#pragma once
#include <algorithm>
#include <cwctype>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace ft::db {
enum class Syntax { Plain, Keyword, String, Comment, Number };
struct Span { size_t start,length;Syntax kind; };
// Only the lexical differences that decide where a string, comment or statement ends.
enum class SqlFlavor { Standard, MySql, SqlServer };

namespace detail {
inline bool SqlDigit(wchar_t c){return c>=L'0'&&c<=L'9';}
inline bool SqlAlpha(wchar_t c){return c<128?(c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z'):iswalpha(c)!=0;}
inline bool SqlWordChar(wchar_t c){return c==L'_'||c==L'$'||SqlDigit(c)||SqlAlpha(c)||(c>=128&&iswalnum(c));}
inline wchar_t SqlUpper(wchar_t c){return c>=L'a'&&c<=L'z'?(wchar_t)(c-32):c;}
inline bool SqlSpace(wchar_t c){return c==L' '||c==L'\t'||c==L'\r'||c==L'\n'||c==L'\f'||c==L'\v';}
inline bool SqlKeyword(const wchar_t* text,size_t length){
    static const std::unordered_set<std::wstring_view> words{
        L"SELECT",L"FROM",L"WHERE",L"INSERT",L"INTO",L"VALUES",L"UPDATE",L"SET",L"DELETE",L"CREATE",L"ALTER",L"DROP",L"TABLE",
        L"VIEW",L"INDEX",L"DATABASE",L"SCHEMA",L"JOIN",L"LEFT",L"RIGHT",L"INNER",L"OUTER",L"FULL",L"CROSS",L"ON",L"USING",L"AS",L"AND",
        L"OR",L"NOT",L"NULL",L"IS",L"IN",L"LIKE",L"ILIKE",L"BETWEEN",L"ORDER",L"BY",L"ASC",L"DESC",L"GROUP",L"HAVING",L"LIMIT",
        L"OFFSET",L"FETCH",L"ROWS",L"ONLY",L"WITH",L"RECURSIVE",L"UNION",L"ALL",L"DISTINCT",L"CASE",L"WHEN",L"THEN",L"ELSE",L"END",
        L"BEGIN",L"COMMIT",L"ROLLBACK",L"SAVEPOINT",L"RETURNING",L"PRIMARY",L"KEY",L"FOREIGN",L"REFERENCES",L"CONSTRAINT",L"DEFAULT",
        L"CHECK",L"UNIQUE",L"EXISTS",L"IF",L"GRANT",L"REVOKE",L"EXPLAIN",L"ANALYZE",L"TRUNCATE",L"TRUE",L"FALSE",L"INTEGER",L"INT",
        L"BIGINT",L"TEXT",L"VARCHAR",L"NUMERIC",L"DECIMAL",L"REAL",L"BOOLEAN",L"DATE",L"TIMESTAMP",L"USE",L"GO",L"INTERSECT",L"EXCEPT",
        L"OVER",L"PARTITION",L"TRIGGER",L"PROCEDURE",L"FUNCTION",L"DECLARE",L"EXEC",L"EXECUTE",L"CALL",L"TOP",L"MERGE",L"REPLACE",
        L"RETURNS",L"LANGUAGE",L"MATERIALIZED",L"TEMPORARY",L"CAST",L"COLLATE",L"CASCADE",L"ADD",L"COLUMN",L"SHOW",L"DESCRIBE",L"PRAGMA"};
    wchar_t upper[16];if(length<2||length>=std::size(upper))return false;
    for(size_t i=0;i<length;++i){if(text[i]>=128)return false;upper[i]=SqlUpper(text[i]);}
    return words.contains(std::wstring_view(upper,length));
}
} // namespace detail

inline std::vector<Span> HighlightSql(const std::wstring& sql,SqlFlavor flavor=SqlFlavor::Standard){
    using namespace detail;
    const bool mysql=flavor==SqlFlavor::MySql;
    std::vector<Span> out;out.reserve(sql.size()/4+8);size_t i=0;const size_t n=sql.size();
    while(i<n){
        const auto start=i;auto kind=Syntax::Plain;const auto c=sql[i++];
        if(c==L'-'&&i<n&&sql[i]==L'-'&&(!mysql||i+1>=n||sql[i+1]<=L' ')){kind=Syntax::Comment;while(i<n&&sql[i]!=L'\n')++i;}
        else if(c==L'#'&&mysql){kind=Syntax::Comment;while(i<n&&sql[i]!=L'\n')++i;}
        // MySQL executes /*! ... */ blocks, so their content must stay visible to the statement checks.
        else if(c==L'/'&&i<n&&sql[i]==L'*'&&!(mysql&&i+1<n&&sql[i+1]==L'!')){
            kind=Syntax::Comment;++i;int depth=1;
            while(i<n&&depth){
                if(!mysql&&i+1<n&&sql[i]==L'/'&&sql[i+1]==L'*'){++depth;i+=2;}
                else if(i+1<n&&sql[i]==L'*'&&sql[i+1]==L'/'){--depth;i+=2;}
                else ++i;
            }
        }else if(c==L'\''||c==L'"'||c==L'`'||c==L'['){
            kind=Syntax::String;const auto close=c==L'['?L']':c;
            const bool escapes=(mysql&&(c==L'\''||c==L'"'))||(c==L'\''&&start>0&&(sql[start-1]==L'E'||sql[start-1]==L'e')&&(start<2||!SqlWordChar(sql[start-2])));
            while(i<n){
                const auto q=sql[i++];
                if(escapes&&q==L'\\'){if(i<n)++i;continue;}
                if(q==close){if(i<n&&sql[i]==close){++i;continue;}break;}
            }
        }else if(c==L'$'&&!mysql&&(start==0||!SqlWordChar(sql[start-1]))){
            size_t end=i;while(end<n&&sql[end]!=L'$'&&(sql[end]==L'_'||SqlDigit(sql[end])||SqlAlpha(sql[end])))++end;
            if(end<n&&sql[end]==L'$'&&(end==i||!SqlDigit(sql[i]))){
                kind=Syntax::String;const auto delimiter=sql.substr(start,end-start+1);const auto close=sql.find(delimiter,end+1);
                i=close==sql.npos?n:close+delimiter.size();
            }
        }else if(SqlDigit(c)){kind=Syntax::Number;while(i<n&&(SqlWordChar(sql[i])||sql[i]==L'.'))++i;}
        else if(SqlAlpha(c)||c==L'_'){
            while(i<n&&SqlWordChar(sql[i]))++i;
            if(SqlKeyword(sql.data()+start,i-start))kind=Syntax::Keyword;
        }
        if(!out.empty()&&out.back().kind==kind&&out.back().start+out.back().length==start)out.back().length=i-out.back().start;
        else out.push_back({start,i-start,kind});
    }return out;
}

// Same length as the input, with strings, quoted identifiers and comments blanked.
inline std::wstring SqlCode(const std::wstring& sql,SqlFlavor flavor=SqlFlavor::Standard){
    auto code=sql;for(const auto& span:HighlightSql(sql,flavor))if(span.kind==Syntax::String||span.kind==Syntax::Comment)
        for(size_t i=span.start;i<span.start+span.length;++i)if(code[i]!=L'\n')code[i]=L' ';
    return code;
}

// Track explicit transaction commands without interpreting strings, quoted identifiers,
// comments or PostgreSQL dollar-quoted function bodies as client commands.
inline bool SqlTransactionState(const std::wstring& sql,bool previous,bool retainStarts=false){
    const auto visible=SqlCode(sql);
    std::vector<std::wstring> words;std::wstring word;
    auto apply=[&]{
        if(words.empty())return;
        if(words[0]==L"BEGIN"||(words[0]==L"START"&&words.size()>1&&words[1]==L"TRANSACTION")||words[0]==L"SAVEPOINT")previous=true;
        else if(!retainStarts&&(words[0]==L"COMMIT"||words[0]==L"END"||(words[0]==L"ROLLBACK"&&(words.size()<2||words[1]!=L"TO"))))previous=false;
        words.clear();
    };
    for(size_t i=0;i<=visible.size();++i){wchar_t c=i<visible.size()?visible[i]:L';';
        if(iswalnum(c)||c==L'_')word+=(wchar_t)towupper(c);
        else{if(!word.empty()){words.push_back(std::move(word));word.clear();}if(c==L';')apply();}
    }return previous;
}

struct SqlRange { size_t start=0,length=0; };
// Statement boundaries: a ';' inside a routine body (BEGIN ... END) does not end the statement.
inline std::vector<SqlRange> SplitSql(const std::wstring& sql,SqlFlavor flavor=SqlFlavor::Standard){
    using namespace detail;
    const auto code=SqlCode(sql,flavor);const bool server=flavor==SqlFlavor::SqlServer;
    std::vector<SqlRange> out;size_t start=0;int depth=0,words=0;bool create=false,routine=false;std::wstring previous;
    const auto finish=[&](size_t end,size_t next){
        bool content=false;for(size_t i=start;i<end&&!content;++i)content=!SqlSpace(code[i]);
        size_t first=start,last=end;
        while(first<last&&SqlSpace(code[first]))++first; // leading comments are not part of it
        while(last>first&&SqlSpace(sql[last-1]))--last;
        if(content)out.push_back({first,last-first});
        start=next;depth=0;words=0;create=routine=false;previous.clear();
    };
    for(size_t i=0;i<code.size();){
        if(code[i]==L';'&&(depth<=0)&&!(server&&routine)){finish(i,i+1);++i;continue;}
        if(!SqlWordChar(code[i])){++i;continue;}
        const auto at=i;std::wstring word;while(i<code.size()&&SqlWordChar(code[i]))word+=SqlUpper(code[i++]);
        if(server&&word==L"GO"){
            size_t a=at,b=i;while(a>0&&code[a-1]!=L'\n'&&SqlSpace(code[a-1]))--a;
            while(b<code.size()&&code[b]!=L'\n'&&(SqlSpace(code[b])||SqlDigit(code[b])))++b;
            if((a==0||code[a-1]==L'\n')&&(b==code.size()||code[b]==L'\n')){finish(a,b);i=b;continue;}
        }
        if(++words==1)create=word==L"CREATE"||word==L"ALTER";
        else if(create&&!routine&&words<=12)routine=word==L"TRIGGER"||word==L"PROCEDURE"||word==L"PROC"||word==L"FUNCTION"||word==L"EVENT"||word==L"PACKAGE";
        if(routine||server){
            const bool closing=previous==L"END";
            if(word==L"BEGIN"||(word==L"CASE"&&!closing))++depth;
            else if(word==L"END")--depth;
            else if(closing&&(word==L"IF"||word==L"LOOP"||word==L"WHILE"||word==L"REPEAT"||word==L"FOR"))++depth;
            else if(previous==L"BEGIN"&&(word==L"TRAN"||word==L"TRANSACTION"||word==L"DISTRIBUTED"))--depth;
        }
        previous=std::move(word);
    }
    finish(code.size(),code.size());return out;
}
// The statement the caret is in; on a blank line the one below it, at the end of a line the one it follows.
inline SqlRange StatementAt(const std::wstring& sql,size_t caret,SqlFlavor flavor=SqlFlavor::Standard){
    const auto parts=SplitSql(sql,flavor);
    for(size_t i=0;i<parts.size();++i){
        if(caret>parts[i].start+parts[i].length+1)continue;
        if(caret>=parts[i].start||i==0)return parts[i];
        const auto newline=sql.find(L'\n',parts[i-1].start+parts[i-1].length);
        return newline==sql.npos||newline>=caret?parts[i-1]:parts[i];
    }
    return parts.empty()?SqlRange{}:parts.back();
}

struct SqlWord { std::wstring text; int group=0; bool call=false,opens=false; };
// Upper-case words outside strings/comments. `group` identifies the enclosing parenthesis,
// `opens` marks the first word in it and `call` a word directly followed by '('.
inline std::vector<SqlWord> SqlWords(const std::wstring& sql,SqlFlavor flavor=SqlFlavor::Standard){
    using namespace detail;
    const auto code=SqlCode(sql,flavor);std::vector<SqlWord> out;std::vector<int> stack{0};int groups=0;bool opened=true;
    for(size_t i=0;i<code.size();){
        if(code[i]==L'('){stack.push_back(++groups);opened=true;++i;continue;}
        if(code[i]==L')'){if(stack.size()>1)stack.pop_back();opened=false;++i;continue;}
        if(!SqlWordChar(code[i])){if(!SqlSpace(code[i]))opened=false;++i;continue;}
        SqlWord word;word.group=stack.back();word.opens=opened;opened=false;
        while(i<code.size()&&SqlWordChar(code[i]))word.text+=SqlUpper(code[i++]);
        size_t next=i;while(next<code.size()&&SqlSpace(code[next]))++next;
        word.call=next<code.size()&&code[next]==L'(';
        out.push_back(std::move(word));
    }return out;
}
// UPDATE/DELETE that has no WHERE of its own and therefore touches every row.
inline bool SqlChangesEveryRow(const std::wstring& sql,SqlFlavor flavor=SqlFlavor::Standard){
    for(const auto& part:SplitSql(sql,flavor)){
        const auto words=SqlWords(sql.substr(part.start,part.length),flavor);if(words.empty())continue;
        bool main=words[0].text==L"WITH";
        for(size_t i=0;i<words.size();++i){
            const auto& w=words[i];bool verb=w.opens&&(i==0||words[0].text==L"WITH");
            if(main&&w.group==0&&(w.text==L"SELECT"||w.text==L"INSERT"||w.text==L"UPDATE"||w.text==L"DELETE"||w.text==L"MERGE")){main=false;verb=true;}
            if(!verb||(w.text!=L"UPDATE"&&w.text!=L"DELETE"))continue;
            if(std::none_of(words.begin()+i,words.end(),[&](const SqlWord& x){return x.group==w.group&&(x.text==L"WHERE"||x.text==L"LIMIT");}))return true;
        }
    }return false;
}
// One plain read whose remaining rows can be skipped without changing what it does. Calls to
// functions that are not known to be pure keep the complete execution they always had.
inline bool SqlCanStopEarly(const std::wstring& sql,SqlFlavor flavor=SqlFlavor::Standard){
    static const std::unordered_set<std::wstring_view> pure{
        L"AS",L"IN",L"ON",L"AND",L"OR",L"NOT",L"ANY",L"ALL",L"SOME",L"EXISTS",L"FROM",L"JOIN",L"SELECT",L"WHERE",L"BY",L"USING",L"VALUES",
        L"UNION",L"EXCEPT",L"INTERSECT",L"DISTINCT",L"WHEN",L"THEN",L"ELSE",L"CASE",L"HAVING",L"LIKE",L"BETWEEN",L"OVER",L"FILTER",L"GROUP",
        L"LATERAL",L"MATERIALIZED",L"SETS",L"CUBE",L"ROLLUP",L"WITHIN",L"IS",L"TOP",L"WITH",L"ARRAY",L"ROW",L"INTERVAL",L"END",L"INDEX",
        L"COUNT",L"SUM",L"AVG",L"MIN",L"MAX",L"COALESCE",L"NULLIF",L"IFNULL",L"ISNULL",L"IIF",L"IF",L"CAST",L"TRY_CAST",L"CONVERT",L"TRY_CONVERT",
        L"LOWER",L"UPPER",L"TRIM",L"LTRIM",L"RTRIM",L"BTRIM",L"SUBSTR",L"SUBSTRING",L"LEFT",L"RIGHT",L"LENGTH",L"LEN",L"CHAR_LENGTH",L"CONCAT",
        L"CONCAT_WS",L"REPLACE",L"REVERSE",L"POSITION",L"STRPOS",L"INSTR",L"CHARINDEX",L"LPAD",L"RPAD",L"FORMAT",L"INITCAP",L"SPLIT_PART",
        L"ABS",L"ROUND",L"FLOOR",L"CEIL",L"CEILING",L"TRUNC",L"MOD",L"POWER",L"SQRT",L"SIGN",L"GREATEST",L"LEAST",L"EXP",L"LN",L"LOG",
        L"DATE",L"TIME",L"TIMESTAMP",L"DATETIME",L"YEAR",L"MONTH",L"DAY",L"HOUR",L"MINUTE",L"SECOND",L"EXTRACT",L"DATE_TRUNC",L"DATE_PART",
        L"DATE_FORMAT",L"DATEADD",L"DATEDIFF",L"DATEPART",L"DATE_ADD",L"DATE_SUB",L"STRFTIME",L"JULIANDAY",L"TO_CHAR",L"TO_DATE",
        L"TO_TIMESTAMP",L"TO_NUMBER",L"NOW",L"GETDATE",L"AGE",L"ROW_NUMBER",L"RANK",L"DENSE_RANK",L"NTILE",L"LAG",L"LEAD",L"FIRST_VALUE",
        L"LAST_VALUE",L"NTH_VALUE",L"STRING_AGG",L"ARRAY_AGG",L"GROUP_CONCAT",L"JSON_AGG",L"JSONB_AGG",L"JSON_EXTRACT",L"JSON_VALUE",L"JSON_QUERY",
        L"JSON_OBJECT",L"JSON_BUILD_OBJECT",L"JSONB_BUILD_OBJECT",L"ROW_TO_JSON",L"TO_JSON",L"TO_JSONB",L"MD5",L"HEX",L"ENCODE",
        L"CHAR",L"VARCHAR",L"NCHAR",L"NVARCHAR",L"CHARACTER",L"VARYING",L"NUMERIC",L"DECIMAL",L"FLOAT",L"BIT",L"BINARY",L"VARBINARY",L"DATETIME2",
        L"GENERATE_SERIES",L"UNNEST",L"FORMAT_TYPE",L"PG_GET_EXPR",L"PG_MY_TEMP_SCHEMA",L"HAS_DATABASE_PRIVILEGE",L"CURRENT_DATABASE"};
    if(SplitSql(sql,flavor).size()!=1||SqlCode(sql,flavor).find(L":=")!=std::wstring::npos)return false;
    const auto words=SqlWords(sql,flavor);if(words.empty())return false;
    const auto& first=words[0].text;if(first!=L"SELECT"&&first!=L"WITH"&&first!=L"TABLE")return false;
    bool rows=first==L"TABLE";
    for(const auto& w:words){
        rows|=w.text==L"FROM";
        for(const auto* blocked:{L"INTO",L"INSERT",L"UPDATE",L"DELETE",L"MERGE",L"LOCK",L"SHARE",L"PROCEDURE",L"SQL_CALC_FOUND_ROWS",L"NEXTVAL",L"NEXT"})
            if(w.text==blocked)return false;
        if(w.call&&!pure.contains(w.text))return false;
    }return rows;
}
// One statement that can be sent a second time (for a full export) without changing data by itself.
inline bool SqlReadsOnly(const std::wstring& sql,SqlFlavor flavor=SqlFlavor::Standard){
    if(SplitSql(sql,flavor).size()!=1)return false;
    const auto words=SqlWords(sql,flavor);if(words.empty())return false;
    bool read=false;
    for(const auto* first:{L"SELECT",L"WITH",L"TABLE",L"VALUES",L"SHOW",L"DESCRIBE",L"DESC",L"PRAGMA",L"EXPLAIN"})read|=words[0].text==first;
    for(const auto& w:words)for(const auto* write:{L"INTO",L"INSERT",L"UPDATE",L"DELETE",L"MERGE",L"CREATE",L"DROP",L"ALTER",L"TRUNCATE",L"NEXTVAL"})if(w.text==write)return false;
    return read;
}
inline bool SqlHasWord(const std::wstring& sql,const wchar_t* word,SqlFlavor flavor=SqlFlavor::Standard){
    const auto words=SqlWords(sql,flavor);
    return std::any_of(words.begin(),words.end(),[&](const SqlWord& w){return w.text==word;});
}
} // namespace ft::db
