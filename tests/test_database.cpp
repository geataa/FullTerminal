#include "database/Database.h"
#include "core/Utf8.h"
#include "database/SqlSyntax.h"
#include <cassert>
#include <iostream>
#include <filesystem>
#include <fstream>

using namespace ft::db;
static Result Run(Backend& b,const std::wstring& sql){Request r;r.sql=sql;auto out=b.Run(r);if(!out.error.empty())std::wcerr<<sql<<L": "<<out.error<<L"\n";return out;}
static Result Act(Backend& b,Action a){Request r;r.action=a;return b.Run(r);}
static void Wait(Session& s){auto until=GetTickCount64()+8000;while(s.busy&&GetTickCount64()<until){s.Poll();Sleep(1);}assert(!s.busy);}
static void Require(const Result& r){if(!r.error.empty())std::wcerr<<r.error<<L"\n";assert(r.error.empty());}
class FailingBackend:public Backend {
public:
 int writes=0;
 Result Open(const Profile&)override{return {};}
 Result Run(const Request& r)override{Result out;if(r.action==Action::Query){++writes;out.lost=true;out.error=L"connection dropped";}return out;}
 void Cancel()override{}
};
static std::string FileText(const std::wstring& path){std::ifstream f(std::filesystem::path(path),std::ios::binary);return {(std::istreambuf_iterator<char>(f)),{}};}
static std::wstring Part(const std::wstring& sql,SqlRange r){return sql.substr(r.start,r.length);}
static std::wstring At(const std::wstring& sql,const wchar_t* needle,SqlFlavor f=SqlFlavor::Standard){const auto at=sql.find(needle);assert(at!=sql.npos);return Part(sql,StatementAt(sql,at,f));}
static void Syntaxes(){
    const std::wstring script=L"SELECT 'a;b' AS x; -- note; here\nUPDATE t SET a=$$;$$ WHERE id=1;\n\nCREATE TRIGGER tr AFTER INSERT ON t BEGIN UPDATE t SET n=CASE WHEN n>1 THEN 1 ELSE 2 END; DELETE FROM u; END;\nSELECT 3";
    const auto parts=SplitSql(script);assert(parts.size()==4);
    assert(Part(script,parts[0])==L"SELECT 'a;b' AS x");assert(Part(script,parts[2]).ends_with(L"DELETE FROM u; END"));
    assert(At(script,L"a;b")==L"SELECT 'a;b' AS x");assert(At(script,L"note")==L"SELECT 'a;b' AS x");assert(At(script,L"DELETE")==Part(script,parts[2]));assert(At(script,L"3")==L"SELECT 3");
    assert(Part(script,StatementAt(script,script.find(L"\n\n")+1))==Part(script,parts[2])); // blank line: the statement below
    assert(SplitSql(L" ; ;\n-- only a comment\n;").empty()&&StatementAt(L"",0).length==0);
    const std::wstring my=L"SELECT 'it\\'s; ok'; # x; y\nCREATE PROCEDURE p() BEGIN IF 1 THEN SELECT 1; END IF; LOOP SELECT 2; END LOOP; END; SELECT 4";
    assert(SplitSql(my,SqlFlavor::MySql).size()==3);
    const std::wstring ms=L"CREATE PROCEDURE p AS SELECT 1; SELECT 2;\nGO\nBEGIN TRAN; UPDATE t SET a=1 WHERE b=2; COMMIT;\ngo 2\nIF 1=1 BEGIN SELECT 1; SELECT 2; END; SELECT 5";
    const auto server=SplitSql(ms,SqlFlavor::SqlServer);assert(server.size()==6&&Part(ms,server[0]).ends_with(L"SELECT 2;")&&Part(ms,server[4])==L"IF 1=1 BEGIN SELECT 1; SELECT 2; END");
    assert(SqlChangesEveryRow(L"DELETE FROM t")&&SqlChangesEveryRow(L"SELECT 1; update t set a=(select 1 where 1=1)"));
    assert(SqlChangesEveryRow(L"WITH d AS (DELETE FROM t RETURNING *) SELECT * FROM d WHERE 1=1")&&SqlChangesEveryRow(L"WITH d AS (SELECT 1 WHERE 1=1) DELETE FROM t"));
    assert(!SqlChangesEveryRow(L"DELETE FROM t WHERE id=1; UPDATE t SET a=1 /* x */ WHERE b=2; INSERT INTO t VALUES(1) ON CONFLICT DO UPDATE SET a=1"));
    assert(!SqlChangesEveryRow(L"-- DELETE FROM t\nSELECT 'DELETE FROM t'"));
    assert(SqlCanStopEarly(L"SELECT * FROM big")&&SqlCanStopEarly(L"WITH a AS (SELECT count(*) c FROM b) SELECT * FROM a;")&&SqlCanStopEarly(L"SELECT lower(name) FROM t ORDER BY 1"));
    assert(!SqlCanStopEarly(L"SELECT send_mail(id) FROM t")&&!SqlCanStopEarly(L"SELECT * INTO x FROM t")&&!SqlCanStopEarly(L"SELECT * FROM t FOR UPDATE")&&!SqlCanStopEarly(L"SELECT 1 FROM t; SELECT 2 FROM t")&&!SqlCanStopEarly(L"DELETE FROM t"));
    assert(SqlReadsOnly(L"SELECT 1;")&&SqlReadsOnly(L"-- x\nWITH a AS (SELECT 1) SELECT * FROM a")&&SqlReadsOnly(L"SELECT 'DELETE' FROM t")&&SqlReadsOnly(L"VALUES(1)"));
    for(const auto* sqlText:{L"",L"SELECT 1; SELECT 2",L"DELETE FROM t",L"WITH d AS (DELETE FROM t RETURNING *) SELECT * FROM d",L"SELECT * INTO x FROM t",L"SELECT nextval('s')",L"CALL p()"})assert(!SqlReadsOnly(sqlText));
    assert(PrettyJson(L"{\"b\":1.10,\"a\":[],\"c\":[1,{\"x\":\"\\u00e7,}\"}]}")==L"{\n  \"b\": 1.10,\n  \"a\": [],\n  \"c\": [\n    1,\n    {\n      \"x\": \"\\u00e7,}\"\n    }\n  ]\n}");
    for(const auto* bad:{L"",L"12",L"{",L"{a:1}",L"[1,]",L"[1 2]",L"{\"a\"}",L"[1]x",L"{]",L"[\"a]"})assert(PrettyJson(bad).empty());
}
static void Tables(const std::filesystem::path& root){
    Profile p;p.engine=Engine::SQLite;p.database=L":memory:";p.id=L"tables";Session s(p);s.Connect();Wait(s);if(s.busy)Wait(s);
    const auto run=[&](const std::wstring& sql){assert(s.Execute(s.documents[0].id,sql));Wait(s);if(!s.error.empty())std::wcerr<<sql<<L": "<<s.error<<L"\n";assert(s.error.empty());};
    run(L"CREATE TABLE owner(id INTEGER PRIMARY KEY); CREATE TABLE item(id INTEGER PRIMARY KEY, name TEXT, price REAL, loose, data BLOB, owner INTEGER REFERENCES owner(id) ON DELETE CASCADE, twice AS (price*2));"
        L"CREATE UNIQUE INDEX item_name ON item(name); INSERT INTO owner VALUES(1);"
        L"INSERT INTO item(id,name,price,loose,data,owner) VALUES(1,'50% off',0.3,5,x'00ff10',1),(2,'50 off',2,'x',NULL,1),(3,'it''s \"q\"',-3,NULL,NULL,NULL),(4,'A_b',4,7,NULL,NULL),(5,'Axb',5,8,NULL,NULL);");
    s.OpenTable({L"",L"main",L"item",L"table"});Wait(s);auto* d=s.Active();assert(d->tableView&&d->result.sets[0].rows.size()==5&&d->tableColumns[6].computed);
    const auto filter=[&](int column,FilterOp op,const wchar_t* text){d->filterColumn=column;d->filterOp=op;d->filter=text;assert(s.LoadTable(d->id));Wait(s);assert(s.error.empty());const auto n=d->result.sets[0].rows.size();
        assert(s.CountRows(d->id));Wait(s);assert(s.error.empty()&&d->totalRows==(int64_t)n);return n;};
    assert(filter(1,FilterOp::Contains,L"0%")==1&&filter(1,FilterOp::Contains,L"OFF")==2&&filter(1,FilterOp::StartsWith,L"a_")==1&&filter(1,FilterOp::EndsWith,L"off")==2);
    assert(filter(2,FilterOp::Greater,L"1")==3&&filter(2,FilterOp::LessEq,L"0.3")==2&&filter(2,FilterOp::Equals,L"0.3")==1&&filter(3,FilterOp::Equals,L"7")==1);
    assert(filter(3,FilterOp::IsNull,L"")==1&&filter(3,FilterOp::NotNull,L"")==4&&filter(0,FilterOp::NotEquals,L"1")==4);
    // A rounded REAL and an untyped number must still count as "unchanged" when the row is saved.
    d->filterColumn=-1;run(L"SELECT 1");d=s.Find(s.active);s.active=s.documents[1].id;d=s.Active();
    run(L"UPDATE item SET data=NULL WHERE id=1");assert(s.LoadTable(d->id));Wait(s);
    d->selectedRow=0;d->editRow=d->result.sets[0].rows[0];d->editRow[1].text=L"half";d->editing=true;std::wstring error;
    assert(s.SaveRow(d->id,false,error));Wait(s);assert(s.error.empty()&&!d->editing);assert(d->result.sets[0].rows[0][1].text==L"half");
    // The sorted column is followed by name when the structure changes on the server.
    d->sortColumn=2;d->filterColumn=1;d->filterOp=FilterOp::Contains;d->filter=L"off";
    run(L"DROP INDEX item_name; ALTER TABLE item DROP COLUMN name;");assert(s.RefreshTable(d->id));Wait(s);if(s.busy)Wait(s);
    assert(s.error.empty()&&d->tableColumns.size()==6&&d->sortColumn==1&&d->filterColumn==-1&&d->result.sets[0].rows.size()==5);
    run(L"CREATE INDEX item_price ON item(price); UPDATE item SET data=x'00ff10',loose='a,\"b'||char(10)||'ç' WHERE id=1");
    assert(s.LoadDetails(d->id));Wait(s);assert(d->detailsLoaded&&d->details.error.empty()&&d->details.sets.size()==3);
    assert(d->details.sets[0].rows.size()==1&&d->details.sets[0].rows[0][3].text==L"price");
    assert(d->details.sets[1].rows.size()==1&&d->details.sets[1].rows[0][2].text==L"owner"&&d->details.sets[1].rows[0][5].text==L"CASCADE");
    assert(d->details.sets[2].rows[0][0].text->find(L"CREATE INDEX item_price")!=std::wstring::npos);
    // Exports are complete, typed and atomic.
    const auto file=[&](const wchar_t* ext){return (root/(L"export-"+std::to_wstring(GetCurrentProcessId())+L"."+ext)).wstring();};
    d->sortColumn=0;d->descending=false;
    const auto exportAs=[&](ExportFormat f){const auto path=file(ExportExtension(f));assert(s.Export(d->id,path,f));assert(s.Exporting());Wait(s);if(!s.error.empty())std::wcerr<<s.error<<L"\n";assert(s.error.empty()&&!s.Exporting()&&s.notice.find(L"Exported 5 rows")==0);
        assert(!std::filesystem::exists(std::filesystem::path(path+L".part")));auto text=FileText(path);std::filesystem::remove(std::filesystem::path(path));return text;};
    const auto csv=exportAs(ExportFormat::Csv);assert(csv.starts_with("\xEF\xBB\xBF\"id\",\"price\"")&&csv.find("\"a,\"\"b\n\xC3\xA7\",\"0x00ff10\"")!=csv.npos);
    const auto js=exportAs(ExportFormat::Json);assert(js.find("{\"id\":1,\"price\":0.3,\"loose\":\"a,\\\"b\\n\xC3\xA7\",\"data\":\"0x00ff10\",\"owner\":1")!=js.npos&&js.find("\"loose\":null")!=js.npos);
    assert(!PrettyJson(ft::Utf8ToWide(js)).empty());
    const auto sql=exportAs(ExportFormat::SqlInsert);assert(sql.find("X'00ff10'")!=sql.npos&&sql.find("twice")==sql.npos);
    run(L"DELETE FROM item");run(ft::Utf8ToWide(sql));run(L"SELECT count(*),sum(id),max(hex(data)) FROM item");
    const auto& back=s.documents[0].result.sets[0].rows[0];assert(back[0].text==L"5"&&back[1].text==L"15"&&back[2].text==L"00FF10");
    // A failed or cancelled export keeps an existing destination.
    const auto keep=file(L"csv");{std::ofstream f{std::filesystem::path(keep)};f<<"old";}
    assert(s.Export(s.documents[0].id,keep,ExportFormat::Csv,L"SELECT * FROM missing_table"));Wait(s);assert(!s.error.empty()&&FileText(keep)=="old");
    assert(s.Export(s.documents[0].id,keep,ExportFormat::Csv,L"WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n) SELECT x FROM n"));
    while(s.Exporting()->rows<1000)Sleep(1);s.Cancel();Wait(s);assert(!s.error.empty()&&FileText(keep)=="old"&&!std::filesystem::exists(std::filesystem::path(keep+L".part")));
    assert(s.Export(s.documents[0].id,(root/L"no-such-dir"/L"x.csv").wstring(),ExportFormat::Csv,L"SELECT 1"));Wait(s);assert(!s.error.empty()&&s.state==State::Connected);
    assert(s.Export(s.documents[0].id,keep,ExportFormat::Csv,L"DELETE FROM owner WHERE id=-1"));Wait(s);assert(s.error.find(L"no result set")!=std::wstring::npos&&FileText(keep)=="old");
    std::filesystem::remove(std::filesystem::path(keep));
    // Per-connection time limit; zero disables it.
    p.queryTimeout=1;Session quick(p);quick.Connect();Wait(quick);if(quick.busy)Wait(quick);
    const auto start=GetTickCount64();quick.Execute(quick.active,L"WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n) SELECT sum(x) FROM n");Wait(quick);
    assert(quick.error.find(L"1 second")!=std::wstring::npos&&GetTickCount64()-start<4000&&quick.state==State::Connected);
}
static void History(const std::filesystem::path& root){
    const auto dir=(root/(L"history-"+std::to_wstring(GetCurrentProcessId()))).wstring();
    assert(LoadHistory(dir,L"a").empty());
    assert(SaveHistory(dir,L"a",{L"SELECT 'gizli-ş'",L"ALTER USER x PASSWORD 'p'",L"SELECT 2"}));
    assert(SaveHistory(dir,L"b",{L"SELECT 3"})&&SaveHistory(dir,L"a",{L"SELECT 4",L"SELECT 2"}));
    const auto a=LoadHistory(dir,L"a");assert(a.size()==3&&a[0]==L"SELECT 4"&&a[1]==L"SELECT 2"&&a[2]==L"SELECT 'gizli-ş'");
    const auto bytes=FileText((std::filesystem::path(dir)/L"sql_history.json").wstring());assert(!bytes.empty()&&bytes.find("SELECT")==bytes.npos&&bytes.find("gizli")==bytes.npos);
    assert(SaveHistory(dir,L"a",{})&&LoadHistory(dir,L"a").empty()&&LoadHistory(dir,L"b").size()==1);
    std::filesystem::remove_all(std::filesystem::path(dir));
}
int main(){
    Syntaxes();Tables(std::filesystem::current_path());History(std::filesystem::current_path());
    assert(SqlTransactionState(L"-- BEGIN\n SELECT 'BEGIN';",false)==false);
    assert(SqlTransactionState(L"BEGIN; SELECT 1;",false));
    assert(!SqlTransactionState(L"BEGIN; SELECT 1; COMMIT;",false));
    assert(SqlTransactionState(L"BEGIN; bad query; COMMIT;",false,true));
    assert(SqlTransactionState(L"ROLLBACK TO savepoint_name",true));
    const auto root=std::filesystem::current_path();const auto file=(root/(L"test-"+std::to_wstring(GetCurrentProcessId())+L".db")).wstring();
    Profile p;p.engine=Engine::SQLite;p.database=file;p.id=L"fixture";p.name=L"SQLite test";
    auto b=MakeBackend(p.engine);Require(b->Open(p));
    Require(Run(*b,L"CREATE TABLE \"odd table\" (id INTEGER PRIMARY KEY, name TEXT, amount REAL, note TEXT DEFAULT 'default', doubled REAL GENERATED ALWAYS AS (amount*2) STORED); INSERT INTO \"odd table\"(id,name,amount,note) VALUES(1,'İstanbul',25.5,NULL),(2,'O''Reilly',-12.25,''); CREATE VIEW v AS SELECT id,name FROM \"odd table\"; ATTACH ':memory:' AS auxiliary; CREATE TABLE auxiliary.extra (id INTEGER);"));
    auto catalog=Act(*b,Action::Catalog);Require(catalog);assert(catalog.databases.size()==2);assert(catalog.schemas.size()==2);assert(catalog.tables.size()==3);
    Table table{L"",L"main",L"odd table",L"table"};Request describe;describe.action=Action::Describe;describe.table=table;
    auto meta=b->Run(describe);Require(meta);const auto cols=meta.sets[0].columns;assert(cols.size()==5&&cols[0].primaryKey&&cols[4].generated);
    auto read=Run(*b,SelectTable(Engine::SQLite,table,cols,0,false,0,201));Require(read);assert(read.sets[0].rows.size()==2);
    Row original=read.sets[0].rows[0],updated=original;updated[1].text=L"Türkçe ' SQL; --";updated[3].text=L"";std::wstring error;
    auto edit=UpdateRow(Engine::SQLite,table,cols,original,updated,false,error);assert(edit);
    Request write;write.action=Action::Edit;write.edits={*edit};Require(b->Run(write));
    auto verify=Run(*b,L"SELECT name,note FROM \"odd table\" WHERE id=1");Require(verify);assert(verify.sets[0].rows[0][0].text==updated[1].text&&verify.sets[0].rows[0][1].text==L"");
    // Stale original must fail and leave the concurrent value intact.
    auto stale=b->Run(write);assert(!stale.error.empty());verify=Run(*b,L"SELECT name FROM \"odd table\" WHERE id=1");assert(verify.sets[0].rows[0][0].text==updated[1].text);
    Row inserted(cols.size());inserted[0].text=L"3";inserted[1].text=L"new";inserted[2].text=L"40";std::vector<bool> include{true,true,true,false,false};
    auto ins=InsertRow(Engine::SQLite,table,cols,inserted,include,error);assert(ins);write.edits={*ins};Require(b->Run(write));verify=Run(*b,L"SELECT note,doubled FROM \"odd table\" WHERE id=3");assert(verify.sets[0].rows[0][0].text==L"default"&&verify.sets[0].rows[0][1].text==L"80.0");
    Request mode;mode.action=Action::AutoCommit;mode.flag=false;Require(b->Run(mode));
    Require(Run(*b,L"UPDATE \"odd table\" SET amount=100 WHERE id=1"));
    write.edits={*ins};assert(!b->Run(write).error.empty()); // duplicate key rollback only grid savepoint
    verify=Run(*b,L"SELECT amount FROM \"odd table\" WHERE id=1");assert(verify.sets[0].rows[0][0].text==L"100.0");
    mode.flag=true;assert(!b->Run(mode).error.empty());Require(Act(*b,Action::Rollback));Require(b->Run(mode));
    verify=Run(*b,L"SELECT amount FROM \"odd table\" WHERE id=1");assert(verify.sets[0].rows[0][0].text==L"25.5");
    // Semicolons inside strings/triggers are parsed by the engine, not split naively.
    auto multi=Run(*b,L"SELECT ';' AS text; SELECT NULL AS x, '' AS x;");Require(multi);assert(multi.sets.size()==2&&multi.sets[0].rows[0][0].text==L";");
    const auto csv=Csv(multi.sets[1]);assert(csv==L"\"x\",\"x\"\r\n,\"\"\r\n");assert(JsonRows(multi.sets[1]).find(L"null")!=std::wstring::npos);
    Request paged;paged.sql=SelectTable(p.engine,table,cols,2,true,1,2);paged.rowLimit=1;auto page=b->Run(paged);Require(page);assert(page.sets[0].limited&&page.sets[0].rows[0][0].text==L"1");
    Request filter;filter.sql=SelectTable(p.engine,table,cols,0,false,0,20,1,FilterOp::Equals);filter.parameters.push_back({Value{updated[1].text}});verify=b->Run(filter);Require(verify);assert(verify.sets[0].rows.size()==1);
    auto row=Run(*b,L"SELECT * FROM \"odd table\" WHERE id=3").sets[0].rows[0];auto del=UpdateRow(p.engine,table,cols,row,row,true,error);assert(del);write.edits={*del};Require(b->Run(write));
    std::vector<Column> noKey=cols;noKey[0].primaryKey=false;assert(!UpdateRow(p.engine,table,noKey,row,row,true,error));
    Require(Act(*b,Action::Disconnect));p.readOnly=true;Require(b->Open(p));assert(!Run(*b,L"DELETE FROM \"odd table\"").error.empty());assert(!Run(*b,L"ATTACH ':memory:' AS bypass").error.empty());Require(Act(*b,Action::Disconnect));b.reset();
    // Two independent sessions, child editor identity, cancellation and no replay on loss.
    p.database=L":memory:";p.readOnly=false;Session s(p),other(p);s.Connect();other.Connect();Wait(s);Wait(other);assert(s.state==State::Connected&&other.state==State::Connected);
    const auto first=s.active;const auto second=s.NewEditor(L"SELECT 42 AS answer;");assert(s.Execute(first,L"SELECT 17;"));s.active=second;Wait(s);assert(s.Find(first)->result.sets[0].rows[0][0].text==L"17");assert(s.Find(second)->result.sets.empty());
    assert(s.Execute(second,L"WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n WHERE x<1000000000) SELECT sum(x) FROM n;"));
    Sleep(80);const auto start=GetTickCount64();assert(other.Execute(other.active,L"SELECT 9;"));Wait(other);assert(GetTickCount64()-start<2000);s.Cancel();Wait(s);assert(s.Find(second)->result.cancelled);
    auto fail=std::make_unique<FailingBackend>();auto* inspect=fail.get();Session disconnected(p,std::move(fail));disconnected.Connect();Wait(disconnected);disconnected.Execute(disconnected.active,L"INSERT ...");Wait(disconnected);assert(disconnected.state==State::Lost&&inspect->writes==1);assert(!disconnected.Execute(disconnected.active));disconnected.Connect();Wait(disconnected);assert(inspect->writes==1);
    // Multi-database PostgreSQL session switching & empty-database catalog auto-expand.
    {
        class MultiDbBackend:public Backend{
        public:
            std::wstring activeDb;
            Result Open(const Profile& pr)override{activeDb=pr.database.empty()?L"postgres":pr.database;Result r;r.connectedDatabase=activeDb;return r;}
            Result Run(const Request& req)override{
                Result r;
                if(req.action==Action::Catalog){
                    r.databases={L"appdb",L"postgres",L"analytics"};
                    r.schemas={L"public"};
                    if(activeDb!=L"postgres")r.tables.push_back({activeDb,L"public",L"projects",L"TABLE"});
                }
                return r;
            }
            void Cancel()override{}
        };
        Profile pg;pg.engine=Engine::PostgreSQL;pg.host=L"127.0.0.1";pg.user=L"tester";
        Session ms(pg,std::make_unique<MultiDbBackend>());
        ms.Connect();Wait(ms);if(ms.busy)Wait(ms);
        assert(ms.state==State::Connected&&ms.Connection().database==L"postgres");
        assert(ms.databases.size()==3&&ms.schemas.size()==1&&ms.tables.empty()&&ms.showDatabases);
        assert(ms.SwitchDatabase(L"analytics"));Wait(ms);if(ms.busy)Wait(ms);
        assert(ms.Connection().database==L"analytics"&&ms.tables.size()==1&&ms.tables[0].name==L"projects"&&!ms.showDatabases);
        // The explorer list is grouped, searchable, collapsible and rebuilt only when something changed.
        using Kind=ExplorerItem::Kind;
        ms.schemas={L"public",L"audit",L"empty"};ms.tables={{L"analytics",L"public",L"projects",L"TABLE"},{L"analytics",L"audit",L"Log",L"VIEW"},{L"analytics",L"public",L"people",L"TABLE"},{L"analytics",L"late",L"x",L"TABLE"}};++ms.revision;
        const auto shape=[&]{std::wstring out;for(const auto& i:ms.Explorer())out+=i.kind==Kind::Table?L"t"+std::to_wstring(i.index):i.kind==Kind::Schema?L"["+i.title+std::to_wstring(i.count)+L"]":i.kind==Kind::Database?L"<"+i.title+(i.active?L"*>":L">"):i.kind==Kind::Section?L"#":L"-";return out;};
        assert(shape()==L"[public2]t0t2[audit1]t1[empty0]-[late1]t3");
        const auto* same=ms.Explorer().data();assert(same==ms.Explorer().data());
        ms.collapsedSchemas={L"public"};assert(shape()==L"[public2][audit1]t1[empty0]-[late1]t3");
        ms.explorerScroll=5;ms.search=L"LOG";assert(shape()==L"[audit1]t1"&&ms.explorerScroll==0);
        ms.search=L"proj";assert(shape()==L"[public1]t0"); // a search also looks into collapsed schemas
        ms.search=L"analyt";assert(shape()==L"#<analytics*>");
        ms.search=L"audit";assert(shape()==L"[audit1]t1");
        ms.search.clear();ms.schemaFilter=L"late";assert(shape()==L"[late1]t3");
        ms.schemaFilter.clear();ms.showDatabases=true;assert(shape().starts_with(L"#<appdb><postgres><analytics*>[public2]"));
    }
    // Connection attributes cannot escape their braces, even with a password containing '};'.
    Profile o;o.engine=Engine::SqlServer;o.driver=L"ODBC Driver 18 for SQL Server";o.password=L"p};Trusted_Connection=yes;";const auto conn=ConnectionString(o);assert(conn.find(L"PWD={p}};Trusted_Connection=yes;};")!=conn.npos);
    auto missing=MakeOdbcBackend();o.driver=L"FullTerminal missing test driver";o.password.clear();auto bad=missing->Open(o);assert(!bad.error.empty());
    assert(QuoteIdentifier(Engine::SqlServer,L"a]b")==L"[a]]b]");assert(QuoteIdentifier(Engine::PostgreSQL,L"a\"b")==L"\"a\"\"b\"");
    // DPAPI roundtrip; inspect serialized bytes for plaintext leakage.
    p.queryTimeout=90;p.password=L"test-secret-ÖĞ-unique";p.database=file;std::vector<Profile> profiles{p};const auto dir=(root/L"profiles").wstring();assert(SaveProfiles(dir,profiles,error));
    std::ifstream f(std::filesystem::path(dir)/L"databases.json");std::string text((std::istreambuf_iterator<char>(f)),{});assert(text.find("test-secret")==text.npos);std::vector<Profile> loaded;assert(LoadProfiles(dir,loaded,error));assert(loaded.size()==1&&loaded[0].password==p.password&&loaded[0].queryTimeout==90);
    std::filesystem::remove(file);
    std::cout<<"Database: CRUD, metadata, NULL/Unicode, optimistic concurrency, savepoints, rollback, paging, cancellation, isolation, loss/no-replay, ODBC errors and DPAPI passed.\n";
}
