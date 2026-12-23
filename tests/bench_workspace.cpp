// Manual performance probe for the SQL and SFTP workspaces (not part of ctest).
//   bench_workspace            UI/CPU measurements, no server required
//   bench_workspace --postgres PGHOST/PGPORT/PGDATABASE/PGUSER/PGPASSWORD, table big(id,name,...)
#include "ui/MainWindowInternal.h"
#include "database/NativeBackend.h"
#include "database/SqlSyntax.h"
#include <cstdio>
#include <cstdlib>
#include <algorithm>

namespace ft {
using Clock = std::chrono::steady_clock;
static double Ms(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }
template <class F> static double Median(int n, F&& f) {
    std::vector<double> v;
    for (int i = 0; i < n; ++i) { const auto t = Clock::now(); f(); v.push_back(Ms(t)); }
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}
static std::wstring Env(const char* k) { const char* v = std::getenv(k); return v ? Utf8ToWide(v) : L""; }

struct CatalogBackend : db::Backend {
    int schemas, perSchema;
    CatalogBackend(int s, int p) : schemas(s), perSchema(p) {}
    db::Result Open(const db::Profile&) override { return {}; }
    void Cancel() override {}
    db::Result Run(const db::Request& r) override {
        db::Result out;
        if (r.action == db::Action::Catalog) {
            for (int s = 0; s < schemas; ++s) {
                const auto name = L"schema_" + std::to_wstring(s);
                out.schemas.push_back(name);
                for (int t = 0; t < perSchema; ++t)
                    out.tables.push_back({L"db", name, L"customer_orders_" + std::to_wstring(t), L"TABLE"});
            }
        } else if (r.action == db::Action::Query) {
            db::ResultSet set;
            for (int c = 0; c < 14; ++c) { db::Column col; col.name = L"column_" + std::to_wstring(c); set.columns.push_back(col); }
            for (int i = 0; i < 1000; ++i) {
                db::Row row;
                for (int c = 0; c < 14; ++c) row.push_back({std::wstring(L"Value ") + std::to_wstring(i * c) + L" some longer descriptive text that needs eliding in the cell"});
                set.rows.push_back(std::move(row));
            }
            out.sets.push_back(std::move(set));
        }
        return out;
    }
};

class DatabaseUiTest {
    static void Settle(MainWindow& w, db::Session& s) { while (s.busy) { s.Poll(); Sleep(1); } (void)w; }
    template <class F> static double Frame(MainWindow& w, int n, F&& draw) {
        std::vector<double> v;
        for (int i = 0; i < n; ++i) {
            if (!w.m_r.Begin()) continue;
            w.m_ui.Begin(w.m_in, w.m_lay.scale);
            const auto t = Clock::now();
            draw();
            v.push_back(Ms(t));
            w.m_ui.End();
            w.m_r.End();
        }
        std::sort(v.begin(), v.end());
        return v.empty() ? -1 : v[v.size() / 2];
    }
public:
    static void Ui() {
        MainWindow w;
        w.m_dataDir = PortableDataDir(); w.m_dpi = 96; w.m_cfg.restoreSessions = false; w.m_cfg.mcpHttp = false;
        w.m_inst = GetModuleHandleW(nullptr);
        WNDCLASSW cls{}; cls.hInstance = w.m_inst; cls.lpszClassName = L"FullTerminal.Bench"; cls.lpfnWndProc = MainWindow::WndProcStatic;
        RegisterClassW(&cls);
        CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, cls.lpszClassName, L"bench", WS_OVERLAPPEDWINDOW, 60, 60, 1600, 1000, nullptr, nullptr, w.m_inst, &w);
        std::wstring error;
        if (!w.m_r.Init(w.m_hwnd, 96, &error)) { std::puts("renderer unavailable"); return; }
        w.ApplyColorScheme(); w.OnResize(); w.SetView(MainWindow::View::Terminal);
        const auto area = w.m_lay.term;

