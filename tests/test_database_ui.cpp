#include "ui/MainWindowInternal.h"
#include <cassert>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include "transport/daemon/SessionDaemon.h"

namespace ft {
class DatabaseUiTest {
    static void Wait(MainWindow& w, db::Session& s) {
        const auto until = GetTickCount64() + 30000; // generous: shared CI machines stall
        while (s.busy && GetTickCount64() < until) {
            w.Tick();
            Sleep(1);
        }
        assert(!s.busy);
        if (!s.error.empty()) std::wcerr << s.error << L"\n";
        assert(s.error.empty());
        w.Render();
        w.Render();
    }
    static void Click(MainWindow& w, float x, float y) {
        auto pt = MAKELPARAM((int)x, (int)y);
        w.WndProc(WM_MOUSEMOVE, 0, pt);
        w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, pt);
        w.Render();
        w.WndProc(WM_LBUTTONUP, 0, pt);
        w.Render();
    }
    static void DblClick(MainWindow& w, float x, float y) {
        auto pt = MAKELPARAM((int)x, (int)y);
        w.WndProc(WM_MOUSEMOVE, 0, pt);
        w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, pt);
        w.Render();
        w.WndProc(WM_LBUTTONUP, 0, pt);
        w.Render();
        w.WndProc(WM_LBUTTONDBLCLK, MK_LBUTTON, pt);
        w.Render();
        w.WndProc(WM_LBUTTONUP, 0, pt);
        w.Render();
    }
    static void CloseTable(MainWindow& w, db::Session& session, uint64_t id) {
        w.CloseDatabaseDocument(session, id);
        w.Render();
        assert(!session.Find(id));
    }
