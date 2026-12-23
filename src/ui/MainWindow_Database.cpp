#include "ui/MainWindowInternal.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>

namespace ft {
namespace {

std::wstring PickDbFile(HWND owner, bool save, const wchar_t* filter, const wchar_t* extension, const wchar_t* suggested = L"") {
    wchar_t file[32768]{};
    wcsncpy_s(file, suggested, _TRUNCATE);
    OPENFILENAMEW ofn{ sizeof(ofn) };
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrDefExt = extension;
    ofn.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn)) ? file : L"";
}

bool WriteDbFile(const std::wstring& path, const std::wstring& text) {
    std::ofstream out(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    const auto bytes = WideToUtf8(text);
    out.write(bytes.data(), bytes.size());
    out.close();
    return !out.fail();
}

const wchar_t* DbStatus(const db::Session& s) {
    if (s.state == db::State::Lost) return TrText(L"Connection lost", L"Bağlantı koptu");
    if (s.state == db::State::Connecting) return TrText(L"Connecting...", L"Bağlanıyor...");
    if (s.busy) return TrText(L"Working...", L"Çalışıyor...");
    if (s.state == db::State::Connected) return TrText(L"Connected", L"Bağlı");
    return TrText(L"Disconnected", L"Bağlı değil");
}

uint32_t DbStatusColor(const db::Session& s) {
    if (s.state == db::State::Lost || (!s.error.empty() && s.state == db::State::Disconnected)) return theme::Red;
    if (s.state == db::State::Connecting || s.busy) return theme::Amber;
    if (s.state == db::State::Connected) return theme::Green;
    return theme::TextDim;
}

uint32_t EngineAccent(db::Engine e) {
    switch (e) {
    case db::Engine::PostgreSQL: return 0x5A9CE8;
    case db::Engine::MySQL:      return 0xEE9B52;
    case db::Engine::SqlServer:  return 0xF0685C;
    case db::Engine::SQLite:     return 0x45B5AC;
    case db::Engine::Oracle:     return 0xE07A5F;
    default:                     return 0x9B8CF7;
    }
}

const wchar_t* EngineShortTag(db::Engine e) {
    switch (e) {
    case db::Engine::PostgreSQL: return L"PG";
    case db::Engine::MySQL:      return L"MY";
    case db::Engine::SqlServer:  return L"MS";
    case db::Engine::SQLite:     return L"SQ";
    case db::Engine::Oracle:     return L"OR";
    default:                     return L"ODBC";
    }
}

db::SqlFlavor FlavorOf(db::Engine e) {
    return e == db::Engine::MySQL ? db::SqlFlavor::MySql : e == db::Engine::SqlServer ? db::SqlFlavor::SqlServer : db::SqlFlavor::Standard;
}

constexpr db::FilterOp kFilterOps[] = {
    db::FilterOp::Contains, db::FilterOp::StartsWith, db::FilterOp::EndsWith, db::FilterOp::Equals, db::FilterOp::NotEquals,
    db::FilterOp::Greater, db::FilterOp::GreaterEq, db::FilterOp::Less, db::FilterOp::LessEq, db::FilterOp::IsNull, db::FilterOp::NotNull };

std::wstring FilterOpLabel(db::FilterOp op) {
    switch (op) {
    case db::FilterOp::Contains:   return TrText(L"contains", L"içerir");
    case db::FilterOp::StartsWith: return TrText(L"starts with", L"ile başlar");
    case db::FilterOp::EndsWith:   return TrText(L"ends with", L"ile biter");
    case db::FilterOp::NotEquals:  return L"≠";
    case db::FilterOp::Greater:    return L">";
    case db::FilterOp::GreaterEq:  return L"≥";
    case db::FilterOp::Less:       return L"<";
    case db::FilterOp::LessEq:     return L"≤";
    case db::FilterOp::IsNull:     return L"IS NULL";
    case db::FilterOp::NotNull:    return L"IS NOT NULL";
    default:                       return L"=";
    }
}

std::wstring GroupDigits(int64_t n) {
    std::wstring out = std::to_wstring(n);
    const wchar_t* mark = TrText(L",", L".");
    for (ptrdiff_t i = (ptrdiff_t)out.size() - 3; i > (n < 0 ? 1 : 0); i -= 3) out.insert((size_t)i, mark);
    return out;
}

std::wstring FileStem(std::wstring name) {
    for (auto& c : name) if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    return name.empty() ? L"results" : name;
}

// Salt okunur metin alanlari (DDL, hucre inceleyici) duzenleyiciyle cakismayan kimlikler kullanir.
int DdlAreaId(const db::Document& d) { return -2 * d.editorId; }
int InspectAreaId(const db::Document& d) { return -2 * d.editorId - 1; }

std::wstring LowerStr(std::wstring v) {
    for (auto& c : v) c = (wchar_t)towlower(c);
    return v;
}

std::wstring SanitizeSingleLine(const std::wstring& src, size_t maxChars = 256) {
    std::wstring out;
    out.reserve(std::min(src.size(), maxChars));
    for (size_t i = 0; i < src.size() && out.size() < maxChars; ++i) {
        const wchar_t ch = src[i];
        if (ch == L'\r') {
            if (i + 1 < src.size() && src[i + 1] == L'\n') ++i;
            out.push_back(L'↵');
        } else if (ch == L'\n') {
            out.push_back(L'↵');
        } else if (ch == L'\t') {
            out.push_back(L' ');
        } else if (ch >= 0x20 || ch == 0) {
            if (ch != 0) out.push_back(ch);
        }
    }
    if (src.size() > maxChars) out.push_back(L'…');
    return out;
}

float MeasureBtnW(Renderer& r, const std::wstring& label, float s, float minLogicalW = 28.0f, float padLogical = 22.0f) {
    const float textW = r.MeasureText(label, 12.5f * s, false);
    return std::max(minLogicalW * s, std::ceil(textW + padLogical * s));
}

void DrawPillBadge(Renderer& r, const D2D1_RECT_F& rect, const std::wstring& text, uint32_t color, float s, bool semibold = true) {
    r.FillRound(rect, 3.5f * s, color, 0.16f);
    r.StrokeRound(rect, 3.5f * s, color, 1.0f, 0.45f);
    r.PushClip(rect);
    r.Text(text, rect, color, 9.5f * s, Renderer::Align::Center, semibold);
    r.PopClip();
}

void DrawTableGlyph(Renderer& r, float cx, float cy, float sz, uint32_t col) {
    const float h = sz * 0.5f;
    const D2D1_RECT_F box = D2D1::RectF(cx - h, cy - h, cx + h, cy + h);
    r.Stroke(box, col, std::max(1.0f, sz * 0.11f));
    r.Line(box.left, cy - h * 0.25f, box.right, cy - h * 0.25f, col, std::max(1.0f, sz * 0.1f));
    r.Line(cx, cy - h * 0.25f, cx, box.bottom, col, std::max(1.0f, sz * 0.09f));
}

void DrawSqlGlyph(Renderer& r, const D2D1_RECT_F& rect, uint32_t col, float s) {
    r.PushClip(rect);
    r.Text(L">_", rect, col, 9.5f * s, Renderer::Align::Center, true, true);
    r.PopClip();
}

void DrawMiniCloseButton(Renderer& r, const D2D1_RECT_F& rect, bool hot, float s) {
    if (hot) {
        r.FillRound(rect, 3.5f * s, theme::Red, 0.24f);
    }
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float d = std::floor(3.4f * s);
    const uint32_t col = hot ? theme::Red : theme::TextMuted;
    const float w = std::max(1.1f, 1.25f * s);
    r.Line(cx - d, cy - d, cx + d, cy + d, col, w);
    r.Line(cx + d, cy - d, cx - d, cy + d, col, w);
}

void ComputeAutoColWidths(Renderer& r, db::Document& d, const db::ResultSet& set, float s, int onlyCol = -1) {
    const size_t nCols = set.columns.size();
    if (nCols == 0) { d.colWidths.clear(); return; }
    if (d.colWidths.size() != nCols) d.colWidths.assign(nCols, 140.0f);
    const size_t sampleRows = std::min<size_t>(set.rows.size(), 40);
    const size_t cStart = (onlyCol >= 0 && onlyCol < (int)nCols) ? (size_t)onlyCol : 0;
    const size_t cEnd = (onlyCol >= 0 && onlyCol < (int)nCols) ? (size_t)onlyCol + 1 : nCols;

    for (size_t c = cStart; c < cEnd; ++c) {
        const std::wstring& hName = set.columns[c].name;
        float maxPx = r.MeasureText(hName.empty() ? L"col" : hName, 11.5f * s, true);
        if (d.tableView && c < d.tableColumns.size() && d.tableColumns[c].primaryKey) maxPx += 24.0f * s;
        maxPx += 18.0f * s; // sort arrow + right divider space
        for (size_t row = 0; row < sampleRows; ++row) {
            if (c >= set.rows[row].size()) continue;
            const auto& v = set.rows[row][c];
            float cellPx = 0.0f;
            if (!v.text) {
                cellPx = r.MeasureText(L"NULL", 10.0f * s, true) + 12.0f * s;
            } else if (v.binary) {
                cellPx = r.MeasureText(L"[BLOB]", 10.0f * s, true) + 12.0f * s;
            } else {
                const auto clean = SanitizeSingleLine(*v.text, nCols == 1 ? 256 : 96);
                cellPx = r.MeasureText(clean, 11.5f * s, false);
            }
            if (cellPx > maxPx) maxPx = cellPx;
        }
        // Tek sutunlu sonuclar (EXPLAIN, DDL, JSON) alani kullanabilsin.
        const float logicalW = std::clamp(std::ceil(maxPx / s) + 24.0f, 76.0f, nCols == 1 ? 1100.0f : 300.0f);
        d.colWidths[c] = logicalW;
    }
}

std::wstring ResultColumnsSignature(const db::Document& d, const db::ResultSet& set) {
    std::wstring sig = std::to_wstring(d.resultIndex) + L"#" + std::to_wstring(set.columns.size());
    for (size_t i = 0; i < set.columns.size() && i < 8; ++i) {
        sig += L"|" + set.columns[i].name;
    }
    return sig;
}

struct Toolbar {
    Ui& ui;
    Renderer& r;
    float scale, left, right, x, y, rowH;
    int next;
    bool Button(const std::wstring& text, float minLogicalW = 28.0f, bool primary = false, bool enabled = true, bool danger = false, float padLogical = 22.0f) {
        const float w = MeasureBtnW(r, text, scale, minLogicalW, padLogical);
        if (x + w > right && x > left) {
            x = left;
            y += rowH + 5.0f * scale;
        }
        const D2D1_RECT_F rect = D2D1::RectF(x, y, std::min(right, x + w), y + rowH);
        x += w + 6.0f * scale;
        return ui.Button(next++, rect, text, primary, danger, enabled);
    }
    float Bottom() const { return y + rowH + 6.0f * scale; }
};

} // namespace

void MainWindow::NewDatabaseTab(const db::Profile& profile) {
    if (!m_r.Ready()) return;
    m_error.clear();
    m_broadcastMode = false;
    auto tab = std::make_shared<TerminalTab>();
    tab->StartDatabase(profile);
    if (auto* session = tab->Database()) session->history = db::LoadHistory(m_dataDir, profile.id);
    m_tabs.push_back(tab);
    m_tabLayouts.push_back(std::make_unique<PaneLayout>(tab));
    m_active = m_tabs.size() - 1;
    m_ui.SetFocus(0);
    ClearSelection();
    ComputeLayout();
    SetView(View::Terminal);
    m_dirty = true;
    SaveSession();
}

void MainWindow::ForgetDatabaseAreas(const db::Document& doc) {
    m_ui.ForgetArea(doc.editorId);
    m_ui.ForgetArea(DdlAreaId(doc));
    m_ui.ForgetArea(InspectAreaId(doc));
}

void MainWindow::SaveDatabaseHistory() {
    for (const auto& tab : m_tabs) {
        auto* session = tab ? tab->Database() : nullptr;
        if (!session || !session->historyDirty || session->busy) continue;
        session->historyDirty = false;
        db::SaveHistory(m_dataDir, session->Connection().id, session->history);
    }
}

void MainWindow::ClearDatabaseHistory(const std::wstring& profile) {
    for (const auto& tab : m_tabs) {
        auto* session = tab ? tab->Database() : nullptr;
        if (!session || session->Connection().id != profile) continue;
        session->history.clear();
        session->historyDirty = false;
    }
    db::SaveHistory(m_dataDir, profile, {});
}

