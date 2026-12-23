#include "database/Database.h"
#include "database/NativeBackend.h"
#include "core/Utf8.h"
#include "mcp/Json.h"
#if defined(_WIN32)
#include <unordered_map>
#include <wincrypt.h>
#else
#include "core/SecretStore.h"
#endif
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace ft::db {
#if defined(_WIN32)
static std::string Protect(const std::wstring& value) {
    DATA_BLOB in{(DWORD)(value.size()*sizeof(wchar_t)),(BYTE*)value.data()},out{};
    if(!CryptProtectData(&in,L"FullTerminal database",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))return {};
    DWORD n=0; CryptBinaryToStringA(out.pbData,out.cbData,CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&n);
    std::string text(n,'\0'); CryptBinaryToStringA(out.pbData,out.cbData,CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,text.data(),&n);
    SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);while(!text.empty()&&!text.back())text.pop_back();return text;
}
static bool Unprotect(const std::string& text,std::wstring& value) {
    DWORD n=0; if(!CryptStringToBinaryA(text.c_str(),(DWORD)text.size(),CRYPT_STRING_BASE64,nullptr,&n,nullptr,nullptr))return false;
    std::vector<BYTE> bytes(n);if(!CryptStringToBinaryA(text.c_str(),(DWORD)text.size(),CRYPT_STRING_BASE64,bytes.data(),&n,nullptr,nullptr))return false;
    DATA_BLOB in{n,bytes.data()},out{};
    if(!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))return false;
    value.assign((wchar_t*)out.pbData,out.cbData/sizeof(wchar_t));SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);return true;
}
#else
static std::string Protect(const std::wstring& value) { return secret::Protect(value, "database"); }
static bool Unprotect(const std::string& text, std::wstring& value) { return secret::Unprotect(text, value, "database"); }
#endif
static bool WriteAtomically(const std::wstring& dir,const wchar_t* name,const std::string& text) {
    std::error_code ec;std::filesystem::create_directories(dir,ec);
    const auto path=std::filesystem::path(dir)/name;
    const auto temp=path.wstring()+L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
    std::ofstream file(std::filesystem::path(temp),std::ios::binary|std::ios::trunc);
#if !defined(_WIN32)
    std::filesystem::permissions(std::filesystem::path(temp),std::filesystem::perms::owner_read|std::filesystem::perms::owner_write,ec);
#endif
    file<<text;file.close();
    if(file.fail()||!MoveFileExW(temp.c_str(),path.wstring().c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){DeleteFileW(temp.c_str());return false;}
    return true;
}
bool LoadProfiles(const std::wstring& dir,std::vector<Profile>& profiles,std::wstring& error) {
    const auto path=std::filesystem::path(dir)/L"databases.json";
    if(!std::filesystem::exists(path))return true;
    std::ifstream file(path,std::ios::binary); std::string text((std::istreambuf_iterator<char>(file)),{});
    bool ok=false;auto root=json::Value::parse(text,&ok);
    if(!ok||!root["connections"].is_array()){error=L"Cannot read databases.json; the existing file was not changed.";return false;}
    std::vector<Profile> loaded;
    for(const auto& item:root["connections"].arrVal) {
        Profile p; p.id=Utf8ToWide(item["id"].as_string());p.name=Utf8ToWide(item["name"].as_string());
        p.engine=(Engine)std::clamp((int)item["engine"].as_int(),0,5);
        p.host=Utf8ToWide(item["host"].as_string());p.port=(int)item["port"].as_int(5432);
        p.database=Utf8ToWide(item["database"].as_string());p.user=Utf8ToWide(item["user"].as_string());
        p.driver=Utf8ToWide(item["driver"].as_string());p.dsn=Utf8ToWide(item["dsn"].as_string());
        p.caFile=Utf8ToWide(item["caFile"].as_string());
        p.integrated=item["integrated"].as_bool();p.readOnly=item["readOnly"].as_bool();
        p.encrypt=item["encrypt"].as_bool(true);p.requireTls=item["requireTls"].as_bool(false);p.trustCertificate=item["trustCertificate"].as_bool();
        p.queryTimeout=std::clamp((int)item["queryTimeout"].as_int(30),0,86400);
        p.protectedPassword=item["secret"].as_string();
        if(!p.protectedPassword.empty())p.secretLocked=!Unprotect(p.protectedPassword,p.password);
        if(!p.id.empty())loaded.push_back(std::move(p));
    }
    profiles=std::move(loaded);return true;
}
bool SaveProfiles(const std::wstring& dir,const std::vector<Profile>& profiles,std::wstring& error) {
    auto root=json::Value::Object(),list=json::Value::Array();root["version"]=1;
    for(const auto& p:profiles) {
        auto item=json::Value::Object();item["id"]=WideToUtf8(p.id);item["name"]=WideToUtf8(p.name);item["engine"]=(int)p.engine;
        item["host"]=WideToUtf8(p.host);item["port"]=p.port;item["database"]=WideToUtf8(p.database);
        item["user"]=WideToUtf8(p.user);item["driver"]=WideToUtf8(p.driver);item["dsn"]=WideToUtf8(p.dsn);
        item["caFile"]=WideToUtf8(p.caFile);
        item["integrated"]=p.integrated;item["readOnly"]=p.readOnly;item["encrypt"]=p.encrypt;item["requireTls"]=p.requireTls;item["trustCertificate"]=p.trustCertificate;item["queryTimeout"]=p.queryTimeout;
        std::string secret=p.secretLocked?p.protectedPassword:std::string{};
        if(!p.password.empty()){secret=Protect(p.password);if(secret.empty()){error=L"The database password could not be encrypted. Nothing was saved.";return false;}}
        item["secret"]=secret;list.push_back(item);
    }
    root["connections"]=list;
    if(!WriteAtomically(dir,L"databases.json",root.dump())){error=L"Could not save database connections.";return false;}
    return true;
}
// SQL is personal data and can embed credentials: entries are encrypted for this user, and
// statements that visibly set a password never reach the disk at all.
static constexpr size_t MaxHistory=200,MaxHistoryText=32*1024;
bool HistoryWorthy(const std::wstring& sql) {
    if(sql.size()>MaxHistoryText)return false;
    std::wstring upper;for(auto c:sql)upper+=c>=L'a'&&c<=L'z'?(wchar_t)(c-32):c;
    for(const auto* word:{L"PASSWORD",L"IDENTIFIED BY",L"SECRET",L"CREATE LOGIN",L"ALTER LOGIN",L"API_KEY",L"APIKEY",L"ACCESS_KEY"})if(upper.find(word)!=upper.npos)return false;
    return true;
}
static json::Value HistoryFile(const std::wstring& dir) {
    std::ifstream file(std::filesystem::path(dir)/L"sql_history.json",std::ios::binary);std::string text((std::istreambuf_iterator<char>(file)),{});
    bool ok=false;auto root=json::Value::parse(text,&ok);
    if(!ok||!root["connections"].is_object()){root=json::Value::Object();root["version"]=1;root["connections"]=json::Value::Object();}
    return root;
}
static std::vector<std::wstring> ReadHistory(const json::Value& root,const std::wstring& profile) {
    std::vector<std::wstring> out;std::wstring plain;
    const auto& all=root["connections"].objVal;const auto found=all.find(WideToUtf8(profile));
    if(found==all.end()||found->second.as_string().empty()||!Unprotect(found->second.as_string(),plain))return out;
    bool ok=false;const auto list=json::Value::parse(WideToUtf8(plain),&ok);
    if(ok)for(const auto& item:list.arrVal)if(out.size()<MaxHistory)out.push_back(Utf8ToWide(item.as_string()));
    return out;
}
std::vector<std::wstring> LoadHistory(const std::wstring& dir,const std::wstring& profile) {
    return profile.empty()?std::vector<std::wstring>{}:ReadHistory(HistoryFile(dir),profile);
}
bool SaveHistory(const std::wstring& dir,const std::wstring& profile,const std::vector<std::wstring>& entries) {
    if(profile.empty())return false;
    auto root=HistoryFile(dir);auto list=json::Value::Array();std::vector<std::wstring> merged;
    const auto add=[&](const std::wstring& sql){if(merged.size()<MaxHistory&&HistoryWorthy(sql)&&std::find(merged.begin(),merged.end(),sql)==merged.end()){merged.push_back(sql);list.push_back(WideToUtf8(sql));}};
    for(const auto& sql:entries)add(sql);
    // Another tab of the same connection may have saved in the meantime. An empty list clears.
    if(!entries.empty())for(const auto& sql:ReadHistory(root,profile))add(sql);
    std::string secret;
    if(!merged.empty()){secret=Protect(Utf8ToWide(list.dump()));if(secret.empty())return false;}
    if(secret.empty())root["connections"].objVal.erase(WideToUtf8(profile));else root["connections"][WideToUtf8(profile)]=secret;
    return WriteAtomically(dir,L"sql_history.json",root.dump());
}
std::unique_ptr<Backend> MakeBackend(Engine e) {
    switch(e){
    case Engine::SQLite:return MakeSqliteBackend();
    case Engine::PostgreSQL:return MakePostgresBackend();
    case Engine::MySQL:return MakeMysqlBackend();
    case Engine::SqlServer:return MakeSqlServerBackend();
    default:return MakeOdbcBackend();
    }
}
Session::Session(Profile p,std::unique_ptr<Backend> backend):m_profile(std::move(p)),m_backend(backend?std::move(backend):MakeBackend(m_profile.engine)) {
    m_healthAt=std::chrono::steady_clock::now(); m_worker=std::thread([this]{Work();});NewEditor();
}
Session::~Session() {
    {std::lock_guard lock(m_mutex);m_stop=true;}m_backend->Cancel();m_wake.notify_one();if(m_worker.joinable())m_worker.join();
    if(!m_profile.password.empty())SecureZeroMemory(m_profile.password.data(),m_profile.password.size()*sizeof(wchar_t));
}
void Session::Work() {
    for(;;) {
        Request request;
        {std::unique_lock lock(m_mutex);m_wake.wait(lock,[&]{return m_stop||m_request.has_value();});if(m_stop)break;request=std::move(*m_request);m_request.reset();}
        Result result; const auto start=std::chrono::steady_clock::now();
        try {result=request.action==Action::Connect?m_backend->Open(m_profile):m_backend->Run(request);}
        catch(const std::exception& e){result.error=Utf8ToWide(e.what());}
        catch(...){result.error=L"Database driver failed.";}
        if(request.sink) {
            std::wstring why;const bool written=request.sink->End(result.error.empty(),why);
            if(written)if(const auto* file=dynamic_cast<const FileSink*>(request.sink.get()))result.exported=file->rows;
            if(!written&&!why.empty())result.error=why;
            result.sets.clear();request.sink.reset();
        }
        result.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        {std::lock_guard lock(m_mutex);m_completed=Completion{std::move(request),std::move(result)};}
    }
    // Drivers that require thread affinity are also disconnected on their owning worker.
    try { Request r;r.action=Action::Disconnect;m_backend->Run(r); } catch(...) {}
}
bool Session::Submit(Request r) {
    if(busy || (r.action!=Action::Connect && r.action!=Action::Disconnect && state!=State::Connected))return false;
    busy=true;error.clear();notice.clear();if(r.action==Action::Connect)state=State::Connecting;
    {std::lock_guard lock(m_mutex);m_request=std::move(r);}m_wake.notify_one();return true;
}
void Session::Cancel(){
    if(!busy)return;
    {std::lock_guard lock(m_mutex);if(m_request){Result r;r.cancelled=true;r.error=L"Operation cancelled before execution.";r.transaction=transaction;m_completed=Completion{std::move(*m_request),std::move(r)};m_request.reset();return;}}
    m_backend->Cancel();
}
void Session::Connect(){Request r;r.action=Action::Connect;Submit(r);}
void Session::RefreshCatalog(){Request r;r.action=Action::Catalog;Submit(r);}
bool Session::SwitchDatabase(const std::wstring& database){
    if(busy||database.empty()||m_profile.engine==Engine::SQLite)return false;
    m_profile.database=database;schemaFilter.clear();collapsedSchemas.clear();explorerScroll=0;
    tables.clear();schemas.clear();showDatabases=false;++revision;
    std::erase_if(documents,[](const Document& doc){return doc.tableView&&!doc.editing;});
    if(documents.empty())NewEditor();else if(!Find(active))active=documents.back().id;
    Request r;r.action=Action::Connect;return Submit(r);
}
const std::vector<ExplorerItem>& Session::Explorer() {
    using Kind=ExplorerItem::Kind;
    const bool jump=m_explorerKey.search!=search;
    if(m_explorerKey.revision==revision&&!jump&&m_explorerKey.schemaFilter==schemaFilter&&m_explorerKey.database==m_profile.database&&
       m_explorerKey.collapsed==collapsedSchemas&&m_explorerKey.databases==showDatabases)return m_explorer;
    if(jump&&m_explorerKey.revision!=~0ull)explorerScroll=0;
    m_explorerKey={revision,search,schemaFilter,m_profile.database,collapsedSchemas,showDatabases};
    const auto lower=[](std::wstring v){for(auto& c:v)c=(wchar_t)towlower(c);return v;};
    if(m_explorerNamesRevision!=revision){
        m_explorerNames.clear();m_explorerNames.reserve(tables.size());
        for(const auto& t:tables)m_explorerNames.push_back(lower(t.schema+L"."+t.name+L" "+t.type));
        m_explorerNamesRevision=revision;
    }
    m_explorer.clear();const auto needle=lower(search);const auto matches=[&](const std::wstring& text){return needle.empty()||text.find(needle)!=text.npos;};
    if((showDatabases||!needle.empty())&&m_profile.engine!=Engine::SQLite){
        const auto header=m_explorer.size();size_t found=0;
        for(const auto& name:databases)if(matches(lower(name))){
            if(!found++)m_explorer.push_back({Kind::Section,{}});
            ExplorerItem item{Kind::Database,name};item.active=name==m_profile.database;m_explorer.push_back(std::move(item));
        }
        if(found)m_explorer[header].count=found;
    }
    std::vector<std::wstring> names=schemas;std::unordered_map<std::wstring,size_t> order;std::vector<std::vector<size_t>> groups;
    for(size_t i=0;i<names.size();++i)order.emplace(names[i],i);
    groups.resize(names.size());
    for(size_t i=0;i<tables.size();++i){
        const auto [at,added]=order.emplace(tables[i].schema,names.size());
        if(added){names.push_back(tables[i].schema);groups.emplace_back();}
        groups[at->second].push_back(i);
    }
    for(size_t g=0;g<names.size();++g){
        const auto& name=names[g];if(!schemaFilter.empty()&&name!=schemaFilter)continue;
        const bool whole=needle.empty()||(!name.empty()&&matches(lower(name)));
        std::vector<size_t> shown;if(whole)shown=groups[g];else for(const auto i:groups[g])if(matches(m_explorerNames[i]))shown.push_back(i);
        if(shown.empty()&&(!whole||name.empty()))continue;
        const bool collapsed=needle.empty()&&!name.empty()&&std::find(collapsedSchemas.begin(),collapsedSchemas.end(),name)!=collapsedSchemas.end();
        if(!name.empty()){ExplorerItem item{Kind::Schema,name};item.count=shown.size();item.expanded=!collapsed;m_explorer.push_back(std::move(item));}
        if(collapsed)continue;
        if(shown.empty())m_explorer.push_back({Kind::Note,{}});
        for(const auto i:shown){ExplorerItem item{Kind::Table,{}};item.index=i;m_explorer.push_back(std::move(item));}
    }
    return m_explorer;
}
Document* Session::Find(uint64_t id){for(auto& d:documents)if(d.id==id)return &d;return nullptr;}
Document* Session::Active(){return Find(active);}
uint64_t Session::NewEditor(const std::wstring& sql) {
    static std::atomic<int> editorIds{1000000};
    Document d;d.id=m_nextDocument++;d.editorId=editorIds.fetch_add(1);d.name=L"SQL "+std::to_wstring(d.id);d.sql=d.savedSql=sql;active=d.id;documents.push_back(std::move(d));return active;
}
uint64_t Session::OpenTable(const Table& table) {
    for(auto& d:documents)if(d.tableView&&d.table==table){active=d.id;return active;}
    if(busy)return 0;
    Document d;d.id=m_nextDocument++;d.name=table.name;d.tableView=true;d.table=table;active=d.id;documents.push_back(std::move(d));
    Request r;r.action=Action::Describe;r.document=active;r.table=table;Submit(r);return active;
}
bool Session::Execute(uint64_t id,const std::wstring& sql) {
    auto* doc=Find(id);if(!doc)return false;
    Request r;r.document=id;r.sql=sql.empty()?doc->sql:sql;r.rowLimit=1000;
    if(r.sql.find_first_not_of(L" \r\n\t")==std::wstring::npos)return false;
    if(!Submit(r))return false;
    const auto text=doc->tableView?std::wstring{}:sql.empty()?doc->sql:sql;
    if(!text.empty()){
        std::erase(history,text);history.insert(history.begin(),text);if(history.size()>MaxHistory)history.pop_back();
        historyDirty|=HistoryWorthy(text);
    }
    return true;
}
// The filter only applies while its column still exists.
static int FilterColumn(const Document& d) {
    return d.filterColumn>=0&&d.filterColumn<(int)d.tableColumns.size()?d.filterColumn:-1;
}
static std::vector<Parameter> FilterParameters(Engine engine,const Document& d) {
    const int n=FilterColumn(d);if(n<0||!FilterNeedsValue(d.filterOp))return {};
    const auto& c=d.tableColumns[n];const bool pattern=d.filterOp==FilterOp::Contains||d.filterOp==FilterOp::StartsWith||d.filterOp==FilterOp::EndsWith;
    return {{Value{FilterText(engine,d.filterOp,d.filter)},pattern?0:c.sqlType,pattern?0:c.size}};
}
bool Session::LoadTable(uint64_t id) {
    auto* d=Find(id);if(!d||!d->tableView)return false;
    Request r;r.document=id;r.rowLimit=d->pageSize;
    r.sql=SelectTable(m_profile.engine,d->table,d->tableColumns,d->sortColumn,d->descending,d->offset,d->pageSize+1,FilterColumn(*d),d->filterOp);
    r.parameters=FilterParameters(m_profile.engine,*d);
    d->sql=r.sql;return Submit(r);
}
bool Session::RefreshTable(uint64_t id) {
    auto* d=Find(id);if(!d||!d->tableView)return false;
    Request r;r.action=Action::Describe;r.document=id;r.table=d->table;
    if(!Submit(r))return false;
    d->totalRows=-1;d->detailsLoaded=false;return true;
}
bool Session::CountRows(uint64_t id) {
    auto* d=Find(id);if(!d||!d->tableView)return false;
    Request r;r.action=Action::Count;r.document=id;
    r.sql=CountTable(m_profile.engine,d->table,d->tableColumns,FilterColumn(*d),d->filterOp);
    r.parameters=FilterParameters(m_profile.engine,*d);return Submit(r);
}
bool Session::LoadDetails(uint64_t id) {
    auto* d=Find(id);if(!d||!d->tableView)return false;
    Request r;r.action=Action::Details;r.document=id;r.table=d->table;return Submit(r);
}
bool Session::Export(uint64_t id,const std::wstring& path,ExportFormat format,const std::wstring& sql) {
    auto* d=Find(id);if(!d||path.empty()||busy)return false;
    Request r;r.action=Action::Export;r.document=id;
    if(d->tableView){
        r.sql=SelectAll(m_profile.engine,d->table,d->tableColumns,d->sortColumn,d->descending,FilterColumn(*d),d->filterOp);
        r.parameters=FilterParameters(m_profile.engine,*d);
    }else r.sql=sql;
    if(r.sql.find_first_not_of(L" \r\n\t")==std::wstring::npos)return false;
    m_export=std::make_shared<FileSink>(path,format,m_profile.engine,d->tableView?d->table:Table{},d->tableView?d->tableColumns:std::vector<Column>{});
    r.sink=m_export;
    if(!Submit(r)){m_export.reset();return false;}
    return true;
}
bool Session::SaveRow(uint64_t id,bool remove,std::wstring& why) {
    auto* d=Find(id);if(!d||m_profile.readOnly){why=L"This connection is read-only.";return false;}
    std::optional<Statement> edit;
    if(d->inserting)edit=InsertRow(m_profile.engine,d->table,d->tableColumns,d->editRow,d->include,why);
    else if(!d->result.sets.empty()&&d->selectedRow>=0&&d->selectedRow<(int)d->result.sets[0].rows.size())
        edit=UpdateRow(m_profile.engine,d->table,d->tableColumns,d->result.sets[0].rows[d->selectedRow],d->editRow,remove,why);
    if(!edit)return false;
    Request r;r.action=Action::Edit;r.document=id;r.edits.push_back(std::move(*edit));return Submit(r);
}
bool Session::HasUnsaved() const {
    if(transaction)return true;
    for(const auto& d:documents)if(d.editing||(!d.tableView&&!SameText(d.sql,d.savedSql)))return true;
    return false;
}
bool Session::Poll() {
    std::optional<Completion> done;
    {std::lock_guard lock(m_mutex);done.swap(m_completed);}
    if(!done) {
        if(!busy&&state==State::Connected&&std::chrono::steady_clock::now()-m_healthAt>std::chrono::seconds(30)) {
            Request r;r.action=Action::Health;Submit(r);return true;
        }return false;
    }
    busy=false;m_healthAt=std::chrono::steady_clock::now();auto& r=done->request;auto& result=done->result;
    error=result.error;notice=result.information;transaction=result.transaction;
    if(result.lost){state=State::Lost;notice=L"Connection lost. Query outcome may be unknown; SQL and results are retained. Reconnect explicitly.";}
    if(r.action==Action::Connect) {
        state=error.empty()?State::Connected:State::Disconnected;
        autoCommit=true;transaction=false;
        if(error.empty()){if(!result.connectedDatabase.empty())m_profile.database=result.connectedDatabase;RefreshCatalog();}
    } else if(r.action==Action::Disconnect){state=State::Disconnected;transaction=false;}
    else if(r.action==Action::Catalog&&error.empty()){
        tables=std::move(result.tables);databases=std::move(result.databases);schemas=std::move(result.schemas);
        for(const auto& t:tables)if(!t.schema.empty()&&std::find(schemas.begin(),schemas.end(),t.schema)==schemas.end())schemas.push_back(t.schema);
        if(!schemaFilter.empty()&&std::find(schemas.begin(),schemas.end(),schemaFilter)==schemas.end())schemaFilter.clear();
        if(tables.empty()&&databases.size()>1)showDatabases=true;
        ++revision;
    }
    else if(r.action==Action::AutoCommit&&error.empty())autoCommit=r.flag;
    else if(r.action==Action::Export){
        if(m_export&&error.empty())notice=L"Exported "+std::to_wstring(result.exported)+L" rows to "+m_export->Path();
        m_export.reset();
    }
    else if(auto* d=Find(r.document)) {
        if(r.action==Action::Describe&&error.empty()&&!result.sets.empty()) {
            // The structure may have changed on the server: follow the sorted/filtered column by name.
            const auto follow=[&](int& column){
                if(column<0)return;
                const auto name=column<(int)d->tableColumns.size()?d->tableColumns[column].name:std::wstring{};column=-1;
                for(size_t i=0;i<result.sets[0].columns.size();++i)if(!name.empty()&&result.sets[0].columns[i].name==name)column=(int)i;
            };
            follow(d->sortColumn);follow(d->filterColumn);follow(d->draftColumn);
            d->tableColumns=std::move(result.sets[0].columns);
            if(d->tableColumns.empty())error=L"The object no longer exists or its columns are not visible to this user.";
            else LoadTable(d->id);
        } else if(r.action==Action::Edit&&error.empty()) {d->editing=false;d->inserting=false;d->totalRows=-1;LoadTable(d->id);}
        else if(r.action==Action::Count){if(error.empty())d->totalRows=result.total;}
        else if(r.action==Action::Details){if(!result.lost)error.clear();d->details=std::move(result);d->detailsLoaded=true;d->detailsWanted=false;}
        else if(r.action==Action::Query || !error.empty()) {
            if(!error.empty()&&result.sets.empty())result.sets=std::move(d->result.sets);
            const bool keepRow = d->tableView && error.empty() && !result.sets.empty() &&
                d->selectedRow >= 0 && d->selectedRow < (int)result.sets[0].rows.size();
            const int prevRow = d->selectedRow;
            const int prevScroll = d->scrollRow;
            d->result=std::move(result);d->resultIndex=0;
            d->scrollRow = d->tableView ? prevScroll : 0;
            d->selectedRow = keepRow ? prevRow : -1;
        }
    }
    return true;
}
} // namespace ft::db
