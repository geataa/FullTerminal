#include "database/NativeBackend.h"
#include "database/SqlSyntax.h"
#include <stdexcept>
#if defined(_WIN32)
#include <wincrypt.h>
#endif
#include <filesystem>
#include <fstream>

namespace ft::db {
WindowsTrustBundle::~WindowsTrustBundle(){
#if defined(_WIN32)
    if(ownsFile&&!path.empty())DeleteFileW(path.c_str());
#else
    if(ownsFile&&!path.empty()){std::error_code ec;std::filesystem::remove(std::filesystem::path(path),ec);}
#endif
}
std::wstring WindowsTrustBundle::Create(){
#if defined(_WIN32)
    wchar_t temp[MAX_PATH+1]{},file[MAX_PATH+1]{};
    if(!GetTempPathW(MAX_PATH,temp)||!GetTempFileNameW(temp,L"ftc",0,file))return {};
    path=file;ownsFile=true;std::ofstream out(std::filesystem::path(path),std::ios::binary);
    HCERTSTORE store=CertOpenSystemStoreW(0,L"ROOT");if(!store)return {};
    PCCERT_CONTEXT cert=nullptr;size_t count=0;
    while((cert=CertEnumCertificatesInStore(store,cert))){DWORD n=0;
        if(CryptBinaryToStringA(cert->pbCertEncoded,cert->cbCertEncoded,CRYPT_STRING_BASE64HEADER,nullptr,&n)){
            std::string text(n,0);if(CryptBinaryToStringA(cert->pbCertEncoded,cert->cbCertEncoded,CRYPT_STRING_BASE64HEADER,text.data(),&n)){while(!text.empty()&&!text.back())text.pop_back();out<<text;++count;}
        }
    }CertCloseStore(store,0);out.close();return count&&!out.fail()?path:L"";
#else
    ownsFile=false;
    if(const char* envCa=getenv("SSL_CERT_FILE");envCa&&*envCa){
        std::error_code ec;
        if(std::filesystem::is_regular_file(envCa,ec))return Utf8ToWide(envCa);
    }
    static const char* const kPaths[]={
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/ca-bundle.pem",
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
        "/etc/ssl/cert.pem"
    };
    for(const char* p:kPaths){
        std::error_code ec;
        if(std::filesystem::is_regular_file(p,ec))return Utf8ToWide(p);
    }
    return {};
#endif
}
bool NativeEngine(Engine e){return e==Engine::PostgreSQL||e==Engine::MySQL||e==Engine::SqlServer;}
Result NativeError(const wchar_t* message){Result r;r.error=message;return r;}
Value NativeText(const char* data,size_t length,size_t& bytes,bool complete){
    Value v;if(!data)return v;
    if(complete){v.text=Utf8ToWide({data,length});return v;}
    // Bound both individual cells and retained result memory, not just rows.
    const auto n=std::min({length,size_t(131072),bytes<16*1024*1024?(16*1024*1024-bytes)/2:size_t(0)});v.text=Utf8ToWide({data,n});
    v.truncated=n<length;bytes+=v.text->size()*sizeof(wchar_t);return v;
}
Value NativeBinary(const void* data,size_t length,bool complete){
    Value v;v.binary=true;
    if(!complete){v.text=L"[BINARY "+std::to_wstring(length)+L" bytes]";return v;}
    static const wchar_t hex[]=L"0123456789abcdef";std::wstring text(length*2,0);const auto* p=(const unsigned char*)data;
    for(size_t i=0;i<length;++i){text[i*2]=hex[p[i]>>4];text[i*2+1]=hex[p[i]&15];}
    v.text=std::move(text);return v;
}
ULONGLONG NativeBackend::Deadline()const{
    if(probing)return GetTickCount64()+10000;
    return sink||profile.queryTimeout<=0?~ULONGLONG(0)/2:GetTickCount64()+(ULONGLONG)profile.queryTimeout*1000;
}
std::wstring NativeBackend::TimeoutText()const{return probing?L"The server did not answer the connection check.": L"Query exceeded the "+std::to_wstring(profile.queryTimeout)+L" second limit of this connection.";}
std::wstring NumberParameters(const std::wstring& sql,const wchar_t* prefix,size_t expected){
    auto spans=HighlightSql(sql);std::wstring out;size_t count=0;
    for(const auto& s:spans)for(size_t i=s.start;i<s.start+s.length;++i){
        if(sql[i]==L'?'&&s.kind!=Syntax::String&&s.kind!=Syntax::Comment)out+=std::wstring(prefix)+std::to_wstring(++count);
        else out+=sql[i];
    }
    if(count!=expected)throw std::runtime_error("SQL parameter count mismatch.");return out;
}
Result NativeBackend::Finish(Result r){
    if(r.lost){connected=false;transaction=false;}
    r.transaction=transaction;
    if(!profile.password.empty())for(size_t p=0;(p=r.error.find(profile.password,p))!=r.error.npos;p+=3)r.error.replace(p,profile.password.size(),L"***");
    return r;
}
Result NativeBackend::Query(const std::wstring& sql,const std::vector<Parameter>& params,int limit){
    auto r=Execute(sql,params,std::clamp(limit,1,10000));transaction=r.transaction;return Finish(std::move(r));
}
static Parameter Param(const std::wstring& s){Parameter p;p.value.text=s;return p;}
Result NativeBackend::Catalog(){
    const bool pg=profile.engine==Engine::PostgreSQL,my=profile.engine==Engine::MySQL;
    auto r=Query(pg?LR"(SELECT current_database(),n.nspname,c.relname,
        CASE c.relkind WHEN 'r' THEN 'TABLE' WHEN 'p' THEN 'PARTITIONED TABLE' WHEN 'v' THEN 'VIEW' WHEN 'm' THEN 'MATVIEW' WHEN 'f' THEN 'FOREIGN TABLE' ELSE 'TABLE' END
        FROM pg_class c JOIN pg_namespace n ON n.oid=c.relnamespace
        WHERE n.nspname NOT IN ('pg_catalog','information_schema') AND n.nspname NOT LIKE 'pg_toast%'
        AND (n.nspname NOT LIKE 'pg_temp_%' OR n.oid=pg_my_temp_schema()) AND c.relkind IN ('r','p','v','m','f')
        ORDER BY CASE WHEN n.nspname='public' THEN 0 ELSE 1 END,n.nspname,c.relname)":
        my?L"SELECT table_schema,table_schema,table_name,table_type FROM information_schema.tables WHERE table_schema=DATABASE() ORDER BY table_name":
        L"SELECT TABLE_CATALOG,TABLE_SCHEMA,TABLE_NAME,TABLE_TYPE FROM INFORMATION_SCHEMA.TABLES ORDER BY TABLE_SCHEMA,TABLE_NAME");
    if(!r.error.empty())return r;
    if(!r.sets.empty())for(const auto& row:r.sets[0].rows)if(row.size()>=4)r.tables.push_back({row[0].text.value_or(L""),row[1].text.value_or(L""),row[2].text.value_or(L""),row[3].text.value_or(L"")});
    if(!r.sets.empty()&&r.sets[0].limited)r.information=L"The object list is limited to 10,000 tables.";
    r.sets.clear();
    auto schemas=Query(pg?LR"(SELECT nspname FROM pg_namespace WHERE nspname NOT IN ('pg_catalog','information_schema')
        AND nspname NOT LIKE 'pg_toast%' AND (nspname NOT LIKE 'pg_temp_%' OR oid=pg_my_temp_schema())
        ORDER BY CASE WHEN nspname='public' THEN 0 ELSE 1 END,nspname)":
        my?L"SELECT COALESCE(DATABASE(),'') WHERE DATABASE() IS NOT NULL":
        L"SELECT name FROM sys.schemas WHERE name NOT IN ('sys','INFORMATION_SCHEMA','guest') AND name NOT LIKE 'db_%' ORDER BY CASE WHEN name='dbo' THEN 0 ELSE 1 END,name");
    if(schemas.lost)return schemas;
    if(schemas.error.empty()&&!schemas.sets.empty())for(const auto& row:schemas.sets[0].rows)if(!row.empty()&&row[0].text&&!row[0].text->empty())r.schemas.push_back(*row[0].text);
    for(const auto& t:r.tables)if(!t.schema.empty()&&std::find(r.schemas.begin(),r.schemas.end(),t.schema)==r.schemas.end())r.schemas.push_back(t.schema);
    auto databases=Query(pg?L"SELECT datname FROM pg_database WHERE datallowconn AND has_database_privilege(datname,'CONNECT') ORDER BY datname":my?L"SHOW DATABASES":L"SELECT name FROM sys.databases WHERE HAS_DBACCESS(name)=1 ORDER BY name");
    if(databases.lost)return databases;
    if(databases.error.empty()&&!databases.sets.empty())for(const auto& row:databases.sets[0].rows)if(!row.empty()&&row[0].text)r.databases.push_back(*row[0].text);
    return r;
}
Result NativeBackend::Describe(const Table& t){
    std::wstring sql;
    if(profile.engine==Engine::PostgreSQL)sql=LR"(SELECT a.attname,format_type(a.atttypid,a.atttypmod),NOT a.attnotnull,
        EXISTS(SELECT 1 FROM pg_index i WHERE i.indrelid=c.oid AND i.indisprimary AND a.attnum=ANY(i.indkey)),
        (a.attidentity<>'' OR a.attgenerated<>'' OR COALESCE(pg_get_expr(d.adbin,d.adrelid),'') LIKE 'nextval(%'),a.attgenerated<>''
        FROM pg_attribute a JOIN pg_class c ON c.oid=a.attrelid JOIN pg_namespace n ON n.oid=c.relnamespace
        LEFT JOIN pg_attrdef d ON d.adrelid=c.oid AND d.adnum=a.attnum
        WHERE n.nspname=? AND c.relname=? AND a.attnum>0 AND NOT a.attisdropped ORDER BY a.attnum)";
    else if(profile.engine==Engine::MySQL)sql=LR"(SELECT COLUMN_NAME,COLUMN_TYPE,IS_NULLABLE='YES',COLUMN_KEY='PRI',
        (EXTRA LIKE '%auto_increment%' OR EXTRA LIKE '%VIRTUAL%' OR EXTRA LIKE '%STORED%' OR EXTRA LIKE '%PERSISTENT%'),
        (EXTRA LIKE '%VIRTUAL%' OR EXTRA LIKE '%STORED%' OR EXTRA LIKE '%PERSISTENT%') FROM information_schema.columns
        WHERE TABLE_SCHEMA=? AND TABLE_NAME=? ORDER BY ORDINAL_POSITION)";
    else sql=LR"(SELECT c.name,TYPE_NAME(c.user_type_id),c.is_nullable,
        CASE WHEN EXISTS(SELECT 1 FROM sys.index_columns ic JOIN sys.indexes i ON i.object_id=ic.object_id AND i.index_id=ic.index_id
          WHERE ic.object_id=c.object_id AND ic.column_id=c.column_id AND i.is_primary_key=1) THEN 1 ELSE 0 END,
        CASE WHEN c.is_identity=1 OR c.is_computed=1 OR c.system_type_id=189 THEN 1 ELSE 0 END,
        CASE WHEN c.is_computed=1 OR c.system_type_id=189 THEN 1 ELSE 0 END
        FROM sys.columns c JOIN sys.objects o ON o.object_id=c.object_id JOIN sys.schemas s ON s.schema_id=o.schema_id
        WHERE s.name=? AND o.name=? ORDER BY c.column_id)";
    auto r=Query(sql,{Param(t.schema.empty()?t.catalog:t.schema),Param(t.name)});
    if(!r.error.empty()||r.sets.empty())return r;
    ResultSet structure;for(const auto& row:r.sets[0].rows)if(row.size()>=5){
        auto yes=[&](size_t i){return row[i].text==L"1"||row[i].text==L"t";};
        Column c;c.name=row[0].text.value_or(L"");c.type=row[1].text.value_or(L"");c.nullable=yes(2);c.primaryKey=yes(3);c.generated=yes(4);c.computed=row.size()>5&&yes(5);structure.columns.push_back(std::move(c));
    }
    r.sets.clear();r.sets.push_back(std::move(structure));return r;
}
// Indexes, foreign keys and the definition, in that order. Each part is optional: missing
// catalogue rights on one of them must not hide the others.
Result NativeBackend::Details(const Table& t){
    const auto schema=t.schema.empty()?t.catalog:t.schema;const std::vector<Parameter> name{Param(schema),Param(t.name)};
    Result out;std::wstring problems;
    const auto part=[&](const std::wstring& sql,const std::vector<Parameter>& params){
        ResultSet set;if(out.lost)return set;
        auto r=Query(sql,params);
        if(!r.error.empty()){out.lost=r.lost;out.cancelled|=r.cancelled;problems+=(problems.empty()?L"":L"\n")+r.error;}
        else if(!r.sets.empty())set=std::move(r.sets[0]);
        return set;
    };
    ResultSet indexes,keys;std::wstring ddl;
    const auto cell=[](const Row& row,size_t i){return i<row.size()?row[i].text.value_or(L""):std::wstring{};};
    if(profile.engine==Engine::PostgreSQL){
        const std::wstring from=L" JOIN pg_class c ON c.oid=x.%1 JOIN pg_namespace n ON n.oid=c.relnamespace WHERE n.nspname=? AND c.relname=?";
        const auto of=[&](const wchar_t* column){auto s=from;s.replace(s.find(L"%1"),2,column);return s;};
        indexes=part(L"SELECT i.relname AS \"index\",CASE WHEN x.indisprimary THEN 'PRIMARY' WHEN x.indisunique THEN 'UNIQUE' ELSE '' END AS \"kind\",m.amname AS \"method\","
            L"(SELECT string_agg(pg_get_indexdef(x.indexrelid,k,true),', ' ORDER BY k) FROM generate_series(1,x.indnatts) k) AS \"columns\","
            L"pg_size_pretty(pg_relation_size(x.indexrelid)) AS \"size\",pg_get_indexdef(x.indexrelid) AS \"definition\" "
            L"FROM pg_index x JOIN pg_class i ON i.oid=x.indexrelid JOIN pg_am m ON m.oid=i.relam"+of(L"indrelid")+L" ORDER BY x.indisprimary DESC,i.relname",name);
        keys=part(L"SELECT x.conname AS \"constraint\",(SELECT string_agg(a.attname,', ' ORDER BY k.n) FROM unnest(x.conkey) WITH ORDINALITY k(num,n) JOIN pg_attribute a ON a.attrelid=x.conrelid AND a.attnum=k.num) AS \"columns\","
            L"x.confrelid::regclass::text AS \"referenced table\",(SELECT string_agg(a.attname,', ' ORDER BY k.n) FROM unnest(x.confkey) WITH ORDINALITY k(num,n) JOIN pg_attribute a ON a.attrelid=x.confrelid AND a.attnum=k.num) AS \"referenced columns\","
            L"pg_get_constraintdef(x.oid,true) AS \"definition\" FROM pg_constraint x"+of(L"conrelid")+L" AND x.contype='f' ORDER BY x.conname",name);
        const auto view=part(L"SELECT CASE c.relkind WHEN 'v' THEN 'CREATE OR REPLACE VIEW ' ELSE 'CREATE MATERIALIZED VIEW ' END||quote_ident(n.nspname)||'.'||quote_ident(c.relname)||E' AS\\n'||pg_get_viewdef(c.oid,true) "
            L"FROM pg_class c JOIN pg_namespace n ON n.oid=c.relnamespace WHERE n.nspname=? AND c.relname=? AND c.relkind IN ('v','m')",name);
        if(!view.rows.empty())ddl=cell(view.rows[0],0);
        else{
            // PostgreSQL has no SHOW CREATE TABLE; rebuild it from the catalogue's own renderings.
            const auto lines=part(L"SELECT quote_ident(x.attname)||' '||format_type(x.atttypid,x.atttypmod)"
                L"||CASE WHEN x.attgenerated<>'' THEN ' GENERATED ALWAYS AS ('||pg_get_expr(d.adbin,d.adrelid)||') STORED' WHEN x.attidentity='a' THEN ' GENERATED ALWAYS AS IDENTITY' WHEN x.attidentity='d' THEN ' GENERATED BY DEFAULT AS IDENTITY' "
                L"WHEN d.adbin IS NOT NULL THEN ' DEFAULT '||pg_get_expr(d.adbin,d.adrelid) ELSE '' END||CASE WHEN x.attnotnull THEN ' NOT NULL' ELSE '' END "
                L"FROM pg_attribute x LEFT JOIN pg_attrdef d ON d.adrelid=x.attrelid AND d.adnum=x.attnum"+of(L"attrelid")+L" AND x.attnum>0 AND NOT x.attisdropped ORDER BY x.attnum",name);
            const auto constraints=part(L"SELECT 'CONSTRAINT '||quote_ident(x.conname)||' '||pg_get_constraintdef(x.oid,true) FROM pg_constraint x"+of(L"conrelid")+L" AND x.contype IN ('p','u','f','c','x') ORDER BY CASE x.contype WHEN 'p' THEN 0 WHEN 'u' THEN 1 WHEN 'c' THEN 2 ELSE 3 END,x.conname",name);
            const auto partition=part(L"SELECT COALESCE(' PARTITION BY '||pg_get_partkeydef(c.oid),'') FROM pg_class c JOIN pg_namespace n ON n.oid=c.relnamespace WHERE n.nspname=? AND c.relname=?",name);
            const auto extra=part(L"SELECT pg_get_indexdef(x.indexrelid) FROM pg_index x"+of(L"indrelid")+L" AND NOT EXISTS(SELECT 1 FROM pg_constraint k WHERE k.conindid=x.indexrelid AND k.conrelid=x.indrelid AND k.contype IN ('p','u','x')) ORDER BY x.indexrelid",name);
            if(!lines.rows.empty()){
                ddl=L"CREATE TABLE "+QualifiedName(profile.engine,t)+L" (";bool first=true;
                for(const auto* set:{&lines,&constraints})for(const auto& row:set->rows){ddl+=(first?L"\n    ":L",\n    ")+cell(row,0);first=false;}
                ddl+=L"\n)"+(partition.rows.empty()?L"":cell(partition.rows[0],0))+L";\n";
                for(const auto& row:extra.rows)ddl+=L"\n"+cell(row,0)+L";";
            }
        }
    }else if(profile.engine==Engine::MySQL){
        indexes=part(L"SELECT INDEX_NAME AS `index`,IF(MAX(INDEX_NAME='PRIMARY')=1,'PRIMARY',IF(MAX(NON_UNIQUE)=0,'UNIQUE','')) AS `kind`,MAX(INDEX_TYPE) AS `method`,"
            L"GROUP_CONCAT(COALESCE(COLUMN_NAME,'(expression)') ORDER BY SEQ_IN_INDEX SEPARATOR ', ') AS `columns` FROM information_schema.statistics WHERE TABLE_SCHEMA=? AND TABLE_NAME=? GROUP BY INDEX_NAME ORDER BY INDEX_NAME='PRIMARY' DESC,INDEX_NAME",name);
        keys=part(L"SELECT k.CONSTRAINT_NAME AS `constraint`,GROUP_CONCAT(k.COLUMN_NAME ORDER BY k.ORDINAL_POSITION SEPARATOR ', ') AS `columns`,"
            L"CONCAT(MAX(k.REFERENCED_TABLE_SCHEMA),'.',MAX(k.REFERENCED_TABLE_NAME)) AS `referenced table`,GROUP_CONCAT(k.REFERENCED_COLUMN_NAME ORDER BY k.ORDINAL_POSITION SEPARATOR ', ') AS `referenced columns`,"
            L"MAX(r.UPDATE_RULE) AS `on update`,MAX(r.DELETE_RULE) AS `on delete` FROM information_schema.key_column_usage k JOIN information_schema.referential_constraints r ON r.CONSTRAINT_SCHEMA=k.CONSTRAINT_SCHEMA AND r.CONSTRAINT_NAME=k.CONSTRAINT_NAME AND r.TABLE_NAME=k.TABLE_NAME "
            L"WHERE k.TABLE_SCHEMA=? AND k.TABLE_NAME=? AND k.REFERENCED_TABLE_NAME IS NOT NULL GROUP BY k.CONSTRAINT_NAME ORDER BY k.CONSTRAINT_NAME",name);
        const auto create=part(L"SHOW CREATE TABLE "+QualifiedName(profile.engine,t),{});
        if(!create.rows.empty())ddl=cell(create.rows[0],1)+L";";
    }else{
        const std::wstring columns=L"STUFF((SELECT ', '+c.name+CASE WHEN ic.is_descending_key=1 THEN ' DESC' ELSE '' END FROM sys.index_columns ic JOIN sys.columns c ON c.object_id=ic.object_id AND c.column_id=ic.column_id WHERE ic.object_id=i.object_id AND ic.index_id=i.index_id AND ic.is_included_column=0 ORDER BY ic.key_ordinal FOR XML PATH('')),1,2,'')";
        const std::wstring object=L" JOIN sys.objects o ON o.object_id=%1 JOIN sys.schemas s ON s.schema_id=o.schema_id WHERE s.name=? AND o.name=?";
        const auto of=[&](const wchar_t* column){auto s=object;s.replace(s.find(L"%1"),2,column);return s;};
        indexes=part(L"SELECT i.name AS [index],CASE WHEN i.is_primary_key=1 THEN 'PRIMARY' WHEN i.is_unique=1 THEN 'UNIQUE' ELSE '' END AS [kind],i.type_desc AS [method],"+columns+L" AS [columns] FROM sys.indexes i"+of(L"i.object_id")+L" AND i.name IS NOT NULL ORDER BY i.is_primary_key DESC,i.name",name);
        const auto list=[](const wchar_t* table,const wchar_t* column){return L"STUFF((SELECT ', '+c.name FROM sys.foreign_key_columns k JOIN sys.columns c ON c.object_id=k."+std::wstring(table)+L" AND c.column_id=k."+column+L" WHERE k.constraint_object_id=f.object_id ORDER BY k.constraint_column_id FOR XML PATH('')),1,2,'')";};
        keys=part(L"SELECT f.name AS [constraint],"+list(L"parent_object_id",L"parent_column_id")+L" AS [columns],OBJECT_SCHEMA_NAME(f.referenced_object_id)+'.'+OBJECT_NAME(f.referenced_object_id) AS [referenced table],"
            +list(L"referenced_object_id",L"referenced_column_id")+L" AS [referenced columns],f.update_referential_action_desc AS [on update],f.delete_referential_action_desc AS [on delete] FROM sys.foreign_keys f"+of(L"f.parent_object_id")+L" ORDER BY f.name",name);
        const auto module=part(L"SELECT m.definition FROM sys.sql_modules m"+of(L"m.object_id"),name);
        if(!module.rows.empty())ddl=cell(module.rows[0],0);
        else{
            const auto lines=part(L"SELECT QUOTENAME(c.name)+' '+CASE WHEN c.is_computed=1 THEN 'AS '+cc.definition ELSE TYPE_NAME(c.user_type_id)+CASE "
                L"WHEN TYPE_NAME(c.user_type_id) IN ('varchar','char','varbinary','binary') THEN '('+CASE WHEN c.max_length=-1 THEN 'max' ELSE CAST(c.max_length AS varchar(10)) END+')' "
                L"WHEN TYPE_NAME(c.user_type_id) IN ('nvarchar','nchar') THEN '('+CASE WHEN c.max_length=-1 THEN 'max' ELSE CAST(c.max_length/2 AS varchar(10)) END+')' "
                L"WHEN TYPE_NAME(c.user_type_id) IN ('decimal','numeric') THEN '('+CAST(c.precision AS varchar(10))+','+CAST(c.scale AS varchar(10))+')' ELSE '' END"
                L"+CASE WHEN c.is_identity=1 THEN ' IDENTITY' ELSE '' END+CASE WHEN c.is_nullable=1 THEN ' NULL' ELSE ' NOT NULL' END+COALESCE(' DEFAULT '+dc.definition,'') END "
                L"FROM sys.columns c LEFT JOIN sys.computed_columns cc ON cc.object_id=c.object_id AND cc.column_id=c.column_id LEFT JOIN sys.default_constraints dc ON dc.object_id=c.default_object_id"+of(L"c.object_id")+L" ORDER BY c.column_id",name);
            if(!lines.rows.empty()){
                ddl=L"CREATE TABLE "+QualifiedName(profile.engine,t)+L" (";bool first=true;
                for(const auto& row:lines.rows){ddl+=(first?L"\n    ":L",\n    ")+cell(row,0);first=false;}
                for(const auto& row:indexes.rows)if(cell(row,1)==L"PRIMARY")ddl+=L",\n    CONSTRAINT "+QuoteIdentifier(profile.engine,cell(row,0))+L" PRIMARY KEY ("+cell(row,3)+L")";
                ddl+=L"\n);\n";
            }
        }
    }
    ResultSet definition;Column column;column.name=L"ddl";definition.columns.push_back(column);
    definition.rows.push_back({Value{ddl}});
    out.sets={std::move(indexes),std::move(keys),std::move(definition)};
    if(out.lost)out.error=problems;else out.information=problems;
    return out;
}
Result NativeBackend::Edit(const Request& r){
    if(profile.readOnly)return NativeError(L"This connection is read-only.");
    if(r.edits.empty())return {};
    const bool own=!transaction;const bool ms=profile.engine==Engine::SqlServer;
    const auto name=L"ft_grid_edit";
    auto result=Query(own?(profile.engine==Engine::MySQL?L"START TRANSACTION":L"BEGIN TRANSACTION"):ms?L"SAVE TRANSACTION ft_grid_edit":L"SAVEPOINT ft_grid_edit");
    if(!result.error.empty())return result;
    for(const auto& edit:r.edits){
        result=Query(edit.sql,edit.parameters,1);
        if(!result.error.empty())break;
        int64_t affected=0;for(const auto& set:result.sets)if(set.affected>0)affected+=set.affected;
        if(edit.expectOne&&affected!=1){result.error=L"The row changed on the server. No grid edits were applied; refresh the table.";break;}
    }
    if(!result.error.empty()){
        // Recover just our savepoint; never commit or discard the user's transaction.
        if(!result.lost){auto rollback=Query(own?L"ROLLBACK":ms?L"ROLLBACK TRANSACTION ft_grid_edit":L"ROLLBACK TO SAVEPOINT ft_grid_edit");
            if(!rollback.error.empty()){result.error+=L" Rollback failed: "+rollback.error;result.lost|=rollback.lost;}}
    }else if(own&&autoCommit)result=Query(L"COMMIT");
    if(!own&&!ms&&!result.lost){auto release=Query(L"RELEASE SAVEPOINT ft_grid_edit");if(result.error.empty()&&!release.error.empty())result=std::move(release);}
    return result;
}
Result NativeBackend::Run(const Request& r){
    if(r.action==Action::Disconnect){Close();connected=false;transaction=false;return {};}
    if(!connected){auto e=NativeError(L"Database is disconnected. Reconnect to continue.");e.lost=true;return e;}
    Result result;
    // Emulate manual commit consistently without toggling server-global state.
    if(!autoCommit&&!transaction&&r.action!=Action::Edit&&r.action!=Action::Health&&r.action!=Action::AutoCommit&&r.action!=Action::Commit&&r.action!=Action::Rollback){
        result=Query(profile.engine==Engine::MySQL?L"START TRANSACTION":L"BEGIN TRANSACTION");if(!result.error.empty())return result;
    }
    switch(r.action){
    case Action::Query:result=Query(r.sql,r.parameters,r.rowLimit);break;
    case Action::Catalog:result=Catalog();break;
    case Action::Describe:result=Describe(r.table);break;
    case Action::Details:result=Details(r.table);break;
    case Action::Count:result=Query(r.sql,r.parameters,1);
        if(result.error.empty()&&!result.sets.empty()&&!result.sets[0].rows.empty())result.total=_wtoi64(result.sets[0].rows[0][0].text.value_or(L"-1").c_str());
        break;
    case Action::Export:{struct Reset{RowSink*& sink;~Reset(){sink=nullptr;}} reset{sink};sink=r.sink.get();result=Query(r.sql,r.parameters,1);break;}
    case Action::Edit:result=Edit(r);break;
    case Action::Health:if(!transaction){probing=true;result=Query(L"SELECT 1",{},1);probing=false;}break;
    case Action::AutoCommit:if(transaction)result.error=L"Commit or rollback before changing auto-commit.";else autoCommit=r.flag;break;
    case Action::Commit:case Action::Rollback:if(transaction)result=Query(r.action==Action::Commit?L"COMMIT":L"ROLLBACK");break;
    default:break;
    }
    return Finish(std::move(result));
}
}
