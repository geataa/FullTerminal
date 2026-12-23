#if defined(_WIN32)
#include <winsock2.h>
#else
#include <poll.h>
#include <sys/socket.h>
#include <cstdlib>
#include <cwctype>
#endif
#include "database/NativeBackend.h"
#include "database/SqlSyntax.h"
#include <libpq-fe.h>

namespace ft::db {
static std::wstring TypeName(Oid oid){
    static const std::pair<Oid,const wchar_t*> names[]={{16,L"boolean"},{17,L"bytea"},{18,L"\"char\""},{19,L"name"},{20,L"bigint"},{21,L"smallint"},{23,L"integer"},{25,L"text"},
        {26,L"oid"},{114,L"json"},{142,L"xml"},{600,L"point"},{650,L"cidr"},{700,L"real"},{701,L"double precision"},{790,L"money"},{829,L"macaddr"},{869,L"inet"},
        {1000,L"boolean[]"},{1005,L"smallint[]"},{1007,L"integer[]"},{1009,L"text[]"},{1015,L"varchar[]"},{1016,L"bigint[]"},{1022,L"double precision[]"},{1042,L"char"},{1043,L"varchar"},
        {1082,L"date"},{1083,L"time"},{1114,L"timestamp"},{1184,L"timestamptz"},{1186,L"interval"},{1231,L"numeric[]"},{1266,L"timetz"},{1560,L"bit"},{1562,L"varbit"},
        {1700,L"numeric"},{2950,L"uuid"},{2951,L"uuid[]"},{3614,L"tsvector"},{3802,L"jsonb"}};
    for(const auto& [id,name]:names)if(id==oid)return name;
    return L"OID "+std::to_wstring(oid);
}
class PostgresBackend final:public NativeBackend {
    PGconn* db=nullptr;
    std::atomic<bool> cancel=false;
    static bool WaitSocket(int pgSock,bool wantRead,bool wantWrite,int timeoutMs){
#if defined(_WIN32)
        const SOCKET s=(SOCKET)pgSock;
        if(s==INVALID_SOCKET){Sleep(5);return true;}
        fd_set rfds,wfds,efds;FD_ZERO(&rfds);FD_ZERO(&wfds);FD_ZERO(&efds);
        if(wantRead)FD_SET(s,&rfds);
        if(wantWrite)FD_SET(s,&wfds);
        FD_SET(s,&efds);
        timeval tv{timeoutMs/1000,(timeoutMs%1000)*1000};
        return select(0,&rfds,&wfds,&efds,&tv)!=0;
#else
        if(pgSock<0){Sleep(5);return true;}
        pollfd pfd{pgSock,(short)((wantRead?POLLIN:0)|(wantWrite?POLLOUT:0)),0};
        return ::poll(&pfd,1,timeoutMs)!=0;
#endif
    }
    void Close() override {if(db)PQfinish(db);db=nullptr;connected=false;transaction=false;}
    Result Error(PGresult* res=nullptr){
        Result r;r.error=Utf8ToWide(res?PQresultErrorMessage(res):db?PQerrorMessage(db):"Could not initialize libpq.");
        if(res)if(auto state=PQresultErrorField(res,PG_DIAG_SQLSTATE))r.sqlState=Utf8ToWide(state);
        r.lost=db&&PQstatus(db)==CONNECTION_BAD;r.cancelled=r.sqlState==L"57014";
        if(db){const auto st=PQtransactionStatus(db);r.transaction=st==PQTRANS_INTRANS||st==PQTRANS_INERROR;}
        return r;
    }
    bool SendCancel(){
        auto* c=PQcancelCreate(db);if(!c)return false;
        bool ok=false;if(PQcancelStart(c)){
            PostgresPollingStatusType st=PGRES_POLLING_WRITING;
            auto until=GetTickCount64()+3000;
            while(GetTickCount64()<until){
                if(!WaitSocket(PQcancelSocket(c),st==PGRES_POLLING_READING,st==PGRES_POLLING_WRITING,50))continue;
                st=PQcancelPoll(c);if(st==PGRES_POLLING_OK){ok=true;break;}if(st==PGRES_POLLING_FAILED)break;
            }
        }
        PQcancelFinish(c);return ok;
    }
    Value Cell(PGresult* res,int column,size_t& bytes){
        if(PQgetisnull(res,0,column))return {};
        const char* data=PQgetvalue(res,0,column);const auto length=(size_t)PQgetlength(res,0,column);
        if(PQftype(res,column)!=17)return NativeText(data,length,bytes,sink!=nullptr);
        if(!sink&&length>=2&&data[0]=='\\'&&data[1]=='x')return NativeBinary(nullptr,(length-2)/2,false);
        size_t size=0;auto* raw=PQunescapeBytea((const unsigned char*)data,&size);
        auto v=NativeBinary(raw,raw?size:0,sink!=nullptr);PQfreemem(raw);return v;
    }
    Result Execute(const std::wstring& sql,const std::vector<Parameter>& params,int limit) override {
        cancel=false;
        // Rows past the limit are never shown. When skipping them cannot change what the statement does,
        // stop the server instead of reading everything: with a cancel request outside a transaction, and
        // inside one (where a cancel would abort the user's work) by fetching just enough through a cursor.
        const bool early=!sink&&SqlCanStopEarly(sql);
        const bool cursor=early&&params.empty()&&PQtransactionStatus(db)==PQTRANS_INTRANS&&!SqlHasWord(sql,L"LIMIT");
        const bool stoppable=early&&PQtransactionStatus(db)==PQTRANS_IDLE;
        auto text=params.empty()?sql:NumberParameters(sql,L"$",params.size());
        if(cursor){
            const auto part=SplitSql(sql)[0];
            text=L"DECLARE ft_page NO SCROLL CURSOR FOR "+sql.substr(part.start,part.length)+L"\n;FETCH FORWARD "+std::to_wstring(limit+1)+L" FROM ft_page;CLOSE ft_page";
        }
        auto bytesSql=WideToUtf8(text);
        std::vector<std::string> data;std::vector<const char*> values;
        for(const auto& p:params)data.push_back(p.value.text?WideToUtf8(*p.value.text):"");
        for(size_t i=0;i<params.size();++i)values.push_back(params[i].value.text?data[i].c_str():nullptr);
        const bool sent=params.empty()?PQsendQuery(db,bytesSql.c_str()):PQsendQueryParams(db,bytesSql.c_str(),(int)params.size(),nullptr,values.data(),nullptr,nullptr,0);
        if(!sent)return Error();PQsetSingleRowMode(db);
        Result result;ResultSet set;size_t bytes=0;int skipped=0;auto deadline=Deadline();
        bool started=false,cancelling=false,stopping=false,stopTried=false,sunk=false;
        const auto abort=[&](std::wstring why){
            cancelling=true;result.cancelled=true;result.error=std::move(why);
            if(!stopping&&!SendCancel())return false;
            deadline=GetTickCount64()+10000;return true;
        };
        const auto interrupt=[&]{
            if(!cancelling&&(cancel||GetTickCount64()>deadline))return abort(cancel?std::wstring(L"Query cancelled."):TimeoutText());
            return !cancelling||GetTickCount64()<deadline;
        };
        const auto begin=[&](PGresult* res,bool keep){
            started=true;set={};
            if(keep)for(int i=0;i<PQnfields(res);++i){Column c;c.name=Utf8ToWide(PQfname(res,i));c.type=TypeName(PQftype(res,i));c.sqlType=PQftype(res,i)==17?-3:0;c.size=PQfsize(res,i);set.columns.push_back(std::move(c));}
            if(sink&&!sunk&&!set.columns.empty()&&!sink->Begin(set.columns)&&!cancelling)return abort(L"Could not create the export file.");
            return true;
        };
        for(;;){
            if(!interrupt()){Close();result.lost=true;return result;}
            // Consume input only when a result is incomplete: reading ahead on every row would buffer
            // the whole answer in memory and make a cancel wait until all of it was processed.
            if(PQisBusy(db)){
                const int flushed=PQflush(db);if(flushed<0)return Error();
                WaitSocket(PQsocket(db),true,flushed>0,25);
                if(!PQconsumeInput(db)){auto e=Error();e.cancelled=cancelling;return e;}
                continue;
            }
            auto* res=PQgetResult(db);if(!res)break;
            const auto status=PQresultStatus(res);bool alive=true;
            if(status==PGRES_SINGLE_TUPLE||status==PGRES_TUPLES_OK||status==PGRES_COMMAND_OK){
                const bool keep=result.sets.size()<32;
                if(!started)alive=begin(res,keep);
                if(status==PGRES_SINGLE_TUPLE){
                    if(sink){
                        if(!sunk&&!cancelling){Row row;for(int i=0;i<PQnfields(res);++i)row.push_back(Cell(res,i,bytes));if(!sink->Write(row))alive=abort(L"Could not write the export file.");}
                    }else if(keep&&(int)set.rows.size()<limit&&bytes<16*1024*1024){Row row;for(int i=0;i<PQnfields(res);++i)row.push_back(Cell(res,i,bytes));set.rows.push_back(std::move(row));}
                    else{
                        set.limited=true;
                        // A short remainder is cheaper to read than another connection for the cancel request.
                        if(stoppable&&!stopTried&&!cancelling&&++skipped>=1000){stopTried=true;stopping=SendCancel();}
                    }
                }else{
                    sunk|=sink&&!set.columns.empty();
                    const std::string command=PQcmdStatus(res);const auto count=PQcmdTuples(res);
                    if(count&&*count&&!(PQnfields(res)>0&&(command.starts_with("SELECT")||command.starts_with("FETCH"))))set.affected=std::strtoll(count,nullptr,10);
                    if(cursor&&!PQnfields(res)){}
                    else if(keep)result.sets.push_back(std::move(set));else result.information=L"Only the first 32 result sets are displayed.";
                    started=false;
                }
            }else if(status==PGRES_COPY_IN||status==PGRES_COPY_OUT||status==PGRES_COPY_BOTH){
                PQclear(res);Close();result.error=L"Streaming COPY is not supported in the SQL grid. The connection was closed; reconnect to continue.";result.lost=true;return result;
            }else if(status==PGRES_FATAL_ERROR||status==PGRES_BAD_RESPONSE){
                auto e=Error(res);
                if(stopping&&!cancelling&&e.cancelled&&!e.lost){if(started)result.sets.push_back(std::move(set));started=false;}
                else{
                    if(!cancelling)result.error=e.error;
                    result.sqlState=e.sqlState;result.lost=e.lost;result.cancelled|=e.cancelled;
                }
            }
            PQclear(res);
            if(!alive){Close();result.lost=true;return result;}
        }
        const auto st=PQtransactionStatus(db);result.transaction=st==PQTRANS_INTRANS||st==PQTRANS_INERROR;result.lost|=PQstatus(db)==CONNECTION_BAD;return result;
    }
public:
    ~PostgresBackend(){Close();}
    void Cancel() override {cancel=true;}
    Result Open(const Profile& p) override {
        Close();profile=p;autoCommit=true;cancel=false;
        if(p.secretLocked)return NativeError(L"Enter the database password again on this Windows account.");
        const bool strictVerify=p.encrypt&&p.requireTls&&!p.trustCertificate;
        WindowsTrustBundle roots;const auto ca=p.caFile.empty()?(strictVerify?roots.Create():std::wstring{}):p.caFile;
        if(strictVerify&&ca.empty())return NativeError(L"Could not read Windows trusted certificates. Select a PEM CA file.");
        const char* sslMode=!p.encrypt?"disable":(!p.requireTls?"prefer":(p.trustCertificate?"require":"verify-full"));
        std::wstring trimmedDb=p.database;
        while(!trimmedDb.empty()&&iswspace(trimmedDb.front()))trimmedDb.erase(trimmedDb.begin());
        while(!trimmedDb.empty()&&iswspace(trimmedDb.back()))trimmedDb.pop_back();
        std::vector<std::wstring> candidates;
        if(!trimmedDb.empty())candidates.push_back(trimmedDb);
        else candidates={L"",L"postgres",L"template1"};
        Result lastError;
        for(size_t idx=0;idx<candidates.size();++idx){
            Close();
            std::vector<const char*> keys={"host","port","dbname","user","password","sslmode","connect_timeout","client_encoding","application_name","gssencmode"};
            std::vector<std::string> data{WideToUtf8(p.host),std::to_string(p.port),WideToUtf8(candidates[idx]),WideToUtf8(p.user),WideToUtf8(p.password),
                sslMode,"10","UTF8","FullTerminal","disable"};
            if(!ca.empty()){keys.push_back("sslrootcert");data.push_back(WideToUtf8(ca));}
            keys.push_back(nullptr);
            std::vector<const char*> values;for(const auto& v:data)values.push_back(v.c_str());values.push_back(nullptr);
            db=PQconnectStartParams(keys.data(),values.data(),0);SecureZeroMemory(data[4].data(),data[4].size());
            if(!db)return Error();
            bool ok=false;
            if(PQstatus(db)==CONNECTION_BAD){lastError=Finish(Error());}
            else{
                PostgresPollingStatusType pollState=PGRES_POLLING_WRITING;
                auto deadline=GetTickCount64()+10000;
                for(;;){
                    if(cancel||GetTickCount64()>deadline){Close();auto r=NativeError(cancel?L"Connection cancelled.":L"Connection timed out (10 seconds).");r.cancelled=cancel;return r;}
                    if(!WaitSocket(PQsocket(db),pollState==PGRES_POLLING_READING,pollState==PGRES_POLLING_WRITING,50))continue;
                    pollState=PQconnectPoll(db);
                    if(pollState==PGRES_POLLING_OK){ok=true;break;}
                    if(pollState==PGRES_POLLING_FAILED){lastError=Finish(Error());break;}
                }
            }
            if(ok)break;
            const std::string rawErr=db&&PQerrorMessage(db)?PQerrorMessage(db):"";
            Close();
            const bool missingDb=trimmedDb.empty()&&idx+1<candidates.size()&&
                (rawErr.find("3D000")!=std::string::npos||(rawErr.find("does not exist")!=std::string::npos&&rawErr.find("role ")==std::string::npos)||rawErr.find("mevcut değil")!=std::string::npos);
            if(!missingDb)return lastError;
        }
        if(PQsetnonblocking(db,1)!=0){auto r=Finish(Error());Close();return r;}
        connected=true;
        if(const char* actual=PQdb(db);actual&&*actual)profile.database=Utf8ToWide(actual);
        if(p.readOnly){auto r=Query(L"SET default_transaction_read_only=on");if(!r.error.empty()){Close();return r;}}
        Result r;r.connectedDatabase=profile.database;
        r.information=L"PostgreSQL "+std::to_wstring(PQserverVersion(db))+L" · "+profile.database+L" · embedded libpq · "+(PQsslInUse(db)?L"TLS":L"unencrypted");return r;
    }
};
std::unique_ptr<Backend> MakePostgresBackend(){return std::make_unique<PostgresBackend>();}
}
