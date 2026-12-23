#include "database/Database.h"
#include "core/Utf8.h"
#include <algorithm>
#include <filesystem>
#include <initializer_list>

namespace ft::db {
#if defined(_WIN32)
static const std::wstring& PathText(const std::wstring& path) { return path; }
#else
static std::string PathText(const std::wstring& path) { return WideToUtf8(path); }
#endif
std::wstring EngineName(Engine engine) {
    switch (engine) {
    case Engine::SQLite: return L"SQLite";
    case Engine::PostgreSQL: return L"PostgreSQL";
    case Engine::MySQL: return L"MySQL / MariaDB";
    case Engine::SqlServer: return L"SQL Server";
    case Engine::Oracle: return L"Oracle";
    default: return L"ODBC / DSN";
    }
}
std::wstring QuoteIdentifier(Engine engine, const std::wstring& name) {
    const wchar_t start = engine == Engine::MySQL ? L'`' : engine == Engine::SqlServer ? L'[' : L'"';
    const wchar_t end = engine == Engine::SqlServer ? L']' : start;
    std::wstring out(1,start);
    for (auto c : name) { if (c == end) out += end; out += c; }
    return out + end;
}
std::wstring QualifiedName(Engine engine, const Table& table) {
    std::wstring out;
    if (!table.catalog.empty() && engine == Engine::SqlServer) out += QuoteIdentifier(engine,table.catalog)+L".";
    if (!table.schema.empty()) out += QuoteIdentifier(engine,table.schema)+L".";
    else if(engine==Engine::MySQL&&!table.catalog.empty()) out += QuoteIdentifier(engine,table.catalog)+L".";
    return out + QuoteIdentifier(engine,table.name);
}
namespace {
// Lower-case type name without length and array suffixes: "Numeric(10,2)[]" -> "numeric".
std::wstring BaseType(const std::wstring& type) {
    std::wstring out;
    for (auto c : type) { if (c == L'(' || c == L'[') break; out += c >= L'A' && c <= L'Z' ? (wchar_t)(c + 32) : c; }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}
bool OneOf(const std::wstring& type, std::initializer_list<const wchar_t*> names) {
    return std::any_of(names.begin(), names.end(), [&](const wchar_t* n) { return type == n; });
}
std::wstring AsText(Engine e, const std::wstring& column) {
    switch (e) {
    case Engine::PostgreSQL: return L"CAST(" + column + L" AS text)";
    case Engine::MySQL: return L"CAST(" + column + L" AS CHAR)";
    case Engine::SqlServer: return L"CAST(" + column + L" AS nvarchar(max))";
    case Engine::SQLite: return L"CAST(" + column + L" AS TEXT)";
    default: return column;
    }
}
// Types without a usable "=" for a bound text value, or whose displayed text does not
// convert back to the exact stored value.
bool ComparesAsText(Engine e, const Column& c) {
    const auto t = BaseType(c.type);
    switch (e) {
    case Engine::PostgreSQL:
        return OneOf(t, {L"json", L"xml", L"point", L"line", L"lseg", L"box", L"path", L"polygon", L"circle", L"real", L"double precision"});
    case Engine::MySQL: return OneOf(t, {L"json", L"float"});
    case Engine::SqlServer: return OneOf(t, {L"text", L"ntext", L"xml"});
    default: return false;
    }
}
bool Orderable(Engine e, const Column& c) {
    const auto t = BaseType(c.type);
    switch (e) {
    case Engine::PostgreSQL: return !OneOf(t, {L"json", L"xml", L"point", L"line", L"lseg", L"box", L"path", L"polygon", L"circle", L"xid", L"cid", L"aclitem", L"refcursor"});
    case Engine::SqlServer: return !OneOf(t, {L"text", L"ntext", L"xml", L"image", L"geometry", L"geography"});
    case Engine::Oracle: return !OneOf(t, {L"clob", L"nclob", L"blob", L"bfile", L"long", L"long raw", L"xmltype"});
    default: return true;
    }
}
std::wstring Condition(Engine e, const Column& c, FilterOp op) {
    const auto name = QuoteIdentifier(e, c.name);
    const bool text = ComparesAsText(e, c);
    switch (op) {
    case FilterOp::IsNull: return name + L" IS NULL";
    case FilterOp::NotNull: return name + L" IS NOT NULL";
    case FilterOp::Contains: case FilterOp::StartsWith: case FilterOp::EndsWith:
        return AsText(e, name) + (e == Engine::PostgreSQL ? L" ILIKE ?" : L" LIKE ?") + L" ESCAPE '!'";
    case FilterOp::Equals: case FilterOp::NotEquals: {
        const auto cmp = op == FilterOp::Equals ? L" = ?" : L" <> ?";
        // SQLite: a declared REAL is shown rounded, and a column without a type has no text/number conversion.
        if (e == Engine::SQLite && (c.type.empty() || OneOf(BaseType(c.type), {L"real", L"float", L"double", L"double precision"})))
            return op == FilterOp::Equals ? L"(" + name + L" = ?1 OR " + AsText(e, name) + L" = ?1)"
                                          : L"(" + name + L" <> ?1 AND " + AsText(e, name) + L" <> ?1)";
        return (text ? AsText(e, name) : name) + cmp;
    }
    case FilterOp::Greater: return name + L" > ?";
    case FilterOp::GreaterEq: return name + L" >= ?";
    case FilterOp::Less: return name + L" < ?";
    default: return name + L" <= ?";
    }
}
std::wstring Where(Engine e, const std::vector<Column>& columns, int filter, FilterOp op) {
    return filter >= 0 && filter < (int)columns.size() ? L" WHERE " + Condition(e, columns[filter], op) : std::wstring{};
}
std::wstring SortKey(Engine e, const Column& c, bool desc) {
    const auto name = QuoteIdentifier(e, c.name);
    std::wstring key = name;
    if (!Orderable(e, c)) {
        const auto t = BaseType(c.type);
        if (e == Engine::SqlServer && t == L"image") key = L"DATALENGTH(" + name + L")";
        else if (e == Engine::SqlServer && (t == L"geometry" || t == L"geography")) key = name + L".ToString()";
        else if (e == Engine::Oracle) key = OneOf(t, {L"clob", L"nclob"}) ? L"DBMS_LOB.SUBSTR(" + name + L",2000,1)" : L"NULL";
        else key = AsText(e, name);
    }
    return key + (desc ? L" DESC" : L" ASC");
}
} // namespace
bool FilterNeedsValue(FilterOp op) { return op != FilterOp::IsNull && op != FilterOp::NotNull; }
std::wstring FilterText(Engine e, FilterOp op, const std::wstring& text) {
    if (op != FilterOp::Contains && op != FilterOp::StartsWith && op != FilterOp::EndsWith) return text;
    std::wstring out = op == FilterOp::StartsWith ? L"" : L"%";
    for (auto c : text) {
        if (c == L'!' || c == L'%' || c == L'_' || (c == L'[' && e == Engine::SqlServer)) out += L'!';
        out += c;
    }
    return op == FilterOp::EndsWith ? out : out + L"%";
}
std::wstring SelectTable(Engine e, const Table& table, const std::vector<Column>& columns,
                         int sort, bool desc, int64_t offset, int limit, int filter, FilterOp op) {
    std::wstring sql = L"SELECT * FROM " + QualifiedName(e, table) + Where(e, columns, filter, op);
    std::vector<std::wstring> order;
    if (sort >= 0 && sort < (int)columns.size()) order.push_back(SortKey(e, columns[sort], desc));
    for (int i = 0; i < (int)columns.size(); ++i) if (columns[i].primaryKey && i != sort) order.push_back(QuoteIdentifier(e, columns[i].name));
    // Paging needs some order: without a key take the first column the server can compare.
    if (order.empty()) for (const auto& c : columns) if (Orderable(e, c)) { order.push_back(QuoteIdentifier(e, c.name)); break; }
    if (!order.empty()) {
        sql += L" ORDER BY "; for (size_t i = 0; i < order.size(); ++i) { if (i) sql += L", "; sql += order[i]; }
    }
    offset = std::clamp<int64_t>(offset, 0, 1000000000000); limit = std::clamp(limit, 1, 10001);
    if (e == Engine::SqlServer || e == Engine::Oracle) {
        if (order.empty()) sql += e == Engine::Oracle ? L" ORDER BY NULL" : L" ORDER BY (SELECT NULL)";
        sql += L" OFFSET " + std::to_wstring(offset) + L" ROWS FETCH NEXT " + std::to_wstring(limit) + L" ROWS ONLY";
    } else if (e != Engine::Odbc) sql += L" LIMIT " + std::to_wstring(limit) + L" OFFSET " + std::to_wstring(offset);
    return sql;
}
std::wstring SelectAll(Engine e, const Table& table, const std::vector<Column>& columns, int sort, bool desc, int filter, FilterOp op) {
    std::wstring sql = L"SELECT * FROM " + QualifiedName(e, table) + Where(e, columns, filter, op);
    if (sort >= 0 && sort < (int)columns.size()) sql += L" ORDER BY " + SortKey(e, columns[sort], desc);
    return sql;
}
std::wstring CountTable(Engine e, const Table& table, const std::vector<Column>& columns, int filter, FilterOp op) {
    return (e == Engine::SqlServer ? L"SELECT COUNT_BIG(*) FROM " : L"SELECT COUNT(*) FROM ") + QualifiedName(e, table) + Where(e, columns, filter, op);
}
bool NumericColumn(const std::wstring& type) {
    const auto t = BaseType(type);
    if (OneOf(t, {L"int", L"integer", L"bigint", L"smallint", L"tinyint", L"mediumint", L"int2", L"int4", L"int8", L"numeric", L"decimal", L"dec", L"number",
                  L"real", L"double", L"double precision", L"float", L"float4", L"float8", L"serial", L"bigserial", L"smallserial", L"unsigned big int"})) return true;
    if (t.starts_with(L"int unsigned") || t.starts_with(L"bigint unsigned") || t.starts_with(L"smallint unsigned") || t.starts_with(L"tinyint unsigned") ||
        t.starts_with(L"mediumint unsigned") || t.starts_with(L"decimal unsigned") || t.starts_with(L"double unsigned") || t.starts_with(L"float unsigned")) return true;
    // Types of free queries: PostgreSQL OIDs, MySQL protocol and TDS type numbers.
    return OneOf(t, {L"oid 20", L"oid 21", L"oid 23", L"oid 700", L"oid 701", L"oid 1700", L"mysql 0", L"mysql 1", L"mysql 2", L"mysql 3", L"mysql 4", L"mysql 5",
                     L"mysql 8", L"mysql 9", L"mysql 246", L"tds 48", L"tds 52", L"tds 56", L"tds 127", L"tds 38", L"tds 59", L"tds 62", L"tds 109", L"tds 106", L"tds 108"});
}
static bool Editable(const std::vector<Column>& columns, const Row& row, std::wstring& error) {
    if(columns.size()!=row.size() || columns.empty()) { error=L"Refresh the table before editing."; return false; }
    if(std::any_of(row.begin(),row.end(),[](const Value& v){return v.binary || v.truncated;})) {
        error=L"This row contains binary or truncated values. Use SQL with explicit parameters instead."; return false;
    }
    return true;
}
std::optional<Statement> UpdateRow(Engine e,const Table& table,const std::vector<Column>& cols,
                                  const Row& original,const Row& updated,bool remove,std::wstring& error) {
    if(!Editable(cols,original,error) || (!remove && !Editable(cols,updated,error))) return {};
    if(std::none_of(cols.begin(),cols.end(),[](const Column& c){return c.primaryKey;})) {
        error=L"A primary key is required for safe grid updates/deletes. Use the SQL editor for this object."; return {};
    }
    Statement statement; statement.expectOne=true;
    auto param=[&](size_t i,const Value& v){statement.parameters.push_back({v,cols[i].sqlType,cols[i].size});};
    statement.sql=remove?L"DELETE FROM ":L"UPDATE "; statement.sql+=QualifiedName(e,table);
    if(!remove) {
        bool any=false;
        for(size_t i=0;i<cols.size();++i) if(original[i]!=updated[i]) {
            if(cols[i].generated) {error=L"Generated columns cannot be changed.";return {};}
            statement.sql+=any?L", ":L" SET "; any=true;
            statement.sql+=QuoteIdentifier(e,cols[i].name)+L" = ?"; param(i,updated[i]);
        }
        if(!any){error=L"No values changed.";return {};}
    }
    // Compare the original row as well as its key: never overwrite a concurrent edit.
    for(size_t i=0;i<cols.size();++i) {
        statement.sql+=i?L" AND ":L" WHERE ";
        auto name=QuoteIdentifier(e,cols[i].name);
        // The key stays bare so its index is used; the displayed text of the rest decides whether the row is unchanged.
        if(original[i].text&&(ComparesAsText(e,cols[i])||(e==Engine::SQLite&&(!cols[i].primaryKey||cols[i].type.empty()))))name=AsText(e,name);
        statement.sql+=name;
        if(original[i].text) {statement.sql+=L" = ?";param(i,original[i]);} else statement.sql+=L" IS NULL";
    }
    return statement;
}
std::optional<Statement> InsertRow(Engine e,const Table& table,const std::vector<Column>& cols,
                                  const Row& row,const std::vector<bool>& include,std::wstring& error) {
    if(!Editable(cols,row,error) || include.size()!=cols.size()) return {};
    Statement out; out.expectOne=true; out.sql=L"INSERT INTO "+QualifiedName(e,table);
    std::wstring names,values;
    for(size_t i=0;i<cols.size();++i) if(include[i]) {
        if(cols[i].generated){error=L"Omit generated columns.";return {};}
        if(!names.empty()){names+=L", ";values+=L", ";}
        names+=QuoteIdentifier(e,cols[i].name); values+=L"?";
        out.parameters.push_back({row[i],cols[i].sqlType,cols[i].size});
    }
    if(names.empty()) out.sql+=e==Engine::MySQL?L" () VALUES ()":L" DEFAULT VALUES";
    else out.sql+=L" ("+names+L") VALUES ("+values+L")";
    return out;
}
namespace {
void AppendQuoted(std::wstring& out, const std::wstring& text) {
    out += L'"';
    for (size_t from = 0;;) {
        const auto at = text.find(L'"', from);
        if (at == text.npos) { out.append(text, from); break; }
        out.append(text, from, at + 1 - from); out += L'"'; from = at + 1;
    }
    out += L'"';
}
template <class S> void AppendJson(S& out, const S& text) {
    static const char hex[] = "0123456789abcdef";
    using C = typename S::value_type;
    const auto put = [&](const char* p) { for (; *p; ++p) out += (C)*p; };
    out += (C)'"';
    size_t from = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = text[i];
        if (c != (C)'"' && c != (C)'\\' && !(c >= 0 && c < 32)) continue;
        out.append(text, from, i - from); from = i + 1;
        switch (c) {
        case '"': put("\\\""); break;
        case '\\': put("\\\\"); break;
        case '\n': put("\\n"); break;
        case '\r': put("\\r"); break;
        case '\t': put("\\t"); break;
        default: put("\\u00"); out += (C)hex[(c >> 4) & 15]; out += (C)hex[c & 15];
        }
    }
    out.append(text, from); out += (C)'"';
}
// A number both JSON and SQL accept unquoted; everything else (NaN, 007, 1e) stays text.
template <class S> bool PlainNumber(const S& t) {
    size_t i = 0; const size_t n = t.size();
    const auto digits = [&] { const auto s = i; while (i < n && t[i] >= '0' && t[i] <= '9') ++i; return i - s; };
    if (i < n && t[i] == '-') ++i;
    if (i < n && t[i] == '0') ++i; else if (!digits()) return false;
    if (i < n && t[i] == '.') { ++i; if (!digits()) return false; }
    if (i < n && (t[i] == 'e' || t[i] == 'E')) { ++i; if (i < n && (t[i] == '+' || t[i] == '-')) ++i; if (!digits()) return false; }
    return n && i == n;
}
} // namespace
std::wstring Csv(const ResultSet& result) {
    std::wstring out;out.reserve(result.rows.size()*result.columns.size()*12+64);
    for(size_t i=0;i<result.columns.size();++i){if(i)out+=L',';AppendQuoted(out,result.columns[i].name);} out+=L"\r\n";
    for(const auto& row:result.rows){for(size_t i=0;i<row.size();++i){if(i)out+=L',';if(row[i].text)AppendQuoted(out,*row[i].text);}out+=L"\r\n";}
    return out;
}
std::wstring JsonRows(const ResultSet& result) {
    // An explicit columns+rows representation preserves duplicate SQL aliases and NULL.
    std::wstring out=L"{\"columns\":[";out.reserve(result.rows.size()*result.columns.size()*14+64);
    for(size_t i=0;i<result.columns.size();++i){if(i)out+=L',';AppendJson(out,result.columns[i].name);}
    out+=L"],\"rows\":[";
    for(size_t r=0;r<result.rows.size();++r){
        out+=r?L",\n[":L"\n[";const auto& row=result.rows[r];
        for(size_t i=0;i<row.size();++i){if(i)out+=L',';if(row[i].text)AppendJson(out,*row[i].text);else out+=L"null";}
        out+=L']';
    }
    return out+L"]}";
}
std::wstring PrettyJson(const std::wstring& t) {
    enum class Next { Value, FirstValue, Key, FirstKey, Colon, After } next = Next::Value;
    std::wstring out, open; size_t i = 0; const size_t n = t.size();
    const auto space = [&] { while (i < n && (t[i] == L' ' || t[i] == L'\t' || t[i] == L'\r' || t[i] == L'\n')) ++i; };
    const auto line = [&] { out += L'\n'; out.append(open.size() * 2, L' '); };
    const auto text = [&] {
        const auto from = i++;
        while (i < n && t[i] != L'"') { if (t[i] < 32) return false; i += t[i] == L'\\' ? 2 : 1; }
        if (i >= n) return false;
        out.append(t, from, ++i - from); return true;
    };
    space(); if (i >= n || (t[i] != L'{' && t[i] != L'[')) return {};
    for (space(); i < n; space()) {
        const auto c = t[i];
        const bool close = (c == L'}' && (next == Next::FirstKey || (next == Next::After && !open.empty() && open.back() == L'{'))) ||
                           (c == L']' && (next == Next::FirstValue || (next == Next::After && !open.empty() && open.back() == L'[')));
        if (close) { open.pop_back(); if (next == Next::After) line(); out += c; ++i; next = Next::After; continue; }
        switch (next) {
        case Next::FirstValue: line(); [[fallthrough]];
        case Next::Value:
            if (c == L'{' || c == L'[') {
                if (open.size() >= 128) return {};
                open += c; out += c; ++i; next = c == L'{' ? Next::FirstKey : Next::FirstValue; continue;
            }
            if (c == L'"') { if (!text()) return {}; }
            else {
                const auto from = i; while (i < n && t[i] > L' ' && t[i] != L',' && t[i] != L']' && t[i] != L'}') ++i;
                const auto word = t.substr(from, i - from);
                if (word != L"true" && word != L"false" && word != L"null" && !PlainNumber(word)) return {};
                out += word;
            }
            next = Next::After; break;
        case Next::FirstKey: case Next::Key:
            if (next == Next::FirstKey) line();
            if (c != L'"' || !text()) return {};
            next = Next::Colon; break;
        case Next::Colon: if (c != L':') return {}; out += L": "; ++i; next = Next::Value; break;
        case Next::After:
            if (c != L',' || open.empty()) return {};
            out += c; line(); ++i; next = open.back() == L'{' ? Next::Key : Next::Value; break;
        }
    }
    return open.empty() && next == Next::After ? out : std::wstring{};
}