        db::Profile p; p.engine = db::Engine::PostgreSQL; p.name = L"bench"; p.id = L"bench";
        for (int schemas : {1, 25}) {
            db::Session s(p, std::make_unique<CatalogBackend>(schemas, 10000 / schemas));
            s.Connect(); Settle(w, s); Settle(w, s);
            std::printf("explorer  %5zu tables / %2d schemas : %8.2f ms/frame\n", s.tables.size(), schemas,
                        Frame(w, 15, [&] { w.DrawDatabaseWorkspace(area, s); }));
        }
        {
            db::Session s(p, std::make_unique<CatalogBackend>(1, 5));
            s.Connect(); Settle(w, s); Settle(w, s);
            std::printf("workspace empty editor              : %8.2f ms/frame\n", Frame(w, 40, [&] { w.DrawDatabaseWorkspace(area, s); }));
            s.Execute(s.active, L"SELECT 1"); Settle(w, s);
            Frame(w, 3, [&] { w.DrawDatabaseWorkspace(area, s); });
            std::printf("grid      1000 rows x 14 cols       : %8.2f ms/frame\n", Frame(w, 60, [&] { w.DrawDatabaseWorkspace(area, s); }));
            for (int kb : {100, 1000}) {
                std::wstring sql;
                while (sql.size() < (size_t)kb * 1024) sql += L"SELECT c.id, c.name, sum(o.total) AS total FROM customers c JOIN orders o ON o.customer_id = c.id WHERE c.city = 'Istanbul' GROUP BY 1, 2; -- note\n";
                s.NewEditor(sql);
                std::printf("editor    %4d KB script            : %8.2f ms/frame\n", kb, Frame(w, 9, [&] { w.DrawDatabaseWorkspace(area, s); }));
            }
        }
        {
            namespace fs = std::filesystem;
            fs::create_directories("bench-files");
            for (int i = 0; i < 10000; ++i) { auto f = fs::path("bench-files") / ("report-" + std::to_string(i * 7919 % 10000) + ".log"); if (!fs::exists(f)) std::ofstream(f) << i; }
            SftpController c(w.m_inv);
            c.SetLocalPath(fs::absolute("bench-files").wstring());
            std::printf("sftp      %5zu local files         : %8.2f ms/frame\n", c.LocalItems().size(), Frame(w, 15, [&] { w.DrawSftpScreen(area, &c); }));
        }
        DestroyWindow(w.m_hwnd);
    }
};

static void Cpu() {
    db::ResultSet set;
    for (int c = 0; c < 12; ++c) { db::Column col; col.name = L"column_" + std::to_wstring(c); set.columns.push_back(col); }
    for (int i = 0; i < 10000; ++i) { db::Row r; for (int c = 0; c < 12; ++c) r.push_back({std::wstring(L"value \"quoted\" ") + std::to_wstring(i * c)}); set.rows.push_back(std::move(r)); }
    std::printf("csv       10000 x 12 in memory      : %8.2f ms\n", Median(5, [&] { volatile size_t n = WideToUtf8(db::Csv(set)).size(); (void)n; }));
    std::printf("json      10000 x 12 in memory      : %8.2f ms\n", Median(5, [&] { volatile size_t n = WideToUtf8(db::JsonRows(set)).size(); (void)n; }));
}

static void Postgres() {
    db::Profile p; p.host = Env("PGHOST"); p.port = _wtoi(Env("PGPORT").c_str()); p.database = Env("PGDATABASE"); p.user = Env("PGUSER"); p.password = Env("PGPASSWORD"); p.encrypt = false;
    auto b = db::MakeBackend(db::Engine::PostgreSQL);
    if (auto r = b->Open(p); !r.error.empty()) { std::printf("connect: %s\n", WideToUtf8(r.error).c_str()); return; }
    auto run = [&](const char* label, const wchar_t* sql, int limit) {
        db::Request r; r.sql = sql; r.rowLimit = limit;
        const auto t = Clock::now(); auto out = b->Run(r); const double ms = Ms(t);
        std::printf("%-36s: %8.1f ms  rows=%zu%s %s\n", label, ms, out.sets.empty() ? 0 : out.sets[0].rows.size(),
                    !out.sets.empty() && out.sets[0].limited ? "+" : "", WideToUtf8(out.error).c_str());
    };
    run("pg SELECT * (2M rows, show 1000)", L"SELECT * FROM big", 1000);
    run("pg SELECT * (2M rows, show 1000) #2", L"SELECT * FROM big", 1000);
    run("pg 10000 rows fetched", L"SELECT * FROM big LIMIT 10000", 10000);
    for (int i = 0; i < 4; ++i) {
        db::Request q; q.action = db::Action::Export; q.sql = L"SELECT * FROM big WHERE id<=400000";
        auto sink = std::make_shared<db::FileSink>(L"bench-export.csv", db::ExportFormat::Csv, db::Engine::PostgreSQL); q.sink = sink;
        const auto t = Clock::now(); auto r = b->Run(q); std::wstring why; const bool ok = sink->End(r.error.empty(), why);
        std::printf("pg export %lld rows to CSV        : %8.0f ms%s\n", (long long)sink->rows, Ms(t), ok ? "" : " FAILED");
    }
    std::remove("bench-export.csv");
}
} // namespace ft

int main(int argc, char** argv) {
#if defined(_WIN32)
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
    if (argc > 1 && std::string(argv[1]) == "--postgres") { ft::Postgres(); return 0; }
    ft::Cpu();
    ft::DatabaseUiTest::Ui();
}
