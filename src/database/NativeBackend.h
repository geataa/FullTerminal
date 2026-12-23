#pragma once
#include "database/Database.h"
#include "core/Utf8.h"
#include <algorithm>

namespace ft::db {
// The SQL workspace has one serialized worker per connection. These adapters
// share catalogue/edit semantics, but use each vendor's wire-protocol library.
class NativeBackend : public Backend {
protected:
    Profile profile;
    bool connected=false, autoCommit=true, transaction=false;
    // Set while an export runs: rows of the first result set go here, complete and unlimited.
    RowSink* sink=nullptr;
    bool probing=false; // health check: a dead network must show up quickly
    ULONGLONG Deadline() const;
    std::wstring TimeoutText() const;
    virtual Result Execute(const std::wstring&,const std::vector<Parameter>&,int)=0;
    virtual void Close()=0;
    Result Query(const std::wstring& sql,const std::vector<Parameter>& params={},int limit=10000);
    Result Catalog();
    Result Describe(const Table&);
    Result Details(const Table&);
    Result Edit(const Request&);
    Result Finish(Result);
public:
    ~NativeBackend(){if(!profile.password.empty())SecureZeroMemory(profile.password.data(),profile.password.size()*sizeof(wchar_t));}
    Result Run(const Request&) override;
};
std::unique_ptr<Backend> MakePostgresBackend();
std::unique_ptr<Backend> MakeMysqlBackend();
std::unique_ptr<Backend> MakeSqlServerBackend();
bool NativeEngine(Engine);
// Placeholders in generated statements only, never in quoted names/literals.
std::wstring NumberParameters(const std::wstring&,const wchar_t* prefix,size_t expected);
Value NativeText(const char* data,size_t length,size_t& bytes,bool complete=false);
// Binary cells are a placeholder in the grid and hexadecimal digits in an export.
Value NativeBinary(const void* data,size_t length,bool complete);
Result NativeError(const wchar_t* message);
// Public trust anchors only; the temporary bundle is removed after TLS setup.
class WindowsTrustBundle {
    std::wstring path;
    bool ownsFile = false;
public:
    ~WindowsTrustBundle();
    std::wstring Create();
};
}