const wchar_t* ExportExtension(ExportFormat format) { return format == ExportFormat::Csv ? L"csv" : format == ExportFormat::Json ? L"json" : L"sql"; }
FileSink::FileSink(std::wstring path, ExportFormat format, Engine engine, Table table, std::vector<Column> known)
    : m_path(std::move(path)), m_part(m_path + L".part"), m_format(format), m_engine(engine), m_table(std::move(table)), m_known(std::move(known)) {}
FileSink::~FileSink() { std::wstring ignored; if (m_file) End(false, ignored); }
bool FileSink::Flush() {
    if (!m_buffer.empty() && (!m_file || std::fwrite(m_buffer.data(), 1, m_buffer.size(), m_file) != m_buffer.size())) m_failed = true;
    m_buffer.clear(); return !m_failed;
}
bool FileSink::Begin(const std::vector<Column>& result) {
#if defined(_WIN32)
    if (_wfopen_s(&m_file, m_part.c_str(), L"wb") != 0) m_file = nullptr;
#else
    m_file = std::fopen(WideToUtf8(m_part).c_str(), "wb");
#endif
    if (!m_file) { m_failed = true; return false; }
    // Prefer the table's declared types when the result has exactly its columns.
    auto columns = result;
    if (m_known.size() == result.size() && std::equal(result.begin(), result.end(), m_known.begin(), [](const Column& a, const Column& b) { return a.name == b.name; })) columns = m_known;
    std::wstring list;
    for (size_t i = 0; i < columns.size(); ++i) {
        const auto& c = columns[i]; const auto type = BaseType(c.type);
        int kind = NumericColumn(c.type) ? 1 : m_engine == Engine::PostgreSQL && (type == L"boolean" || type == L"oid 16") ? 2 : 0;
        if (m_format == ExportFormat::SqlInsert) {
            if (c.computed) kind = -1;
            else { m_identity |= c.generated; list += (list.empty() ? L"" : L", ") + QuoteIdentifier(m_engine, c.name); }
        }
        m_kind.push_back(kind);
        auto name = WideToUtf8(c.name), unique = name;
        for (int n = 2; std::find(m_names.begin(), m_names.end(), unique) != m_names.end(); ++n) unique = name + "_" + std::to_string(n);
        m_names.push_back(std::move(unique));
    }
    if (m_format == ExportFormat::Csv) {
        std::wstring head; for (size_t i = 0; i < columns.size(); ++i) { if (i) head += L','; AppendQuoted(head, columns[i].name); }
        m_buffer = "\xEF\xBB\xBF" + WideToUtf8(head) + "\r\n";
    } else if (m_format == ExportFormat::Json) m_buffer = "[";
    else {
        const auto name = m_table.name.empty() ? QuoteIdentifier(m_engine, L"query_result") : QualifiedName(m_engine, m_table);
        m_prefix = WideToUtf8(L"INSERT INTO " + name + L" (" + list + L")" + (m_identity && m_engine == Engine::PostgreSQL ? L" OVERRIDING SYSTEM VALUE" : L"") + L" VALUES (");
        if (m_identity && m_engine == Engine::SqlServer) m_buffer = WideToUtf8(L"SET IDENTITY_INSERT " + name + L" ON;\n");
    }
    return Flush();
}
bool FileSink::Write(const Row& row) {
    if (m_failed) return false;
    const bool json = m_format == ExportFormat::Json, insert = m_format == ExportFormat::SqlInsert;
    if (json) m_buffer += rows ? ",\n{" : "\n{"; else if (insert) m_buffer += m_prefix;
    bool first = true;
    for (size_t i = 0; i < row.size() && i < m_kind.size(); ++i) {
        if (m_kind[i] < 0) continue;
        if (!first) m_buffer += insert ? ", " : ",";
        first = false;
        if (json) { AppendJson(m_buffer, m_names[i]); m_buffer += ':'; }
        const auto& v = row[i];
        if (!v.text) { if (json) m_buffer += "null"; else if (insert) m_buffer += "NULL"; continue; }
        const auto text = WideToUtf8(*v.text);
        if (insert && v.binary) {
            switch (m_engine) {
            case Engine::PostgreSQL: m_buffer += "'\\x" + text + "'"; break;
            case Engine::SqlServer: m_buffer += "0x" + text; break;
            case Engine::Oracle: m_buffer += "HEXTORAW('" + text + "')"; break;
            default: m_buffer += "X'" + text + "'";
            }
        } else if (m_kind[i] == 1 && (json || insert) && !v.binary && PlainNumber(text)) m_buffer += text;
        else if (json && m_kind[i] == 2 && (text == "t" || text == "f")) m_buffer += text == "t" ? "true" : "false";
        else if (json) AppendJson(m_buffer, v.binary ? "0x" + text : text);
        else {
            const char quote = insert ? '\'' : '"';
            if (insert && m_engine == Engine::SqlServer) m_buffer += 'N';
            m_buffer += quote; if (v.binary) m_buffer += "0x";
            for (char c : text) { if (c == quote || (insert && c == '\\' && m_engine == Engine::MySQL)) m_buffer += c; m_buffer += c; }
            m_buffer += quote;
        }
    }
    m_buffer += json ? "}" : insert ? ");\n" : "\r\n";
    ++rows;
    return m_buffer.size() < 1024 * 1024 || Flush();
}
bool FileSink::End(bool success, std::wstring& error) {
    const bool began = m_file != nullptr;
    if (success && began) {
        if (m_format == ExportFormat::Json) m_buffer += "\n]\n";
        else if (m_format == ExportFormat::SqlInsert && m_identity && m_engine == Engine::SqlServer) m_buffer += WideToUtf8(L"SET IDENTITY_INSERT " + QualifiedName(m_engine, m_table) + L" OFF;\n");
        Flush();
    }
    if (m_file && std::fclose(m_file) != 0) m_failed = true;
    m_file = nullptr;
    const std::filesystem::path part(PathText(m_part)), path(PathText(m_path)); std::error_code ec;
    if (success && !began && !m_failed) { error = L"The statement returned no result set to export."; return false; }
    if (success && !m_failed) {
        std::filesystem::rename(part, path, ec);
        if (!ec) return true;
    }
    if (began) { std::error_code ignored; std::filesystem::remove(part, ignored); }
    if (success) error = L"Could not write the export file: " + m_path;
    return false;
}
} // namespace ft::db