void MainWindow::CloseDatabaseDocument(db::Session& session, uint64_t docId) {
    auto* doc = session.Find(docId);
    if (!doc) return;
    if (!doc->tableView && !SameText(doc->sql, doc->savedSql)) {
        if (MessageBoxW(m_hwnd,
                        TrText(L"Discard unsaved SQL?", L"Kaydedilmemiş SQL silinsin mi?"),
                        L"FullTerminal", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
            return;
        }
    }
    const bool wasActive = (session.active == docId);
    ForgetDatabaseAreas(*doc);
    std::erase_if(session.documents, [&](const auto& item) { return item.id == docId; });
    if (session.documents.empty()) {
        session.NewEditor();
    } else if (wasActive || !session.Find(session.active)) {
        session.active = session.documents.back().id;
    }
    m_ui.SetFocus(0);
    m_dirty = true;
}

bool MainWindow::BeginInlineCellEdit(db::Session& session, db::Document& d, int row, int col) {
    if (!d.tableView || session.busy || session.state != db::State::Connected || session.Connection().readOnly) return false;
    if (d.result.sets.empty()) return false;
    const auto& set = d.result.sets[0];
    if (row < 0 || row >= (int)set.rows.size() || col < 0 || col >= (int)set.columns.size()) return false;
    if (col >= (int)d.tableColumns.size()) return false;
    const auto& c = d.tableColumns[col];
    const auto& v = set.rows[row][col];
    if (c.generated || v.binary || v.truncated) {
        d.inspecting = true;
        d.inspectRow = row;
        d.inspectCol = col;
        d.inspectScroll = 0;
        m_ui.SetFocus(0);
        return false;
    }
    d.selectedRow = row;
    d.selectedColumn = col;
    d.inlineEditing = true;
    d.inlineRow = row;
    d.inlineCol = col;
    d.inlineNull = !v.text.has_value();
    d.inlineText = v.text.value_or(L"");
    d.inlineJustOpened = true;
    m_ui.SetFocus(37950);
    m_ui.SelectAll();
    return true;
}

bool MainWindow::CommitInlineCellEdit(db::Session& session, db::Document& d, int advanceCol) {
    if (!d.inlineEditing) return false;
    if (d.result.sets.empty() || d.inlineRow < 0 || d.inlineRow >= (int)d.result.sets[0].rows.size() ||
        d.inlineCol < 0 || d.inlineCol >= (int)d.tableColumns.size()) {
        d.inlineEditing = false;
        m_ui.SetFocus(0);
        return false;
    }
    const int row = d.inlineRow;
    const int col = d.inlineCol;
    const auto& orig = d.result.sets[0].rows[row];
    const std::optional<std::wstring> nextVal = d.inlineNull ? std::nullopt : std::optional<std::wstring>(d.inlineText);
    const bool unchanged = (col < (int)orig.size() && orig[col].text == nextVal);
    d.inlineEditing = false;
    m_ui.SetFocus(0);

    if (!unchanged) {
        d.selectedRow = row;
        d.selectedColumn = col;
        d.editRow = orig;
        if (col < (int)d.editRow.size()) {
            d.editRow[col].text = nextVal;
        }
        d.include.assign(d.tableColumns.size(), true);
        d.inserting = false;
        d.editing = false;
        std::wstring error;
        if (!session.SaveRow(d.id, false, error)) {
            Toast(error);
            return false;
        }
    }
    if (advanceCol != 0 && !d.result.sets[0].columns.empty()) {
        const int nextCol = std::clamp(col + advanceCol, 0, (int)d.result.sets[0].columns.size() - 1);
        d.selectedColumn = nextCol;
        if (unchanged && nextCol != col) {
            BeginInlineCellEdit(session, d, row, nextCol);
        }
    }
    return true;
}

void MainWindow::DrawDatabaseConnections(const D2D1_RECT_F& a) {
    if (!m_dbLoaded) {
        m_dbLoaded = true;
        db::LoadProfiles(m_dataDir, m_dbProfiles, m_dbError);
        m_dbDrivers = db::InstalledDrivers();
    }
    const float s = m_lay.scale;
    const float x = a.left + 22.0f * s;
    const float right = a.right - 22.0f * s;
    float y = a.top + 16.0f * s;

    // Header band
    m_r.Text(TrText(L"Databases & SQL Workspaces", L"Veritabanları ve SQL Çalışma Alanları"),
             D2D1::RectF(x, y, right, y + 30.0f * s), theme::TextHi, 22.0f * s, Renderer::Align::Left, true);
    y += 32.0f * s;
    m_r.Text(TrText(L"Native static drivers for PostgreSQL, MySQL/MariaDB, SQL Server, and SQLite. Double-click any card to connect.",
                    L"PostgreSQL, MySQL/MariaDB, SQL Server ve SQLite için gömülü yerel sürücüler. Bağlanmak için karta çift tıklayın."),
             D2D1::RectF(x, y, right, y + 20.0f * s), theme::TextMuted, 11.5f * s);
    y += 28.0f * s;

    if (!m_dbEditing) {
        // Action bar + inline search
        Toolbar bar{ m_ui, m_r, s, x, right, x, y, 30.0f * s, 36100 };
        if (bar.Button(TrText(L"+ New Connection", L"+ Yeni Bağlantı"), 126, true)) {
            m_dbDraft = {};
            m_dbDraft.name = L"PostgreSQL";
            m_dbDraft.driver = db::DefaultDriver(m_dbDraft.engine, m_dbDrivers);
            m_dbEditing = true;
            m_mainScroll = 0;
            m_ui.SetFocus(0);
            return;
        }
        if (bar.Button(TrText(L"Open SQLite...", L"SQLite Aç..."), 108)) {
            const auto file = PickDbFile(m_hwnd, false, L"SQLite\0*.db;*.sqlite;*.sqlite3\0All files\0*.*\0", L"db");
            if (!file.empty()) {
                m_dbDraft = {};
                m_dbDraft.engine = db::Engine::SQLite;
                m_dbDraft.database = file;
                m_dbDraft.name = std::filesystem::path(file).stem().wstring();
                m_dbEditing = true;
                m_mainScroll = 0;
            }
            return;
        }
        if (bar.Button(TrText(L"Create SQLite...", L"SQLite Oluştur..."), 118)) {
            const auto file = PickDbFile(m_hwnd, true, L"SQLite\0*.db\0", L"db", L"database.db");
            if (!file.empty()) {
                m_dbDraft = {};
                m_dbDraft.engine = db::Engine::SQLite;
                m_dbDraft.database = file;
                m_dbDraft.name = std::filesystem::path(file).stem().wstring();
                m_dbEditing = true;
                m_mainScroll = 0;
            }
            return;
        }
        if (m_dbProfiles.size() >= 2) {
            const float searchW = std::clamp(230.0f * s, 140.0f * s, right - bar.x);
            if (right - bar.x >= 160.0f * s) {
                m_ui.Field(36180, D2D1::RectF(right - searchW, bar.y, right, bar.y + 30.0f * s),
                           m_dbConnSearch, TrText(L"Filter connections...", L"Bağlantı ara..."));
            }
        }
        y = bar.Bottom() + 6.0f * s;

        std::vector<size_t> filtered;
        const std::wstring needle = LowerStr(m_dbConnSearch);
        for (size_t i = 0; i < m_dbProfiles.size(); ++i) {
            const auto& p = m_dbProfiles[i];
            if (needle.empty() ||
                LowerStr(p.name).find(needle) != std::wstring::npos ||
                LowerStr(p.host).find(needle) != std::wstring::npos ||
                LowerStr(p.database).find(needle) != std::wstring::npos ||
                LowerStr(db::EngineName(p.engine)).find(needle) != std::wstring::npos) {
                filtered.push_back(i);
            }
        }

        if (m_dbProfiles.empty()) {
            const D2D1_RECT_F emptyBox = D2D1::RectF(x, y + 6.0f * s, right, y + 110.0f * s);
            m_r.FillRound(emptyBox, 10.0f * s, theme::Surface);
            m_r.StrokeRound(emptyBox, 10.0f * s, theme::Border, 1.0f);
            m_r.Text(TrText(L"No saved database connections yet", L"Henüz kayıtlı veritabanı bağlantısı yok"),
                     D2D1::RectF(emptyBox.left + 20.0f * s, emptyBox.top + 22.0f * s, emptyBox.right - 20.0f * s, emptyBox.top + 48.0f * s),
                     theme::TextHi, 15.0f * s, Renderer::Align::Left, true);
            m_r.Text(TrText(L"Click '+ New Connection' to configure PostgreSQL, MySQL, SQL Server, or open a local SQLite database.",
                            L"PostgreSQL, MySQL, SQL Server eklemek veya yerel bir SQLite dosyası açmak için '+ Yeni Bağlantı'ya tıklayın."),
                     D2D1::RectF(emptyBox.left + 20.0f * s, emptyBox.top + 52.0f * s, emptyBox.right - 20.0f * s, emptyBox.bottom - 16.0f * s),
                     theme::TextMuted, 12.0f * s, Renderer::Align::Left, false, false, 1.0f, true);
            return;
        }

        if (filtered.empty()) {
            m_r.Text(TrText(L"No connections match your filter.", L"Filtreyle eşleşen bağlantı yok."),
                     D2D1::RectF(x, y + 10.0f * s, right, y + 40.0f * s), theme::TextMuted, 12.5f * s);
            return;
        }

        const float availW = right - x;
        const int cols = (availW >= 840.0f * s) ? 2 : 1;
        const float colGap = 12.0f * s;
        const float cardW = (cols == 2) ? std::floor((availW - colGap) * 0.5f) : availW;
        const float cardH = 78.0f * s;
        const float rowStep = cardH + 10.0f * s;
        const int totalRows = (int)((filtered.size() + cols - 1) / cols);
        const int visRows = std::max(1, (int)((a.bottom - y - 24.0f * s) / rowStep));
        m_dbScroll = std::clamp(m_dbScroll, 0, std::max(0, totalRows - visRows));
        if (m_ui.Hot(a) && m_in.wheel) {
            m_dbScroll = std::clamp(m_dbScroll - m_in.wheel, 0, std::max(0, totalRows - visRows));
        }

        m_r.PushClip(D2D1::RectF(x, y, right, a.bottom - 10.0f * s));
        for (int rIdx = m_dbScroll; rIdx < totalRows; ++rIdx) {
            const float cy = y + (rIdx - m_dbScroll) * rowStep;
            if (cy + cardH > a.bottom - 8.0f * s) break;
            for (int cIdx = 0; cIdx < cols; ++cIdx) {
                const size_t fi = (size_t)rIdx * cols + (size_t)cIdx;
                if (fi >= filtered.size()) break;
                const size_t i = filtered[fi];
                const auto& p = m_dbProfiles[i];
                const float cx = x + cIdx * (cardW + colGap);
                const D2D1_RECT_F card = D2D1::RectF(cx, cy, cx + cardW, cy + cardH);
                const bool cardHot = m_ui.Hot(card);
                const uint32_t engCol = EngineAccent(p.engine);

                m_r.FillRound(card, 8.0f * s, cardHot ? theme::Elevated : theme::Surface);
                m_r.StrokeRound(card, 8.0f * s, cardHot ? theme::BorderHi : theme::Border, 1.0f);
                // Left colored engine stripe
                m_r.Fill(D2D1::RectF(card.left, card.top + 8.0f * s, card.left + 3.5f * s, card.bottom - 8.0f * s), engCol);

                // Action buttons on right side of card
                const float btnH = 28.0f * s;
                const float btnY = card.top + (cardH - btnH) * 0.5f;
                const float delW = 28.0f * s;
                const float editW = MeasureBtnW(m_r, TrText(L"Edit", L"Düzenle"), s, 54.0f, 18.0f);
                const float connW = MeasureBtnW(m_r, TrText(L"Connect", L"Bağlan"), s, 72.0f, 20.0f);
                const D2D1_RECT_F delR = D2D1::RectF(card.right - 10.0f * s - delW, btnY, card.right - 10.0f * s, btnY + btnH);
                const D2D1_RECT_F editR = D2D1::RectF(delR.left - 6.0f * s - editW, btnY, delR.left - 6.0f * s, btnY + btnH);
                const D2D1_RECT_F connR = D2D1::RectF(editR.left - 6.0f * s - connW, btnY, editR.left - 6.0f * s, btnY + btnH);

                const float textRight = connR.left - 10.0f * s;
                const float tx = card.left + 14.0f * s;

                // Engine badge pill + title
                const std::wstring tag = EngineShortTag(p.engine);
                const float tagW = std::max(28.0f * s, std::ceil(m_r.MeasureText(tag, 9.5f * s, true) + 12.0f * s));
                const D2D1_RECT_F tagR = D2D1::RectF(tx, card.top + 13.0f * s, tx + tagW, card.top + 31.0f * s);
                DrawPillBadge(m_r, tagR, tag, engCol, s, true);

                float metaRight = textRight;
                auto drawMetaPill = [&](const std::wstring& txt, uint32_t col) {
                    const float pw = std::ceil(m_r.MeasureText(txt, 9.5f * s, true) + 10.0f * s);
                    if (metaRight - pw > tagR.right + 50.0f * s) {
                        const D2D1_RECT_F pr = D2D1::RectF(metaRight - pw, card.top + 13.0f * s, metaRight, card.top + 30.0f * s);
                        DrawPillBadge(m_r, pr, txt, col, s, true);
                        metaRight = pr.left - 5.0f * s;
                    }
                };
                if (p.secretLocked) drawMetaPill(L"LOCK", theme::Amber);
                if (p.readOnly) drawMetaPill(L"RO", theme::Amber);
                if (p.engine != db::Engine::SQLite && p.encrypt) drawMetaPill(L"TLS", theme::Green);

                const D2D1_RECT_F nameR = D2D1::RectF(tagR.right + 8.0f * s, card.top + 11.0f * s, metaRight, card.top + 33.0f * s);
                m_r.PushClip(nameR);
                const std::wstring fitName = ElideTail(m_r, p.name, std::max(10.0f, nameR.right - nameR.left), 14.0f * s, true);
                m_r.Text(fitName, nameR, theme::TextHi, 14.0f * s, Renderer::Align::Left, true);
                m_r.PopClip();

                const std::wstring dbLabel = p.database.empty() ? TrText(L"(auto)", L"(otomatik)") : p.database;
                const std::wstring ep = (p.engine == db::Engine::SQLite)
                    ? p.database
                    : (p.host + L":" + std::to_wstring(p.port) + L"  ·  " + dbLabel + (p.user.empty() ? L"" : L"  ·  " + p.user));
                const D2D1_RECT_F epR = D2D1::RectF(tx, card.top + 41.0f * s, textRight, card.top + 64.0f * s);
                m_r.PushClip(epR);
                const std::wstring fitEp = ElideTail(m_r, ep, std::max(10.0f, epR.right - epR.left), 11.0f * s, false, true);
                m_r.Text(fitEp, epR, theme::TextMuted, 11.0f * s, Renderer::Align::Left, false, true);
                m_r.PopClip();

                if (m_ui.Button(36200 + (int)i * 3, connR, TrText(L"Connect", L"Bağlan"), true)) {
                    NewDatabaseTab(p);
                    m_r.PopClip();
                    return;
                }
                if (m_ui.Button(36201 + (int)i * 3, editR, TrText(L"Edit", L"Düzenle"))) {
                    m_dbDraft = p;
                    m_dbEditing = true;
                    m_mainScroll = 0;
                    m_ui.SetFocus(0);
                    m_r.PopClip();
                    return;
                }
                // Compact delete × icon button
                const bool delHot = m_ui.Hot(delR);
                m_r.FillRound(delR, 4.0f * s, delHot ? theme::Red : theme::Base, delHot ? 0.20f : 0.7f);
                m_r.StrokeRound(delR, 4.0f * s, delHot ? theme::Red : theme::Border, 1.0f);
                DrawMiniCloseButton(m_r, delR, delHot, s);
                if (m_ui.Clicked(delR)) {
                    if (MessageBoxW(m_hwnd,
                                    TrText(L"Delete the saved connection profile? Open tabs stay open.", L"Kayıtlı bağlantı profili silinsin mi? Açık sekmeler açık kalır."),
                                    L"FullTerminal", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
                        auto profiles = m_dbProfiles;
                        std::erase_if(profiles, [&](const auto& item) { return item.id == p.id; });
                        if (db::SaveProfiles(m_dataDir, profiles, m_dbError)) {
                            m_dbProfiles = std::move(profiles);
                            Toast(TrText(L"Connection deleted", L"Bağlantı silindi"));
                        }
                    }
                    m_r.PopClip();
                    return;
                }

                // Double-clicking the card itself connects immediately
                if (m_ui.DblClicked(card) && !m_ui.Hot(connR) && !m_ui.Hot(editR) && !m_ui.Hot(delR)) {
                    NewDatabaseTab(p);
                    m_r.PopClip();
                    return;
                }
            }
        }
        m_r.PopClip();
    } else {
        // Grouped, clean connection profile editor form
        const float top = y;
        const float bottom = a.bottom - 66.0f * s;
        const float formW = std::min(right - x, 720.0f * s);
        const float contentH = (m_dbDraft.engine == db::Engine::SQLite ? 415.0f : 760.0f) * s;
        m_mainScroll = std::clamp(m_mainScroll, 0.0f, std::max(0.0f, contentH - (bottom - top)));
        if (m_ui.Hot(D2D1::RectF(x, top, right, bottom)) && m_in.wheel) {
            m_mainScroll = std::clamp(m_mainScroll - m_in.wheel * 48.0f * s, 0.0f, std::max(0.0f, contentH - (bottom - top)));
        }

        y -= m_mainScroll;
        {
        m_r.PushClip(D2D1::RectF(x, top, right, bottom));
        PointerMask mask(m_in, m_in.my < top || m_in.my > bottom || m_in.py < top || m_in.py > bottom);

        auto drawSection = [&](const wchar_t* title, float boxH, auto&& body) {
            const D2D1_RECT_F box = D2D1::RectF(x, y, x + formW, y + boxH);
            m_r.FillRound(box, 8.0f * s, theme::Surface);
            m_r.StrokeRound(box, 8.0f * s, theme::Border, 1.0f);
            m_r.Text(title, D2D1::RectF(box.left + 16.0f * s, box.top + 10.0f * s, box.right - 16.0f * s, box.top + 30.0f * s),
                     theme::AcHi(), 11.0f * s, Renderer::Align::Left, true);
            body(box.left + 16.0f * s, box.right - 16.0f * s, box.top + 36.0f * s);
            y += boxH + 12.0f * s;
        };

        auto fieldIn = [&](int id, float fx0, float fx1, float& fy, const wchar_t* label, std::wstring& value, bool secret = false, const wchar_t* hint = L"") {
            m_r.Text(label, D2D1::RectF(fx0, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
            fy += 20.0f * s;
            m_ui.Field(id, D2D1::RectF(fx0, fy, fx1, fy + 30.0f * s), value, hint, secret);
            fy += 38.0f * s;
        };

        auto timeoutRow = [&](float fx0, float fx1, float fy) {
            m_r.Text(TrText(L"Statement timeout in seconds (0 = no limit)", L"Sorgu zaman aşımı, saniye (0 = sınırsız)"),
                     D2D1::RectF(fx0, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
            m_ui.NumField(36316, D2D1::RectF(fx0, fy + 20.0f * s, fx0 + 130.0f * s, fy + 50.0f * s), m_dbDraft.queryTimeout, 0, 86400);
        };

        // Section 1: General (full-width engine selector prevents label collision)
        drawSection(TrText(L"GENERAL", L"GENEL"), 192.0f * s, [&](float fx0, float fx1, float fy) {
            fieldIn(36300, fx0, fx1, fy, TrText(L"Connection name", L"Bağlantı adı"), m_dbDraft.name, false, L"Production DB");
            m_r.Text(TrText(L"Database engine", L"Veritabanı motoru"), D2D1::RectF(fx0, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
            fy += 20.0f * s;
            const db::Engine choices[] = { db::Engine::SQLite, db::Engine::PostgreSQL, db::Engine::MySQL, db::Engine::SqlServer, db::Engine::Odbc };
            std::vector<std::wstring> engines;
            int engine = 4;
            for (int e = 0; e < 5; ++e) {
                engines.push_back(db::EngineName(choices[e]));
                if (choices[e] == m_dbDraft.engine) engine = e;
            }
            if (m_ui.Choice(36301, D2D1::RectF(fx0, fy, fx1, fy + 30.0f * s), engines, engine)) {
                m_dbDraft.engine = choices[engine];
                m_dbDraft.driver = db::DefaultDriver(m_dbDraft.engine, m_dbDrivers);
                m_dbDraft.dsn.clear();
                m_dbDraft.port = engine == 1 ? 5432 : engine == 2 ? 3306 : engine == 3 ? 1433 : engine == 4 ? 1521 : 0;
            }
            fy += 36.0f * s;
            m_r.Text((m_dbDraft.engine == db::Engine::Odbc || m_dbDraft.engine == db::Engine::Oracle)
                         ? TrText(L"Uses installed 64-bit ODBC driver / DSN", L"Kurulu 64 bit ODBC sürücüsü / DSN kullanır")
                         : TrText(L"Built-in statically linked native client · zero external drivers required",
                                  L"Gömülü statik yerel istemci · harici sürücü kurulumu gerektirmez"),
                     D2D1::RectF(fx0, fy, fx1, fy + 20.0f * s), theme::AcHi(), 11.5f * s);
        });

        if (m_dbDraft.engine != db::Engine::SQLite) {
            const bool external = m_dbDraft.engine == db::Engine::Odbc || m_dbDraft.engine == db::Engine::Oracle;
            const float secH = (external ? 310.0f : 230.0f) * s + (m_dbDraft.secretLocked ? 22.0f * s : 0.0f) + (m_dbDraft.engine == db::Engine::SqlServer ? 30.0f * s : 0.0f);
            drawSection(TrText(L"CONNECTION & AUTHENTICATION", L"BAĞLANTI VE KİMLİK DOĞRULAMA"), secH, [&](float fx0, float fx1, float fy) {
                const float portW = 110.0f * s;
                m_r.Text(TrText(L"Host", L"Sunucu"), D2D1::RectF(fx0, fy, fx1 - portW - 12.0f * s, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
                m_r.Text(L"Port", D2D1::RectF(fx1 - portW, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
                fy += 20.0f * s;
                m_ui.Field(36302, D2D1::RectF(fx0, fy, fx1 - portW - 12.0f * s, fy + 30.0f * s), m_dbDraft.host, L"localhost");
                m_ui.NumField(36303, D2D1::RectF(fx1 - portW, fy, fx1, fy + 30.0f * s), m_dbDraft.port, 0, 65535);
                fy += 38.0f * s;

                const float half = std::floor((fx1 - fx0 - 12.0f * s) * 0.5f);
                m_r.Text(m_dbDraft.engine == db::Engine::PostgreSQL
                             ? TrText(L"Database (optional · auto-detected)", L"Veritabanı (isteğe bağlı · otomatik)")
                             : TrText(L"Database", L"Veritabanı"),
                         D2D1::RectF(fx0, fy, fx0 + half, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
                m_r.Text(TrText(L"User", L"Kullanıcı"), D2D1::RectF(fx0 + half + 12.0f * s, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
                fy += 20.0f * s;
                m_ui.Field(36304, D2D1::RectF(fx0, fy, fx0 + half, fy + 30.0f * s), m_dbDraft.database,
                           m_dbDraft.engine == db::Engine::PostgreSQL ? TrText(L"user / postgres", L"kullanıcı / postgres") : L"");
                m_ui.Field(36305, D2D1::RectF(fx0 + half + 12.0f * s, fy, fx1, fy + 30.0f * s), m_dbDraft.user, L"postgres");
                fy += 38.0f * s;

                if (m_dbDraft.secretLocked) {
                    m_r.Text(TrText(L"Password must be re-entered on this account.", L"Bu hesapta parola yeniden girilmeli."),
                             D2D1::RectF(fx0, fy, fx1, fy + 20.0f * s), theme::Amber, 11.0f * s);
                    fy += 22.0f * s;
                }
                const auto before = m_dbDraft.password;
                fieldIn(36306, fx0, fx1, fy,
                        TrText(L"Password (encrypted locally)", L"Parola (yerel şifreli kayıt)"),
                        m_dbDraft.password, true);
                if (before != m_dbDraft.password) {
                    m_dbDraft.secretLocked = false;
                    m_dbDraft.protectedPassword.clear();
                }

                if (external) {
                    m_r.Text(TrText(L"64-bit ODBC driver", L"64 bit ODBC sürücüsü"), D2D1::RectF(fx0, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
                    fy += 20.0f * s;
                    if (m_ui.Button(36307, D2D1::RectF(fx0, fy, fx1, fy + 30.0f * s),
                                    m_dbDraft.driver.empty() ? TrText(L"Select installed driver", L"Kurulu sürücü seç") : m_dbDraft.driver)) {
                        m_dbDrivers = db::InstalledDrivers();
                        POINT pt{ (LONG)fx0, (LONG)(fy + 30.0f * s) };
                        ClientToScreen(m_hwnd, &pt);
                        int n = ShowListMenu(pt, m_dbDrivers);
                        if (n >= 0) m_dbDraft.driver = m_dbDrivers[n];
                        else if (m_dbDrivers.empty()) Toast(TrText(L"No 64-bit ODBC drivers installed.", L"Kurulu 64 bit ODBC sürücüsü yok."));
                    }
                    fy += 38.0f * s;
                    fieldIn(36308, fx0, fx1, fy, L"DSN (optional)", m_dbDraft.dsn);
                }
                if (m_dbDraft.engine == db::Engine::SqlServer) {
                    m_ui.Check(36309, D2D1::RectF(fx0, fy, fx1, fy + 26.0f * s), m_dbDraft.integrated,
                               TrText(L"Windows / Integrated authentication", L"Windows / Tümleşik kimlik doğrulaması"));
                }
            });

            int tlsMode = !m_dbDraft.encrypt ? 1 : (!m_dbDraft.requireTls ? 0 : (m_dbDraft.trustCertificate ? 2 : 3));
            const bool showCa = (tlsMode == 3 || !m_dbDraft.caFile.empty()) && !external;
            drawSection(TrText(L"SECURITY & OPTIONS", L"GÜVENLİK VE SEÇENEKLER"), (showCa ? 246.0f : 184.0f) * s, [&](float fx0, float fx1, float fy) {
                std::vector<std::wstring> tlsLabels{
                    TrText(L"TLS: Auto (Prefer)", L"TLS: Otomatik"),
                    TrText(L"TLS: Disabled", L"TLS: Kapalı"),
                    TrText(L"TLS: Require", L"TLS: Zorunlu"),
                    TrText(L"TLS: Verify CA", L"TLS: CA Doğrula")
                };
                m_r.Text(TrText(L"Transport security (TLS / SSL)", L"Bağlantı güvenliği (TLS / SSL)"), D2D1::RectF(fx0, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
                fy += 20.0f * s;
                if (m_ui.Choice(36310, D2D1::RectF(fx0, fy, fx1, fy + 30.0f * s), tlsLabels, tlsMode)) {
                    m_dbDraft.encrypt = (tlsMode != 1);
                    m_dbDraft.requireTls = (tlsMode == 2 || tlsMode == 3);
                    m_dbDraft.trustCertificate = (tlsMode == 2);
                }
                fy += 38.0f * s;
                if (showCa) {
                    m_r.Text(TrText(L"CA certificate PEM file (optional)", L"CA sertifikası PEM dosyası (isteğe bağlı)"),
                             D2D1::RectF(fx0, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
                    fy += 20.0f * s;
                    const float pickW = MeasureBtnW(m_r, TrText(L"Browse...", L"Gözat..."), s, 72.0f, 18.0f);
                    m_ui.Field(36314, D2D1::RectF(fx0, fy, fx1 - pickW - 8.0f * s, fy + 30.0f * s), m_dbDraft.caFile, L"/path/to/ca.pem");
                    if (m_ui.Button(36315, D2D1::RectF(fx1 - pickW, fy, fx1, fy + 30.0f * s), TrText(L"Browse...", L"Gözat..."))) {
                        const auto ca = PickDbFile(m_hwnd, false, L"PEM / CRT\0*.pem;*.crt;*.cer\0All files\0*.*\0", L"pem");
                        if (!ca.empty()) m_dbDraft.caFile = ca;
                    }
                    fy += 38.0f * s;
                }
                m_ui.Check(36313, D2D1::RectF(fx0, fy, fx1, fy + 26.0f * s), m_dbDraft.readOnly,
                           TrText(L"Read-only connection (blocks edits in UI)", L"Salt okunur bağlantı (düzenlemeyi engeller)"));
                timeoutRow(fx0, fx1, fy + 34.0f * s);
            });
        } else {
            drawSection(TrText(L"SQLITE STORAGE & OPTIONS", L"SQLITE DOSYASI VE SEÇENEKLER"), 190.0f * s, [&](float fx0, float fx1, float fy) {
                m_r.Text(TrText(L"Database file path (or :memory:)", L"Veritabanı dosya yolu (veya :memory:)"),
                         D2D1::RectF(fx0, fy, fx1, fy + 18.0f * s), theme::TextMuted, 11.0f * s);
                fy += 20.0f * s;
                const float pickW = MeasureBtnW(m_r, TrText(L"Browse...", L"Gözat..."), s, 72.0f, 18.0f);
                m_ui.Field(36312, D2D1::RectF(fx0, fy, fx1 - pickW - 8.0f * s, fy + 30.0f * s), m_dbDraft.database, L":memory:");
                if (m_ui.Button(36315, D2D1::RectF(fx1 - pickW, fy, fx1, fy + 30.0f * s), TrText(L"Browse...", L"Gözat..."))) {
                    const auto f = PickDbFile(m_hwnd, false, L"SQLite\0*.db;*.sqlite;*.sqlite3\0All files\0*.*\0", L"db");
                    if (!f.empty()) m_dbDraft.database = f;
                }
                fy += 38.0f * s;
                m_ui.Check(36313, D2D1::RectF(fx0, fy, fx1, fy + 26.0f * s), m_dbDraft.readOnly,
                           TrText(L"Read-only connection", L"Salt okunur bağlantı"));
                timeoutRow(fx0, fx1, fy + 34.0f * s);
            });
        }

        m_r.PopClip();
        } // end scrollable form PointerMask

        // Sticky footer bar
        const float footY = a.bottom - 52.0f * s;
        m_r.Line(x, footY - 8.0f * s, right, footY - 8.0f * s, theme::Border, 1.0f);

        auto save = [&](bool connect) {
            const bool external = m_dbDraft.engine == db::Engine::Odbc || m_dbDraft.engine == db::Engine::Oracle;
            if (m_dbDraft.name.empty() || (external && m_dbDraft.driver.empty() && m_dbDraft.dsn.empty())) {
                m_dbError = TrText(L"A connection name is required. Generic ODBC also needs a driver or DSN.",
                                   L"Bağlantı adı gerekli. Genel ODBC için ayrıca sürücü veya DSN seçilmeli.");
                return;
            }
            if (!external && m_dbDraft.engine != db::Engine::SQLite && (m_dbDraft.host.empty() || m_dbDraft.port < 1)) {
                m_dbError = TrText(L"Host and a valid port are required.", L"Sunucu ve geçerli bir port gerekli.");
                return;
            }
            auto profiles = m_dbProfiles;
            if (m_dbDraft.id.empty()) m_dbDraft.id = Inventory::NewId();
            bool found = false;
            for (auto& p : profiles) {
                if (p.id == m_dbDraft.id) { p = m_dbDraft; found = true; break; }
            }
            if (!found) profiles.push_back(m_dbDraft);
            if (!db::SaveProfiles(m_dataDir, profiles, m_dbError)) return;
            m_dbProfiles = std::move(profiles);
            m_dbEditing = false;
            m_mainScroll = 0;
            m_dbError.clear();
            m_ui.SetFocus(0);
            if (connect) NewDatabaseTab(m_dbDraft);
        };

        float fx = x;
        const std::wstring scLabel = TrText(L"Save & Connect", L"Kaydet ve Bağlan");
        const float scW = MeasureBtnW(m_r, scLabel, s, 128.0f, 24.0f);
        if (m_ui.Button(36320, D2D1::RectF(fx, footY, fx + scW, footY + 32.0f * s), scLabel, true)) { save(true); return; }
        fx += scW + 8.0f * s;

        const std::wstring sLabel = TrText(L"Save", L"Kaydet");
        const float sW = MeasureBtnW(m_r, sLabel, s, 76.0f, 24.0f);
        m_dbSaveBtn = D2D1::RectF(fx, footY, fx + sW, footY + 32.0f * s);
        if (m_ui.Button(36321, m_dbSaveBtn, sLabel)) { save(false); return; }
        fx += sW + 8.0f * s;

        const std::wstring cLabel = TrText(L"Cancel", L"Vazgeç");
        const float cW = MeasureBtnW(m_r, cLabel, s, 76.0f, 24.0f);
        if (m_ui.Button(36322, D2D1::RectF(fx, footY, fx + cW, footY + 32.0f * s), cLabel)) {
            m_dbEditing = false;
            m_mainScroll = 0;
            m_dbError.clear();
            m_ui.SetFocus(0);
            return;
        }

        if (!m_dbDraft.id.empty()) {
            const std::wstring dLabel = TrText(L"Delete profile", L"Profili sil");
            const float dW = MeasureBtnW(m_r, dLabel, s, 108.0f, 22.0f);
            if (m_ui.Button(36323, D2D1::RectF(right - dW, footY, right, footY + 32.0f * s), dLabel, false, true)) {
                if (MessageBoxW(m_hwnd,
                                TrText(L"Delete the saved connection profile? Open connections stay open.", L"Kayıtlı bağlantı profili silinsin mi? Açık bağlantılar açık kalır."),
                                L"FullTerminal", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
                    auto profiles = m_dbProfiles;
                    std::erase_if(profiles, [&](const auto& p) { return p.id == m_dbDraft.id; });
                    if (db::SaveProfiles(m_dataDir, profiles, m_dbError)) {
                        m_dbProfiles = std::move(profiles);
                        m_dbEditing = false;
                        m_mainScroll = 0;
                    }
                }
                return;
            }
        }
    }

    if (!m_dbError.empty()) {
        m_r.Text(m_dbError, D2D1::RectF(x, a.bottom - 86.0f * s, right, a.bottom - 62.0f * s), theme::Red, 11.5f * s);
    }
}

std::wstring MainWindow::DatabaseSql(const db::Session& session, const db::Document& d, DbRun scope) const {
    if (scope != DbRun::All) {
        auto text = m_ui.SelectedText(d.editorId, d.sql);
        if (text.find_first_not_of(L" \t\r\n") != std::wstring::npos) return text;
        if (scope == DbRun::Statement) {
            const auto range = db::StatementAt(d.sql, m_ui.CaretAt(d.editorId, d.sql), FlavorOf(session.Connection().engine));
            if (range.length) return d.sql.substr(range.start, range.length);
        }
    }
    return d.sql;
}

void MainWindow::DatabaseExecute(DbRun scope) {
    auto* tab = Active();
    if (!tab || !tab->Database()) return;
    auto& session = *tab->Database();
    auto* d = session.Active();
    if (!d || session.busy) return;
    m_dirty = true;
    if (session.state != db::State::Connected) {
        Toast(TrText(L"Connect to the database first", L"Önce veritabanına bağlanın"));
        return;
    }
    if (d->tableView) {
        session.RefreshTable(d->id);
        return;
    }
    const auto sql = DatabaseSql(session, *d, scope);
    if (db::SqlChangesEveryRow(sql, FlavorOf(session.Connection().engine)) &&
        MessageBoxW(m_hwnd,
                    TrText(L"This UPDATE or DELETE has no WHERE clause and changes every row of the table. Run it anyway?",
                           L"Bu UPDATE veya DELETE ifadesinde WHERE yok; tablodaki tüm satırları değiştirir. Yine de çalıştırılsın mı?"),
                    L"FullTerminal", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
        return;
    }
    session.Execute(d->id, sql);
    m_ui.FocusArea(d->editorId);
}

void MainWindow::DatabaseExport(db::Session& session, db::Document& d, db::ExportFormat format) {
    std::wstring sql;
    if (!d.tableView) {
        // Tam aktarim sorguyu yeniden calistirir; yalniz okuyan tek ifade icin guvenlidir.
        sql = DatabaseSql(session, d, DbRun::Statement);
        if (!db::SqlReadsOnly(sql, FlavorOf(session.Connection().engine))) {
            Toast(TrText(L"Full export needs a single read-only statement (select it or put the caret in it)",
                         L"Tam aktarım için tek bir okuma sorgusu gerekir (seçin veya imleci içine koyun)"));
            return;
        }
    }
    const wchar_t* filter = format == db::ExportFormat::Csv ? L"CSV\0*.csv\0" : format == db::ExportFormat::Json ? L"JSON\0*.json\0" : L"SQL\0*.sql\0";
    const std::wstring extension = db::ExportExtension(format);
    const auto path = PickDbFile(m_hwnd, true, filter, extension.c_str(), (FileStem(d.name) + L"." + extension).c_str());
    if (path.empty()) return;
    if (!session.Export(d.id, path, format, sql)) Toast(TrText(L"Export could not be started", L"Dışa aktarma başlatılamadı"));
    m_dirty = true;
}

void MainWindow::ApplyDatabaseFilter(db::Session& session, db::Document& d) {
    if (session.busy || session.state != db::State::Connected) return;
    if (d.draftColumn < 0 && !d.draftFilter.empty()) {
        Toast(TrText(L"Choose the column to filter first", L"Önce filtrelenecek sütunu seçin"));
        return;
    }
    const bool needsText = db::FilterNeedsValue(d.draftOp) && d.draftOp != db::FilterOp::Equals && d.draftOp != db::FilterOp::NotEquals;
    d.filterColumn = needsText && d.draftFilter.empty() ? -1 : d.draftColumn;
    d.filterOp = d.draftOp;
    d.filter = d.draftFilter;
    d.offset = 0;
    d.scrollRow = 0;
    d.selectedRow = -1;
    d.totalRows = -1;
    session.LoadTable(d.id);
}

void MainWindow::DatabaseFile(bool save) {
    auto* tab = Active();
    if (!tab || !tab->Database()) return;
    auto& session = *tab->Database();
    auto* d = session.Active();
    if (!d) return;
    const auto file = PickDbFile(m_hwnd, save, L"SQL scripts\0*.sql\0All files\0*.*\0", L"sql", save ? L"query.sql" : L"");
    if (file.empty()) return;
    if (save) {
        if (WriteDbFile(file, d->sql)) {
            d->savedSql = d->sql;
            Toast(TrText(L"SQL saved", L"SQL kaydedildi"));
        } else {
            Toast(TrText(L"Could not save SQL file", L"SQL dosyası kaydedilemedi"));
        }
    } else {
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        if (ec || size > 1024 * 1024) {
            Toast(TrText(L"SQL file could not be read (maximum 1 MiB).", L"SQL dosyası okunamadı (en fazla 1 MiB)."));
            return;
        }
        std::ifstream f(std::filesystem::path(file), std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(f)), {});
        if (bytes.starts_with("\xEF\xBB\xBF")) bytes.erase(0, 3);
        session.NewEditor(Utf8ToWide(bytes));
        m_ui.SetFocus(0);
    }
}

bool MainWindow::DatabaseKey(WPARAM key, bool ctrl, bool shift) {
    if (m_view != View::Terminal || !Active() || !Active()->Database()) return false;
    auto& s = *Active()->Database();
    auto* d = s.Active();
    if (!d) return false;

    if (d->editing) {
        if (key == VK_ESCAPE) {
            d->editing = false;
            m_ui.SetFocus(0);
            return true;
        }
        return false;
    }
    if (d->inspecting) {
        if (key == VK_ESCAPE) {
            d->inspecting = false;
            m_ui.SetFocus(0);
            return true;
        }
        return false;
    }
    if (d->inlineEditing) {
        if (key == VK_RETURN) {
            CommitInlineCellEdit(s, *d, 0);
            return true;
        }
        if (key == VK_ESCAPE) {
            d->inlineEditing = false;
            m_ui.SetFocus(0);
            return true;
        }
        if (key == VK_TAB) {
            CommitInlineCellEdit(s, *d, shift ? -1 : 1);
            return true;
        }
        return false;
    }

    // Pressing Enter inside the inline table filter field applies the filter immediately
    if (key == VK_RETURN && m_ui.Focus() == 37290 && d->tableView) {
        ApplyDatabaseFilter(s, *d);
        return true;
    }

    // F5: secim ya da tum betik · Ctrl+Enter: secim ya da imlecteki ifade · Ctrl+Shift+Enter: her zaman tumu
    if ((ctrl && key == VK_RETURN) || key == VK_F5) {
        DatabaseExecute(key == VK_F5 ? DbRun::Selection : shift ? DbRun::All : DbRun::Statement);
        return true;
    }
    if (key == VK_ESCAPE && s.busy) {
        s.Cancel();
        return true;
    }
    if (ctrl && !shift && key == 'S') { DatabaseFile(true); return true; }
    if (ctrl && !shift && key == 'O') { DatabaseFile(false); return true; }
    if (ctrl && !shift && key == 'N') { s.NewEditor(); m_ui.SetFocus(0); return true; }

    // Grid keyboard navigation when no text field/editor has focus
    if (!m_ui.WantsKeyboard() && !d->structure && !d->chart && !d->result.sets.empty()) {
        const size_t setIdx = std::min(d->resultIndex, d->result.sets.size() - 1);
        const auto& set = d->result.sets[setIdx];
        if (!set.rows.empty() && !set.columns.empty()) {
            if (key == VK_UP || key == VK_DOWN || key == VK_LEFT || key == VK_RIGHT ||
                key == VK_PRIOR || key == VK_NEXT || key == VK_HOME || key == VK_END) {
                const float scale = m_lay.scale;
                const float rowH = 26.0f * scale;
                const float gridH = std::max(rowH, m_dbGrid.bottom - m_dbGrid.top - 38.0f * scale);
                const int visRows = std::max(1, (int)(gridH / rowH));
                const int lastRow = (int)set.rows.size() - 1, lastCol = (int)set.columns.size() - 1;
                int r = std::clamp(d->selectedRow, 0, lastRow);
                int c = std::clamp(d->selectedColumn, 0, lastCol);
                switch (key) {
                case VK_UP:    r = ctrl ? 0 : r - 1; break;
                case VK_DOWN:  r = ctrl ? lastRow : r + 1; break;
                case VK_LEFT:  c = c - 1; break;
                case VK_RIGHT: c = c + 1; break;
                case VK_PRIOR: r -= std::max(1, visRows - 1); break;
                case VK_NEXT:  r += std::max(1, visRows - 1); break;
                case VK_HOME:  c = 0; if (ctrl) r = 0; break;
                default:       c = lastCol; if (ctrl) r = lastRow; break;
                }
                r = std::clamp(r, 0, lastRow);
                c = std::clamp(c, 0, lastCol);
                d->selectedRow = r;
                d->selectedColumn = c;
                if (r < d->scrollRow) d->scrollRow = r;
                if (r >= d->scrollRow + visRows) d->scrollRow = r - visRows + 1;
                if (c < (int)d->colWidths.size()) {
                    float left = 0.0f;
                    for (int i = 0; i < c; ++i) left += d->colWidths[i] * scale;
                    const float right = left + d->colWidths[c] * scale;
                    const float view = std::max(1.0f, m_dbGrid.right - m_dbGrid.left - 60.0f * scale);
                    if (right > d->scrollX + view) d->scrollX = right - view;
                    if (left < d->scrollX) d->scrollX = left;
                }
                return true;
            }
            if ((key == VK_F2 || key == VK_RETURN) && !ctrl && !shift && d->selectedRow >= 0) {
                const int c = std::clamp(d->selectedColumn, 0, (int)set.columns.size() - 1);
                if (!BeginInlineCellEdit(s, *d, d->selectedRow, c)) {
                    d->inspecting = true;
                    d->inspectRow = d->selectedRow;
                    d->inspectCol = c;
                    d->inspectScroll = 0;
                }
                return true;
            }
            if (ctrl && !shift && key == 'C' && d->selectedRow >= 0 && d->selectedRow < (int)set.rows.size()) {
                const int c = std::clamp(d->selectedColumn, 0, (int)set.columns.size() - 1);
                const auto val = (c < (int)set.rows[d->selectedRow].size())
                    ? set.rows[d->selectedRow][c].text.value_or(L"NULL")
                    : L"";
                ClipboardSetText(m_hwnd, val);
                Toast(TrText(L"Cell copied", L"Hücre kopyalandı"));
                return true;
            }
            if (key == VK_DELETE && d->tableView && !s.busy && s.state == db::State::Connected &&
                !s.Connection().readOnly && d->selectedRow >= 0) {
                if (MessageBoxW(m_hwnd,
                                TrText(L"Delete the selected row?", L"Seçilen satır silinsin mi?"),
                                L"FullTerminal", MB_OKCANCEL | MB_ICONWARNING) == IDOK) {
                    d->editRow = set.rows[d->selectedRow];
                    d->include.assign(d->tableColumns.size(), true);
                    d->inserting = false;
                    std::wstring err;
                    if (!s.SaveRow(d->id, true, err)) Toast(err);
                }
                return true;
            }
        }
    }
    return false;
}

void MainWindow::DrawDatabaseWorkspace(const D2D1_RECT_F& a, db::Session& session) {
    const float s = m_lay.scale;
    const float pad = 8.0f * s;
    const auto& p = session.Connection();
    m_r.Fill(a, theme::Base);
    m_r.PushClip(a);

    auto* d = session.Active();
    const bool modal = d && (d->editing || d->inspecting);
    {
    PointerMask modalMask(m_in, modal);

    // Clear active drag when mouse button released
    if (!m_in.down) {
        m_dbDrag = DbDragKind::None;
        m_dbDragCol = -1;
    }

    const float x = a.left + pad;
    const float right = a.right - pad;
    const float headerH = 38.0f * s;
    const D2D1_RECT_F hdrR = D2D1::RectF(x, a.top + 4.0f * s, right, a.top + 4.0f * s + headerH);
    m_r.FillRound(hdrR, 6.0f * s, theme::Surface);
    m_r.StrokeRound(hdrR, 6.0f * s, theme::Border, 1.0f);

    const bool idle = !session.busy;
    const bool online = idle && session.state == db::State::Connected;
    const std::wstring activeDb = p.database.empty() ? TrText(L"(default)", L"(varsayılan)") : p.database;
    const float btnH = 26.0f * s;
    const float btnY = hdrR.top + (headerH - btnH) * 0.5f;

    // Right-aligned session & transaction action clusters inside workspace header
    float rx = hdrR.right - 8.0f * s;
    auto pushRightBtn = [&](int id, const std::wstring& lbl, float minW, bool primary = false, bool enabled = true, bool danger = false) -> bool {
        const float w = MeasureBtnW(m_r, lbl, s, minW, 18.0f);
        const D2D1_RECT_F r = D2D1::RectF(rx - w, btnY, rx, btnY + btnH);
        rx -= w + 5.0f * s;
        return m_ui.Button(id, r, lbl, primary, danger, enabled);
    };

    const std::wstring connLbl = (session.state == db::State::Connected)
        ? TrText(L"Disconnect", L"Kes")
        : TrText(L"Connect", L"Bağlan");
    if (pushRightBtn(36500, connLbl, 64.0f, session.state != db::State::Connected, idle)) {
        if (session.state == db::State::Connected) {
            if (!session.transaction ||
                MessageBoxW(m_hwnd,
                            TrText(L"Rollback pending transaction and disconnect?", L"Bekleyen işlem geri alınıp bağlantı kesilsin mi?"),
                            L"FullTerminal", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
                db::Request r;
                r.action = db::Action::Disconnect;
                session.Submit(r);
            }
        } else {
            session.Connect();
        }
    }
    if (pushRightBtn(36502, L"+ SQL", 58.0f, true)) {
        session.NewEditor();
        m_ui.SetFocus(0);
        m_r.PopClip();
        return;
    }
    if (pushRightBtn(36501, L"↻", 28.0f, false, online)) {
        session.RefreshCatalog();
    }

    // Divider before transaction controls
    rx -= 3.0f * s;
    m_r.Line(rx, btnY + 3.0f * s, rx, btnY + btnH - 3.0f * s, theme::Border, 1.0f);
    rx -= 6.0f * s;

    if (!session.autoCommit || session.transaction) {
        if (pushRightBtn(36506, TrText(L"Rollback", L"Geri Al"), 68.0f, false, online && session.transaction, true)) {
            db::Request r;
            r.action = db::Action::Rollback;
            session.Submit(r);
        }
        if (pushRightBtn(36505, L"Commit", 64.0f, false, online && session.transaction)) {
            db::Request r;
            r.action = db::Action::Commit;
            session.Submit(r);
        }
    }
    const std::wstring acLbl = session.autoCommit
        ? TrText(L"Auto-commit", L"Auto-commit")
        : TrText(L"Manual TX", L"Manuel TX");
    if (pushRightBtn(36504, acLbl, 84.0f, !session.autoCommit, online)) {
        db::Request r;
        r.action = db::Action::AutoCommit;
        r.flag = !session.autoCommit;
        session.Submit(r);
    }

    // Left cluster inside workspace header: status dot + engine pill + name + DB switcher pill + busy stop
    float lx = hdrR.left + 12.0f * s;
    const uint32_t stCol = DbStatusColor(session);
    m_r.Disc(lx + 4.0f * s, hdrR.top + headerH * 0.5f, 4.2f * s, stCol);
    lx += 14.0f * s;

    const std::wstring engTag = EngineShortTag(p.engine);
    const float engW = std::max(28.0f * s, std::ceil(m_r.MeasureText(engTag, 9.5f * s, true) + 12.0f * s));
    const D2D1_RECT_F engR = D2D1::RectF(lx, hdrR.top + 10.0f * s, lx + engW, hdrR.bottom - 10.0f * s);
    DrawPillBadge(m_r, engR, engTag, EngineAccent(p.engine), s, true);
    lx = engR.right + 8.0f * s;

    if (session.busy) {
        const std::wstring stopLbl = TrText(L"Stop", L"Durdur");
        const float stopW = MeasureBtnW(m_r, stopLbl, s, 50.0f, 16.0f);
        if (rx - stopW - 8.0f * s > lx + 80.0f * s) {
            if (m_ui.Button(36503, D2D1::RectF(rx - stopW, btnY, rx, btnY + btnH), stopLbl, false, true, true)) {
                session.Cancel();
            }
            rx -= stopW + 6.0f * s;
            const std::wstring busyTxt = session.Exporting()
                ? TrText(L"Exported ", L"Aktarılan ") + GroupDigits(session.Exporting()->rows) + TrText(L" rows", L" satır")
                : std::wstring(DbStatus(session));
            const float busyW = std::ceil(m_r.MeasureText(busyTxt, 10.5f * s, true) + 14.0f * s);
            if (rx - busyW > lx + 60.0f * s) {
                DrawPillBadge(m_r, D2D1::RectF(rx - busyW, hdrR.top + 9.0f * s, rx, hdrR.bottom - 9.0f * s), busyTxt, theme::Amber, s, true);
                rx -= busyW + 8.0f * s;
            }
        }
    }

    // Active database switcher pill (non-SQLite)
    if (p.engine != db::Engine::SQLite && rx - lx > 200.0f * s) {
        const std::wstring dbBtnLbl = Trunc(activeDb, 16) + L" ▾";
        const float dbBtnW = std::min(155.0f * s, MeasureBtnW(m_r, dbBtnLbl, s, 60.0f, 18.0f));
        const D2D1_RECT_F dbPill = D2D1::RectF(rx - dbBtnW, btnY, rx, btnY + btnH);
        if (m_ui.Button(36510, dbPill, dbBtnLbl, false, false, online && !session.databases.empty())) {
            std::vector<std::wstring> menu = session.databases;
            POINT pt{ (LONG)dbPill.left, (LONG)dbPill.bottom };
            ClientToScreen(m_hwnd, &pt);
            const int picked = ShowListMenu(pt, menu);
            if (picked >= 0 && picked < (int)menu.size() && menu[picked] != p.database) {
                if (!session.transaction ||
                    MessageBoxW(m_hwnd,
                                TrText(L"Rollback pending transaction and switch database?", L"Bekleyen işlem geri alınıp veritabanı değiştirilsin mi?"),
                                L"FullTerminal", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
                    session.SwitchDatabase(menu[picked]);
                    SaveSession();
                    m_ui.SetFocus(0);
                    m_r.PopClip();
                    return;
                }
            }
            m_r.PopClip();
            return;
        }
        rx = dbPill.left - 8.0f * s;
    }

    const std::wstring ep = (p.engine == db::Engine::SQLite)
        ? p.name + L"  ·  " + activeDb
        : p.name + L"  ·  " + p.host + L":" + std::to_wstring(p.port);
    if (rx > lx + 20.0f * s) {
        const D2D1_RECT_F titleR = D2D1::RectF(lx, hdrR.top, rx - 6.0f * s, hdrR.bottom);
        m_r.PushClip(titleR);
        m_r.Text(ElideTail(m_r, ep, titleR.right - titleR.left, 12.5f * s, true),
                 titleR, theme::TextHi, 12.5f * s, Renderer::Align::Left, true);
        m_r.PopClip();
    }

    float y = hdrR.bottom + 7.0f * s;
    const bool hasBanner = !session.error.empty() || !session.notice.empty();
    const float messageH = hasBanner ? 34.0f * s : 0.0f;
    const float bottom = a.bottom - pad - messageH;

    // Resizable & collapsible Left Explorer
    const float maxExpLogical = std::max(180.0f, std::min(400.0f, (right - x) * 0.45f / s));
    session.explorerWidth = std::clamp(session.explorerWidth, 175.0f, maxExpLogical);
    const float explorerW = session.explorerCollapsed ? 30.0f * s : std::floor(session.explorerWidth * s);
    const float split = x + explorerW;
    const D2D1_RECT_F splitBar = D2D1::RectF(split, y, split + 5.0f * s, bottom);

    if (!session.explorerCollapsed) {
        if (m_dbDrag == DbDragKind::ExplorerSplit) {
            session.explorerWidth = std::clamp((m_in.mx - x) / s, 175.0f, maxExpLogical);
        } else if (m_ui.DblClicked(splitBar)) {
            session.explorerWidth = 236.0f;
        } else if (m_ui.Hot(splitBar) && m_in.down && m_ui.PressIn(splitBar)) {
            m_dbDrag = DbDragKind::ExplorerSplit;
        }
    }

    m_dbExplorer = D2D1::RectF(x, y, split, bottom);
    m_r.FillRound(m_dbExplorer, 6.0f * s, theme::Surface);
    m_r.StrokeRound(m_dbExplorer, 6.0f * s, theme::Border, 1.0f);

    if (session.explorerCollapsed) {
        if (m_ui.Button(36609, D2D1::RectF(x + 3.0f * s, y + 4.0f * s, split - 3.0f * s, y + 28.0f * s), L"▸", false, false, true)) {
            session.explorerCollapsed = false;
        }
        m_r.Text(L"DB", D2D1::RectF(x, y + 36.0f * s, split, y + 58.0f * s), theme::TextMuted, 10.0f * s, Renderer::Align::Center, true);
    } else {
        // Explorer header + collapse button
        const D2D1_RECT_F expHdr = D2D1::RectF(x + 8.0f * s, y + 6.0f * s, split - 6.0f * s, y + 28.0f * s);
        const std::wstring expTitle = std::wstring(TrText(L"EXPLORER", L"GEZGİN")) +
            (session.tables.empty() ? L"" : L" (" + std::to_wstring(session.tables.size()) + L")");
        m_r.PushClip(D2D1::RectF(expHdr.left, expHdr.top, expHdr.right - 26.0f * s, expHdr.bottom));
        m_r.Text(expTitle, D2D1::RectF(expHdr.left, expHdr.top, expHdr.right - 26.0f * s, expHdr.bottom),
                 theme::TextMuted, 10.0f * s, Renderer::Align::Left, true);
        m_r.PopClip();
        if (m_ui.Button(36609, D2D1::RectF(expHdr.right - 24.0f * s, expHdr.top, expHdr.right, expHdr.top + 22.0f * s), L"◂")) {
            session.explorerCollapsed = true;
            m_r.PopClip();
            return;
        }

        float ey = y + 32.0f * s;
        const float clearW = session.search.empty() ? 0.0f : 24.0f * s;
        m_ui.Field(36600, D2D1::RectF(x + 6.0f * s, ey, split - 6.0f * s - (clearW > 0 ? clearW + 3.0f * s : 0.0f), ey + 26.0f * s),
                   session.search, TrText(L"Filter tables / DBs...", L"Tablo / DB ara..."));
        if (clearW > 0) {
            if (m_ui.Button(36608, D2D1::RectF(split - 6.0f * s - clearW, ey, split - 6.0f * s, ey + 26.0f * s), L"×")) {
                session.search.clear();
                session.explorerScroll = 0;
            }
        }
        ey += 31.0f * s;

        if (p.engine != db::Engine::SQLite) {
            const std::wstring dbCount = session.databases.empty() ? L"" : L" (" + std::to_wstring(session.databases.size()) + L")";
            const std::wstring dbBtn = (session.showDatabases ? L"▾ " : L"▸ ") + Trunc(activeDb, 14) + dbCount;
            if (m_ui.Button(36601, D2D1::RectF(x + 6.0f * s, ey, split - 6.0f * s, ey + 24.0f * s), dbBtn, session.showDatabases, false, !session.databases.empty() || online)) {
                session.showDatabases = !session.showDatabases;
                session.explorerScroll = 0;
            }
            ey += 28.0f * s;
        }
        if (session.state == db::State::Connected && !session.schemas.empty()) {
            const std::wstring schLabel = std::wstring(TrText(L"Schema: ", L"Şema: ")) +
                (session.schemaFilter.empty() ? std::wstring(TrText(L"All", L"Tümü")) + L" (" + std::to_wstring(session.schemas.size()) + L")" : Trunc(session.schemaFilter, 14));
            if (m_ui.Button(36602, D2D1::RectF(x + 6.0f * s, ey, split - 6.0f * s, ey + 24.0f * s), schLabel, false, false, online)) {
                std::vector<std::wstring> menu{ TrText(L"All schemas", L"Tüm şemalar") };
                for (const auto& sc : session.schemas) menu.push_back(sc);
                POINT pt{ (LONG)(x + 6.0f * s), (LONG)(ey + 24.0f * s) };
                ClientToScreen(m_hwnd, &pt);
                const int picked = ShowListMenu(pt, menu);
                if (picked == 0) { session.schemaFilter.clear(); session.explorerScroll = 0; }
                else if (picked > 0 && picked - 1 < (int)session.schemas.size()) {
                    session.schemaFilter = session.schemas[picked - 1];
                    session.explorerScroll = 0;
                }
                m_r.PopClip();
                return;
            }
            ey += 28.0f * s;
        }

        if (session.state == db::State::Connecting || (session.busy && session.tables.empty() && session.schemas.empty())) {
            m_r.Text(TrText(L"Connecting & loading catalog...", L"Bağlanılıyor ve şemalar yükleniyor..."),
                     D2D1::RectF(x + 10.0f * s, ey + 6.0f * s, split - 10.0f * s, bottom - 8.0f * s),
                     theme::Amber, 11.0f * s, Renderer::Align::Left, false, false, 1.0f, true);
        } else if (session.state != db::State::Connected) {
            const std::wstring why = session.error.empty()
                ? TrText(L"Not connected. Click Connect above to browse databases and tables.",
                         L"Bağlı değil. Veritabanı ve tabloları görmek için yukarıdan Bağlan'a tıklayın.")
                : (std::wstring(TrText(L"Connection failed:\n", L"Bağlantı hatası:\n")) + session.error);
            m_r.Text(why, D2D1::RectF(x + 10.0f * s, ey + 6.0f * s, split - 10.0f * s, std::min(bottom - 40.0f * s, ey + 170.0f * s)),
                     session.error.empty() ? theme::TextMuted : theme::Red, 10.5f * s, Renderer::Align::Left, false, false, 1.0f, true);
            if (idle && m_ui.Button(36605, D2D1::RectF(x + 10.0f * s, std::min(bottom - 36.0f * s, ey + 176.0f * s), split - 10.0f * s, std::min(bottom - 8.0f * s, ey + 206.0f * s)),
                                    TrText(L"Reconnect", L"Yeniden Bağlan"), true)) {
                session.Connect();
            }
        } else {
            using ItemKind = db::ExplorerItem::Kind;
            const auto& items = session.Explorer();
            const float rowStep = 26.0f * s;
            const int rows = std::max(1, (int)((bottom - ey - 6.0f * s) / rowStep));
            session.explorerScroll = std::clamp(session.explorerScroll, 0, std::max(0, (int)items.size() - rows));
            if (m_ui.Hot(m_dbExplorer) && m_in.wheel) {
                session.explorerScroll = std::clamp(session.explorerScroll - m_in.wheel * 3, 0, std::max(0, (int)items.size() - rows));
            }
            m_r.PushClip(D2D1::RectF(x + 2.0f * s, ey, split - 2.0f * s, bottom - 4.0f * s));
            float ry = ey;
            for (int n = session.explorerScroll; n < (int)items.size() && ry < bottom - 4.0f * s; ++n) {
                const auto& it = items[n];
                const int baseId = 36700 + (n - session.explorerScroll) * 2;
                if (it.kind == ItemKind::Section) {
                    m_r.Text(std::wstring(TrText(L"DATABASES", L"VERİTABANLARI")) + L" (" + std::to_wstring(it.count) + L")",
                             D2D1::RectF(x + 8.0f * s, ry + 3.0f * s, split - 8.0f * s, ry + 20.0f * s),
                             theme::TextMuted, 9.5f * s, Renderer::Align::Left, true);
                    ry += 22.0f * s;
                } else if (it.kind == ItemKind::Database) {
                    const float plusW = it.active ? 0.0f : 22.0f * s;
                    const D2D1_RECT_F rr = D2D1::RectF(x + 4.0f * s, ry, split - 4.0f * s - (plusW > 0 ? plusW + 3.0f * s : 0.0f), ry + 24.0f * s);
                    if (m_ui.Row(baseId, rr, it.active) && online && !it.active) {
                        if (!session.transaction ||
                            MessageBoxW(m_hwnd,
                                        TrText(L"Rollback pending transaction and switch database?", L"Bekleyen işlem geri alınıp veritabanı değiştirilsin mi?"),
                                        L"FullTerminal", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
                            session.SwitchDatabase(it.title);
                            SaveSession();
                            m_ui.SetFocus(0);
                            m_r.PopClip();
                            m_r.PopClip();
                            return;
                        }
                    }
                    const D2D1_RECT_F lblR = D2D1::RectF(rr.left + 6.0f * s, ry, rr.right - 40.0f * s, ry + 24.0f * s);
                    m_r.PushClip(lblR);
                    m_r.Text((it.active ? L"● " : L"○ ") + ElideTail(m_r, it.title, std::max(10.0f, lblR.right - lblR.left - 14.0f * s), 10.5f * s, it.active),
                             lblR, it.active ? theme::AcHi() : theme::Text, 10.5f * s, Renderer::Align::Left, it.active);
                    m_r.PopClip();
                    m_r.Text(it.active ? TrText(L"active", L"aktif") : TrText(L"switch", L"geç"), D2D1::RectF(rr.right - 38.0f * s, ry, rr.right - 4.0f * s, ry + 24.0f * s),
                             it.active ? theme::AcHi() : theme::TextDim, 9.0f * s, Renderer::Align::Right);
                    if (!it.active && m_ui.Button(baseId + 1, D2D1::RectF(split - 4.0f * s - plusW, ry + 1.0f * s, split - 4.0f * s, ry + 23.0f * s), L"+", false, false, online)) {
                        auto copy = p;
                        copy.database = it.title;
                        const auto basePos = p.name.find(L" / ");
                        copy.name = (basePos == std::wstring::npos ? p.name : p.name.substr(0, basePos)) + L" / " + copy.database;
                        NewDatabaseTab(copy);
                        m_r.PopClip();
                        m_r.PopClip();
                        return;
                    }
                    ry += 25.0f * s;
                } else if (it.kind == ItemKind::Schema) {
                    const D2D1_RECT_F rr = D2D1::RectF(x + 4.0f * s, ry, split - 4.0f * s, ry + 24.0f * s);
                    m_r.FillRound(rr, 4.0f * s, theme::Elevated);
                    if (m_ui.Clicked(rr)) {
                        auto found = std::find(session.collapsedSchemas.begin(), session.collapsedSchemas.end(), it.title);
                        if (found == session.collapsedSchemas.end()) session.collapsedSchemas.push_back(it.title);
                        else session.collapsedSchemas.erase(found);
                    }
                    const D2D1_RECT_F sLblR = D2D1::RectF(rr.left + 6.0f * s, ry, rr.right - 32.0f * s, ry + 24.0f * s);
                    m_r.PushClip(sLblR);
                    m_r.Text((it.expanded ? L"▾ " : L"▸ ") + ElideTail(m_r, it.title, std::max(10.0f, sLblR.right - sLblR.left - 14.0f * s), 10.5f * s, true),
                             sLblR, theme::TextHi, 10.5f * s, Renderer::Align::Left, true);
                    m_r.PopClip();
                    m_r.Text(std::to_wstring(it.count), D2D1::RectF(rr.right - 32.0f * s, ry, rr.right - 6.0f * s, ry + 24.0f * s),
                             theme::TextMuted, 9.5f * s, Renderer::Align::Right);
                    ry += 26.0f * s;
                } else if (it.kind == ItemKind::Note) {
                    m_r.Text(TrText(L"(no tables)", L"(tablo yok)"), D2D1::RectF(x + 14.0f * s, ry, split - 8.0f * s, ry + 22.0f * s), theme::TextDim, 9.5f * s);
                    ry += 22.0f * s;
                } else if (it.kind == ItemKind::Table) {
                    if (it.index >= session.tables.size()) break;
                    const auto& t = session.tables[it.index];
                    const D2D1_RECT_F rr = D2D1::RectF(x + 4.0f * s, ry, split - 4.0f * s, ry + 25.0f * s);
                    const bool selected = d && d->tableView && d->table == t;
                    if (m_ui.Row(baseId, rr, selected) && online) {
                        session.OpenTable(t);
                        m_ui.SetFocus(0);
                        m_r.PopClip();
                        m_r.PopClip();
                        return;
                    }
                    if (m_ui.RClicked(rr)) {
                        std::vector<std::wstring> menu{
                            TrText(L"Open Table", L"Tabloyu Aç"),
                            TrText(L"View Structure", L"Yapıyı Göster"),
                            TrText(L"View DDL", L"DDL Göster"),
                            TrText(L"New SELECT Query", L"Yeni SELECT Sorgusu"),
                            TrText(L"Copy Table Name", L"Tablo Adını Kopyala")
                        };
                        POINT pt{ (LONG)m_in.mx, (LONG)m_in.my };
                        ClientToScreen(m_hwnd, &pt);
                        const int picked = ShowListMenu(pt, menu);
                        if (picked >= 0 && picked <= 2) {
                            const uint64_t tid = session.OpenTable(t);
                            if (auto* td = session.Find(tid)) {
                                td->structure = picked > 0;
                                td->structureTab = picked == 2 ? 3 : 0;
                                td->chart = false;
                            }
                            m_ui.SetFocus(0);
                        } else if (picked == 3) {
                            session.NewEditor(L"SELECT * FROM " + db::QualifiedName(p.engine, t) + L";");
                            m_ui.SetFocus(0);
                        } else if (picked == 4) {
                            ClipboardSetText(m_hwnd, db::QualifiedName(p.engine, t));
                            Toast(TrText(L"Table name copied", L"Tablo adı kopyalandı"));
                        }
                        m_r.PopClip();
                        m_r.PopClip();
                        return;
                    }
                    const std::wstring tLower = LowerStr(t.type);
                    const bool isView = tLower.find(L"view") != std::wstring::npos;
                    const bool isMat = tLower.find(L"materialized") != std::wstring::npos || tLower == L"matview";
                    const bool isPart = tLower.find(L"partition") != std::wstring::npos;
                    const wchar_t* badge = isMat ? L"MV" : (isView ? L"VW" : (isPart ? L"PT" : L"TBL"));
                    const uint32_t bCol = isMat ? theme::Amber : (isView ? theme::Violet : (isPart ? 0x5A9CE8 : theme::Ac()));
                    const float badgeW = 26.0f * s;
                    const D2D1_RECT_F bR = D2D1::RectF(rr.left + 8.0f * s, ry + 5.0f * s, rr.left + 8.0f * s + badgeW, ry + 20.0f * s);
                    DrawPillBadge(m_r, bR, badge, bCol, s, true);

                    const D2D1_RECT_F tR = D2D1::RectF(bR.right + 6.0f * s, ry, rr.right - 6.0f * s, ry + 25.0f * s);
                    m_r.PushClip(tR);
                    m_r.Text(ElideTail(m_r, t.name, std::max(10.0f, tR.right - tR.left), 11.0f * s, selected),
                             tR, selected ? theme::AcHi() : theme::Text, 11.0f * s, Renderer::Align::Left, selected);
                    m_r.PopClip();
                    ry += 26.0f * s;
                }
            }
            if (items.empty()) {
                m_r.Text(session.search.empty() ? TrText(L"No schemas or tables found.", L"Şema veya tablo bulunamadı.") : TrText(L"No matching objects.", L"Eşleşen nesne yok."),
                         D2D1::RectF(x + 10.0f * s, ey + 6.0f * s, split - 10.0f * s, ey + 56.0f * s),
                         theme::TextMuted, 11.0f * s, Renderer::Align::Left, false, false, 1.0f, true);
            }
            m_r.PopClip();
        }
    }

    // Visual splitter line
    if (!session.explorerCollapsed) {
        const bool spHot = m_ui.Hot(splitBar) || m_dbDrag == DbDragKind::ExplorerSplit;
        if (spHot) {
            m_r.Fill(D2D1::RectF(split + 1.5f * s, y + 6.0f * s, split + 3.5f * s, bottom - 6.0f * s), theme::Ac(), 0.75f);
        }
    }

    const float cx = split + 6.0f * s;
    float sy = y;

    // IDE-style Subtab Strip (32*s) with per-tab micro icon + mini × close button
    const float subH = 30.0f * s;
    const float plusTabW = 28.0f * s;
    const float overTabW = 28.0f * s;
    const float tabsLimitRight = right - overTabW - 4.0f * s;
    m_dbSubtabs = D2D1::RectF(cx, sy, right, sy + subH);

    int activeIndex = 0;
    for (int n = 0; n < (int)session.documents.size(); ++n) {
        if (session.documents[n].id == session.active) { activeIndex = n; break; }
    }
    const float estSlotW = 144.0f * s;
    const int estSlots = std::max(1, (int)((tabsLimitRight - cx - plusTabW) / estSlotW));
    if (activeIndex < session.subScroll) session.subScroll = activeIndex;
    if (activeIndex >= session.subScroll + estSlots) session.subScroll = activeIndex - estSlots + 1;
    session.subScroll = std::clamp(session.subScroll, 0, std::max(0, (int)session.documents.size() - 1));

    float tx = cx;
    m_r.Line(cx, sy + subH, right, sy + subH, theme::Border, 1.0f);
    for (int n = session.subScroll; n < (int)session.documents.size(); ++n) {
        auto& doc = session.documents[n];
        const bool selected = (doc.id == session.active);
        const bool dirtySql = (!doc.tableView && !SameText(doc.sql, doc.savedSql));
        const std::wstring rawTitle = doc.name + (dirtySql ? L" ●" : L"");
        const float wantedW = std::clamp(std::ceil(m_r.MeasureText(rawTitle, 11.5f * s, selected) + 52.0f * s), 96.0f * s, 188.0f * s);
        if (tx + 72.0f * s > tabsLimitRight - plusTabW && n > session.subScroll) break;
        const float tabW = std::min(wantedW, std::max(60.0f * s, tabsLimitRight - plusTabW - tx));
        const D2D1_RECT_F tr = D2D1::RectF(tx, sy, tx + tabW, sy + subH);
        const bool tabHot = m_ui.Hot(tr);

        m_r.FillRound(tr, 5.0f * s, selected ? theme::Elevated : (tabHot ? theme::Surface : theme::Base));
        if (selected) {
            m_r.StrokeRound(tr, 5.0f * s, theme::BorderHi, 1.0f);
            m_r.Fill(D2D1::RectF(tr.left + 4.0f * s, tr.top, tr.right - 4.0f * s, tr.top + 2.0f * s), theme::Ac());
        } else {
            m_r.StrokeRound(tr, 5.0f * s, theme::Border, 1.0f, 0.55f);
        }

        // Micro icon
        const D2D1_RECT_F icoR = D2D1::RectF(tr.left + 7.0f * s, tr.top + 6.0f * s, tr.left + 21.0f * s, tr.bottom - 6.0f * s);
        const uint32_t icoCol = selected ? theme::AcHi() : theme::TextMuted;
        if (doc.tableView) DrawTableGlyph(m_r, (icoR.left + icoR.right) * 0.5f, (icoR.top + icoR.bottom) * 0.5f, 10.0f * s, icoCol);
        else DrawSqlGlyph(m_r, icoR, icoCol, s);

        // Mini × close button on right of tab
        const float closeSz = 16.0f * s;
        const D2D1_RECT_F closeR = D2D1::RectF(tr.right - 5.0f * s - closeSz, tr.top + (subH - closeSz) * 0.5f,
                                               tr.right - 5.0f * s, tr.top + (subH + closeSz) * 0.5f);
        const bool closeHot = m_ui.Hot(closeR);

        // Strictly clipped tab title
        const D2D1_RECT_F titleR = D2D1::RectF(icoR.right + 4.0f * s, tr.top, closeR.left - 4.0f * s, tr.bottom);
        m_r.PushClip(titleR);
        const std::wstring fitTab = ElideTail(m_r, rawTitle, std::max(8.0f, titleR.right - titleR.left), 11.5f * s, selected);
        m_r.Text(fitTab, titleR, selected ? theme::TextHi : theme::Text, 11.5f * s, Renderer::Align::Left, selected);
        m_r.PopClip();

        DrawMiniCloseButton(m_r, closeR, closeHot, s);
        if (selected) m_dbActiveSubtabClose = closeR;

        if (m_ui.Clicked(closeR) || m_ui.MClicked(tr)) {
            CloseDatabaseDocument(session, doc.id);
            m_r.PopClip();
            return;
        }
        if (m_ui.Clicked(tr) && !closeHot) {
            session.active = doc.id;
            m_ui.SetFocus(0);
            m_r.PopClip();
            return;
        }
        if (m_ui.RClicked(tr)) {
            const uint64_t targetId = doc.id;
            std::vector<std::wstring> menu{
                TrText(L"Close Tab", L"Sekmeyi Kapat"),
                TrText(L"Close Other Tabs", L"Diğer Sekmeleri Kapat"),
                TrText(L"Close All Table Tabs", L"Tüm Tablo Sekmelerini Kapat")
            };
            POINT pt{ (LONG)m_in.mx, (LONG)m_in.my };
            ClientToScreen(m_hwnd, &pt);
            const int picked = ShowListMenu(pt, menu);
            if (picked == 0) {
                CloseDatabaseDocument(session, targetId);
            } else if (picked == 1) {
                std::vector<uint64_t> toClose;
                for (const auto& item : session.documents) if (item.id != targetId) toClose.push_back(item.id);
                for (uint64_t cid : toClose) CloseDatabaseDocument(session, cid);
                session.active = targetId;
            } else if (picked == 2) {
                std::vector<uint64_t> toClose;
                for (const auto& item : session.documents) if (item.tableView) toClose.push_back(item.id);
                for (uint64_t cid : toClose) CloseDatabaseDocument(session, cid);
            }
            m_r.PopClip();
            return;
        }
        tx += tabW + 4.0f * s;
    }

    // Inline '+' button right next to tabs
    if (tx + plusTabW <= right - overTabW) {
        if (m_ui.Button(36991, D2D1::RectF(tx + 2.0f * s, sy + 2.0f * s, tx + 2.0f * s + plusTabW, sy + subH - 2.0f * s), L"+")) {
            session.NewEditor();
            m_ui.SetFocus(0);
            m_r.PopClip();
            return;
        }
    }
    // Overflow tab switcher menu button
    if (m_ui.Button(36990, D2D1::RectF(right - overTabW, sy + 2.0f * s, right, sy + subH - 2.0f * s), L"▾")) {
        std::vector<std::wstring> names;
        for (const auto& doc : session.documents) names.push_back(doc.name);
        POINT pt{ (LONG)(right - 140.0f * s), (LONG)(sy + subH) };
        ClientToScreen(m_hwnd, &pt);
        const int n = ShowListMenu(pt, names);
        if (n >= 0 && n < (int)session.documents.size()) {
            session.active = session.documents[n].id;
            m_ui.SetFocus(0);
        }
        m_r.PopClip();
        return;
    }

    sy += subH + 5.0f * s;

    if (d) {
        // Unified single Context Toolbar (table view OR SQL view)
        const float tbPad = 5.0f * s;
        const float tbRowH = 26.0f * s;
        const float tbStartY = sy;
        float txLeft = cx + tbPad;
        float txRight = right - tbPad;
        float ty = sy + 4.0f * s;

        auto drawSeg = [&](int baseId, float sx1, float sy0, const std::vector<std::wstring>& labels, int curIdx) -> int {
            float totalW = 0.0f;
            std::vector<float> ws;
            for (const auto& l : labels) {
                float w = MeasureBtnW(m_r, l, s, 46.0f, 14.0f);
                ws.push_back(w);
                totalW += w + 2.0f * s;
            }
            float curX = sx1 - totalW;
            int chosen = -1;
            for (int i = 0; i < (int)labels.size(); ++i) {
                if (m_ui.Button(baseId + i, D2D1::RectF(curX, sy0, curX + ws[i], sy0 + tbRowH), labels[i], i == curIdx)) {
                    chosen = i;
                }
                curX += ws[i] + 2.0f * s;
            }
            return chosen;
        };

        // Right-aligned view mode segmented control + Export menu
        const std::wstring expLbl = TrText(L"Export ▾", L"Dışa Aktar ▾");
        const float expW = MeasureBtnW(m_r, expLbl, s, 72.0f, 16.0f);
        const D2D1_RECT_F expBtnR = D2D1::RectF(txRight - expW, ty, txRight, ty + tbRowH);
        const bool hasRows = !d->result.sets.empty();
        if (m_ui.Button(37125, expBtnR, expLbl, false, false, hasRows || online)) {
            enum : int { AllCsv, AllJson, AllSql, LoadedCsv, LoadedJson, RowCsv, RowJson, SelectSql, None };
            std::vector<std::wstring> menu;
            std::vector<int> acts;
            const auto add = [&](int act, const std::wstring& label) { menu.push_back(label); acts.push_back(act); };
            const std::wstring all = d->tableView ? TrText(L"All rows", L"Tüm satırlar") : TrText(L"Whole query result", L"Sorgunun tüm sonucu");
            if (online) {
                add(AllCsv, all + L" → CSV...");
                add(AllJson, all + L" → JSON...");
                add(AllSql, all + L" → SQL INSERT...");
            }
            if (hasRows) {
                if (!menu.empty()) add(None, L"---");
                const std::wstring loaded = TrText(L"Loaded rows", L"Yüklü satırlar");
                add(LoadedCsv, loaded + L" → CSV...");
                add(LoadedJson, loaded + L" → JSON...");
                if (d->selectedRow >= 0) {
                    add(None, L"---");
                    add(RowCsv, TrText(L"Copy Selected Row (CSV)", L"Seçili Satırı Kopyala (CSV)"));
                    add(RowJson, TrText(L"Copy Selected Row (JSON)", L"Seçili Satırı Kopyala (JSON)"));
                }
            }
            if (d->tableView) {
                add(None, L"---");
                add(SelectSql, TrText(L"Copy SELECT SQL", L"SELECT SQL Kopyala"));
            }
            POINT pt{ (LONG)expBtnR.left, (LONG)expBtnR.bottom };
            ClientToScreen(m_hwnd, &pt);
            const int picked = ShowListMenu(pt, menu);
            const int act = picked >= 0 && picked < (int)acts.size() ? acts[picked] : None;
            if (act == AllCsv || act == AllJson || act == AllSql) {
                DatabaseExport(session, *d, act == AllCsv ? db::ExportFormat::Csv : act == AllJson ? db::ExportFormat::Json : db::ExportFormat::SqlInsert);
            } else if ((act == LoadedCsv || act == LoadedJson) && hasRows) {
                const auto& set = d->result.sets[std::min(d->resultIndex, d->result.sets.size() - 1)];
                const bool csv = act == LoadedCsv;
                const auto path = PickDbFile(m_hwnd, true, csv ? L"CSV\0*.csv\0" : L"JSON\0*.json\0", csv ? L"csv" : L"json",
                                             (FileStem(d->name) + (csv ? L".csv" : L".json")).c_str());
                if (!path.empty()) {
                    Toast(WriteDbFile(path, csv ? db::Csv(set) : db::JsonRows(set))
                              ? GroupDigits((int64_t)set.rows.size()) + TrText(L" rows exported", L" satır aktarıldı")
                              : std::wstring(TrText(L"Export failed", L"Dışa aktarılamadı")));
                }
            } else if ((act == RowCsv || act == RowJson) && hasRows && d->selectedRow >= 0) {
                const auto& set = d->result.sets[std::min(d->resultIndex, d->result.sets.size() - 1)];
                if (d->selectedRow < (int)set.rows.size()) {
                    db::ResultSet one;
                    one.columns = set.columns;
                    one.rows.push_back(set.rows[d->selectedRow]);
                    ClipboardSetText(m_hwnd, act == RowCsv ? db::Csv(one) : db::JsonRows(one));
                    Toast(TrText(L"Row copied", L"Satır kopyalandı"));
                }
            } else if (act == SelectSql) {
                ClipboardSetText(m_hwnd, L"SELECT * FROM " + db::QualifiedName(p.engine, d->table) + L";");
                Toast(TrText(L"SQL copied", L"SQL kopyalandı"));
            }
            m_r.PopClip();
            return;
        }
        txRight = expBtnR.left - 6.0f * s;

        if (d->tableView) {
            const int curMode = d->structure ? 1 : (d->chart ? 2 : 0);
            std::vector<std::wstring> segs{ TrText(L"Data", L"Veri"), TrText(L"Struct", L"Yapı"), TrText(L"Chart", L"Grafik") };
            const int pickedMode = drawSeg(37120, txRight, ty, segs, curMode);
            if (pickedMode == 0) { d->structure = false; d->chart = false; }
            else if (pickedMode == 1) { d->structure = true; d->chart = false; }
            else if (pickedMode == 2) { d->chart = true; d->structure = false; }
            for (const auto& l : segs) txRight -= MeasureBtnW(m_r, l, s, 46.0f, 14.0f) + 2.0f * s;
            txRight -= 6.0f * s;

            // Left CRUD buttons
            Toolbar act{ m_ui, m_r, s, txLeft, txRight, txLeft, ty, tbRowH, 37100 };
            if (act.Button(TrText(L"↻", L"↻"), 28.0f, true, online, false, 12.0f)) session.RefreshTable(d->id);
            if (act.Button(TrText(L"+ Row", L"+ Satır"), 58.0f, false, online && !p.readOnly && !d->tableColumns.empty(), false, 14.0f)) {
                d->editRow.assign(d->tableColumns.size(), {});
                d->include.assign(d->tableColumns.size(), false);
                d->inserting = d->editing = true;
                d->editScroll = 0;
                m_ui.SetFocus(0);
            }
            if (act.Button(TrText(L"Edit", L"Düzenle"), 52.0f, false, online && !p.readOnly && d->selectedRow >= 0 && !d->result.sets.empty(), false, 14.0f)) {
                d->editRow = d->result.sets[0].rows[d->selectedRow];
                d->include.assign(d->tableColumns.size(), true);
                d->inserting = false;
                d->editing = true;
                d->editScroll = 0;
                m_ui.SetFocus(0);
            }
            if (act.Button(TrText(L"Del", L"Sil"), 44.0f, false, online && !p.readOnly && d->selectedRow >= 0 && !d->result.sets.empty(), true, 14.0f)) {
                if (MessageBoxW(m_hwnd, TrText(L"Delete the selected row?", L"Seçilen satır silinsin mi?"),
                                L"FullTerminal", MB_OKCANCEL | MB_ICONWARNING) == IDOK) {
                    d->editRow = d->result.sets[0].rows[d->selectedRow];
                    d->include.assign(d->tableColumns.size(), true);
                    d->inserting = false;
                    std::wstring err;
                    if (!session.SaveRow(d->id, true, err)) Toast(err);
                }
            }

            // Inline Filter controls on the SAME row when width allows, wrapping cleanly if narrow
            float fx = act.x + 6.0f * s;
            float fy = act.y;
            const bool hasActiveFilter = (d->filterColumn >= 0 || d->draftColumn >= 0 || !d->draftFilter.empty());
            const bool wantsText = db::FilterNeedsValue(d->draftOp);
            const std::wstring colLbl = (d->draftColumn >= 0 && d->draftColumn < (int)d->tableColumns.size())
                ? Trunc(d->tableColumns[d->draftColumn].name, 14) + L" ▾"
                : std::wstring(TrText(L"Filter col ▾", L"Sütun ▾"));
            const float colW = MeasureBtnW(m_r, colLbl, s, 76.0f, 14.0f);
            const std::wstring opLbl = FilterOpLabel(d->draftOp) + L" ▾";
            const float opW = MeasureBtnW(m_r, opLbl, s, 30.0f, 12.0f);
            const std::wstring applyLbl = TrText(L"Apply", L"Uygula");
            const float applyW = MeasureBtnW(m_r, applyLbl, s, 50.0f, 14.0f);
            const float clrW = hasActiveFilter ? 24.0f * s : 0.0f;
            const float fieldMinW = 90.0f * s;
            const float neededInlineW = colW + opW + fieldMinW + applyW + clrW + 20.0f * s;

            if (fx + neededInlineW > txRight && fx > txLeft) {
                fx = txLeft;
                fy += tbRowH + 5.0f * s;
                txRight = right - tbPad;
            } else {
                m_r.Line(fx - 4.0f * s, fy + 3.0f * s, fx - 4.0f * s, fy + tbRowH - 3.0f * s, theme::Border, 1.0f);
                fx += 2.0f * s;
            }

            if (m_ui.Button(37200, D2D1::RectF(fx, fy, fx + colW, fy + tbRowH), colLbl, d->draftColumn >= 0, false, online)) {
                std::vector<std::wstring> names{ TrText(L"No filter", L"Filtre yok") };
                for (const auto& c : d->tableColumns) names.push_back(c.name);
                POINT pt{ (LONG)fx, (LONG)(fy + tbRowH) };
                ClientToScreen(m_hwnd, &pt);
                const int n = ShowListMenu(pt, names);
                if (n == 0) {
                    const bool applied = d->filterColumn >= 0;
                    d->draftColumn = -1;
                    d->draftFilter.clear();
                    if (applied) ApplyDatabaseFilter(session, *d);
                } else if (n > 0) {
                    d->draftColumn = n - 1;
                    if (!wantsText || !d->draftFilter.empty()) ApplyDatabaseFilter(session, *d);
                    else m_ui.SetFocus(37290);
                }
                m_r.PopClip();
                return;
            }
            fx += colW + 4.0f * s;
            if (m_ui.Button(37201, D2D1::RectF(fx, fy, fx + opW, fy + tbRowH), opLbl, false, false, online)) {
                std::vector<std::wstring> names;
                for (const auto op : kFilterOps) names.push_back(FilterOpLabel(op));
                POINT pt{ (LONG)fx, (LONG)(fy + tbRowH) };
                ClientToScreen(m_hwnd, &pt);
                const int n = ShowListMenu(pt, names);
                if (n >= 0 && n < (int)std::size(kFilterOps)) {
                    d->draftOp = kFilterOps[n];
                    if (d->draftColumn >= 0 && (!db::FilterNeedsValue(d->draftOp) || !d->draftFilter.empty())) ApplyDatabaseFilter(session, *d);
                    else m_ui.SetFocus(37290);
                }
                m_r.PopClip();
                return;
            }
            fx += opW + 4.0f * s;

            const float fieldW = std::clamp(txRight - fx - applyW - (clrW > 0 ? clrW + 4.0f * s : 0.0f) - 4.0f * s, 60.0f * s, 210.0f * s);
            if (wantsText) {
                m_ui.Field(37290, D2D1::RectF(fx, fy, fx + fieldW, fy + tbRowH), d->draftFilter, TrText(L"Value (Enter)...", L"Değer (Enter)..."));
                fx += fieldW + 4.0f * s;
            }
            if (m_ui.Button(37202, D2D1::RectF(fx, fy, fx + applyW, fy + tbRowH), applyLbl, false, false, online)) ApplyDatabaseFilter(session, *d);
            fx += applyW + 4.0f * s;
            if (hasActiveFilter) {
                if (m_ui.Button(37203, D2D1::RectF(fx, fy, fx + clrW, fy + tbRowH), L"×", false, true, online)) {
                    d->draftColumn = -1;
                    d->draftFilter.clear();
                    ApplyDatabaseFilter(session, *d);
                }
            }
            sy = fy + tbRowH + 8.0f * s;
        } else {
            // SQL View Toolbar
            const int curMode = d->chart ? 1 : 0;
            std::vector<std::wstring> segs{ TrText(L"Grid", L"Tablo"), TrText(L"Chart", L"Grafik") };
            const int pickedMode = drawSeg(37120, txRight, ty, segs, curMode);
            if (pickedMode == 0) d->chart = false;
            else if (pickedMode == 1) d->chart = true;
            for (const auto& l : segs) txRight -= MeasureBtnW(m_r, l, s, 46.0f, 14.0f) + 2.0f * s;

            if (d->result.sets.size() > 1) {
                txRight -= 6.0f * s;
                const std::wstring resLbl = L"Result " + std::to_wstring(d->resultIndex + 1) + L"/" + std::to_wstring(d->result.sets.size()) + L" ▾";
                const float resW = MeasureBtnW(m_r, resLbl, s, 82.0f, 16.0f);
                const D2D1_RECT_F resR = D2D1::RectF(txRight - resW, ty, txRight, ty + tbRowH);
                if (m_ui.Button(37302, resR, resLbl)) {
                    std::vector<std::wstring> menu;
                    for (size_t ri = 0; ri < d->result.sets.size(); ++ri) {
                        menu.push_back(L"Result " + std::to_wstring(ri + 1) + L" (" + std::to_wstring(d->result.sets[ri].rows.size()) + L" rows)");
                    }
                    POINT pt{ (LONG)resR.left, (LONG)resR.bottom };
                    ClientToScreen(m_hwnd, &pt);
                    const int picked = ShowListMenu(pt, menu);
                    if (picked >= 0 && picked < (int)d->result.sets.size()) {
                        d->resultIndex = (size_t)picked;
                        d->scrollRow = 0;
                        d->scrollX = 0.0f;
                        d->selectedRow = -1;
                    }
                    m_r.PopClip();
                    return;
                }
                txRight = resR.left - 6.0f * s;
            } else {
                txRight -= 6.0f * s;
            }

            Toolbar act{ m_ui, m_r, s, txLeft, txRight, txLeft, ty, tbRowH, 37100 };
            if (act.Button(TrText(L"▶ Run · F5", L"▶ Çalıştır · F5"), 94.0f, true, online, false, 18.0f)) DatabaseExecute(DbRun::Selection);
            if (act.Button(TrText(L"Statement · Ctrl+↵", L"İfade · Ctrl+↵"), 100.0f, false, online, false, 16.0f)) DatabaseExecute(DbRun::Statement);
            if (act.Button(L"EXPLAIN", 68.0f, false, online && p.engine != db::Engine::SqlServer && p.engine != db::Engine::Odbc, false, 16.0f)) {
                const auto statement = DatabaseSql(session, *d, DbRun::Statement);
                const auto words = db::SqlWords(statement, FlavorOf(p.engine));
                const bool already = !words.empty() && words[0].text == L"EXPLAIN";
                session.Execute(d->id, (already ? L"" : p.engine == db::Engine::SQLite ? L"EXPLAIN QUERY PLAN " : p.engine == db::Engine::Oracle ? L"EXPLAIN PLAN FOR " : L"EXPLAIN ") + statement);
                m_ui.FocusArea(d->editorId);
            }
            if (act.Button(TrText(L"Open", L"Aç"), 52.0f, false, true, false, 16.0f)) {
                DatabaseFile(false);
                m_r.PopClip();
                return;
            }
            if (act.Button(TrText(L"Save", L"Kaydet"), 56.0f, false, true, false, 16.0f)) DatabaseFile(true);
            if (act.Button(TrText(L"History ▾", L"Geçmiş ▾"), 74.0f, false, !session.history.empty(), false, 16.0f)) {
                constexpr size_t kShown = 30;   // menu ekrana sigsin; daha eskiler listede kalir
                std::vector<std::wstring> labels;
                for (size_t i = 0; i < session.history.size() && i < kShown; ++i) labels.push_back(Trunc(SanitizeSingleLine(session.history[i], 200), 90));
                const int clearIndex = (int)labels.size() + 1;
                labels.push_back(L"---");
                labels.push_back(TrText(L"Clear history", L"Geçmişi temizle"));
                POINT pt{ (LONG)cx, (LONG)act.Bottom() };
                ClientToScreen(m_hwnd, &pt);
                const int n = ShowListMenu(pt, labels);
                if (n == clearIndex) {
                    const auto profile = p.id;
                    ClearDatabaseHistory(profile);
                } else if (n >= 0 && n + 1 < clearIndex) {
                    session.NewEditor(session.history[n]);
                    m_ui.SetFocus(0);
                    m_r.PopClip();
                    return;
                }
            }
            sy = act.Bottom() + 4.0f * s;
        }
        m_r.Line(cx, tbStartY, right, tbStartY, theme::Border, 1.0f);

        if (!d->tableView) {
            const float availH = std::max(120.0f * s, bottom - sy);
            const float minEdH = 72.0f * s;
            const float maxEdH = std::max(minEdH, availH - 110.0f * s);
            const D2D1_RECT_F sqlSplitR = D2D1::RectF(cx, sy + std::clamp(availH * session.sqlEditorRatio, minEdH, maxEdH),
                                                      right, sy + std::clamp(availH * session.sqlEditorRatio, minEdH, maxEdH) + 7.0f * s);
            if (m_dbDrag == DbDragKind::SqlSplit) {
                session.sqlEditorRatio = std::clamp((m_in.my - sy) / availH, 0.16f, 0.72f);
            } else if (m_ui.DblClicked(sqlSplitR)) {
                session.sqlEditorRatio = 0.38f;
            } else if (m_ui.Hot(sqlSplitR) && m_in.down && m_ui.PressIn(sqlSplitR)) {
                m_dbDrag = DbDragKind::SqlSplit;
            }

            const float edH = std::clamp(availH * session.sqlEditorRatio, minEdH, maxEdH);
            m_dbEditor = D2D1::RectF(cx, sy, right, std::min(bottom, sy + edH));
            AreaOptions look;
            look.sql = look.lineNumbers = true;
            look.flavor = FlavorOf(p.engine);
            m_ui.TextArea(d->editorId, m_dbEditor, d->sql, L"SELECT ...", true, look);

            const D2D1_RECT_F gripBar = D2D1::RectF(cx, m_dbEditor.bottom, right, m_dbEditor.bottom + 7.0f * s);
            const bool gripHot = m_ui.Hot(gripBar) || m_dbDrag == DbDragKind::SqlSplit;
            const float gxMid = (cx + right) * 0.5f;
            const float gyMid = (gripBar.top + gripBar.bottom) * 0.5f;
            m_r.FillRound(D2D1::RectF(gxMid - 20.0f * s, gyMid - 1.5f * s, gxMid + 20.0f * s, gyMid + 1.5f * s),
                          1.5f * s, gripHot ? theme::Ac() : theme::BorderHi);
            sy = gripBar.bottom + 2.0f * s;
        }

        DrawDatabaseGrid(D2D1::RectF(cx, sy, right, bottom), session, *d);
    }

    if (hasBanner) {
        const bool isErr = !session.error.empty();
        const std::wstring& msg = isErr ? session.error : session.notice;
        const D2D1_RECT_F banner = D2D1::RectF(x, bottom + 4.0f * s, right, a.bottom - 4.0f * s);
        m_r.FillRound(banner, 5.0f * s, theme::Surface);
        m_r.StrokeRound(banner, 5.0f * s, isErr ? theme::Red : theme::BorderHi, 1.0f);
        m_r.Fill(D2D1::RectF(banner.left, banner.top + 4.0f * s, banner.left + 3.5f * s, banner.bottom - 4.0f * s), isErr ? theme::Red : theme::Ac());
        const D2D1_RECT_F disR = D2D1::RectF(banner.right - 24.0f * s, banner.top + 4.0f * s, banner.right - 4.0f * s, banner.bottom - 4.0f * s);
        const D2D1_RECT_F txtR = D2D1::RectF(banner.left + 10.0f * s, banner.top, disR.left - 6.0f * s, banner.bottom);
        m_r.PushClip(txtR);
        m_r.Text(ElideTail(m_r, SanitizeSingleLine(msg, 300), std::max(20.0f, txtR.right - txtR.left), 11.0f * s),
                 txtR, isErr ? theme::Red : theme::TextMuted, 11.0f * s);
        m_r.PopClip();
        DrawMiniCloseButton(m_r, disR, m_ui.Hot(disR), s);
        if (m_ui.Clicked(disR)) {
            session.error.clear();
            session.notice.clear();
        } else if (m_ui.DblClicked(txtR)) {
            ClipboardSetText(m_hwnd, msg);
            Toast(TrText(L"Message copied", L"Mesaj kopyalandı"));
        }
    }
    } // end modalMask

    if (d && d->editing) DrawDatabaseRowEditor(a, session, *d);
    else if (d && d->inspecting) DrawDatabaseCellInspector(a, session, *d);
    if (d) d->inlineJustOpened = false;
    m_r.PopClip();
}

// Sutunlar | Dizinler | Yabanci anahtarlar | DDL. Son ucu istendiginde tek seferde okunur.
void MainWindow::DrawDatabaseStructure(const D2D1_RECT_F& a, db::Session& session, db::Document& d) {
    const float s = m_lay.scale;
    const bool online = !session.busy && session.state == db::State::Connected;
    const float btnH = 24.0f * s;
    const float stripY = m_dbGrid.top + 5.0f * s;
    const float top = stripY + btnH + 6.0f * s;
    const std::wstring names[] = { TrText(L"Columns", L"Sütunlar"), TrText(L"Indexes", L"Dizinler"), TrText(L"Foreign keys", L"Yabancı anahtarlar"), L"DDL" };
    float tx = m_dbGrid.left + 6.0f * s;
    for (int i = 0; i < 4; ++i) {
        const float w = MeasureBtnW(m_r, names[i], s, 60.0f, 18.0f);
        if (m_ui.Button(37420 + i, D2D1::RectF(tx, stripY, tx + w, stripY + btnH), names[i], d.structureTab == i)) {
            d.structureTab = i;
            d.scrollRow = 0;
        }
        tx += w + 4.0f * s;
    }

    if (d.structureTab > 0) {
        if (!d.detailsLoaded && !d.detailsWanted && online) d.detailsWanted = session.LoadDetails(d.id);
        const auto message = [&](const std::wstring& text, uint32_t color) {
            m_r.Text(text, D2D1::RectF(m_dbGrid.left + 14.0f * s, top + 8.0f * s, m_dbGrid.right - 14.0f * s, m_dbGrid.bottom - 8.0f * s),
                     color, 11.5f * s, Renderer::Align::Left, false, false, 1.0f, true);
        };
        const auto& sets = d.details.sets;
        const size_t index = (size_t)d.structureTab - 1;
        const std::wstring problem = !d.details.error.empty() ? d.details.error : d.details.information;
        if (!d.detailsLoaded) {
            message(session.state == db::State::Connected ? TrText(L"Reading structure...", L"Yapı okunuyor...")
                                                          : TrText(L"Not connected.", L"Bağlı değil."), theme::TextMuted);
        } else if (index >= sets.size() || sets[index].rows.empty() ||
                   (index == 2 && (sets[index].rows[0].empty() || !sets[index].rows[0][0].text))) {
            message(!problem.empty() ? problem
                    : index == 0 ? std::wstring(TrText(L"This object has no indexes.", L"Bu nesnede dizin yok."))
                    : index == 1 ? std::wstring(TrText(L"This object has no foreign keys.", L"Bu nesnede yabancı anahtar yok."))
                                 : std::wstring(TrText(L"No definition is available for this object.", L"Bu nesne için tanım alınamadı.")),
                    !problem.empty() ? theme::Amber : theme::TextMuted);
        } else if (index == 2) {
            auto& ddl = *d.details.sets[2].rows[0][0].text;
            const std::wstring copy = TrText(L"Copy", L"Kopyala"), open = TrText(L"Open in editor", L"Düzenleyicide aç");
            const float copyW = MeasureBtnW(m_r, copy, s, 60.0f, 18.0f), openW = MeasureBtnW(m_r, open, s, 90.0f, 18.0f);
            float bx = m_dbGrid.right - 6.0f * s;
            if (bx - copyW - openW - 4.0f * s > tx) {
                if (m_ui.Button(37426, D2D1::RectF(bx - copyW, stripY, bx, stripY + btnH), copy)) {
                    ClipboardSetText(m_hwnd, ddl);
                    Toast(TrText(L"DDL copied", L"DDL kopyalandı"));
                }
                bx -= copyW + 4.0f * s;
                if (m_ui.Button(37427, D2D1::RectF(bx - openW, stripY, bx, stripY + btnH), open)) {
                    const std::wstring text = ddl;
                    session.NewEditor(text);
                    m_ui.SetFocus(0);
                    m_r.PopClip();
                    return;
                }
            }
            AreaOptions look;
            look.sql = look.lineNumbers = look.readOnly = true;
            look.flavor = FlavorOf(session.Connection().engine);
            m_ui.TextArea(DdlAreaId(d), D2D1::RectF(m_dbGrid.left + 6.0f * s, top, m_dbGrid.right - 6.0f * s, m_dbGrid.bottom - 6.0f * s), ddl, L"", true, look);
        } else {
            const auto& set = sets[index];
            const float hdrH = 28.0f * s, rowH = 26.0f * s, left = m_dbGrid.left + 6.0f * s, right = m_dbGrid.right - 6.0f * s;
            std::vector<float> widths;
            float total = 0.0f;
            for (size_t c = 0; c < set.columns.size(); ++c) {
                float w = m_r.MeasureText(set.columns[c].name, 11.0f * s, true);
                for (size_t row = 0; row < set.rows.size() && row < 60; ++row) {
                    if (c < set.rows[row].size()) w = std::max(w, m_r.MeasureText(set.rows[row][c].text.value_or(L""), 11.0f * s, false, true));
                }
                widths.push_back(std::clamp(w + 20.0f * s, 60.0f * s, 340.0f * s));
                total += widths.back();
            }
            if (!widths.empty() && total < right - left) widths.back() += right - left - total;
            const int vis = std::max(1, (int)((m_dbGrid.bottom - top - hdrH) / rowH));
            const int maxScroll = std::max(0, (int)set.rows.size() - vis);
            if (m_ui.Hot(m_dbGrid) && m_in.wheel) d.scrollRow -= m_in.wheel * 3;
            d.scrollRow = std::clamp(d.scrollRow, 0, maxScroll);
            m_r.Fill(D2D1::RectF(m_dbGrid.left, top, m_dbGrid.right, top + hdrH), theme::Elevated);
            for (int n = d.scrollRow - 1; n < (int)set.rows.size(); ++n) {
                const bool header = n < d.scrollRow;
                const float ry = header ? top : top + hdrH + (n - d.scrollRow) * rowH;
                const float bottom = ry + (header ? hdrH : rowH);
                if (ry >= m_dbGrid.bottom) break;
                if (!header) m_r.Fill(D2D1::RectF(m_dbGrid.left, ry, m_dbGrid.right, bottom), n % 2 ? theme::Surface : theme::Base);
                m_r.Line(m_dbGrid.left, bottom, m_dbGrid.right, bottom, header ? theme::BorderHi : theme::Border, header ? 1.0f : 0.6f);
                float cx = left;
                for (size_t c = 0; c < widths.size() && cx < right; ++c) {
                    const D2D1_RECT_F cell = D2D1::RectF(cx + 6.0f * s, ry, std::min(right, cx + widths[c] - 6.0f * s), bottom);
                    const std::wstring value = header ? set.columns[c].name : c < set.rows[n].size() ? set.rows[n][c].text.value_or(L"") : L"";
                    if (cell.right > cell.left && !value.empty()) {
                        m_r.Text(ElideTail(m_r, SanitizeSingleLine(value, 400), cell.right - cell.left, 11.0f * s, header, !header), cell,
                                 header ? theme::TextHi : c == 0 ? theme::AcHi() : theme::Text, 11.0f * s, Renderer::Align::Left, header, !header);
                    }
                    if (!header && !value.empty() && m_ui.DblClicked(D2D1::RectF(cx, ry, std::min(right, cx + widths[c]), bottom))) {
                        ClipboardSetText(m_hwnd, value);
                        Toast(TrText(L"Value copied", L"Değer kopyalandı"));
                    }
                    cx += widths[c];
                }
            }
        }
        m_r.PopClip();
        const std::wstring summary = d.detailsLoaded && index < 2 && index < sets.size()
            ? std::to_wstring(sets[index].rows.size()) + (index == 0 ? TrText(L" indexes", L" dizin") : TrText(L" foreign keys", L" yabancı anahtar")) : std::wstring{};
        m_r.Text(summary, D2D1::RectF(a.left + 4.0f * s, m_dbGrid.bottom + 3.0f * s, a.right, a.bottom), theme::TextMuted, 10.5f * s);
        return;
    }

    const float hdrH = 28.0f * s;
    const float rowH = 26.0f * s;
    const float gutterW = 42.0f * s;
    const float nameW = std::clamp((m_dbGrid.right - m_dbGrid.left - gutterW) * 0.36f, 120.0f * s, 260.0f * s);
    const float typeW = std::clamp((m_dbGrid.right - m_dbGrid.left - gutterW) * 0.30f, 100.0f * s, 220.0f * s);

    const D2D1_RECT_F hdr = D2D1::RectF(m_dbGrid.left, top, m_dbGrid.right, top + hdrH);
    m_r.Fill(hdr, theme::Elevated);
    m_r.Line(hdr.left, hdr.bottom, hdr.right, hdr.bottom, theme::BorderHi, 1.0f);
    m_r.Text(L"#", D2D1::RectF(hdr.left, hdr.top, hdr.left + gutterW, hdr.bottom), theme::TextMuted, 10.5f * s, Renderer::Align::Center, true);
    m_r.Text(TrText(L"Column", L"Sütun"), D2D1::RectF(hdr.left + gutterW + 8.0f * s, hdr.top, hdr.left + gutterW + nameW, hdr.bottom), theme::TextHi, 11.0f * s, Renderer::Align::Left, true);
    m_r.Text(TrText(L"Type", L"Tür"), D2D1::RectF(hdr.left + gutterW + nameW + 8.0f * s, hdr.top, hdr.left + gutterW + nameW + typeW, hdr.bottom), theme::TextHi, 11.0f * s, Renderer::Align::Left, true);
    m_r.Text(TrText(L"Attributes", L"Özellikler"), D2D1::RectF(hdr.left + gutterW + nameW + typeW + 8.0f * s, hdr.top, hdr.right - 8.0f * s, hdr.bottom), theme::TextHi, 11.0f * s, Renderer::Align::Left, true);

    const int vis = std::max(1, (int)((m_dbGrid.bottom - hdr.bottom) / rowH));
    d.scrollRow = std::clamp(d.scrollRow, 0, std::max(0, (int)d.tableColumns.size() - vis));
    if (m_ui.Hot(m_dbGrid) && m_in.wheel) {
        d.scrollRow = std::clamp(d.scrollRow - m_in.wheel * 3, 0, std::max(0, (int)d.tableColumns.size() - vis));
    }

    float ry = hdr.bottom;
    for (int n = d.scrollRow; n < (int)d.tableColumns.size() && ry < m_dbGrid.bottom; ++n) {
        const auto& c = d.tableColumns[n];
        const D2D1_RECT_F rr = D2D1::RectF(m_dbGrid.left, ry, m_dbGrid.right, ry + rowH);
        m_r.Fill(rr, n % 2 ? theme::Surface : theme::Base);
        m_r.Line(rr.left, rr.bottom, rr.right, rr.bottom, theme::Border, 0.6f);
        m_r.Text(std::to_wstring(n + 1), D2D1::RectF(rr.left, ry, rr.left + gutterW, ry + rowH), theme::TextDim, 10.5f * s, Renderer::Align::Center, false, true);

        const D2D1_RECT_F nr = D2D1::RectF(rr.left + gutterW + 8.0f * s, ry, rr.left + gutterW + nameW - 6.0f * s, ry + rowH);
        m_r.PushClip(nr);
        m_r.Text(ElideTail(m_r, c.name, std::max(8.0f, nr.right - nr.left), 11.5f * s, c.primaryKey),
                 nr, c.primaryKey ? theme::AcHi() : theme::TextHi, 11.5f * s, Renderer::Align::Left, c.primaryKey);
        m_r.PopClip();

        const D2D1_RECT_F tr = D2D1::RectF(rr.left + gutterW + nameW + 8.0f * s, ry, rr.left + gutterW + nameW + typeW - 6.0f * s, ry + rowH);
        m_r.PushClip(tr);
        m_r.Text(ElideTail(m_r, c.type, std::max(8.0f, tr.right - tr.left), 11.0f * s, false, true),
                 tr, theme::TextMuted, 11.0f * s, Renderer::Align::Left, false, true);
        m_r.PopClip();

        float ax = rr.left + gutterW + nameW + typeW + 8.0f * s;
        auto drawAttrPill = [&](const std::wstring& txt, uint32_t col) {
            const float pw = std::ceil(m_r.MeasureText(txt, 9.5f * s, true) + 12.0f * s);
            if (ax + pw <= rr.right - 6.0f * s) {
                DrawPillBadge(m_r, D2D1::RectF(ax, ry + 4.0f * s, ax + pw, ry + rowH - 4.0f * s), txt, col, s, true);
                ax += pw + 5.0f * s;
            }
        };
        if (c.primaryKey) drawAttrPill(L"PK", theme::Ac());
        drawAttrPill(c.nullable ? L"NULL" : L"NOT NULL", c.nullable ? theme::TextDim : theme::Amber);
        if (c.generated) drawAttrPill(L"GEN", theme::Violet);

        if (m_ui.DblClicked(rr)) {
            ClipboardSetText(m_hwnd, c.name);
            Toast(TrText(L"Column name copied", L"Sütun adı kopyalandı"));
        }
        ry += rowH;
    }
    m_r.PopClip();

    const std::wstring summary = std::to_wstring(d.tableColumns.size()) + TrText(L" columns", L" sütun");
    m_r.Text(summary, D2D1::RectF(a.left + 4.0f * s, m_dbGrid.bottom + 3.0f * s, a.right, a.bottom), theme::TextMuted, 10.5f * s);
}

void MainWindow::DrawDatabaseGrid(const D2D1_RECT_F& a, db::Session& session, db::Document& d) {
    const float s = m_lay.scale;
    const bool online = !session.busy && session.state == db::State::Connected;
    if (a.bottom - a.top < 56.0f * s) return;

    const float footerH = 28.0f * s;
    m_dbGrid = D2D1::RectF(a.left, a.top, a.right, a.bottom - footerH);
    m_r.FillRound(m_dbGrid, 6.0f * s, theme::Sunken);
    m_r.StrokeRound(m_dbGrid, 6.0f * s, theme::Border, 1.0f);
    m_r.PushClip(m_dbGrid);

    if (d.structure) {
        DrawDatabaseStructure(a, session, d);
        return;
    }

    if (d.result.sets.empty()) {
        if (session.state == db::State::Connecting) {
            m_r.Text(TrText(L"Connecting to database server...", L"Veritabanı sunucusuna bağlanılıyor..."),
                     D2D1::RectF(m_dbGrid.left + 16.0f * s, m_dbGrid.top + 16.0f * s, m_dbGrid.right - 16.0f * s, m_dbGrid.bottom - 16.0f * s),
                     theme::Amber, 12.0f * s, Renderer::Align::Left, false, false, 1.0f, true);
        } else if (session.state != db::State::Connected && !session.error.empty()) {
            m_r.Text(std::wstring(TrText(L"Could not connect to database:\n", L"Veritabanına bağlanılamadı:\n")) + session.error,
                     D2D1::RectF(m_dbGrid.left + 16.0f * s, m_dbGrid.top + 16.0f * s, m_dbGrid.right - 16.0f * s, m_dbGrid.bottom - 16.0f * s),
                     theme::Red, 12.0f * s, Renderer::Align::Left, false, false, 1.0f, true);
        } else {
            m_r.Text(TrText(L"Run SQL (F5 or Ctrl+Enter) to view results. Double-click table cells to edit inline.",
                            L"Sonuçları görmek için SQL çalıştırın (F5 veya Ctrl+Enter). Tablo hücrelerini satır içi düzenlemek için çift tıklayın."),
                     D2D1::RectF(m_dbGrid.left + 16.0f * s, m_dbGrid.top + 16.0f * s, m_dbGrid.right - 16.0f * s, m_dbGrid.bottom - 16.0f * s),
                     theme::TextMuted, 12.0f * s, Renderer::Align::Left, false, false, 1.0f, true);
        }
        m_r.PopClip();
        return;
    }

    d.resultIndex = std::min(d.resultIndex, d.result.sets.size() - 1);
    const auto& set = d.result.sets[d.resultIndex];
    const std::wstring sig = ResultColumnsSignature(d, set);
    if (d.colWidthsSig != sig || d.colWidths.size() != set.columns.size()) {
        d.colWidthsSig = sig;
        ComputeAutoColWidths(m_r, d, set, s);
        d.scrollX = 0.0f;
        d.scrollColumn = 0;
    }

    // Chart View
    if (d.chart && !set.columns.empty()) {
        float cy = m_dbGrid.top + 8.0f * s;
        d.chartColumn = std::clamp(d.chartColumn, 0, (int)set.columns.size() - 1);
        const D2D1_RECT_F yBtn = D2D1::RectF(m_dbGrid.left + 10.0f * s, cy, std::min(m_dbGrid.right - 10.0f * s, m_dbGrid.left + 260.0f * s), cy + 26.0f * s);
        if (m_ui.Button(37400, yBtn, L"Y: " + set.columns[d.chartColumn].name)) {
            std::vector<std::wstring> columns;
            for (const auto& c : set.columns) columns.push_back(c.name);
            POINT pt{ (LONG)yBtn.left, (LONG)yBtn.bottom };
            ClientToScreen(m_hwnd, &pt);
            const int selected = ShowListMenu(pt, columns);
            if (selected >= 0) d.chartColumn = selected;
        }
        cy += 34.0f * s;

        double maximum = 0;
        std::vector<std::pair<int, double>> numbers;
        for (int i = 0; i < (int)set.rows.size(); ++i) {
            if (d.chartColumn >= (int)set.rows[i].size()) continue;
            const auto& v = set.rows[i][d.chartColumn];
            if (!v.text) continue;
            wchar_t* end = nullptr;
            const double val = wcstod(v.text->c_str(), &end);
            if (end == v.text->c_str() || *end || !std::isfinite(val)) continue;
            maximum = std::max(maximum, std::abs(val));
            numbers.push_back({ i, val });
        }

        const int vis = std::max(1, (int)((m_dbGrid.bottom - cy) / (25.0f * s)));
        d.scrollRow = std::clamp(d.scrollRow, 0, std::max(0, (int)numbers.size() - vis));
        if (m_ui.Hot(m_dbGrid) && m_in.wheel) {
            d.scrollRow = std::clamp(d.scrollRow - m_in.wheel * 3, 0, std::max(0, (int)numbers.size() - vis));
        }

        if (numbers.empty()) {
            m_r.Text(TrText(L"Choose a numeric column.", L"Sayısal bir sütun seçin."),
                     D2D1::RectF(m_dbGrid.left + 12.0f * s, cy, m_dbGrid.right - 12.0f * s, cy + 36.0f * s), theme::TextMuted, 12.0f * s);
        } else {
            const float cLeft = m_dbGrid.left + 12.0f * s;
            const float cRight = m_dbGrid.right - 14.0f * s;
            const float lblW = std::min(180.0f * s, (cRight - cLeft) * 0.25f);
            const float valW = 86.0f * s;
            const float barLeft = cLeft + lblW + 10.0f * s;
            const float barRight = cRight - valW - 10.0f * s;
            const float origin = (barLeft + barRight) * 0.5f;
            const float extent = std::max(10.0f, (barRight - barLeft) * 0.48f);
            m_r.Line(origin, cy, origin, m_dbGrid.bottom - 6.0f * s, theme::BorderHi, 1.0f);
            for (int n = d.scrollRow; n < (int)numbers.size() && cy + 24.0f * s <= m_dbGrid.bottom; ++n) {
                const auto [i, val] = numbers[n];
                const float w = maximum ? (float)(val / maximum) * extent : 0.0f;
                const D2D1_RECT_F lR = D2D1::RectF(cLeft, cy, cLeft + lblW, cy + 22.0f * s);
                m_r.PushClip(lR);
                const std::wstring lbl = set.rows[i].empty() ? L"" : set.rows[i][0].text.value_or(L"NULL");
                m_r.Text(ElideTail(m_r, lbl, lblW, 10.5f * s), lR, theme::TextMuted, 10.5f * s);
                m_r.PopClip();
                m_r.FillRound(D2D1::RectF(std::min(origin, origin + w), cy + 3.0f * s, std::max(origin, origin + w), cy + 19.0f * s),
                              3.0f * s, val < 0 ? theme::Red : theme::Ac(), 0.78f);
                const D2D1_RECT_F vR = D2D1::RectF(cRight - valW, cy, cRight, cy + 22.0f * s);
                m_r.PushClip(vR);
                m_r.Text(set.rows[i][d.chartColumn].text.value_or(L""), vR, theme::TextHi, 10.5f * s, Renderer::Align::Right, false, true);
                m_r.PopClip();
                cy += 25.0f * s;
            }
        }
        m_r.PopClip();
        m_r.Text(std::to_wstring(set.rows.size()) + TrText(L" rows", L" satır"),
                 D2D1::RectF(a.left + 4.0f * s, m_dbGrid.bottom + 3.0f * s, a.right, a.bottom), theme::TextMuted, 10.5f * s);
        return;
    }

    // AAA Data Grid Geometry
    const float gutterW = std::max(44.0f * s, std::ceil(m_r.MeasureText(std::to_wstring(d.offset + (int64_t)set.rows.size()), 10.0f * s, true, true) + 14.0f * s));
    std::vector<char> numeric;
    for (size_t c = 0; c < set.columns.size(); ++c)
        numeric.push_back(db::NumericColumn(d.tableView && c < d.tableColumns.size() ? d.tableColumns[c].type : set.columns[c].type));
    const float headerH = 30.0f * s;
    const float rowH = 26.0f * s;
    const float sbThick = 9.0f * s;

    float totalColsW = 0.0f;
    for (float w : d.colWidths) totalColsW += w * s;
    const float dataLeft = m_dbGrid.left + gutterW;
    const bool needHScroll = totalColsW > (m_dbGrid.right - sbThick - dataLeft);
    const float dataBottom = m_dbGrid.bottom - (needHScroll ? sbThick : 0.0f);
    const float maxRowsF = std::max(1.0f, (dataBottom - m_dbGrid.top - headerH) / rowH);
    const int maxRows = std::max(1, (int)maxRowsF);
    const bool needVScroll = (int)set.rows.size() > maxRows;
    const float dataRight = m_dbGrid.right - (needVScroll ? sbThick : 0.0f);
    const float dataViewW = std::max(1.0f, dataRight - dataLeft);

    const float maxScrollX = std::max(0.0f, totalColsW - dataViewW);
    d.scrollX = std::clamp(d.scrollX, 0.0f, maxScrollX);

    // Handle active column resize / scroll drag
    if (m_dbDrag == DbDragKind::ColResize && m_dbDragCol >= 0 && m_dbDragCol < (int)d.colWidths.size()) {
        d.colWidths[m_dbDragCol] = std::clamp(m_dbDragStartVal + (m_in.mx - m_dbDragStartMouse) / s, 48.0f, 600.0f);
    } else if (m_dbDrag == DbDragKind::VScroll && set.rows.size() > (size_t)maxRows) {
        const float trackH = std::max(1.0f, dataBottom - (m_dbGrid.top + headerH));
        const int maxSR = std::max(1, (int)set.rows.size() - maxRows);
        const float frac = std::clamp((m_in.my - (m_dbGrid.top + headerH)) / trackH, 0.0f, 1.0f);
        d.scrollRow = std::clamp((int)std::lround(frac * maxSR), 0, maxSR);
    } else if (m_dbDrag == DbDragKind::HScroll && maxScrollX > 0.0f) {
        const float trackW = std::max(1.0f, dataRight - dataLeft);
        const float frac = std::clamp((m_in.mx - dataLeft) / trackW, 0.0f, 1.0f);
        d.scrollX = std::clamp(frac * maxScrollX, 0.0f, maxScrollX);
    }

    // Mouse wheel vertical & horizontal scrolling
    if (m_ui.Hot(m_dbGrid)) {
        if (m_in.hwheel != 0 && maxScrollX > 0.0f) {
            d.scrollX = std::clamp(d.scrollX + m_in.hwheel * 64.0f * s, 0.0f, maxScrollX);
        }
        if (m_in.wheel != 0) {
            if (m_in.wheelShift && maxScrollX > 0.0f) {
                d.scrollX = std::clamp(d.scrollX - m_in.wheel * 64.0f * s, 0.0f, maxScrollX);
            } else {
                d.scrollRow = std::clamp(d.scrollRow - m_in.wheel * 3, 0, std::max(0, (int)set.rows.size() - maxRows));
            }
        }
    }
    d.scrollRow = std::clamp(d.scrollRow, 0, std::max(0, (int)set.rows.size() - maxRows));

    // Top-left '#' corner header
    const D2D1_RECT_F cornerR = D2D1::RectF(m_dbGrid.left, m_dbGrid.top, dataLeft, m_dbGrid.top + headerH);
    m_r.Fill(cornerR, theme::Elevated);
    m_r.Text(L"#", cornerR, theme::TextMuted, 10.5f * s, Renderer::Align::Center, true);
    m_r.Line(cornerR.right, cornerR.top, cornerR.right, dataBottom, theme::BorderHi, 1.0f);
    if (m_ui.DblClicked(cornerR)) {
        ComputeAutoColWidths(m_r, d, set, s);
        d.scrollX = 0.0f;
    }

    // Column Headers with strict clipping & interactive right-edge resize dividers
    m_r.PushClip(D2D1::RectF(dataLeft, m_dbGrid.top, dataRight, m_dbGrid.top + headerH));
    float colX = dataLeft - d.scrollX;
    for (int c = 0; c < (int)set.columns.size(); ++c) {
        const float colW = (c < (int)d.colWidths.size() ? d.colWidths[c] : 140.0f) * s;
        const float colRight = colX + colW;
        if (colRight > dataLeft && colX < dataRight) {
            const D2D1_RECT_F visHdr = D2D1::RectF(std::max(dataLeft, colX), m_dbGrid.top, std::min(dataRight, colRight), m_dbGrid.top + headerH);
            const bool hdrHot = m_ui.Hot(visHdr);
            m_r.Fill(visHdr, hdrHot ? theme::Border : theme::Elevated);

            const D2D1_RECT_F divR = D2D1::RectF(std::max(dataLeft, colRight - 5.0f * s), m_dbGrid.top,
                                                 std::min(dataRight, colRight + 4.0f * s), m_dbGrid.top + headerH);
            const bool divHot = (divR.right > divR.left) && (m_ui.Hot(divR) || (m_dbDrag == DbDragKind::ColResize && m_dbDragCol == c));

            const bool isPk = (d.tableView && c < (int)d.tableColumns.size() && d.tableColumns[c].primaryKey);
            const std::wstring sortMark = (d.sortColumn == c) ? (d.descending ? L" ↓" : L" ↑") : L"";
            float titleLeft = colX + 8.0f * s;
            if (isPk && colRight - titleLeft > 42.0f * s) {
                const D2D1_RECT_F pkR = D2D1::RectF(titleLeft, m_dbGrid.top + 7.0f * s, titleLeft + 21.0f * s, m_dbGrid.top + headerH - 7.0f * s);
                DrawPillBadge(m_r, pkR, L"PK", theme::Ac(), s, true);
                titleLeft = pkR.right + 5.0f * s;
            }
            const D2D1_RECT_F hdrTxtR = D2D1::RectF(titleLeft, m_dbGrid.top, colRight - 6.0f * s, m_dbGrid.top + headerH);
            if (hdrTxtR.right > hdrTxtR.left) {
                m_r.PushClip(hdrTxtR);
                const float sortW = sortMark.empty() ? 0.0f : m_r.MeasureText(sortMark, 11.0f * s, true);
                const std::wstring fitHdr = ElideTail(m_r, set.columns[c].name, std::max(4.0f, hdrTxtR.right - hdrTxtR.left - sortW), 11.5f * s, true);
                m_r.Text(fitHdr + sortMark, hdrTxtR, d.sortColumn == c ? theme::AcHi() : theme::TextHi, 11.5f * s, Renderer::Align::Left, true);
                m_r.PopClip();
            }

            m_r.Line(colRight - 0.5f, m_dbGrid.top + 4.0f * s, colRight - 0.5f, m_dbGrid.top + headerH - 4.0f * s,
                     divHot ? theme::Ac() : theme::BorderHi, divHot ? 2.0f : 1.0f);

            if (divR.right > divR.left && m_ui.DblClicked(divR)) {
                ComputeAutoColWidths(m_r, d, set, s, c);
            } else if (divR.right > divR.left && m_ui.Hot(divR) && m_in.down && m_ui.PressIn(divR) && m_dbDrag == DbDragKind::None) {
                m_dbDrag = DbDragKind::ColResize;
                m_dbDragCol = c;
                m_dbDragStartMouse = m_in.mx;
                m_dbDragStartVal = d.colWidths[c];
            } else if (m_ui.Clicked(visHdr) && !m_ui.Hot(divR) && d.tableView && online) {
                if (d.sortColumn == c) d.descending = !d.descending;
                else { d.sortColumn = c; d.descending = false; }
                d.offset = 0;
                session.LoadTable(d.id);
                m_r.PopClip();
                m_r.PopClip();
                return;
            } else if (m_ui.RClicked(visHdr)) {
                std::vector<std::wstring> menu{
                    TrText(L"Sort Ascending", L"Artan Sırala"),
                    TrText(L"Sort Descending", L"Azalan Sırala"),
                    TrText(L"Filter by this Column", L"Bu Sütuna Göre Filtrele"),
                    TrText(L"Auto-fit Column", L"Sütunu Sığdır"),
                    TrText(L"Auto-fit All Columns", L"Tüm Sütunları Sığdır"),
                    TrText(L"Copy Column Name", L"Sütun Adını Kopyala")
                };
                POINT pt{ (LONG)m_in.mx, (LONG)m_in.my };
                ClientToScreen(m_hwnd, &pt);
                const int picked = ShowListMenu(pt, menu);
                if ((picked == 0 || picked == 1) && d.tableView && online) {
                    d.sortColumn = c;
                    d.descending = (picked == 1);
                    d.offset = 0;
                    session.LoadTable(d.id);
                } else if (picked == 2 && d.tableView && c < (int)d.tableColumns.size()) {
                    d.draftColumn = c;
                    if (db::FilterNeedsValue(d.draftOp)) m_ui.SetFocus(37290);
                    else ApplyDatabaseFilter(session, d);
                } else if (picked == 3) {
                    ComputeAutoColWidths(m_r, d, set, s, c);
                } else if (picked == 4) {
                    ComputeAutoColWidths(m_r, d, set, s);
                    d.scrollX = 0.0f;
                } else if (picked == 5) {
                    ClipboardSetText(m_hwnd, set.columns[c].name);
                    Toast(TrText(L"Column name copied", L"Sütun adı kopyalandı"));
                }
                m_r.PopClip();
                m_r.PopClip();
                return;
            }
        }
        colX = colRight;
    }
    m_r.PopClip();
    m_r.Line(m_dbGrid.left, m_dbGrid.top + headerH, dataRight, m_dbGrid.top + headerH, theme::BorderHi, 1.0f);

    // Data Rows
    const float rowsTop = m_dbGrid.top + headerH;
    bool clickedOutsideInline = (d.inlineEditing && !d.inlineJustOpened && m_in.clicked);
    bool inlineCellHit = false;

    for (int row = d.scrollRow; row < (int)set.rows.size() && row < d.scrollRow + maxRows; ++row) {
        const float ry = rowsTop + (row - d.scrollRow) * rowH;
        if (ry + rowH > dataBottom + 0.5f) break;

        const bool rowSelected = (row == d.selectedRow);
        const D2D1_RECT_F fullRowR = D2D1::RectF(m_dbGrid.left, ry, dataRight, ry + rowH);
        const bool rowHot = m_ui.Hot(fullRowR);
        m_r.Fill(fullRowR, rowSelected ? theme::Elevated : (rowHot ? theme::Elevated : (row % 2 ? theme::Surface : theme::Base)),
                 (!rowSelected && rowHot) ? 0.50f : 1.0f);
        m_r.Line(fullRowR.left, fullRowR.bottom, fullRowR.right, fullRowR.bottom, theme::Border, 0.5f);

        // Sticky '#' row-number gutter
        const D2D1_RECT_F gutR = D2D1::RectF(m_dbGrid.left, ry, dataLeft, ry + rowH);
        m_r.Fill(gutR, rowSelected ? theme::Elevated : theme::Surface);
        if (rowSelected) {
            m_r.Fill(D2D1::RectF(gutR.left, ry + 2.0f * s, gutR.left + 3.0f * s, ry + rowH - 2.0f * s), theme::Ac());
        }
        m_r.PushClip(gutR);
        m_r.Text(std::to_wstring(d.offset + row + 1),
                 D2D1::RectF(gutR.left + 3.0f * s, ry, gutR.right - 6.0f * s, ry + rowH),
                 rowSelected ? theme::AcHi() : theme::TextDim, 10.0f * s, Renderer::Align::Right, rowSelected, true);
        m_r.PopClip();
        m_r.Line(gutR.right, ry, gutR.right, ry + rowH, theme::BorderHi, 1.0f);

        if (m_ui.Clicked(gutR)) {
            d.selectedRow = row;
            m_ui.SetFocus(0);
        }
        if (m_ui.DblClicked(gutR) && d.tableView && online && !session.Connection().readOnly && !d.tableColumns.empty()) {
            d.selectedRow = row;
            d.editRow = set.rows[row];
            d.include.assign(d.tableColumns.size(), true);
            d.inserting = false;
            d.editing = true;
            d.editScroll = 0;
            d.inlineEditing = false;
            m_ui.SetFocus(0);
            m_r.PopClip();
            return;
        }

        // Data cells clipped strictly inside [dataLeft, dataRight]
        m_r.PushClip(D2D1::RectF(dataLeft, ry, dataRight, ry + rowH));
        colX = dataLeft - d.scrollX;
        for (int c = 0; c < (int)set.columns.size(); ++c) {
            const float colW = (c < (int)d.colWidths.size() ? d.colWidths[c] : 140.0f) * s;
            const float colRight = colX + colW;
            if (colRight > dataLeft && colX < dataRight && c < (int)set.rows[row].size()) {
                const D2D1_RECT_F visCellR = D2D1::RectF(std::max(dataLeft, colX), ry, std::min(dataRight, colRight), ry + rowH);
                const bool isEditingThis = (d.inlineEditing && d.inlineRow == row && d.inlineCol == c);

                if (isEditingThis) {
                    if (m_ui.Hot(visCellR)) inlineCellHit = true;
                    const bool nullableCol = (c < (int)d.tableColumns.size() && d.tableColumns[c].nullable);
                    const float nullBtnW = nullableCol ? 32.0f * s : 0.0f;
                    const D2D1_RECT_F fR = D2D1::RectF(visCellR.left + 1.0f * s, ry + 1.0f * s,
                                                       std::max(visCellR.left + 20.0f * s, visCellR.right - nullBtnW - (nullBtnW > 0 ? 3.0f * s : 1.0f * s)),
                                                       ry + rowH - 1.0f * s);
                    const std::wstring prev = d.inlineText;
                    if (m_ui.Field(37950, fR, d.inlineText, d.inlineNull ? L"NULL" : L"") && d.inlineText != prev) {
                        d.inlineNull = false;
                    }
                    if (nullableCol && visCellR.right - visCellR.left > 60.0f * s) {
                        const D2D1_RECT_F nBtnR = D2D1::RectF(visCellR.right - nullBtnW - 1.0f * s, ry + 2.0f * s,
                                                              visCellR.right - 1.0f * s, ry + rowH - 2.0f * s);
                        if (m_ui.Button(37951, nBtnR, L"∅", d.inlineNull, false, true)) {
                            d.inlineNull = !d.inlineNull;
                            if (d.inlineNull) d.inlineText.clear();
                            m_ui.SetFocus(37950);
                        }
                    }
                } else {
                    const auto& v = set.rows[row][c];
                    const bool cellActive = (rowSelected && d.selectedColumn == c);
                    if (cellActive) {
                        m_r.Fill(visCellR, theme::Ac(), 0.11f);
                        m_r.Stroke(visCellR, theme::Ac(), std::max(1.2f, 1.5f * s));
                    }

                    const D2D1_RECT_F padR = D2D1::RectF(colX + 8.0f * s, ry, colRight - 6.0f * s, ry + rowH);
                    if (padR.right > padR.left) {
                        m_r.PushClip(padR);
                        if (!v.text) {
                            const float nw = std::min(padR.right - padR.left, std::ceil(m_r.MeasureText(L"NULL", 9.5f * s, true) + 10.0f * s));
                            DrawPillBadge(m_r, D2D1::RectF(padR.left, ry + 5.0f * s, padR.left + nw, ry + rowH - 5.0f * s), L"NULL", theme::TextDim, s, true);
                        } else if (v.binary) {
                            const std::wstring label = v.text->empty() ? L"[BLOB]" : Trunc(*v.text, 32);
                            const float bw = std::min(padR.right - padR.left, std::ceil(m_r.MeasureText(label, 9.5f * s, true) + 10.0f * s));
                            DrawPillBadge(m_r, D2D1::RectF(padR.left, ry + 5.0f * s, padR.left + bw, ry + rowH - 5.0f * s), label, theme::Amber, s, true);
                        } else {
                            const std::wstring clean = SanitizeSingleLine(*v.text, 256);
                            const std::wstring fitVal = ElideTail(m_r, clean, std::max(4.0f, padR.right - padR.left), 11.5f * s, false);
                            m_r.Text(fitVal, padR, theme::Text, 11.5f * s, numeric[c] ? Renderer::Align::Right : Renderer::Align::Left);
                        }
                        m_r.PopClip();
                    }
                    m_r.Line(colRight - 0.5f, ry, colRight - 0.5f, ry + rowH, theme::Border, 0.7f);

                    if (m_ui.Clicked(visCellR) && !m_ui.DblClicked(visCellR)) {
                        d.selectedRow = row;
                        d.selectedColumn = c;
                        if (!d.inlineEditing) m_ui.SetFocus(0);
                    }
                    if (m_ui.DblClicked(visCellR)) {
                        d.selectedRow = row;
                        d.selectedColumn = c;
                        if (d.inlineEditing) CommitInlineCellEdit(session, d, 0);
                        if (!BeginInlineCellEdit(session, d, row, c)) {
                            d.inspecting = true;
                            d.inspectRow = row;
                            d.inspectCol = c;
                            d.inspectScroll = 0;
                        }
                        m_r.PopClip();
                        m_r.PopClip();
                        return;
                    }
                    if (m_ui.RClicked(visCellR)) {
                        d.selectedRow = row;
                        d.selectedColumn = c;
                        const bool canEditTable = d.tableView && online && !session.Connection().readOnly && c < (int)d.tableColumns.size();
                        std::vector<std::wstring> menu;
                        std::vector<int> acts;
                        if (canEditTable) {
                            menu.push_back(TrText(L"Edit Cell Inline", L"Hücreyi Düzenle")); acts.push_back(1);
                            menu.push_back(TrText(L"Edit Row...", L"Satırı Düzenle...")); acts.push_back(2);
                        }
                        menu.push_back(TrText(L"Inspect Full Value", L"Tam Değeri İncele")); acts.push_back(3);
                        menu.push_back(TrText(L"Copy Cell", L"Hücreyi Kopyala")); acts.push_back(4);
                        menu.push_back(TrText(L"Copy Row (CSV)", L"Satırı Kopyala (CSV)")); acts.push_back(5);
                        menu.push_back(TrText(L"Copy Row (JSON)", L"Satırı Kopyala (JSON)")); acts.push_back(6);
                        if (d.tableView && online && c < (int)d.tableColumns.size() && !v.binary && !v.truncated) {
                            menu.push_back(TrText(L"Only This Value", L"Yalnız Bu Değer")); acts.push_back(7);
                            menu.push_back(TrText(L"Exclude This Value", L"Bu Değeri Hariç Tut")); acts.push_back(9);
                        }
                        if (canEditTable) {
                            menu.push_back(TrText(L"Delete Row...", L"Satırı Sil...")); acts.push_back(8);
                        }
                        POINT pt{ (LONG)m_in.mx, (LONG)m_in.my };
                        ClientToScreen(m_hwnd, &pt);
                        const int picked = ShowListMenu(pt, menu);
                        if (picked >= 0 && picked < (int)acts.size()) {
                            switch (acts[picked]) {
                            case 1: BeginInlineCellEdit(session, d, row, c); break;
                            case 2:
                                d.editRow = set.rows[row];
                                d.include.assign(d.tableColumns.size(), true);
                                d.inserting = false;
                                d.editing = true;
                                d.editScroll = 0;
                                m_ui.SetFocus(0);
                                break;
                            case 3:
                                d.inspecting = true;
                                d.inspectRow = row;
                                d.inspectCol = c;
                                d.inspectScroll = 0;
                                m_ui.SetFocus(0);
                                break;
                            case 4:
                                ClipboardSetText(m_hwnd, v.text.value_or(L"NULL"));
                                Toast(TrText(L"Cell copied", L"Hücre kopyalandı"));
                                break;
                            case 5:
                            case 6: {
                                db::ResultSet one;
                                one.columns = set.columns;
                                one.rows.push_back(set.rows[row]);
                                ClipboardSetText(m_hwnd, acts[picked] == 5 ? db::Csv(one) : db::JsonRows(one));
                                Toast(TrText(L"Row copied", L"Satır kopyalandı"));
                                break;
                            }
                            case 7:
                            case 9:
                                d.draftColumn = c;
                                d.draftOp = acts[picked] == 7 ? (v.text ? db::FilterOp::Equals : db::FilterOp::IsNull)
                                                              : (v.text ? db::FilterOp::NotEquals : db::FilterOp::NotNull);
                                d.draftFilter = v.text.value_or(L"");
                                ApplyDatabaseFilter(session, d);
                                break;
                            case 8:
                                if (MessageBoxW(m_hwnd, TrText(L"Delete the selected row?", L"Seçilen satır silinsin mi?"),
                                                L"FullTerminal", MB_OKCANCEL | MB_ICONWARNING) == IDOK) {
                                    d.editRow = set.rows[row];
                                    d.include.assign(d.tableColumns.size(), true);
                                    d.inserting = false;
                                    std::wstring err;
                                    if (!session.SaveRow(d.id, true, err)) Toast(err);
                                }
                                break;
                            default: break;
                            }
                        }
                        m_r.PopClip();
                        m_r.PopClip();
                        return;
                    }
                }
            }
            colX = colRight;
        }
        m_r.PopClip();
    }

    if (clickedOutsideInline && !inlineCellHit) {
        CommitInlineCellEdit(session, d, 0);
    }

    // Visual Vertical & Horizontal Scrollbars
    if (needVScroll) {
        const D2D1_RECT_F track = D2D1::RectF(dataRight, rowsTop, m_dbGrid.right, dataBottom);
        m_r.Fill(track, theme::Base);
        const float trackH = std::max(1.0f, track.bottom - track.top);
        const float ratio = (float)maxRows / (float)set.rows.size();
        const float thumbH = std::max(24.0f * s, trackH * ratio);
        const int maxSR = std::max(1, (int)set.rows.size() - maxRows);
        const float thumbY = track.top + ((float)d.scrollRow / (float)maxSR) * (trackH - thumbH);
        const D2D1_RECT_F thumb = D2D1::RectF(track.left + 2.0f * s, thumbY, track.right - 2.0f * s, thumbY + thumbH);
        const bool vHot = m_ui.Hot(track) || m_dbDrag == DbDragKind::VScroll;
        m_r.FillRound(thumb, 3.0f * s, vHot ? theme::Ac() : theme::BorderHi);
        if (m_ui.Hot(track) && m_in.down && m_ui.PressIn(track) && m_dbDrag == DbDragKind::None) {
            m_dbDrag = DbDragKind::VScroll;
        }
    }
    if (needHScroll) {
        const D2D1_RECT_F track = D2D1::RectF(dataLeft, dataBottom, dataRight, m_dbGrid.bottom);
        m_r.Fill(track, theme::Base);
        const float trackW = std::max(1.0f, track.right - track.left);
        const float ratio = dataViewW / std::max(1.0f, totalColsW);
        const float thumbW = std::max(28.0f * s, trackW * ratio);
        const float thumbX = track.left + (d.scrollX / std::max(1.0f, maxScrollX)) * (trackW - thumbW);
        const D2D1_RECT_F thumb = D2D1::RectF(thumbX, track.top + 2.0f * s, thumbX + thumbW, track.bottom - 2.0f * s);
        const bool hHot = m_ui.Hot(track) || m_dbDrag == DbDragKind::HScroll;
        m_r.FillRound(thumb, 3.0f * s, hHot ? theme::Ac() : theme::BorderHi);
        if (m_ui.Hot(track) && m_in.down && m_ui.PressIn(track) && m_dbDrag == DbDragKind::None) {
            m_dbDrag = DbDragKind::HScroll;
        }
    }

    m_r.PopClip();

    // Footer & Pagination Bar
    const float fy = m_dbGrid.bottom + 4.0f * s;
    const float fh = 22.0f * s;
    float frx = a.right;

    if (d.tableView) {
        const bool paging = session.Connection().engine != db::Engine::Odbc;
        const bool hasNext = d.result.sets[0].limited && paging;
        const int size = std::max(1, d.pageSize);
        const int64_t pages = d.totalRows >= 0 ? std::max<int64_t>(1, (d.totalRows + size - 1) / size) : -1;
        const float navW = 26.0f * s;
        const auto go = [&](int64_t offset) {
            d.offset = std::max<int64_t>(0, offset);
            d.scrollRow = 0;
            d.selectedRow = -1;
            session.LoadTable(d.id);
        };
        const auto nav = [&](int id, const wchar_t* label, bool enabled) {
            const D2D1_RECT_F r = D2D1::RectF(frx - navW, fy, frx, fy + fh);
            frx -= navW + 4.0f * s;
            return m_ui.Button(id, r, label, false, false, online && enabled);
        };
        if (nav(37303, L"»", hasNext && pages > 0)) go((pages - 1) * size);
        if (nav(37301, L"›", hasNext)) go(d.offset + size);
        const std::wstring pageLbl = TrText(L"Page ", L"Sayfa ") + GroupDigits(d.offset / size + 1) + (pages > 0 ? L" / " + GroupDigits(pages) : L"");
        const float pageW = std::ceil(m_r.MeasureText(pageLbl, 10.5f * s, true) + 10.0f * s);
        m_r.Text(pageLbl, D2D1::RectF(frx - pageW, fy, frx, fy + fh), theme::Text, 10.5f * s, Renderer::Align::Center, true);
        frx -= pageW + 4.0f * s;
        if (nav(37300, L"‹", d.offset > 0)) go(d.offset - size);
        if (nav(37304, L"«", d.offset > 0)) go(0);
        frx -= 4.0f * s;

        const std::wstring sizeLbl = std::to_wstring(size) + TrText(L" / page ▾", L" / sayfa ▾");
        const float sizeW = MeasureBtnW(m_r, sizeLbl, s, 60.0f, 12.0f);
        const D2D1_RECT_F sizeR = D2D1::RectF(frx - sizeW, fy, frx, fy + fh);
        frx -= sizeW + 6.0f * s;
        if (m_ui.Button(37305, sizeR, sizeLbl, false, false, online)) {
            const int sizes[] = { 50, 100, 200, 500, 1000 };
            std::vector<std::wstring> menu;
            for (const int n : sizes) menu.push_back(std::to_wstring(n));
            POINT pt{ (LONG)sizeR.left, (LONG)sizeR.bottom };
            ClientToScreen(m_hwnd, &pt);
            const int picked = ShowListMenu(pt, menu);
            if (picked >= 0 && picked < (int)std::size(sizes) && sizes[picked] != size) {
                d.pageSize = sizes[picked];
                go(d.offset / d.pageSize * d.pageSize);
            }
            return;
        }
        if (d.totalRows < 0) {
            const std::wstring countLbl = TrText(L"Count rows", L"Satırları say");
            const float countW = MeasureBtnW(m_r, countLbl, s, 60.0f, 14.0f);
            if (m_ui.Button(37306, D2D1::RectF(frx - countW, fy, frx, fy + fh), countLbl, false, false, online)) session.CountRows(d.id);
            frx -= countW + 6.0f * s;
        }
    }

    const std::wstring fitLbl = TrText(L"Auto-fit", L"Sığdır");
    const float fitW = MeasureBtnW(m_r, fitLbl, s, 54.0f, 14.0f);
    if (m_ui.Button(37310, D2D1::RectF(frx - fitW, fy, frx, fy + fh), fitLbl)) {
        ComputeAutoColWidths(m_r, d, set, s);
        d.scrollX = 0.0f;
    }
    frx -= fitW + 10.0f * s;

    std::wstring summary;
    if (d.tableView && !set.rows.empty()) {
        summary = GroupDigits(d.offset + 1) + L"–" + GroupDigits(d.offset + (int64_t)set.rows.size()) +
            (d.totalRows >= 0 ? L" / " + GroupDigits(d.totalRows) : set.limited ? L"+" : L"") + TrText(L" rows", L" satır");
    } else {
        summary = GroupDigits((int64_t)set.rows.size()) + TrText(L" rows", L" satır") +
            (set.limited ? TrText(L" (first rows only)", L" (yalnız ilk satırlar)") : L"");
    }
    if (set.affected >= 0) summary += L"  ·  " + std::to_wstring(set.affected) + TrText(L" affected", L" etkilendi");
    summary += L"  ·  " + std::to_wstring((int)d.result.milliseconds) + L" ms";
    if (d.selectedRow >= 0 && !set.columns.empty()) {
        summary += L"  ·  R" + std::to_wstring(d.offset + d.selectedRow + 1) +
            L":C" + std::to_wstring(std::clamp(d.selectedColumn, 0, (int)set.columns.size() - 1) + 1);
    }

    float flx = a.left + 4.0f * s;
    if (d.tableView && d.filterColumn >= 0 && d.filterColumn < (int)d.tableColumns.size()) {
        const std::wstring chipTxt = d.tableColumns[d.filterColumn].name + L" " + FilterOpLabel(d.filterOp) + (db::FilterNeedsValue(d.filterOp) ? L" " + Trunc(d.filter, 12) : L"") + L" ×";
        const float chipW = std::min(190.0f * s, std::ceil(m_r.MeasureText(chipTxt, 10.0f * s, true) + 14.0f * s));
        if (flx + chipW < frx - 90.0f * s) {
            const D2D1_RECT_F chipR = D2D1::RectF(flx, fy + 1.0f * s, flx + chipW, fy + fh - 1.0f * s);
            DrawPillBadge(m_r, chipR, chipTxt, theme::Ac(), s, true);
            if (m_ui.Clicked(chipR) && online) {
                d.draftColumn = -1;
                d.draftFilter.clear();
                ApplyDatabaseFilter(session, d);
            }
            flx += chipW + 10.0f * s;
        }
    }
    if (frx > flx + 20.0f * s) {
        const D2D1_RECT_F sumR = D2D1::RectF(flx, fy, frx, fy + fh);
        m_r.PushClip(sumR);
        m_r.Text(ElideTail(m_r, summary, sumR.right - sumR.left, 10.5f * s), sumR, theme::TextMuted, 10.5f * s);
        m_r.PopClip();
    }
}

void MainWindow::DrawDatabaseRowEditor(const D2D1_RECT_F& a, db::Session& session, db::Document& d) {
    const float s = m_lay.scale;
    const float w = std::min(680.0f * s, a.right - a.left - 24.0f * s);
    const float h = std::min(540.0f * s, a.bottom - a.top - 24.0f * s);
    const float x = (a.left + a.right - w) * 0.5f;
    const float top = (a.top + a.bottom - h) * 0.5f;
    const D2D1_RECT_F r = D2D1::RectF(x, top, x + w, top + h);
    m_dbRowEditor = r;

    m_r.Fill(a, 0x000000, 0.72f);
    m_r.FillRound(r, 10.0f * s, theme::Surface);
    m_r.StrokeRound(r, 10.0f * s, theme::BorderHi, 1.0f);

    const float left = x + 18.0f * s;
    const float right = x + w - 18.0f * s;
    const float hdrH = 46.0f * s;
    m_r.Line(r.left, top + hdrH, r.right, top + hdrH, theme::Border, 1.0f);

    const std::wstring title = d.inserting
        ? (d.table.name + L"  ·  " + TrText(L"Insert Row", L"Satır Ekle"))
        : (d.table.name + L"  ·  " + TrText(L"Edit Row", L"Satırı Düzenle"));
    const D2D1_RECT_F xBtn = D2D1::RectF(right - 24.0f * s, top + 11.0f * s, right, top + 35.0f * s);
    m_r.Text(title, D2D1::RectF(left, top + 6.0f * s, xBtn.left - 8.0f * s, top + 28.0f * s), theme::TextHi, 13.5f * s, Renderer::Align::Left, true);
    m_r.Text(d.inserting
                 ? TrText(L"Unchecked fields use table defaults", L"İşaretsiz alanlar tablo varsayılanını kullanır")
                 : TrText(L"Primary key verified parameterized update", L"Birincil anahtar doğrulamalı parametreli güncelleme"),
             D2D1::RectF(left, top + 27.0f * s, xBtn.left - 8.0f * s, top + 43.0f * s), theme::TextMuted, 10.0f * s);
    DrawMiniCloseButton(m_r, xBtn, m_ui.Hot(xBtn), s);
    if (m_ui.Clicked(xBtn)) {
        d.editing = d.inserting = false;
        m_ui.SetFocus(0);
        return;
    }

    const float listTop = top + hdrH + 10.0f * s;
    const float listBot = top + h - 78.0f * s;
    const float itemStep = 60.0f * s;
    const int count = std::max(1, (int)((listBot - listTop) / itemStep));
    d.editScroll = std::clamp(d.editScroll, 0, std::max(0, (int)d.tableColumns.size() - count));
    if (m_ui.Hot(r) && m_in.wheel) {
        d.editScroll = std::clamp(d.editScroll - m_in.wheel * 2, 0, std::max(0, (int)d.tableColumns.size() - count));
    }

    float y = listTop;
    for (int i = d.editScroll; i < (int)d.tableColumns.size() && i < d.editScroll + count; ++i) {
        const auto& c = d.tableColumns[i];
        if (i >= (int)d.editRow.size()) break;
        auto& v = d.editRow[i];
        const bool editable = !c.generated && !v.binary && !v.truncated && !session.busy;

        m_r.Text(c.name, D2D1::RectF(left, y, right - 180.0f * s, y + 18.0f * s), c.primaryKey ? theme::AcHi() : theme::TextHi, 11.0f * s, Renderer::Align::Left, true);
        m_r.Text(c.type + (c.primaryKey ? L"  · PK" : L"") + (!editable ? TrText(L"  · RO", L"  · Salt Okunur") : L""),
                 D2D1::RectF(left + 120.0f * s, y, right, y + 18.0f * s), theme::TextMuted, 10.0f * s, Renderer::Align::Right, false, true);
        y += 20.0f * s;

        if (d.inserting) {
            bool include = d.include[i];
            if (m_ui.Check(37500 + i * 4, D2D1::RectF(left, y, left + 26.0f * s, y + 28.0f * s), include, L"") && editable) {
                d.include[i] = include;
            }
        }
        const float fieldX = left + (d.inserting ? 32.0f * s : 0.0f);
        auto text = v.text.value_or(L"");
        if (editable) {
            if (m_ui.Field(37501 + i * 4, D2D1::RectF(fieldX, y, right - 84.0f * s, y + 28.0f * s), text, v.text ? L"" : L"NULL")) {
                v.text = text;
                if (d.inserting) d.include[i] = true;
            }
        } else {
            m_r.FillRound(D2D1::RectF(fieldX, y, right - 84.0f * s, y + 28.0f * s), 4.0f * s, theme::Base);
            m_r.Text(ElideTail(m_r, v.text.value_or(L"NULL"), std::max(10.0f, right - 96.0f * s - fieldX), 11.0f * s),
                     D2D1::RectF(fieldX + 8.0f * s, y, right - 90.0f * s, y + 28.0f * s), theme::TextDim, 11.0f * s);
        }
        bool isNull = !v.text;
        if (editable && m_ui.Check(37502 + i * 4, D2D1::RectF(right - 76.0f * s, y, right, y + 28.0f * s), isNull, L"NULL")) {
            v.text = isNull ? std::nullopt : std::optional<std::wstring>(L"");
            if (d.inserting) d.include[i] = true;
        }
        y += 38.0f * s;
    }

    m_r.Line(r.left, top + h - 72.0f * s, r.right, top + h - 72.0f * s, theme::Border, 1.0f);
    Toolbar bar{ m_ui, m_r, s, left, right, left, top + h - 64.0f * s, 29.0f * s, 37800 };
    if (bar.Button(TrText(L"Save row", L"Satırı kaydet"), 102.0f, true, !session.busy)) {
        std::wstring error;
        if (!session.SaveRow(d.id, false, error)) Toast(error);
    }
    if (bar.Button(TrText(L"Cancel", L"Vazgeç"), 76.0f, false, !session.busy)) {
        d.editing = d.inserting = false;
        m_ui.SetFocus(0);
    }
    if (!d.inserting) {
        const std::wstring delLbl = TrText(L"Delete row", L"Satırı sil");
        const float delW = MeasureBtnW(m_r, delLbl, s, 94.0f, 18.0f);
        if (m_ui.Button(37810, D2D1::RectF(right - delW, top + h - 64.0f * s, right, top + h - 35.0f * s), delLbl, false, true, !session.busy)) {
            if (MessageBoxW(m_hwnd, TrText(L"Delete the selected row?", L"Seçilen satır silinsin mi?"),
                            L"FullTerminal", MB_OKCANCEL | MB_ICONWARNING) == IDOK) {
                std::wstring error;
                if (!session.SaveRow(d.id, true, error)) Toast(error);
            }
        }
    }
    m_r.Text(session.error.empty()
                 ? TrText(L"NULL and empty text are distinct. Scroll for more columns.", L"NULL ve boş metin farklıdır. Diğer sütunlar için kaydırın.")
                 : session.error,
             D2D1::RectF(left, top + h - 30.0f * s, right, top + h - 6.0f * s),
             session.error.empty() ? theme::TextMuted : theme::Red, 10.0f * s, Renderer::Align::Left, false, false, 1.0f, true);
}

void MainWindow::DrawDatabaseCellInspector(const D2D1_RECT_F& a, db::Session& session, db::Document& d) {
    if (d.result.sets.empty()) { d.inspecting = false; return; }
    const auto& set = d.result.sets[std::min(d.resultIndex, d.result.sets.size() - 1)];
    if (d.inspectRow < 0 || d.inspectRow >= (int)set.rows.size() ||
        d.inspectCol < 0 || d.inspectCol >= (int)set.columns.size() ||
        d.inspectCol >= (int)set.rows[d.inspectRow].size()) {
        d.inspecting = false;
        return;
    }

    const float s = m_lay.scale;
    const float w = std::min(920.0f * s, a.right - a.left - 28.0f * s);
    const float h = std::min(640.0f * s, a.bottom - a.top - 28.0f * s);
    const float x = (a.left + a.right - w) * 0.5f;
    const float top = (a.top + a.bottom - h) * 0.5f;
    const D2D1_RECT_F r = D2D1::RectF(x, top, x + w, top + h);

    m_r.Fill(a, 0x000000, 0.72f);
    m_r.FillRound(r, 10.0f * s, theme::Surface);
    m_r.StrokeRound(r, 10.0f * s, theme::BorderHi, 1.0f);

    const float left = x + 16.0f * s;
    const float right = x + w - 16.0f * s;
    const D2D1_RECT_F xBtn = D2D1::RectF(right - 24.0f * s, top + 10.0f * s, right, top + 34.0f * s);
    const auto& col = set.columns[d.inspectCol];
    const auto& val = set.rows[d.inspectRow][d.inspectCol];
    const std::wstring type = d.tableView && d.inspectCol < (int)d.tableColumns.size() ? d.tableColumns[d.inspectCol].type : col.type;
    const int area = InspectAreaId(d);

    const std::wstring raw = !val.text ? L"NULL" : val.binary && val.text->empty() ? L"[BLOB]" : *val.text;
    if (d.inspectSource != raw || d.inspectText.empty()) {
        d.inspectSource = raw;
        d.inspectText = val.text && !val.binary && !val.truncated ? db::PrettyJson(raw) : std::wstring{};
        d.inspectJson = !d.inspectText.empty() && d.inspectText != raw;
        if (d.inspectText.empty()) d.inspectText = raw;
        d.inspectRaw = false;
        m_ui.ForgetArea(area);
        m_ui.SetFocus(area);
        m_ui.MoveCaret(0);
    }

    m_r.Text(ElideTail(m_r, col.name + (type.empty() ? L"" : L"  ·  " + type), xBtn.left - left - 8.0f * s, 13.0f * s, true),
             D2D1::RectF(left, top + 8.0f * s, xBtn.left - 8.0f * s, top + 32.0f * s), theme::TextHi, 13.0f * s, Renderer::Align::Left, true);
    DrawMiniCloseButton(m_r, xBtn, m_ui.Hot(xBtn), s);
    bool close = m_ui.Clicked(xBtn);
    m_r.Line(r.left, top + 40.0f * s, r.right, top + 40.0f * s, theme::Border, 1.0f);

    AreaOptions look;
    look.readOnly = look.wrap = true;
    auto& shown = d.inspectRaw ? d.inspectSource : d.inspectText;
    m_ui.TextArea(area, D2D1::RectF(left, top + 50.0f * s, right, top + h - 54.0f * s), shown, val.text ? TrText(L"(empty text)", L"(boş metin)") : L"NULL", true, look);

    const float footY = top + h - 42.0f * s;
    const std::wstring cpLbl = TrText(L"Copy Value", L"Değeri Kopyala");
    const float cpW = MeasureBtnW(m_r, cpLbl, s, 96.0f, 18.0f);
    if (m_ui.Button(37960, D2D1::RectF(left, footY, left + cpW, footY + 28.0f * s), cpLbl, true)) {
        ClipboardSetText(m_hwnd, raw);
        Toast(TrText(L"Value copied", L"Değer kopyalandı"));
    }
    float fx = left + cpW + 8.0f * s;
    if (d.inspectJson) {
        const std::wstring jsLbl = d.inspectRaw ? TrText(L"Formatted JSON", L"Biçimli JSON") : TrText(L"Raw text", L"Ham metin");
        const float jsW = MeasureBtnW(m_r, jsLbl, s, 86.0f, 18.0f);
        if (m_ui.Button(37962, D2D1::RectF(fx, footY, fx + jsW, footY + 28.0f * s), jsLbl)) d.inspectRaw = !d.inspectRaw;
        fx += jsW + 8.0f * s;
    }
    const std::wstring clLbl = TrText(L"Close", L"Kapat");
    const float clW = MeasureBtnW(m_r, clLbl, s, 72.0f, 18.0f);
    close |= m_ui.Button(37961, D2D1::RectF(right - clW, footY, right, footY + 28.0f * s), clLbl);
    const std::wstring note = val.truncated ? TrText(L"Truncated in the grid · export to get the full value", L"Izgarada kısaltıldı · tam değer için dışa aktarın")
        : val.text && !val.binary ? GroupDigits((int64_t)val.text->size()) + TrText(L" characters", L" karakter") : std::wstring{};
    if (!note.empty() && right - clW - fx > 40.0f * s) {
        m_r.Text(ElideTail(m_r, note, right - clW - fx - 8.0f * s, 10.5f * s), D2D1::RectF(fx, footY, right - clW - 8.0f * s, footY + 28.0f * s),
                 val.truncated ? theme::Amber : theme::TextMuted, 10.5f * s);
    }
    if (close) {
        d.inspecting = false;
        m_ui.SetFocus(0);
    }
    (void)session;
}

} // namespace ft