public:
    static int Wsl() {
        MainWindow w;
        w.m_dataDir = PortableDataDir();
        w.m_dpi = 96;
        w.m_inst = GetModuleHandleW(nullptr);
        w.m_cfg.restoreSessions = false;
        WNDCLASSW cls{};
        cls.hInstance = w.m_inst;
        cls.lpszClassName = L"FullTerminal.WslRegression";
        cls.lpfnWndProc = MainWindow::WndProcStatic;
        assert(RegisterClassW(&cls));
        assert(CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, cls.lpszClassName, L"WSL regression",
                               WS_OVERLAPPEDWINDOW, 100, 100, 1000, 700, nullptr, nullptr, w.m_inst, &w));
        std::wstring error;
        assert(w.m_r.Init(w.m_hwnd, 96, &error));
        w.OnResize();
        w.m_profiles = DiscoverShellProfiles();
        int tested = 0;
        for (size_t n = 0; n < w.m_profiles.size(); ++n) {
            const auto profile = w.m_profiles[n];
            if (profile.kind != ProfileKind::Wsl) continue;
            for (bool hub : {false, true}) {
                bool started = false;
                if (hub) {
                    ConnectionNode node;
                    node.type = NodeType::Wsl;
                    node.id = WideToUtf8(profile.id);
                    node.name = WideToUtf8(profile.wslDistro);
                    started = w.LaunchNode(node);
                } else {
                    started = w.NewTab(n);
                }
                assert(started);
                auto* tab = w.Active();
                assert(tab->profile().wslDistro == profile.wslDistro);
                auto until = GetTickCount64() + 20000;
                bool marker = false;
                ULONGLONG sent = 0;
                while (GetTickCount64() < until && !marker && !tab->Dead() && !tab->Exited()) {
                    tab->Pump();
                    if (GetTickCount64() - sent > 1000) {
                        tab->Write("printf '__FT_WSL_%s__\\n' READY\r");
                        sent = GetTickCount64();
                    }
                    for (const auto& line : tab->screen().GetTailLines(100)) {
                        if (line.find("__FT_WSL_READY__") != line.npos) marker = true;
                    }
                    Sleep(20);
                }
                if (!marker) {
                    for (const auto& line : tab->screen().GetTailLines(100)) std::cerr << line << "\n";
                }
                assert(marker);
                std::wcout << (hub ? L"Hub: " : L"Plus: ") << profile.wslDistro << L" OK\n";
                w.CloseTab(w.m_active);
                ++tested;
            }
        }
        DestroyWindow(w.m_hwnd);
        auto request = json::Value::Object();
        json::Value response;
        request["action"] = "stop";
        SessionDaemon::Request(request, response);
        return tested ? 0 : 77;
    }

    static void Run() {
        MainWindow w;
        w.m_dataDir = PortableDataDir();
        w.m_dpi = 96;
        w.m_sidebarOpen = true;
        w.m_focused = true;
        w.m_cfg.restoreSessions = false;
        w.m_cfg.mcpHttp = false;
        w.m_inst = GetModuleHandleW(nullptr);
        WNDCLASSW cls{};
        cls.hInstance = w.m_inst;
        cls.lpszClassName = L"FullTerminal.DatabaseRegression";
        cls.style = CS_DBLCLKS;
        cls.lpfnWndProc = MainWindow::WndProcStatic;
        assert(RegisterClassW(&cls));
        assert(CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, cls.lpszClassName, L"Database regression",
                               WS_OVERLAPPEDWINDOW, 100, 100, 1400, 900, nullptr, nullptr, w.m_inst, &w));
        w.m_ui.SetOwner(w.m_hwnd);
        std::wstring error;
        assert(w.m_r.Init(w.m_hwnd, 96, &error));
        w.ApplyColorScheme();
        w.OnResize();

        db::Profile profile;
        profile.engine = db::Engine::SQLite;
        profile.database = L":memory:";
        profile.name = L"Analytics · local";
        profile.id = L"analytics";
        w.NewDatabaseTab(profile);
        auto* session = w.Active()->Database();
        assert(session);
        Wait(w, *session);
        assert(!w.TerminalHasKeyboard());

        // Type and execute via the actual UI dispatch; no key goes to a terminal PTY.
        Click(w, w.m_dbEditor.left + 25, w.m_dbEditor.top + 15);
        assert(w.m_ui.Focus() == session->Active()->editorId);
        w.m_in.keys.push_back({'A', true, false});
        w.Render();
        const std::wstring sql =
            L"CREATE TABLE sales(id INTEGER PRIMARY KEY, region TEXT, revenue REAL, note TEXT);\n"
            L"INSERT INTO sales VALUES(1,'İstanbul',4200,NULL),(2,'Ankara',2800,'Q1'),(3,'İzmir',3500,''),(4,'Bursa',1800,'Q1');\n"
            L"SELECT region,revenue FROM sales ORDER BY revenue DESC;";
        for (auto c : sql) w.OnChar(c, false);
        w.Render();
        assert(session->Active()->sql == sql);
        w.m_in.keys.push_back({'Z', true, false});
        w.Render();
        assert(session->Active()->sql == L"SELECT 1;");
        w.m_in.keys.push_back({'Y', true, false});
        w.Render();
        assert(session->Active()->sql == sql);
        w.OnKeyDown(VK_F5, false);
        Wait(w, *session);
        assert(session->Active()->result.sets.back().rows.size() == 4);
        session->RefreshCatalog();
        Wait(w, *session);
        assert(session->tables.size() == 1);

        const auto editor = session->active;
        session->OpenTable(session->tables[0]);
        Wait(w, *session);
        assert(session->documents.size() == 2);
        assert(session->Active()->tableColumns[0].primaryKey);
        auto* d = session->Active();
        assert(d->result.sets[0].rows.size() == 4);
        w.Render();
        w.Render();

        // Auto-fit column widths are populated and bounded.
        assert(d->colWidths.size() == 4);
        for (float cw : d->colWidths) assert(cw >= 76.0f && cw <= 300.0f);
        assert(w.SaveScreenshot(L"database-table.png"));

        // Dynamic header click dispatches server-side sorting on column 2 (revenue).
        const float s = w.m_lay.scale;
        const float gutterW = 44.0f * s;
        const float col2MidX = w.m_dbGrid.left + gutterW + (d->colWidths[0] + d->colWidths[1] + d->colWidths[2] * 0.5f) * s;
        Click(w, col2MidX, w.m_dbGrid.top + 15.0f * s);
        Wait(w, *session);
        assert(d->sortColumn == 2);
        assert(d->result.sets[0].rows[0][2].text == L"1800.0");

        // Grid click selection on row 0, col 0.
        Click(w, w.m_dbGrid.left + gutterW + 12.0f * s, w.m_dbGrid.top + 30.0f * s + 12.0f * s);
        assert(d->selectedRow == 0);

        // Double-click cell (row 0, col 3 = note) to open inline cell editor, type new value, and commit with Enter.
        const float col3MidX = w.m_dbGrid.left + gutterW + (d->colWidths[0] + d->colWidths[1] + d->colWidths[2] + d->colWidths[3] * 0.5f) * s;
        const float row0MidY = w.m_dbGrid.top + 30.0f * s + 13.0f * s;
        DblClick(w, col3MidX, row0MidY);
        assert(d->inlineEditing && d->inlineRow == 0 && d->inlineCol == 3);
        const std::wstring inlineVal = L"InlineEditOK";
        for (wchar_t ch : inlineVal) w.OnChar(ch, false);
        w.Render();
        assert(d->inlineText == inlineVal);
        w.OnKeyDown(VK_RETURN, false);
        Wait(w, *session);
        assert(!d->inlineEditing);
        assert(d->result.sets[0].rows[0][3].text == inlineVal);

        // Row editor modal and parameterized CRUD still work identically.
        d->editRow = d->result.sets[0].rows[0];
        d->include.assign(d->tableColumns.size(), true);
        d->editing = true;
        d->inserting = false;
        w.Render();
        assert(w.SaveScreenshot(L"database-row-editor.png"));
        d->editRow[3].text = L"Updated from UI fixture";
        assert(session->SaveRow(d->id, false, error));
        Wait(w, *session);
        assert(!d->editing);

        // Structure view renders cleanly without errors.
        d->structure = true;
        w.Render();
        d->structure = false;

        // Chart view renders and captures screenshot.
        d->chart = true;
        d->chartColumn = 2;
        w.Render();
        w.Render();
        assert(w.SaveScreenshot(L"database-chart.png"));
        d->chart = false;

        // Mini × close button on active table subtab closes it cleanly.
        w.Render();
        Click(w, (w.m_dbActiveSubtabClose.left + w.m_dbActiveSubtabClose.right) * 0.5f,
                 (w.m_dbActiveSubtabClose.top + w.m_dbActiveSubtabClose.bottom) * 0.5f);
        assert(session->documents.size() == 1);

        // SQL view: inspect a result cell via double-click, verify Escape closes inspector.
        session->active = editor;
        w.m_ui.SetFocus(0);
        session->Active()->resultIndex = 2;
        w.Render();
        w.Render();
        assert(w.SaveScreenshot(L"database-sql.png"));
        auto* sqlDoc = session->Active();
        assert(sqlDoc && !sqlDoc->colWidths.empty());
        DblClick(w, w.m_dbGrid.left + gutterW + 16.0f * s, w.m_dbGrid.top + 30.0f * s + 13.0f * s);
        assert(sqlDoc->inspecting);
        w.OnKeyDown(VK_ESCAPE, false);
        assert(!sqlDoc->inspecting);

        // Filter bar: nothing changes until it is applied; then rows, count and export all follow it.
        w.m_ui.SetFocus(0);
        assert(session->Execute(editor, L"CREATE TABLE doc(id INTEGER PRIMARY KEY, owner INTEGER REFERENCES sales(id), body TEXT); CREATE INDEX doc_owner ON doc(owner);"
            L"WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n WHERE x<450) INSERT INTO doc SELECT x, 1+x%4, '{\"n\":'||x||',\"tags\":[\"a\",\"b\"]}' FROM n;"));
        Wait(w, *session);
        session->RefreshCatalog();
        Wait(w, *session);
        const auto docTable = std::find_if(session->tables.begin(), session->tables.end(), [](const db::Table& t) { return t.name == L"doc"; });
        assert(docTable != session->tables.end());
        session->OpenTable(*docTable);
        Wait(w, *session);
        d = session->Active();
        assert(d->tableView && d->result.sets[0].rows.size() == 200);
        d->draftColumn = 0;
        d->draftOp = db::FilterOp::Greater;
        d->draftFilter = L"100";
        w.Render();
        assert(d->filterColumn == -1 && d->result.sets[0].rows[0][0].text == L"1");
        w.m_ui.SetFocus(37290);
        assert(w.DatabaseKey(VK_RETURN, false, false));
        Wait(w, *session);
        w.m_ui.SetFocus(0);
        assert(d->filterColumn == 0 && d->result.sets[0].rows[0][0].text == L"101");
        assert(session->CountRows(d->id));
        Wait(w, *session);
        assert(d->totalRows == 350);
        assert(w.SaveScreenshot(L"database-filter.png"));
        const auto exported = std::filesystem::absolute("ui-export.csv");
        assert(session->Export(d->id, exported.wstring(), db::ExportFormat::Csv));
        w.Render(); // progress pill
        Wait(w, *session);
        {
            std::ifstream in(exported, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), {});
            assert(std::count(text.begin(), text.end(), '\n') == 351);
        }
        std::filesystem::remove(exported);

        // Cell inspector formats JSON; structure tabs load their details on demand.
        d->inspecting = true;
        d->inspectRow = 0;
        d->inspectCol = 2;
        w.Render();
        assert(d->inspectJson && d->inspectText.find(L"\n  \"tags\": [") != std::wstring::npos);
        w.Render();
        assert(w.SaveScreenshot(L"database-inspector.png"));
        assert(w.DatabaseKey(VK_ESCAPE, false, false) && !d->inspecting);
        d->structure = true;
        d->structureTab = 1;
        w.Render();
        assert(session->busy);
        Wait(w, *session);
        assert(d->detailsLoaded && d->details.sets.size() == 3 && d->details.sets[0].rows.size() == 1 && d->details.sets[1].rows.size() == 1);
        assert(w.SaveScreenshot(L"database-structure.png"));
        for (int tab : {0, 2, 3}) { d->structureTab = tab; w.Render(); }
        w.Render(); // a flipped swap chain returns the frame before the last one
        assert(w.SaveScreenshot(L"database-ddl.png"));
        d->structure = false;

        // Ctrl+Enter runs the statement at the caret, Ctrl+Shift+Enter everything, F5 the selection.
        session->active = editor;
        sqlDoc = session->Active();
        sqlDoc->sql = L"SELECT 1 AS a;\n\nSELECT 2 AS b;\n\nSELECT 3 AS c;";
        w.Render();
        w.m_ui.FocusArea(sqlDoc->editorId);
        w.m_ui.MoveCaret((int)sqlDoc->sql.find(L"2 AS"));
        w.Render();
        assert(w.DatabaseKey(VK_RETURN, true, false));
        Wait(w, *session);
        assert(sqlDoc->result.sets.size() == 1 && sqlDoc->result.sets[0].columns[0].name == L"b");
        assert(w.m_ui.Focus() == sqlDoc->editorId && w.m_ui.CaretAt(sqlDoc->editorId, sqlDoc->sql) == sqlDoc->sql.find(L"2 AS"));
        assert(w.DatabaseKey(VK_RETURN, true, true));
        Wait(w, *session);
        assert(sqlDoc->result.sets.size() == 3);
        w.m_ui.SelectAll();
        w.Render();
        w.m_ui.SetFocus(0); // a toolbar button takes the focus before it reports the click
        assert(w.m_ui.SelectedText(sqlDoc->editorId, sqlDoc->sql) == sqlDoc->sql);

        // History is kept per connection, encrypted, and can be cleared.
        w.Tick();
        const auto history = db::LoadHistory(w.m_dataDir, L"analytics");
        assert(!history.empty() && std::find(history.begin(), history.end(), L"SELECT 2 AS b") != history.end());
        {
            std::ifstream in(std::filesystem::path(w.m_dataDir) / "sql_history.json", std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), {});
            assert(!text.empty() && text.find("SELECT") == std::string::npos);
        }
        w.ClearDatabaseHistory(L"analytics");
        assert(session->history.empty() && db::LoadHistory(w.m_dataDir, L"analytics").empty());
        CloseTable(w, *session, d->id);

        // Another connection has independent child tabs, SQL, results and selection.
        profile.id = L"second";
        profile.name = L"Scratchpad";
        w.NewDatabaseTab(profile);
        auto* second = w.Active()->Database();
        Wait(w, *second);
        assert(second != session && second->documents.size() == 1);
        assert(second->tables.empty());
        w.SelectTab(0);
        assert(w.Active()->Database() == session && session->documents.size() == 1);
        w.SplitActiveTab(SplitDirection::Vertical);
        assert(w.m_tabLayouts[0]->PaneCount() == 1);

        for (auto size : {SIZE{1024, 700}, SIZE{1600, 920}, SIZE{1280, 820}}) {
            SetWindowPos(w.m_hwnd, nullptr, 0, 0, size.cx, size.cy, SWP_NOMOVE | SWP_NOZORDER);
            w.OnResize();
            w.Render();
            assert(w.m_dbGrid.right > w.m_dbGrid.left);
        }

        // Connections screen & profile editor screenshots + save button test.
        db::Profile pgProfile = profile;
        pgProfile.id = L"pg-preview";
        pgProfile.engine = db::Engine::PostgreSQL;
        pgProfile.name = L"Production PostgreSQL";
        pgProfile.host = L"10.0.10.24";
        pgProfile.database = L"analytics";
        pgProfile.user = L"analyst";
        w.m_dbLoaded = true;
        w.m_dbProfiles = {profile, pgProfile};
        w.SetView(MainWindow::View::Databases);
        w.Render();
        w.Render();
        assert(w.SaveScreenshot(L"database-connections.png"));

        w.m_dbDraft = pgProfile;
        w.m_dbEditing = true;
        w.Render();
        w.Render();
        assert(w.SaveScreenshot(L"database-profile.png"));

        // The native engines must save without an installed ODBC driver or DSN.
        w.m_dbDraft.id = L"native-profile";
        w.m_dbDraft.driver.clear();
        w.m_dbDraft.dsn.clear();
        Click(w, (w.m_dbSaveBtn.left + w.m_dbSaveBtn.right) * 0.5f,
                 (w.m_dbSaveBtn.top + w.m_dbSaveBtn.bottom) * 0.5f);
        assert(!w.m_dbEditing && w.m_dbError.empty());
        bool nativeSaved = false;
        for (const auto& p : w.m_dbProfiles) {
            if (p.id == L"native-profile") {
                nativeSaved = true;
                assert(p.engine == db::Engine::PostgreSQL && p.driver.empty());
            }
        }
        assert(nativeSaved);

        // DB profiles restore disconnected; there is never an implicit SQL replay.
        auto node = json::Value::Object();
        node["type"] = "database";
        node["databaseProfile"] = "second";
        auto restored = w.RestoreTabFromNode(node, 80, 24);
        assert(restored && restored->IsDatabase());
        assert(restored->Database()->state == db::State::Disconnected);
        node["databaseName"] = "another_database";
        node["databaseConnectionName"] = "Scratchpad / another_database";
        auto otherDb = w.RestoreTabFromNode(node, 80, 24);
        assert(otherDb->Database()->Connection().database == L"another_database");

        DestroyWindow(w.m_hwnd);
        std::cout << "Database UI: AAA layout, auto-fit columns, inline double-click edit, cell inspector, mini tab close, sorting/chart, resize and disconnected restore passed.\n";
    }
};
} // namespace ft

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--daemon") return ft::SessionDaemon::RunStandalone();
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (argc > 1 && std::string(argv[1]) == "--wsl") return ft::DatabaseUiTest::Wsl();
    ft::DatabaseUiTest::Run();
    CoUninitialize();
}
