#if defined(_WIN32)
#include <winsock2.h>
using SockLen = int;
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <unistd.h>
#ifndef INVALID_SOCKET
#define INVALID_SOCKET (-1)
#endif
using SOCKET = int;
using SockLen = socklen_t;
inline int closesocket(int s){return ::close(s);}
#endif
#include "database/NativeBackend.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

using namespace ft;using namespace ft::db;using namespace std::string_literals;
static Parameter P(std::optional<std::wstring> s){Parameter p;p.value.text=std::move(s);return p;}
static Result Query(Backend& db,const std::wstring& sql,std::vector<Parameter> params={}){Request r;r.sql=sql;r.parameters=std::move(params);return db.Run(r);}
static void Good(const Result& r){if(!r.error.empty()){std::fprintf(stderr,"Database operation failed: %s\n",WideToUtf8(r.error).c_str());}assert(r.error.empty());assert(!r.lost);}
static std::wstring Env(const wchar_t* key){
#if defined(_WIN32)
    wchar_t* value=nullptr;size_t n=0;_wdupenv_s(&value,&n,key);std::wstring out=value?value:L"";if(value){SecureZeroMemory(value,n*sizeof(wchar_t));free(value);}return out;
#else
    const char* v=std::getenv(WideToUtf8(key).c_str());return v?Utf8ToWide(v):L"";
#endif
}

