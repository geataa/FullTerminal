#if defined(_WIN32)
#include <winsock2.h>
#else
#include <sys/socket.h>
#ifndef INVALID_SOCKET
#define INVALID_SOCKET (-1)
#endif
#ifndef SD_BOTH
#define SD_BOTH SHUT_RDWR
#endif
using SOCKET = int;
#endif
#include "database/NativeBackend.h"
#include "database/SqlSyntax.h"
#include <mysql.h>
#include <array>
#include <mutex>

namespace ft::db {
static std::wstring TypeName(const MYSQL_FIELD& f,bool binary){
    const bool wide=f.type==MYSQL_TYPE_BLOB||f.type==MYSQL_TYPE_LONG_BLOB||f.type==MYSQL_TYPE_MEDIUM_BLOB||f.type==MYSQL_TYPE_TINY_BLOB;
    if(wide)return binary?L"blob":L"text";
    switch((int)f.type){
    case MYSQL_TYPE_DECIMAL:case MYSQL_TYPE_NEWDECIMAL:return L"decimal";case MYSQL_TYPE_TINY:return L"tinyint";case MYSQL_TYPE_SHORT:return L"smallint";
    case MYSQL_TYPE_LONG:return L"int";case MYSQL_TYPE_FLOAT:return L"float";case MYSQL_TYPE_DOUBLE:return L"double";case MYSQL_TYPE_TIMESTAMP:return L"timestamp";
    case MYSQL_TYPE_LONGLONG:return L"bigint";case MYSQL_TYPE_INT24:return L"mediumint";case MYSQL_TYPE_DATE:return L"date";case MYSQL_TYPE_TIME:return L"time";
    case MYSQL_TYPE_DATETIME:return L"datetime";case MYSQL_TYPE_YEAR:return L"year";case MYSQL_TYPE_BIT:return L"bit";case 245:return L"json";
    case MYSQL_TYPE_ENUM:return L"enum";case MYSQL_TYPE_SET:return L"set";case MYSQL_TYPE_VAR_STRING:case MYSQL_TYPE_VARCHAR:return binary?L"varbinary":L"varchar";
    case MYSQL_TYPE_STRING:return binary?L"binary":L"char";case MYSQL_TYPE_GEOMETRY:return L"geometry";default:return L"MySQL "+std::to_wstring((int)f.type);
    }
}
class MysqlBackend final:public NativeBackend {
    enum Stop { Running, Cancelled, TimedOut };
    MYSQL* db=nullptr;
    std::atomic<bool> cancel=false;
    std::atomic<int> stop=Running;
    std::mutex socketMutex,watchMutex;
    std::condition_variable watchWake;
    SOCKET socket=INVALID_SOCKET;
    bool threadInitialized=false;
    std::wstring sinkFailure;
    int selectLimit=0; // SQL_SELECT_LIMIT this session currently has; 0 is the server default
    void Close() override {
        {std::lock_guard lock(socketMutex);socket=INVALID_SOCKET;if(db)mysql_close(db);db=nullptr;}
        connected=false;transaction=false;selectLimit=0;
        if(threadInitialized){mysql_thread_end();threadInitialized=false;}
    }
    Result Error(MYSQL_STMT* stmt=nullptr){
        Result r;auto code=stmt?mysql_stmt_errno(stmt):mysql_errno(db);
        r.error=Utf8ToWide(stmt?mysql_stmt_error(stmt):mysql_error(db));r.sqlState=Utf8ToWide(stmt?mysql_stmt_sqlstate(stmt):mysql_sqlstate(db));
        r.lost=code==2006||code==2013||code==2055;r.cancelled=code==1317||code==1969||code==3024;
        if(r.error.empty())r.error=L"MySQL client could not complete the operation.";
        return Outcome(std::move(r));
    }
    Result Outcome(Result r){
        if(stop!=Running){r.cancelled=true;r.error=stop==TimedOut?TimeoutText():L"Query cancelled.";}
        if(!sinkFailure.empty()){r.cancelled=false;r.error=sinkFailure;}
        r.transaction=db&&!r.lost&&(db->server_status&SERVER_STATUS_IN_TRANS);return r;
    }
    static bool Binary(const MYSQL_FIELD& f){return f.charsetnr==63&&(f.type==MYSQL_TYPE_BLOB||f.type==MYSQL_TYPE_LONG_BLOB||f.type==MYSQL_TYPE_MEDIUM_BLOB||f.type==MYSQL_TYPE_TINY_BLOB||f.type==MYSQL_TYPE_STRING||f.type==MYSQL_TYPE_VAR_STRING||f.type==MYSQL_TYPE_BIT||f.type==MYSQL_TYPE_GEOMETRY);}
    static void Columns(ResultSet& set,MYSQL_RES* meta){
        auto fields=mysql_fetch_fields(meta);for(unsigned i=0;i<mysql_num_fields(meta);++i){const auto& f=fields[i];Column c;c.name=Utf8ToWide({f.name,f.name_length});c.type=TypeName(f,Binary(f));c.size=f.length;c.nullable=!(f.flags&NOT_NULL_FLAG);c.primaryKey=f.flags&PRI_KEY_FLAG;c.generated=f.flags&AUTO_INCREMENT_FLAG;c.sqlType=Binary(f)?-3:0;set.columns.push_back(std::move(c));}
    }
    static MYSQL* Dial(const Profile& p,unsigned timeout,unsigned long flags){
        auto* conn=mysql_init(nullptr);if(!conn)return nullptr;
        unsigned localFiles=0,protocol=MYSQL_PROTOCOL_TCP;my_bool tls=p.encrypt&&p.requireTls,verify=p.encrypt&&p.requireTls&&!p.trustCertificate,reconnect=0;
        // There is no socket read timeout: it would close the connection under a long query.
        // Every statement has a watchdog instead, which also covers a network that went silent.
        mysql_options(conn,MYSQL_OPT_CONNECT_TIMEOUT,&timeout);mysql_options(conn,MYSQL_OPT_WRITE_TIMEOUT,&timeout);
        mysql_options(conn,MYSQL_OPT_LOCAL_INFILE,&localFiles);
        mysql_options(conn,MYSQL_OPT_PROTOCOL,&protocol);mysql_options(conn,MYSQL_OPT_RECONNECT,&reconnect);mysql_options(conn,MYSQL_SET_CHARSET_NAME,"utf8mb4");
        mysql_options(conn,MYSQL_OPT_SSL_ENFORCE,&tls);mysql_options(conn,MYSQL_OPT_SSL_VERIFY_SERVER_CERT,&verify);
        const auto ca=WideToUtf8(p.caFile);if(!ca.empty())mysql_ssl_set(conn,nullptr,nullptr,ca.c_str(),nullptr,nullptr);
        const auto host=WideToUtf8(p.host),user=WideToUtf8(p.user),database=WideToUtf8(p.database);auto password=WideToUtf8(p.password);
        mysql_real_connect(conn,host.c_str(),user.c_str(),password.c_str(),database.empty()?nullptr:database.c_str(),p.port,nullptr,flags);
        SecureZeroMemory(password.data(),password.size());return conn; // the caller checks mysql_errno
    }
    void Hangup(){std::lock_guard lock(socketMutex);if(socket!=INVALID_SOCKET)shutdown(socket,SD_BOTH);}
    // Waits beside a running statement. MySQL has no in-band cancel, so a stop request is a
    // KILL QUERY on a second connection: the session, its transaction and variables survive.
    class Watchdog {
        MysqlBackend& owner;const unsigned long id;const ULONGLONG deadline;bool done=false;std::thread thread;
        void Work(){
            std::unique_lock lock(owner.watchMutex);
            const auto finished=[&]{return done;};
            for(auto now=GetTickCount64();!done&&!owner.cancel&&now<deadline;now=GetTickCount64())
                owner.watchWake.wait_for(lock,std::chrono::milliseconds(std::min<ULONGLONG>(deadline-now,60000)));
            if(done)return;
            owner.stop=owner.cancel?Cancelled:TimedOut;lock.unlock();
            bool killed=false;
            if(!mysql_thread_init()){
                if(auto* control=Dial(owner.profile,5,0)){
                    killed=!mysql_errno(control)&&!mysql_query(control,("KILL QUERY "+std::to_string(id)).c_str());mysql_close(control);
                }mysql_thread_end();
            }
            lock.lock();
            // Closing the socket is the last resort: it loses the session but always ends the wait.
            if(!killed||!owner.watchWake.wait_for(lock,std::chrono::seconds(10),finished)){if(!done){lock.unlock();owner.Hangup();}}
        }
    public:
        Watchdog(MysqlBackend& o,ULONGLONG until):owner(o),id(mysql_thread_id(o.db)),deadline(until),thread([this]{Work();}){}
        ~Watchdog(){{std::lock_guard lock(owner.watchMutex);done=true;}owner.watchWake.notify_all();thread.join();}
    };
    Result Execute(const std::wstring& sql,const std::vector<Parameter>& params,int limit) override {
        cancel=false;stop=Running;sinkFailure.clear();
        Result r;
        {
            Watchdog watch(*this,Deadline());
            // The server stops at the grid's limit by itself; statements with side effects or their own LIMIT keep the default.
            const int wanted=!sink&&SqlCanStopEarly(sql,SqlFlavor::MySql)&&!SqlHasWord(sql,L"LIMIT",SqlFlavor::MySql)?limit+1:0;
            if(wanted!=selectLimit){
                const auto set="SET SQL_SELECT_LIMIT="+(wanted?std::to_string(wanted):std::string("DEFAULT"));
                if(mysql_real_query(db,set.data(),(unsigned long)set.size()))return Error();
                selectLimit=wanted;
            }
            r=params.empty()?Text(sql,limit):Prepared(sql,params,limit);
        }
        if(stop!=Running&&!r.lost){
            // A KILL that arrived after the statement ended must not hit the user's next one.
            if(mysql_query(db,"DO 0")&&(mysql_errno(db)==2006||mysql_errno(db)==2013))r.lost=true;
        }
        return Outcome(std::move(r));
    }
    // Nowhere to write: end the statement on the server and only read what is already on its way.
    void SinkFailed(const wchar_t* why){sinkFailure=why;Cancel();}
    void Keep(Result& r,ResultSet& set,bool keep){if(keep)r.sets.push_back(std::move(set));else r.information=L"Only the first 32 result sets are displayed.";}
    Result Text(const std::wstring& sql,int limit){
        const auto query=WideToUtf8(sql);Result r;size_t bytes=0;bool sunk=false;
        if(mysql_real_query(db,query.data(),(unsigned long)query.size()))return Error();
        for(;;){
            ResultSet set;auto* res=mysql_use_result(db);const bool keep=r.sets.size()<32;
            if(res){
                struct Guard{MYSQL_RES* p;~Guard(){mysql_free_result(p);}}guard{res};
                if(keep)Columns(set,res);
                if(sink&&!sunk&&!sink->Begin(set.columns))SinkFailed(L"Could not create the export file.");
                const auto* fields=mysql_fetch_fields(res);const auto count=mysql_num_fields(res);
                while(auto row=mysql_fetch_row(res)){
                    const bool store=sink?!sunk&&sinkFailure.empty():keep&&(int)set.rows.size()<limit&&bytes<16*1024*1024;
                    if(!store){set.limited=true;continue;}
                    Row values;auto lengths=mysql_fetch_lengths(res);
                    for(unsigned i=0;i<count;++i)values.push_back(!row[i]?Value{}:Binary(fields[i])?NativeBinary(row[i],lengths[i],sink!=nullptr):NativeText(row[i],lengths[i],bytes,sink!=nullptr));
                    if(!sink)set.rows.push_back(std::move(values));
                    else if(!sink->Write(values))SinkFailed(L"Could not write the export file.");
                }
                if(mysql_errno(db))return Error();
                sunk=true;
            }else if(mysql_field_count(db))return Error();
            else if(const auto count=mysql_affected_rows(db);count!=(my_ulonglong)-1)set.affected=(int64_t)count;
            Keep(r,set,keep);
            const auto next=mysql_next_result(db);if(next<0)break;if(next>0){auto e=Error();e.sets=std::move(r.sets);return e;}
        }
        return r;
    }
    Result Prepared(const std::wstring& sql,const std::vector<Parameter>& params,int limit){
        const auto query=WideToUtf8(sql);Result r;size_t bytes=0;bool sunk=false;
        auto* stmt=mysql_stmt_init(db);if(!stmt)return NativeError(L"Could not allocate a MySQL statement.");
        struct Guard{MYSQL_STMT* stmt;~Guard(){mysql_stmt_close(stmt);}}guard{stmt};
        if(mysql_stmt_prepare(stmt,query.data(),(unsigned long)query.size()))return Error(stmt);
        if(mysql_stmt_param_count(stmt)!=params.size())return NativeError(L"SQL parameter count mismatch.");
        std::vector<std::string> data(params.size());std::vector<MYSQL_BIND> binds(params.size());std::vector<unsigned long> lengths(params.size());std::vector<my_bool> nulls(params.size());
        for(size_t i=0;i<params.size();++i){data[i]=params[i].value.text?WideToUtf8(*params[i].value.text):"";lengths[i]=(unsigned long)data[i].size();nulls[i]=!params[i].value.text;auto& b=binds[i];b.buffer_type=MYSQL_TYPE_STRING;b.buffer=data[i].data();b.buffer_length=lengths[i];b.length=&lengths[i];b.is_null=&nulls[i];}
        if(mysql_stmt_bind_param(stmt,binds.data())||mysql_stmt_execute(stmt))return Error(stmt);
        for(;;){
            ResultSet set;auto* meta=mysql_stmt_result_metadata(stmt);const bool keep=r.sets.size()<32;
            if(meta){
                struct MetaGuard{MYSQL_RES* p;~MetaGuard(){mysql_free_result(p);}}metaGuard{meta};
                const auto n=mysql_num_fields(meta);if(keep)Columns(set,meta);
                if(sink&&!sunk&&!sink->Begin(set.columns))SinkFailed(L"Could not create the export file.");
                std::vector<std::array<char,4096>> buffers(n);std::vector<MYSQL_BIND> output(n);std::vector<unsigned long> sizes(n);std::vector<my_bool> isNull(n),truncated(n);
                for(unsigned i=0;i<n;++i){auto& b=output[i];b.buffer_type=MYSQL_TYPE_STRING;b.buffer=buffers[i].data();b.buffer_length=(unsigned long)buffers[i].size();b.length=&sizes[i];b.is_null=&isNull[i];b.error=&truncated[i];}
                if(mysql_stmt_bind_result(stmt,output.data()))return Error(stmt);
                const auto* fields=mysql_fetch_fields(meta);
                int code;while((code=mysql_stmt_fetch(stmt))!=MYSQL_NO_DATA){
                    if(code!=0&&code!=MYSQL_DATA_TRUNCATED)return Error(stmt);
                    const bool store=sink?!sunk&&sinkFailure.empty():keep&&(int)set.rows.size()<limit&&bytes<16*1024*1024;
                    if(!store){set.limited=true;continue;}
                    Row row;
                    for(unsigned i=0;i<n;++i){
                        if(isNull[i]){row.push_back({});continue;}
                        const bool binary=Binary(fields[i]);const char* cell=buffers[i].data();std::string text;auto have=std::min<unsigned long>(sizes[i],(unsigned long)buffers[i].size());
                        if(sizes[i]>have&&(sink||!binary)){
                            text.resize(sink?sizes[i]:std::min<unsigned long>(sizes[i],131072));auto b=output[i];b.buffer=text.data();b.buffer_length=(unsigned long)text.size();
                            if(mysql_stmt_fetch_column(stmt,&b,i,0))return Error(stmt);
                            cell=text.data();have=(unsigned long)text.size();
                        }
                        auto v=binary?NativeBinary(cell,sink?have:sizes[i],sink!=nullptr):NativeText(cell,have,bytes,sink!=nullptr);
                        v.truncated|=!sink&&!binary&&sizes[i]>have;row.push_back(std::move(v));
                    }
                    if(!sink)set.rows.push_back(std::move(row));
                    else if(!sink->Write(row))SinkFailed(L"Could not write the export file.");
                }
                sunk=true;
            }else if(const auto count=mysql_stmt_affected_rows(stmt);count!=(my_ulonglong)-1)set.affected=(int64_t)count;
            Keep(r,set,keep);
            const auto next=mysql_stmt_next_result(stmt);if(next<0)break;if(next>0)return Error(stmt);
        }
        return r;
    }
public:
    ~MysqlBackend(){Close();}
    void Cancel() override {{std::lock_guard lock(watchMutex);cancel=true;}watchWake.notify_all();}
    Result Open(const Profile& p) override {
        Close();profile=p;autoCommit=true;cancel=false;stop=Running;
        if(p.secretLocked)return NativeError(L"Enter the database password again on this Windows account.");
        static std::once_flag once;static bool initialized=false;std::call_once(once,[]{initialized=mysql_library_init(0,nullptr,nullptr)==0;});
        if(!initialized)return NativeError(L"Could not initialize the embedded MariaDB client.");
        if(mysql_thread_init())return NativeError(L"Could not initialize MySQL client thread.");threadInitialized=true;
        db=Dial(p,10,CLIENT_MULTI_STATEMENTS|CLIENT_MULTI_RESULTS|CLIENT_FOUND_ROWS);if(!db)return NativeError(L"Could not initialize the embedded MariaDB client.");
        if(mysql_errno(db)){auto r=Finish(Error());Close();return r;}
        {std::lock_guard lock(socketMutex);socket=(SOCKET)mysql_get_socket(db);}
        if(cancel){Close();return NativeError(L"Connection cancelled.");}
        if(p.encrypt&&p.requireTls&&!mysql_get_ssl_cipher(db)){Close();return NativeError(L"The server did not negotiate the required TLS connection.");}
        connected=true;if(p.readOnly){auto r=Query(L"SET SESSION TRANSACTION READ ONLY");if(!r.error.empty()){Close();return r;}}
        Result r;r.connectedDatabase=p.database;r.information=L"MySQL/MariaDB "+Utf8ToWide(mysql_get_server_info(db))+L" · embedded Connector/C · "+(mysql_get_ssl_cipher(db)?L"TLS":L"unencrypted");return r;
    }
};
std::unique_ptr<Backend> MakeMysqlBackend(){return std::make_unique<MysqlBackend>();}
}