// Shared by the live servers: grid edits, filters, exports and the stop-at-limit path on real types.
static Table Describe(Backend& db,const std::wstring& database,const std::wstring& schema,const wchar_t* name,std::vector<Column>& columns){
    Table t{database,schema,name,L"TABLE"};Request q;q.action=Action::Describe;q.table=t;auto r=db.Run(q);Good(r);columns=r.sets[0].columns;assert(!columns.empty());return t;
}
static Result Load(Backend& db,Engine e,const Table& t,const std::vector<Column>& c,int sort=-1,int filter=-1,FilterOp op=FilterOp::Equals,const wchar_t* text=L""){
    Request q;q.sql=SelectTable(e,t,c,sort,true,0,201,filter,op);q.rowLimit=200;
    if(filter>=0&&FilterNeedsValue(op))q.parameters.push_back(P(FilterText(e,op,text)));
    auto r=db.Run(q);if(!r.error.empty())std::fprintf(stderr,"%s\n",WideToUtf8(q.sql).c_str());Good(r);return r;
}
static void EditEveryColumn(Backend& db,Engine e,const Table& t,const std::vector<Column>& c,int column,const wchar_t* value){
    // Every other column takes part in the "row unchanged" check, so each type must compare to its own text.
    auto rows=Load(db,e,t,c).sets[0].rows;assert(!rows.empty());
    for(const auto& row:rows){auto updated=row;updated[column].text=value;std::wstring why;auto edit=UpdateRow(e,t,c,row,updated,false,why);assert(edit);
        Request q;q.action=Action::Edit;q.edits={*edit};Good(db.Run(q));}
}
static double Seconds(ULONGLONG since){return (GetTickCount64()-since)/1000.0;}
static std::string ExportText(Backend& db,Engine e,const Table& t,const std::vector<Column>& c,ExportFormat format){
    const std::wstring path=L"live-export."+std::wstring(ExportExtension(format));
    auto sink=std::make_shared<FileSink>(path,format,e,t,c);Request q;q.action=Action::Export;q.sql=SelectAll(e,t,c,-1,false);q.sink=sink;
    Good(db.Run(q));std::wstring why;assert(sink->End(true,why));
    std::FILE* f=std::fopen(WideToUtf8(path).c_str(),"rb");assert(f);std::string out;char b[65536];for(size_t n;(n=std::fread(b,1,sizeof(b),f))>0;)out.append(b,n);std::fclose(f);std::remove(WideToUtf8(path).c_str());return out;
}
static void PostgresTypes(Backend& db,const std::wstring& database){
    const auto e=Engine::PostgreSQL;std::vector<Column> c;
    Good(Query(db,L"DROP SCHEMA IF EXISTS ft_live CASCADE; CREATE SCHEMA ft_live"));
    Good(Query(db,L"CREATE TABLE ft_live.typed(j json,id int PRIMARY KEY,note text,jb jsonb,x xml,p point,f real,d double precision,ts timestamptz,a int[],ch char(5),b boolean,n numeric(20,4),i inet,twice int GENERATED ALWAYS AS (id*2) STORED);"
        L"INSERT INTO ft_live.typed VALUES('{\"a\": 1}',1,'50% off','{\"b\":2}','<x/>','(1,2)',0.1,0.1::float8+0.2,now(),'{1,2}','ab',true,1.5,'10.0.0.1'); INSERT INTO ft_live.typed(id,note) VALUES(2,'50 off')"));
    auto t=Describe(db,database,L"ft_live",L"typed",c);assert(c.size()==15&&c[1].primaryKey&&c[14].computed);
    EditEveryColumn(db,e,t,c,2,L"changed 5%");
    assert(Load(db,e,t,c,0).sets[0].rows.size()==2); // sort by json
    assert(Load(db,e,t,c,-1,2,FilterOp::Contains,L"5%").sets[0].rows.size()==2&&Load(db,e,t,c,-1,0,FilterOp::Contains,L"\"A\"").sets[0].rows.size()==1);
    assert(Load(db,e,t,c,-1,1,FilterOp::GreaterEq,L"2").sets[0].rows.size()==1&&Load(db,e,t,c,-1,7,FilterOp::Equals,L"0.30000000000000004").sets[0].rows.size()==1&&Load(db,e,t,c,-1,4,FilterOp::IsNull).sets[0].rows.size()==1);
    Request q;q.action=Action::Count;q.sql=CountTable(e,t,c,2,FilterOp::EndsWith);q.parameters={P(FilterText(e,FilterOp::EndsWith,L"5%"))};auto r=db.Run(q);Good(r);assert(r.total==2);
    // The first column of this table cannot be ordered and there is no key.
    Good(Query(db,L"CREATE TABLE ft_live.odd(j json,p point,\"Name\" text); INSERT INTO ft_live.odd VALUES('{}','(0,0)','x')"));
    t=Describe(db,database,L"ft_live",L"odd",c);assert(Load(db,e,t,c).sets[0].rows.size()==1);
    // Indexes, keys, DDL; the generated definition must be executable.
    Good(Query(db,L"CREATE TABLE ft_live.parent(a int,b int,PRIMARY KEY(a,b)); CREATE TABLE ft_live.child(id int GENERATED ALWAYS AS IDENTITY PRIMARY KEY,a int,b int,data bytea,ok boolean DEFAULT true,CONSTRAINT fk FOREIGN KEY(a,b) REFERENCES ft_live.parent(a,b) ON DELETE CASCADE,CHECK(a>0));"
        L"CREATE INDEX child_low ON ft_live.child(lower(ok::text),b DESC); INSERT INTO ft_live.parent VALUES(1,2); INSERT INTO ft_live.child(a,b,data) VALUES(1,2,'\\x00ff'),(NULL,NULL,NULL); CREATE VIEW ft_live.v AS SELECT id FROM ft_live.child"));
    t=Describe(db,database,L"ft_live",L"child",c);q={};q.action=Action::Details;q.table=t;r=db.Run(q);Good(r);assert(r.information.empty()&&r.sets.size()==3);
    assert(r.sets[0].rows.size()==2&&r.sets[0].rows[0][1].text==L"PRIMARY"&&r.sets[0].rows[1][3].text==L"lower(ok::text), b");
    assert(r.sets[1].rows.size()==1&&r.sets[1].rows[0][1].text==L"a, b"&&r.sets[1].rows[0][2].text==L"ft_live.parent"&&r.sets[1].rows[0][3].text==L"a, b");
    const auto ddl=*r.sets[2].rows[0][0].text;const auto insert=ExportText(db,e,t,c,ExportFormat::SqlInsert);
    assert(ExportText(db,e,t,c,ExportFormat::Json).find("{\"id\":1,\"a\":1,\"b\":2,\"data\":\"0x00ff\",\"ok\":true}")!=std::string::npos);
    Good(Query(db,L"DROP TABLE ft_live.child CASCADE"));auto again=Query(db,ddl);if(!again.error.empty())std::fprintf(stderr,"%s\n",WideToUtf8(ddl).c_str());Good(again);
    Good(Query(db,Utf8ToWide(insert)));r=Query(db,L"SELECT count(*),max(id),max(encode(data,'hex')) FROM ft_live.child");Good(r);assert(r.sets[0].rows[0][0].text==L"2"&&r.sets[0].rows[0][1].text==L"2"&&r.sets[0].rows[0][2].text==L"00ff");
    q.table={database,L"ft_live",L"parent",L"TABLE"};Good(db.Run(q));
    Good(Query(db,L"CREATE VIEW ft_live.v AS SELECT id FROM ft_live.child"));q.table.name=L"v";r=db.Run(q);Good(r);assert(r.sets[2].rows[0][0].text->find(L"CREATE OR REPLACE VIEW ft_live.v")==0);
}
static void PostgresBig(Backend& db,const std::wstring& database,Profile p){
    Good(Query(db,L"CREATE TABLE ft_live.big AS SELECT i AS id,md5(i::text) AS hash,repeat('x',60) AS pad FROM generate_series(1,2000000) i"));
    Request q;q.sql=L"SELECT * FROM ft_live.big";q.rowLimit=1000;auto start=GetTickCount64();auto r=db.Run(q);auto took=Seconds(start);Good(r);
    assert(r.sets.size()==1&&r.sets[0].limited&&r.sets[0].rows.size()==1000&&r.sets[0].affected==-1&&!r.cancelled);std::printf("PostgreSQL live: first 1000 of 2,000,000 rows in %.2f s\n",took);assert(took<5);
    r=Query(db,L"SELECT count(*) FROM ft_live.big");Good(r);assert(r.sets[0].rows[0][0].text==L"2000000");
    // Inside a transaction the user's uncommitted work must survive the early stop.
    Good(Query(db,L"BEGIN; CREATE TABLE ft_live.pending(a int); INSERT INTO ft_live.pending VALUES(1)"));
    start=GetTickCount64();r=db.Run(q);took=Seconds(start);Good(r);assert(r.transaction&&r.sets.size()==1&&r.sets[0].limited&&r.sets[0].rows.size()==1000&&took<5);
    r=Query(db,L"SELECT count(*) FROM ft_live.pending");Good(r);assert(r.sets[0].rows[0][0].text==L"1");Good(Query(db,L"COMMIT"));
    // A function that may have side effects runs for every row, as it did before.
    Good(Query(db,L"CREATE SEQUENCE ft_live.seq"));q.sql=L"SELECT nextval('ft_live.seq') FROM ft_live.big WHERE id<=5000";r=db.Run(q);Good(r);assert(r.sets[0].limited);
    r=Query(db,L"SELECT last_value FROM ft_live.seq");Good(r);assert(r.sets[0].rows[0][0].text==L"5000");
    std::vector<Column> c;auto t=Describe(db,database,L"ft_live",L"big",c);start=GetTickCount64();const auto csv=ExportText(db,Engine::PostgreSQL,t,c,ExportFormat::Csv);
    assert(std::count(csv.begin(),csv.end(),'\n')==2000001);std::printf("PostgreSQL live: 2,000,000 rows exported in %.2f s\n",Seconds(start));
    std::thread cancel([&]{Sleep(300);db.Cancel();});start=GetTickCount64();r=Query(db,L"SELECT nextval('ft_live.seq'),b.* FROM ft_live.big b,ft_live.big c");cancel.join();assert(r.cancelled&&!r.lost&&Seconds(start)<8);
    p.queryTimeout=1;p.readOnly=false;Good(db.Open(p));start=GetTickCount64();r=Query(db,L"SELECT pg_sleep(20)");assert(r.cancelled&&!r.lost&&r.error.find(L"1 second")!=r.error.npos&&Seconds(start)<6);p.queryTimeout=30;Good(db.Open(p));
    Good(Query(db,L"DROP SCHEMA ft_live CASCADE"));
}
static void MysqlLive(){
    Profile p;p.engine=Engine::MySQL;p.host=Env(L"FT_MYSQL_HOST");p.port=_wtoi(Env(L"FT_MYSQL_PORT").c_str());if(!p.port)p.port=3306;
    p.database=Env(L"FT_MYSQL_DATABASE");p.user=Env(L"FT_MYSQL_USER");p.password=Env(L"FT_MYSQL_PASSWORD");p.trustCertificate=true;assert(!p.database.empty());
    const auto e=Engine::MySQL;auto db=MakeBackend(e);Good(db->Open(p));
    Good(Query(*db,L"SET FOREIGN_KEY_CHECKS=0; DROP TABLE IF EXISTS ft_child,ft_parent,ft_typed,ft_big; DROP PROCEDURE IF EXISTS ft_proc; SET FOREIGN_KEY_CHECKS=1"));
    Good(Query(*db,L"CREATE TABLE ft_typed(id INT PRIMARY KEY,note VARCHAR(50),j JSON,f FLOAT,d DOUBLE,n DECIMAL(20,4),ts TIMESTAMP DEFAULT CURRENT_TIMESTAMP,en ENUM('a','b'),dt DATETIME(3),twice INT GENERATED ALWAYS AS (id*2) STORED);"
        L"INSERT INTO ft_typed(id,note,j,f,d,n,en,dt) VALUES(1,'50% off','{\"a\": 1}',0.1,0.1,1.5,'a','2026-01-02 03:04:05.678'),(2,'Türkçe 😃',NULL,NULL,NULL,NULL,NULL,NULL)"));
    std::vector<Column> c;auto t=Describe(*db,p.database,p.database,L"ft_typed",c);assert(c.size()==10&&c[0].primaryKey&&!c[6].generated&&c[9].computed);
    EditEveryColumn(*db,e,t,c,1,L"it's \\ 5%");
    assert(Load(*db,e,t,c,-1,1,FilterOp::EndsWith,L"5%").sets[0].rows.size()==2&&Load(*db,e,t,c,-1,3,FilterOp::Equals,L"0.1").sets[0].rows.size()==1&&Load(*db,e,t,c,2,0,FilterOp::Greater,L"1").sets[0].rows.size()==1);
    Request q;q.action=Action::Count;q.sql=CountTable(e,t,c);auto r=db->Run(q);Good(r);assert(r.total==2);
    const auto insert=ExportText(*db,e,t,c,ExportFormat::SqlInsert);Good(Query(*db,L"DELETE FROM ft_typed"));Good(Query(*db,Utf8ToWide(insert)));
    r=Query(*db,L"SELECT note,CAST(j AS CHAR) FROM ft_typed WHERE id=1");Good(r);assert(r.sets[0].rows[0][0].text==L"it's \\ 5%"&&r.sets[0].rows[0][1].text==L"{\"a\": 1}"&&r.sets[0].affected==-1);
    Good(Query(*db,L"CREATE TABLE ft_parent(a INT,b INT,PRIMARY KEY(a,b)); CREATE TABLE ft_child(id INT AUTO_INCREMENT PRIMARY KEY,a INT,b INT,UNIQUE KEY u(b),CONSTRAINT ft_fk FOREIGN KEY(a,b) REFERENCES ft_parent(a,b) ON DELETE CASCADE)"));
    q={};q.action=Action::Details;q.table={p.database,p.database,L"ft_child",L"TABLE"};r=db->Run(q);Good(r);assert(r.information.empty()&&r.sets[0].rows[0][1].text==L"PRIMARY"&&r.sets[0].rows.size()>=2);
    assert(r.sets[1].rows.size()==1&&r.sets[1].rows[0][1].text==L"a, b"&&r.sets[1].rows[0][3].text==L"a, b"&&r.sets[2].rows[0][0].text->find(L"CREATE TABLE")==0);
    // Stop at the limit, without leaking it into statements with side effects.
    Good(Query(*db,L"CREATE TABLE ft_big(id INT AUTO_INCREMENT PRIMARY KEY,pad CHAR(100)); INSERT INTO ft_big(pad) VALUES('x'),('x'),('x'),('x'),('x'),('x'),('x'),('x')"));
    for(int i=0;i<16;++i)Good(Query(*db,L"INSERT INTO ft_big(pad) SELECT pad FROM ft_big"));
    q={};q.sql=L"SELECT * FROM ft_big";q.rowLimit=1000;auto start=GetTickCount64();r=db->Run(q);Good(r);assert(r.sets[0].limited&&r.sets[0].rows.size()==1000);std::printf("MySQL live: first 1000 of 524,288 rows in %.2f s\n",Seconds(start));
    Good(Query(*db,L"CREATE TEMPORARY TABLE ft_copy AS SELECT * FROM ft_big"));r=Query(*db,L"SELECT count(*) FROM ft_copy");Good(r);assert(r.sets[0].rows[0][0].text==L"524288");
    t=Describe(*db,p.database,p.database,L"ft_big",c);const auto csv=ExportText(*db,e,t,c,ExportFormat::Csv);assert(std::count(csv.begin(),csv.end(),'\n')==524289);
    // Cancel and the time limit end the statement but keep the session (temporary table, transaction).
    Good(Query(*db,L"START TRANSACTION; UPDATE ft_typed SET note='open' WHERE id=2"));
    std::thread cancel([&]{Sleep(300);db->Cancel();});start=GetTickCount64();r=Query(*db,L"SELECT SLEEP(20)");cancel.join();assert(r.cancelled&&!r.lost&&r.transaction&&Seconds(start)<8);
    r=Query(*db,L"SELECT note FROM ft_typed WHERE id=2");Good(r);assert(r.sets[0].rows[0][0].text==L"open");q={};q.action=Action::Rollback;Good(db->Run(q));
    r=Query(*db,L"SELECT count(*) FROM ft_copy");Good(r);
    Good(Query(*db,L"CREATE PROCEDURE ft_proc() BEGIN SELECT 1; SELECT 2; END"));r=Query(*db,L"CALL ft_proc()");Good(r);assert(r.sets.size()==3);
    r=Query(*db,L"SELECT missing_column FROM ft_big");assert(!r.error.empty()&&!r.lost&&!r.cancelled);
    p.queryTimeout=1;Good(db->Open(p));start=GetTickCount64();r=Query(*db,L"SELECT count(*) FROM ft_big a,ft_big b WHERE a.pad<>b.pad");assert(r.cancelled&&!r.lost&&r.error.find(L"1 second")!=r.error.npos&&Seconds(start)<8);
    Good(Query(*db,L"DROP TABLE ft_child,ft_parent,ft_typed,ft_big; DROP PROCEDURE ft_proc"));
    puts("MySQL live PASS: types, grid edits, filters, exports, structure, stop at limit, cancel and time limit without losing the session.");
}
static void PostgresLive(){
    Profile p;p.host=Env(L"PGHOST");p.port=_wtoi(Env(L"PGPORT").c_str());if(!p.port)p.port=5432;
    p.database=Env(L"PGDATABASE");p.user=Env(L"PGUSER");p.password=Env(L"PGPASSWORD");p.encrypt=Env(L"PGSSLMODE")!=L"disable";p.trustCertificate=true;
    assert(!p.password.empty());auto db=MakeBackend(Engine::PostgreSQL);
    auto openRes=db->Open(p);Good(openRes);
    const auto expectedDb=p.database.empty()?openRes.connectedDatabase:p.database;
    assert(!expectedDb.empty());
    auto r=Query(*db,L"SELECT current_database(),current_user,version()");Good(r);assert(r.sets[0].rows[0][0].text==expectedDb);assert(r.sets[0].rows[0][1].text==p.user);
    Request req;req.action=Action::Catalog;r=db->Run(req);Good(r);
    assert(!r.databases.empty()&&!r.schemas.empty());
    std::printf("PostgreSQL live: catalogue read (%zu dbs, %zu schemas, %zu tables).\n",r.databases.size(),r.schemas.size(),r.tables.size());
    Good(Query(*db,L"CREATE TEMPORARY TABLE ft_native_test(id integer PRIMARY KEY, txt text, amount numeric(20,4), generated_id bigint GENERATED ALWAYS AS IDENTITY)"));
    r=Query(*db,L"SELECT n.nspname FROM pg_namespace n WHERE n.oid=pg_my_temp_schema()");Good(r);Table table{expectedDb,*r.sets[0].rows[0][0].text,L"ft_native_test",L"TABLE"};
    req={};req.action=Action::Describe;req.table=table;r=db->Run(req);Good(r);auto columns=r.sets[0].columns;assert(columns.size()==4&&columns[0].primaryKey&&columns[3].generated);
    Good(Query(*db,L"INSERT INTO ft_native_test(id,txt,amount) VALUES (?,?,?),(?,?,?),(?,?,?)",{P(L"1"),P(L"Türkçe 😃 ' ; --"),P(L"1234567890123.4567"),P(L"2"),P(L""),P(L"0"),P(L"3"),P(std::nullopt),P(std::nullopt)}));
    r=Query(*db,L"SELECT txt,amount FROM ft_native_test ORDER BY id");Good(r);assert(r.sets[0].rows.size()==3);assert(r.sets[0].rows[0][0].text==L"Türkçe 😃 ' ; --");assert(r.sets[0].rows[0][1].text==L"1234567890123.4567");assert(r.sets[0].rows[1][0].text==L"");assert(!r.sets[0].rows[2][0].text);
    req={};req.sql=L"SELECT generate_series(1,100)";req.rowLimit=3;r=db->Run(req);Good(r);assert(r.sets[0].limited&&r.sets[0].rows.size()==3);
    r=Query(*db,L"SELECT 1; SELECT 2;");Good(r);assert(r.sets.size()==2);
    r=Query(*db,L"SELECT * FROM ft_native_test ORDER BY id");Good(r);auto original=r.sets[0].rows[0],updated=original;updated[1].text=L"edited";std::wstring error;
    auto edit=UpdateRow(Engine::PostgreSQL,table,columns,original,updated,false,error);assert(edit);
    req={};req.action=Action::Edit;req.edits={*edit};Good(db->Run(req));
    r=db->Run(req);assert(!r.error.empty()&&!r.transaction); // stale edit rolls back
    req={};req.action=Action::AutoCommit;req.flag=false;Good(db->Run(req));
    r=Query(*db,L"UPDATE ft_native_test SET txt='rollback' WHERE id=1");Good(r);assert(r.transaction);
    req.action=Action::Rollback;r=db->Run(req);Good(r);assert(!r.transaction);
    req.action=Action::AutoCommit;req.flag=true;Good(db->Run(req));
    r=Query(*db,L"SELECT txt FROM ft_native_test WHERE id=1");Good(r);assert(r.sets[0].rows[0][0].text==L"edited");
    Good(Query(*db,L"BEGIN; UPDATE ft_native_test SET txt='outer transaction' WHERE id=1"));
    r=Query(*db,L"SELECT * FROM ft_native_test WHERE id=1");Good(r);original=r.sets[0].rows[0];updated=original;updated[1].text=L"savepoint edit";
    edit=UpdateRow(Engine::PostgreSQL,table,columns,original,updated,false,error);assert(edit);req={};req.action=Action::Edit;req.edits={*edit};
    r=db->Run(req);Good(r);assert(r.transaction);r=db->Run(req);assert(!r.error.empty()&&r.transaction);
    req.action=Action::Rollback;Good(db->Run(req));r=Query(*db,L"SELECT txt FROM ft_native_test WHERE id=1");Good(r);assert(r.sets[0].rows[0][0].text==L"edited");
    r=Query(*db,L"SELECT definitely_missing_column FROM ft_native_test");assert(!r.error.empty()&&!r.lost);
    Good(Query(*db,L"SELECT 1"));
    std::thread cancel([&]{Sleep(200);db->Cancel();});r=Query(*db,L"SELECT pg_sleep(10)");cancel.join();assert(r.cancelled&&!r.lost);Good(Query(*db,L"SELECT 1"));
    Good(Query(*db,L"DROP TABLE pg_temp.ft_native_test"));req={};req.action=Action::Disconnect;Good(db->Run(req));
    Good(db->Open(p));Good(Query(*db,L"SELECT 1"));
    PostgresTypes(*db,expectedDb);PostgresBig(*db,expectedDb,p);
    p.readOnly=true;Good(db->Open(p));r=Query(*db,L"SHOW transaction_read_only");Good(r);assert(r.sets[0].rows[0][0].text==L"on");
    // Terminate this fixture's own backend only, never another user's session.
    r=Query(*db,L"SELECT pg_terminate_backend(pg_backend_pid())");assert(r.lost);
    Good(db->Open(p));Good(Query(*db,L"SELECT 1"));
    puts("PostgreSQL live PASS: auth, metadata, temporary-table CRUD, Unicode/NULL/empty, decimal, row limit, multiple results, rollback, stale edits, cancellation, reconnect, read-only.");
}
int main(int argc,char** argv){
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(argc>1&&std::string(argv[1])=="--postgres-live"){PostgresLive();return 0;}
    if(argc>1&&std::string(argv[1])=="--mysql-live"){MysqlLive();return 0;}
    assert(NumberParameters(L"SELECT ? AS \"?\", '?' /* ? */ -- ?\n, ?",L"$",2)==L"SELECT $1 AS \"?\", '?' /* ? */ -- ?\n, $2");
    assert(NumberParameters(L"SELECT $$?$$, $body$ ? $body$, ?",L"@p",1)==L"SELECT $$?$$, $body$ ? $body$, @p1");
    bool caught=false;try{NumberParameters(L"SELECT ?",L"$",2);}catch(...){caught=true;}assert(caught);
    size_t bytes=16*1024*1024;auto value=NativeText("hello",5,bytes);assert(value.truncated&&value.text==L"");
#if defined(_WIN32)
    WSADATA ws{};assert(WSAStartup(MAKEWORD(2,2),&ws)==0);
#endif
    auto reserved=socket(AF_INET,SOCK_STREAM,0);assert(reserved!=INVALID_SOCKET);
    sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);assert(bind(reserved,(sockaddr*)&addr,sizeof(addr))==0);SockLen len=sizeof(addr);getsockname(reserved,(sockaddr*)&addr,&len);
    for(auto engine:{Engine::PostgreSQL,Engine::MySQL,Engine::SqlServer}){
        Profile p;p.engine=engine;p.host=L"127.0.0.1";p.port=ntohs(addr.sin_port);p.user=L"fixture";p.password=L"DO_NOT_LOG_TEST_PASSWORD";
        auto backend=MakeBackend(engine);auto r=backend->Open(p);assert(!r.error.empty());assert(r.error.find(p.password)==r.error.npos);assert(r.error.find(L"ODBC")==r.error.npos);
        Request request;request.sql=L"SELECT 1";assert(backend->Run(request).lost);
    }
    closesocket(reserved);
    // Verify PostgreSQL sslmode=prefer fallback on SSLRequest='N', strict requireTls rejection, and empty-DB 3D000 fallback to 'postgres'.
    {
        auto srv=socket(AF_INET,SOCK_STREAM,0);assert(srv!=INVALID_SOCKET);
        sockaddr_in saddr{};saddr.sin_family=AF_INET;saddr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        assert(bind(srv,(sockaddr*)&saddr,sizeof(saddr))==0);assert(listen(srv,8)==0);
        SockLen slen=sizeof(saddr);getsockname(srv,(sockaddr*)&saddr,&slen);
        std::atomic<bool> stopSrv{false};
        std::thread mockPg([&]{
            auto recvExact=[](SOCKET c,char* buf,int n){int got=0;while(got<n){int r=(int)recv(c,buf+got,n-got,0);if(r<=0)return false;got+=r;}return true;};
            auto sendMsg=[](SOCKET c,char type,const std::string& body){
                uint32_t mlen=htonl((uint32_t)(body.size()+4));
                send(c,&type,1,0);send(c,(const char*)&mlen,4,0);if(!body.empty())send(c,body.data(),(int)body.size(),0);
            };
            while(!stopSrv){
#if defined(_WIN32)
                fd_set fds;FD_ZERO(&fds);FD_SET(srv,&fds);timeval tv{0,50000};
                if(select(0,&fds,nullptr,nullptr,&tv)<=0)continue;
#else
                pollfd pfd{srv,POLLIN,0};
                if(::poll(&pfd,1,50)<=0||!(pfd.revents&POLLIN))continue;
#endif
                SOCKET c=accept(srv,nullptr,nullptr);if(c==INVALID_SOCKET)continue;
                for(;;){
                    uint32_t netLen=0;if(!recvExact(c,(char*)&netLen,4))break;
                    uint32_t pktLen=ntohl(netLen);if(pktLen<8||pktLen>8192)break;
                    std::string body(pktLen-4,'\0');if(!recvExact(c,body.data(),(int)body.size()))break;
                    uint32_t code=0;std::memcpy(&code,body.data(),4);code=ntohl(code);
                    if(code==80877103){const char noSsl='N';send(c,&noSsl,1,0);continue;}
                    std::string dbName;
                    for(size_t i=4;i<body.size();){
                        std::string k(&body[i]);i+=k.size()+1;if(k.empty()||i>=body.size())break;
                        std::string v(&body[i]);i+=v.size()+1;if(k=="database")dbName=v;
                    }
                    if(dbName!="postgres"){
                        std::string err=std::string("SFATAL",7)+std::string("C3D000",7)+"Mdatabase \""+dbName+"\" does not exist"+std::string("\0\0",2);
                        sendMsg(c,'E',err);break;
                    }
                    uint32_t authOk=0;sendMsg(c,'R',std::string((const char*)&authOk,4));
                    std::string ver=std::string("server_version",15)+std::string("16.4",5);sendMsg(c,'S',ver);
                    sendMsg(c,'Z',"I");
                    char drain[64];while(recv(c,drain,sizeof(drain),0)>0){}
                    break;
                }
                closesocket(c);
            }
        });
        Profile strictP;strictP.engine=Engine::PostgreSQL;strictP.host=L"127.0.0.1";strictP.port=ntohs(saddr.sin_port);
        strictP.user=L"fixture";strictP.password=L"DO_NOT_LOG_TEST_PASSWORD";strictP.encrypt=true;strictP.requireTls=true;strictP.trustCertificate=true;
        {auto pg=MakeBackend(Engine::PostgreSQL);auto r=pg->Open(strictP);assert(!r.error.empty());}
        Profile autoP;autoP.engine=Engine::PostgreSQL;autoP.host=L"127.0.0.1";autoP.port=ntohs(saddr.sin_port);
        autoP.user=L"fixture";autoP.password=L"DO_NOT_LOG_TEST_PASSWORD"; // default encrypt=true, requireTls=false, database=L""
        {auto pg=MakeBackend(Engine::PostgreSQL);auto r=pg->Open(autoP);Good(r);assert(r.connectedDatabase==L"postgres");assert(r.information.find(L"unencrypted")!=std::wstring::npos);
         Request disc;disc.action=Action::Disconnect;pg->Run(disc);}
        stopSrv=true;closesocket(srv);mockPg.join();
    }
#if defined(_WIN32)
    WSACleanup();
#endif
    puts("Native adapters PASS: parameter lexer, bounded cells, no-driver connection errors, password redaction, PostgreSQL non-TLS prefer & 3D000 database fallback, disconnected state.");
}
