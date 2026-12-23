#include "database/SqlSyntax.h"
#include "ui/Ui.h"
#include "ui/Theme.h"
#include "core/Platform.h"
#include "core/Utf8.h"

#if !defined(_WIN32)
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <chrono>
#include <unistd.h>
#ifdef None
#undef None
#endif
#ifdef Status
#undef Status
#endif
#ifdef Success
#undef Success
#endif
#ifdef True
#undef True
#endif
#ifdef False
#undef False
#endif
#endif

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>

namespace ft {
namespace {

constexpr size_t kMaxPaste = 4096;   // tek satirlik alana yapistirma tavani

bool IsLowSurrogate(wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; }

bool IsDigitW(wchar_t c) { return c >= L'0' && c <= L'9'; }

int HexVal(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

// Yalniz rakamlardan olusan, tasmayacak uzunlukta metni cozer.
bool ParseDigits(const std::wstring& s, long long& out) {
    if (s.empty() || s.size() > 9) return false;
    long long v = 0;
    for (wchar_t c : s) {
        if (!IsDigitW(c)) return false;
        v = v * 10 + (c - L'0');
    }
    out = v;
    return true;
}

// "#RRGGBB" veya "RRGGBB"; tam alti hane sart, wcstoul tasmasi olmaz.
bool ParseHex6(const std::wstring& s, uint32_t& out) {
    const size_t i0 = (!s.empty() && s[0] == L'#') ? 1 : 0;
    if (s.size() - i0 != 6) return false;
    uint32_t v = 0;
    for (size_t i = i0; i < s.size(); ++i) {
        const int d = HexVal(s[i]);
        if (d < 0) return false;
        v = (v << 4) | (uint32_t)d;
    }
    out = v & 0xFFFFFFu;
    return true;
}

std::wstring FormatHex6(uint32_t v) {
    wchar_t b[16];
    swprintf(b, sizeof(b) / sizeof(wchar_t), L"#%06X", v & 0xFFFFFFu);
    return b;
}

} // namespace

// ------------------------------------------------------------------ pano ---

#if defined(_WIN32)
std::wstring ClipboardGetText(HWND owner) {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return {};
    // Panoyu baska bir surec tutuyor olabilir; birkac kez dene.
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(owner)) {
            std::wstring out;
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                if (const wchar_t* p = (const wchar_t*)GlobalLock(h)) {
                    out = p;
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
            return out;
        }
        Sleep(12);
    }
    return {};
}

bool ClipboardSetText(HWND owner, const std::wstring& text) {
    if (text.empty()) return false;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(owner)) {
            EmptyClipboard();
            bool ok = false;
            const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
            if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                if (void* p = GlobalLock(g)) {
                    memcpy(p, text.c_str(), bytes);
                    GlobalUnlock(g);
                    ok = (SetClipboardData(CF_UNICODETEXT, g) != nullptr);
                    if (!ok) GlobalFree(g);
                } else {
                    GlobalFree(g);
                }
            }
            CloseClipboard();
            return ok;
        }
        Sleep(12);
    }
    return false;
}
#else
static std::wstring s_uiClipboard;

std::wstring ClipboardGetText(HWND owner) {
    if (owner) {
        auto* lh = reinterpret_cast<LinuxWindowHandle*>(owner);
        if (lh && lh->display && lh->window) {
            Display* dpy = reinterpret_cast<Display*>(lh->display);
            Window win = static_cast<Window>(lh->window);
            Atom clipAtom = XInternAtom(dpy, "CLIPBOARD", 0);
            Window clipOwner = XGetSelectionOwner(dpy, clipAtom);
            if (clipOwner == win) {
                return s_uiClipboard;
            }
            if (clipOwner != 0) {
                Atom utf8Atom = XInternAtom(dpy, "UTF8_STRING", 0);
                Atom propAtom = XInternAtom(dpy, "FT_CLIP_PROP", 0);
                XConvertSelection(dpy, clipAtom, utf8Atom, propAtom, win, 0L /*CurrentTime*/);
                XFlush(dpy);

                auto start = std::chrono::steady_clock::now();
                XEvent ev;
                bool got = false;
                while (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count() < 120) {
                    if (XCheckTypedWindowEvent(dpy, win, SelectionNotify, &ev)) {
                        got = true;
                        break;
                    }
                    usleep(3000);
                }

                if (got && ev.xselection.property != 0) {
                    Atom actualType = 0;
                    int actualFormat = 0;
                    unsigned long nitems = 0, bytesAfter = 0;
                    unsigned char* data = nullptr;
                    if (XGetWindowProperty(dpy, win, ev.xselection.property, 0, 1024 * 1024,
                                           0, AnyPropertyType, &actualType, &actualFormat,
                                           &nitems, &bytesAfter, &data) == 0 && data) {
                        std::string u8(reinterpret_cast<char*>(data), nitems);
                        XFree(data);
                        XDeleteProperty(dpy, win, ev.xselection.property);
                        if (!u8.empty()) {
                            s_uiClipboard = Utf8ToWide(u8);
                            return s_uiClipboard;
                        }
                    }
                }
            }
        }
    }
    return s_uiClipboard;
}

bool ClipboardSetText(HWND owner, const std::wstring& text) {
    s_uiClipboard = text;
    if (owner) {
        auto* lh = reinterpret_cast<LinuxWindowHandle*>(owner);
        if (lh && lh->display && lh->window) {
            Display* dpy = reinterpret_cast<Display*>(lh->display);
            Window win = static_cast<Window>(lh->window);
            Atom clipAtom = XInternAtom(dpy, "CLIPBOARD", 0);
            Atom primAtom = XA_PRIMARY;
            XSetSelectionOwner(dpy, clipAtom, win, 0L /*CurrentTime*/);
            XSetSelectionOwner(dpy, primAtom, win, 0L /*CurrentTime*/);
            XFlush(dpy);
        }
    }
    return true;
}
#endif

// ---------------------------------------------------------------- cerceve ---

void Ui::Begin(UiInput& in, float scale) {
    m_in = &in;
    m_s = scale;
    if (!in.down) m_dragField = 0;   // fare birakildiysa surukleme biter
}

void Ui::End() {
    if (m_in) {
        m_in->chars.clear();
        m_in->keys.clear();
        if (m_in->clicked) m_in->px = m_in->py = -1.0f;   // basis bu tikla tuketildi
        m_in->clicked = false;
        m_in->dblClick = false;
        m_in->rclicked = false;
        m_in->mclicked = false;
        m_in->wheelShift = false;
        m_in->wheel = 0;
        m_in->hwheel = 0;
    }
    m_in = nullptr;
}

void Ui::SetFocus(int id) {
    m_focus = id;
    m_caret = -1;
    m_anchor = -1;
    m_fieldOffset = 0.0f;
    m_dragField = 0;
}

bool Ui::Hot(const D2D1_RECT_F& r) const {
    if (!m_in) return false;
    return m_in->mx >= r.left && m_in->mx < r.right &&
           m_in->my >= r.top && m_in->my < r.bottom;
}

bool Ui::PressIn(const D2D1_RECT_F& r) const {
    if (!m_in) return false;
    return m_in->px >= r.left && m_in->px < r.right &&
           m_in->py >= r.top && m_in->py < r.bottom;
}

bool Ui::Clicked(const D2D1_RECT_F& r) const {
    return m_in && (m_in->clicked || m_in->dblClick) && Hot(r) && PressIn(r);
}

bool Ui::DblClicked(const D2D1_RECT_F& r) const {
    return m_in && m_in->dblClick && Hot(r) && PressIn(r);
}

bool Ui::RClicked(const D2D1_RECT_F& r) const {
    return m_in && m_in->rclicked && Hot(r);
}

bool Ui::MClicked(const D2D1_RECT_F& r) const {
    return m_in && m_in->mclicked && Hot(r);
}

// ---------------------------------------------------------------- buton ----

bool Ui::Button(int id, const D2D1_RECT_F& r, const std::wstring& label,
                bool primary, bool danger, bool enabled) {
    const bool hot = enabled && Hot(r);
    const bool pressed = hot && m_in && m_in->down && PressIn(r);
    const float rad = std::floor(4 * m_s);

    uint32_t bg, fg, border = 0;
    if (!enabled) {
        bg = theme::Surface; fg = theme::TextDim; border = theme::Border;
    } else if (danger) {
        bg = pressed ? theme::Red : (hot ? theme::Red : theme::Surface);
        fg = hot ? 0xFFFFFF : theme::Red;
        border = theme::Red;
    } else if (primary) {
        bg = pressed ? theme::AcDim() : (hot ? theme::AcHi() : theme::Ac());
        fg = 0x0A0D11;
    } else {
        bg = pressed ? theme::Base : (hot ? theme::Elevated : theme::Surface);
        fg = theme::Text;
        border = hot ? theme::BorderHi : theme::Border;
    }

    m_r.FillRound(r, rad, bg, (danger && !hot) ? 0.0f : 1.0f);
    if (border) m_r.Stroke(r, border, std::max(1.0f, std::floor(1 * m_s)));

    const float w = r.right - r.left;
    const float padX = (w <= std::floor(34 * m_s)) ? std::floor(2 * m_s) : std::floor(5 * m_s);
    const D2D1_RECT_F inner = D2D1::RectF(r.left + padX, r.top, std::max(r.left + padX, r.right - padX), r.bottom);
    const float availW = inner.right - inner.left;
    const float fontPx = 12.5f * m_s;
    std::wstring fitLabel = label;
    if (!fitLabel.empty() && availW > 0.0f && m_r.MeasureText(fitLabel, fontPx, primary) > availW + 0.5f) {
        const std::wstring ell(1, (wchar_t)0x2026);
        const float ellW = m_r.MeasureText(ell, fontPx, primary);
        if (ellW <= availW) {
            size_t lo = 0, hi = fitLabel.size();
            while (lo < hi) {
                const size_t mid = (lo + hi + 1) / 2;
                if (m_r.MeasureText(fitLabel.substr(0, mid), fontPx, primary) + ellW <= availW) lo = mid;
                else hi = mid - 1;
            }
            if (lo > 0 && lo < fitLabel.size() && fitLabel[lo - 1] >= 0xD800 && fitLabel[lo - 1] <= 0xDBFF) --lo;
            fitLabel = (lo == 0) ? ell : (fitLabel.substr(0, lo) + ell);
        }
    }
    if (r.right > r.left && r.bottom > r.top) {
        m_r.PushClip(r);
        m_r.Text(fitLabel, inner, fg, fontPx, Renderer::Align::Center, primary);
        m_r.PopClip();
    }

    if (hot && m_in && m_in->clicked && PressIn(r)) {
        SetFocus(0);
        return true;
    }
    (void)id;
    return false;
}

// ---------------------------------------------------------- liste satiri ----

bool Ui::Row(int id, const D2D1_RECT_F& r, bool selected, uint32_t stripe) {
    const bool hot = Hot(r);
    if (selected)  m_r.Fill(r, theme::Elevated);
    else if (hot)  m_r.Fill(r, theme::Elevated, 0.45f);

    if (stripe) {
        m_r.Fill(D2D1::RectF(r.left, r.top, r.left + std::floor(3 * m_s), r.bottom), stripe);
    }
    if (selected) {
        m_r.Fill(D2D1::RectF(r.right - std::floor(2 * m_s), r.top, r.right, r.bottom), theme::Ac());
    }
    (void)id;
    return hot && m_in && m_in->clicked && PressIn(r);
}

// --------------------------------------------------------- metin girdisi ----

void Ui::ForgetArea(int id) {
    m_areas.erase(id);
    if (m_focus == id) SetFocus(0);
}

std::wstring Ui::SelectedText(int id, const std::wstring& text) const {
    int caret = m_caret, anchor = m_anchor;
    if (m_focus != id) {
        const auto found = m_areas.find(id);
        if (found == m_areas.end() || !SameText(found->second.text, text)) return {};
        caret = found->second.caret;
        anchor = found->second.anchor;
    }
    if (caret < 0 || anchor < 0) return {};
    const auto lo = (size_t)std::min({ caret, anchor, (int)text.size() });
    const auto hi = (size_t)std::min(std::max(caret, anchor), (int)text.size());
    return text.substr(lo, hi - lo);
}

size_t Ui::CaretAt(int id, const std::wstring& text) const {
    int caret = m_caret;
    if (m_focus != id) {
        const auto found = m_areas.find(id);
        caret = found == m_areas.end() ? -1 : found->second.caret;
    }
    return caret < 0 ? text.size() : std::min((size_t)caret, text.size());
}

void Ui::FocusArea(int id) {
    if (m_focus == id) return;
    SetFocus(id);
    const auto found = m_areas.find(id);
    if (found == m_areas.end()) return;
    m_caret = found->second.caret;
    m_anchor = found->second.anchor;
}

void Ui::LayoutArea(AreaState& area, const std::wstring& text, const AreaOptions& options, size_t wrap) {
    area.text = text;
    area.lines.clear();
    for (size_t cur = 0;;) {
        const size_t nl = text.find(L'\n', cur);
        size_t at = cur, len = (nl == std::wstring::npos ? text.size() : nl) - cur;
        if (len > 0 && text[cur + len - 1] == L'\r') --len;
        while (wrap > 1 && len > wrap) {
            const size_t take = IsLowSurrogate(text[at + wrap]) ? wrap - 1 : wrap;
            area.lines.push_back({ at, take });
            at += take;
            len -= take;
        }
        area.lines.push_back({ at, len });
        if (nl == std::wstring::npos) break;
        cur = nl + 1;
    }
    if (options.sql) area.spans = db::HighlightSql(text, options.flavor);
    else area.spans.clear();
    area.sql = options.sql;
    area.flavor = options.flavor;
    area.wrap = wrap;
    area.ready = true;
}

int Ui::CaretFromX(const std::wstring& shown, float px, float relX, bool mono) {
    if (shown.empty() || relX <= 0.0f) return 0;
    if (m_r.MeasureText(shown, px, false, mono) <= relX) return (int)shown.size();

    size_t lo = 0, hi = shown.size();
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (m_r.MeasureText(shown.substr(0, mid), px, false, mono) <= relX) lo = mid;
        else hi = mid - 1;
    }
    if (lo < shown.size()) {
        const float a = m_r.MeasureText(shown.substr(0, lo), px, false, mono);
        const float b = m_r.MeasureText(shown.substr(0, lo + 1), px, false, mono);
        if (relX > (a + b) * 0.5f) ++lo;
    }
    if (lo < shown.size() && IsLowSurrogate(shown[lo])) ++lo;  // vekil ciftin ortasi
    return (int)lo;
}

void Ui::EditField(std::wstring& text, bool password) {
    if (!m_in) return;

    auto clampAll = [&] {
        const int n = (int)text.size();
        m_caret = std::clamp(m_caret < 0 ? n : m_caret, 0, n);
        m_anchor = std::clamp(m_anchor < 0 ? m_caret : m_anchor, 0, n);
    };
    clampAll();

    auto hasSel = [&] { return m_caret != m_anchor; };
    auto selLo  = [&] { return std::min(m_caret, m_anchor); };
    auto selHi  = [&] { return std::max(m_caret, m_anchor); };

    auto eraseSel = [&] {
        if (!hasSel()) return false;
        const int a = selLo(), b = selHi();
        text.erase((size_t)a, (size_t)(b - a));
        m_caret = m_anchor = a;
        return true;
    };
    // Secim yoksa alanin tamami kopyalanir: bu alanlar tek degerlik, kullanici
    // once "tumunu sec" yapmak zorunda kalmasin.
    auto copyOut = [&] {
        if (password) return;
        ClipboardSetText(m_owner,
            hasSel() ? text.substr((size_t)selLo(), (size_t)(selHi() - selLo())) : text);
    };
    auto pasteIn = [&] {
        std::wstring cb = ClipboardGetText(m_owner);
        if (cb.empty()) return;
        if (cb.size() > kMaxPaste) cb.resize(kMaxPaste);
        for (wchar_t& c : cb) {
            if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        }
        eraseSel();
        text.insert((size_t)m_caret, cb);
        m_caret += (int)cb.size();
        m_anchor = m_caret;
    };
    auto wordLeft = [&](int i) {
        while (i > 0 && iswspace(text[(size_t)i - 1])) --i;
        while (i > 0 && !iswspace(text[(size_t)i - 1])) --i;
        return i;
    };
    auto wordRight = [&](int i) {
        const int n = (int)text.size();
        while (i < n && !iswspace(text[(size_t)i])) ++i;
        while (i < n && iswspace(text[(size_t)i])) ++i;
        return i;
    };

    for (const UiKey& k : m_in->keys) {
        switch (k.vk) {
        case VK_LEFT:
            if (k.ctrl)                    m_caret = wordLeft(m_caret);
            else if (hasSel() && !k.shift) m_caret = selLo();
            else                           m_caret = std::max(0, m_caret - 1);
            if (!k.shift) m_anchor = m_caret;
            break;

        case VK_RIGHT:
            if (k.ctrl)                    m_caret = wordRight(m_caret);
            else if (hasSel() && !k.shift) m_caret = selHi();
            else                           m_caret = std::min((int)text.size(), m_caret + 1);
            if (!k.shift) m_anchor = m_caret;
            break;

        case VK_HOME:
            m_caret = 0;
            if (!k.shift) m_anchor = 0;
            break;

        case VK_END:
            m_caret = (int)text.size();
            if (!k.shift) m_anchor = m_caret;
            break;

        case VK_BACK:
            if (!eraseSel() && m_caret > 0) {
                const int from = k.ctrl ? wordLeft(m_caret) : m_caret - 1;
                text.erase((size_t)from, (size_t)(m_caret - from));
                m_caret = m_anchor = from;
            }
            break;

        case VK_DELETE:
            if (k.shift) {                       // Shift+Del = kes
                copyOut();
                if (!eraseSel()) { text.clear(); m_caret = m_anchor = 0; }
            } else if (!eraseSel() && m_caret < (int)text.size()) {
                const int to = k.ctrl ? wordRight(m_caret) : m_caret + 1;
                text.erase((size_t)m_caret, (size_t)(to - m_caret));
                m_anchor = m_caret;
            }
            break;

        case VK_INSERT:
            if (k.ctrl)       copyOut();
            else if (k.shift) pasteIn();
            break;

        case 'A': if (k.ctrl) { m_anchor = 0; m_caret = (int)text.size(); } break;
        case 'C': if (k.ctrl) copyOut(); break;
        case 'V': if (k.ctrl) pasteIn(); break;
        case 'X':
            if (k.ctrl) {
                copyOut();
                if (!eraseSel()) { text.clear(); m_caret = m_anchor = 0; }
            }
            break;
        default: break;
        }
        clampAll();
    }

    for (wchar_t c : m_in->chars) {
        if (c < 0x20 || c == 0x7F) continue;   // kontrol karakterleri
        eraseSel();
        text.insert((size_t)m_caret, 1, c);
        ++m_caret;
        m_anchor = m_caret;
    }

    m_in->chars.clear();
    m_in->keys.clear();
}

void Ui::EditTextArea(std::wstring& text) {
    if (!m_in) return;

    auto clampAll = [&] {
        const int n = (int)text.size();
        m_caret = std::clamp(m_caret < 0 ? n : m_caret, 0, n);
        m_anchor = std::clamp(m_anchor < 0 ? m_caret : m_anchor, 0, n);
    };
    clampAll();
    if (m_in->keys.empty() && m_in->chars.empty()) return;

    auto hasSel = [&] { return m_caret != m_anchor; };
    auto selLo  = [&] { return std::min(m_caret, m_anchor); };
    auto selHi  = [&] { return std::max(m_caret, m_anchor); };

    auto eraseSel = [&] {
        if (!hasSel()) return false;
        const int a = selLo(), b = selHi();
        text.erase((size_t)a, (size_t)(b - a));
        m_caret = m_anchor = a;
        return true;
    };

    auto copyOut = [&] {
        ClipboardSetText(m_owner,
            hasSel() ? text.substr((size_t)selLo(), (size_t)(selHi() - selLo())) : text);
    };

    auto pasteIn = [&] {
        std::wstring cb = ClipboardGetText(m_owner);
        if (cb.empty()) return;
        constexpr size_t kMaxAreaPaste = 1024 * 1024;   // SQL dosyasi siniriyla ayni
        if (cb.size() > kMaxAreaPaste) cb.resize(kMaxAreaPaste);
        std::wstring norm;
        norm.reserve(cb.size());
        for (wchar_t c : cb) {
            if (c == L'\r') continue;
            norm.push_back(c);
        }
        eraseSel();
        text.insert((size_t)m_caret, norm);
        m_caret += (int)norm.size();
        m_anchor = m_caret;
    };

    std::vector<size_t> lineStarts;
    lineStarts.push_back(0);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\n') lineStarts.push_back(i + 1);
    }

    auto posToLineCol = [&](int pos, int& outLine, int& outCol) {
        outLine = 0;
        outCol = 0;
        for (int i = 0; i < (int)lineStarts.size(); ++i) {
            size_t nextStart = (i + 1 < (int)lineStarts.size()) ? lineStarts[i + 1] : (text.size() + 1);
            if ((size_t)pos < nextStart || i == (int)lineStarts.size() - 1) {
                outLine = i;
                outCol = (int)((size_t)pos - lineStarts[i]);
                return;
            }
        }
    };

    auto lineColToPos = [&](int l, int c) -> int {
        l = std::clamp(l, 0, (int)lineStarts.size() - 1);
        size_t nextStart = (l + 1 < (int)lineStarts.size()) ? lineStarts[l + 1] : (text.size() + 1);
        size_t lineLen = (nextStart > lineStarts[l]) ? (nextStart - lineStarts[l] - (l + 1 < (int)lineStarts.size() ? 1 : 0)) : 0;
        if (lineLen > 0 && lineStarts[l] + lineLen <= text.size() && text[lineStarts[l] + lineLen - 1] == L'\r') --lineLen;
        c = std::clamp(c, 0, (int)lineLen);
        return (int)(lineStarts[l] + c);
    };

    auto wordLeft = [&](int i) {
        while (i > 0 && iswspace(text[(size_t)i - 1])) --i;
        while (i > 0 && !iswspace(text[(size_t)i - 1])) --i;
        return i;
    };
    auto wordRight = [&](int i) {
        const int n = (int)text.size();
        while (i < n && !iswspace(text[(size_t)i])) ++i;
        while (i < n && iswspace(text[(size_t)i])) ++i;
        return i;
    };

    for (const UiKey& k : m_in->keys) {
        lineStarts.assign(1,0);
        for(size_t n=0;n<text.size();++n)if(text[n]==L'\n')lineStarts.push_back(n+1);
        int curL = 0, curC = 0;
        posToLineCol(m_caret, curL, curC);

        switch (k.vk) {
        case VK_LEFT:
            if (k.ctrl)                    m_caret = wordLeft(m_caret);
            else if (hasSel() && !k.shift) m_caret = selLo();
            else                           m_caret = std::max(0, m_caret - 1);
            if (!k.shift) m_anchor = m_caret;
            break;
        case VK_RIGHT:
            if (k.ctrl)                    m_caret = wordRight(m_caret);
            else if (hasSel() && !k.shift) m_caret = selHi();
            else                           m_caret = std::min((int)text.size(), m_caret + 1);
            if (!k.shift) m_anchor = m_caret;
            break;
        case VK_UP:
            if (curL > 0) m_caret = lineColToPos(curL - 1, curC);
            else          m_caret = 0;
            if (!k.shift) m_anchor = m_caret;
            break;
        case VK_DOWN:
            if (curL + 1 < (int)lineStarts.size()) m_caret = lineColToPos(curL + 1, curC);
            else                                   m_caret = (int)text.size();
            if (!k.shift) m_anchor = m_caret;
            break;
        case VK_HOME:
            if (k.ctrl) m_caret = 0;
            else        m_caret = (int)lineStarts[curL];
            if (!k.shift) m_anchor = m_caret;
            break;
        case VK_END:
            if (k.ctrl) m_caret = (int)text.size();
            else {
                size_t nextStart = (curL + 1 < (int)lineStarts.size()) ? lineStarts[curL + 1] : (text.size() + 1);
                size_t lineLen = (nextStart > lineStarts[curL]) ? (nextStart - lineStarts[curL] - (curL + 1 < (int)lineStarts.size() ? 1 : 0)) : 0;
                m_caret = (int)(lineStarts[curL] + lineLen);
            }
            if (!k.shift) m_anchor = m_caret;
            break;
        case VK_RETURN:
            eraseSel();
            text.insert((size_t)m_caret, 1, L'\n');
            ++m_caret;
            m_anchor = m_caret;
            break;
        case VK_BACK:
            if (!eraseSel() && m_caret > 0) {
                const int from = k.ctrl ? wordLeft(m_caret) : m_caret - 1;
                text.erase((size_t)from, (size_t)(m_caret - from));
                m_caret = m_anchor = from;
            }
            break;
        case VK_DELETE:
            if (!eraseSel() && m_caret < (int)text.size()) {
                const int to = k.ctrl ? wordRight(m_caret) : m_caret + 1;
                text.erase((size_t)m_caret, (size_t)(to - m_caret));
                m_anchor = m_caret;
            }
            break;
        case 'A':
            if (k.ctrl) {
                m_anchor = 0;
                m_caret = (int)text.size();
            }
            break;
        case 'C':
            if (k.ctrl) copyOut();
            break;
        case 'V':
            if (k.ctrl) pasteIn();
            break;
        case 'X':
            if (k.ctrl) {
                copyOut();
                if (!eraseSel()) { text.clear(); m_caret = m_anchor = 0; }
            }
            break;
        default: break;
        }
        clampAll();
    }

    for (wchar_t c : m_in->chars) {
        if (c == 0x7F) continue;
        if (c < 0x20 && c != L'\n' && c != L'\t') continue;
        eraseSel();
        if (c == L'\t') {
            text.insert((size_t)m_caret, L"  ");
            m_caret += 2;
        } else if (c == L'\r' || c == L'\n') {
            text.insert((size_t)m_caret, 1, L'\n');
            ++m_caret;
        } else {
            text.insert((size_t)m_caret, 1, c);
            ++m_caret;
        }
        m_anchor = m_caret;
    }

    m_in->chars.clear();
    m_in->keys.clear();
}

bool Ui::Field(int id, const D2D1_RECT_F& r, std::wstring& text,
               const std::wstring& placeholder, bool password, float leftPad) {
    const bool hot = Hot(r);
    const float pad = std::floor(9 * m_s) + leftPad;
    const float size = 12.5f * m_s;
    const D2D1_RECT_F inner = D2D1::RectF(r.left + pad, r.top, r.right - pad, r.bottom);

    std::wstring shown = password ? std::wstring(text.size(), L'*') : text;
    const std::wstring before = text;

    // ---- fare: odak, imlec konumu, surukleyerek secim ----------------------
    if (m_in) {
        const float offsetNow = (m_focus == id) ? m_fieldOffset : 0.0f;
        const float relX = m_in->mx - inner.left + offsetNow;

        if (hot && m_in->down && m_dragField != id && PressIn(r)) {
            m_focus = id;                                   // basar basmaz odak
            m_dragField = id;
            m_caret = m_anchor = CaretFromX(shown, size, relX);
        } else if (m_dragField == id && m_in->down) {
            m_caret = CaretFromX(shown, size, relX);        // capa kalsin, imlec kaysin
        }
        if (hot && m_in->dblClick && m_focus == id) {
            m_anchor = 0;
            m_caret = (int)text.size();
        }
    }

    const bool focused = (m_focus == id);
    if (focused) {
        EditField(text, password);
        shown = password ? std::wstring(text.size(), L'*') : text;
    }

    // ---- kutu --------------------------------------------------------------
    const float rad = std::floor(4 * m_s);
    m_r.FillRound(r, rad, theme::Sunken);
    m_r.Stroke(r, focused ? theme::Ac() : (hot ? theme::BorderHi : theme::Border),
               std::max(1.0f, std::floor((focused ? 1.6f : 1.0f) * m_s)));

    if (shown.empty() && !focused) {
        m_r.Text(placeholder, inner, theme::TextDim, size);
        return text != before;
    }

    // ---- imlec gorunur kalsin diye yatay kaydirma --------------------------
    float offset = 0.0f;
    if (focused) {
        const int caret = std::clamp(m_caret < 0 ? (int)shown.size() : m_caret,
                                     0, (int)shown.size());
        const float caretW = m_r.MeasureText(shown.substr(0, (size_t)caret), size);
        const float avail = std::max(1.0f, inner.right - inner.left);
        const float total = m_r.MeasureText(shown, size);
        offset = m_fieldOffset;
        if (caretW - offset > avail - std::floor(2 * m_s)) offset = caretW - avail + std::floor(2 * m_s);
        if (caretW - offset < 0.0f) offset = caretW;
        if (total - offset < avail) offset = std::max(0.0f, total - avail);
        if (total <= avail) offset = 0.0f;
        m_fieldOffset = offset;
    }

    m_r.PushClip(inner);

    // ---- secim vurgusu -----------------------------------------------------
    if (focused && m_caret != m_anchor) {
        const int lo = std::clamp(std::min(m_caret, m_anchor), 0, (int)shown.size());
        const int hi = std::clamp(std::max(m_caret, m_anchor), 0, (int)shown.size());
        const float a = m_r.MeasureText(shown.substr(0, (size_t)lo), size);
        const float b = m_r.MeasureText(shown.substr(0, (size_t)hi), size);
        m_r.Fill(D2D1::RectF(inner.left - offset + a, r.top + std::floor(5 * m_s),
                             inner.left - offset + b, r.bottom - std::floor(5 * m_s)),
                 theme::Ac(), 0.35f);
    }

    m_r.Text(shown, D2D1::RectF(inner.left - offset, inner.top, inner.right + 4000.0f, inner.bottom),
             theme::TextHi, size);

    if (focused && m_caretOn && m_caret == m_anchor) {
        const int caret = std::clamp(m_caret < 0 ? (int)shown.size() : m_caret,
                                     0, (int)shown.size());
        const float cx = inner.left - offset + m_r.MeasureText(shown.substr(0, (size_t)caret), size);
        m_r.Fill(D2D1::RectF(cx, r.top + std::floor(7 * m_s),
                             cx + std::max(1.0f, std::floor(1.5f * m_s)),
                             r.bottom - std::floor(7 * m_s)), theme::Ac());
    }

    m_r.PopClip();
    return text != before;
}

bool Ui::TextArea(int id, const D2D1_RECT_F& r, std::wstring& text,
                  const std::wstring& placeholder, bool mono, const AreaOptions& options) {
    const bool hot = Hot(r);
    const float pad = std::floor(8 * m_s);
    const float size = 11.5f * m_s;
    const float lineH = std::floor(17.0f * m_s);
    auto& area = m_areas[id];
    const float digitW = std::max(1.0f, m_r.MeasureText(L"0", size, false, mono));
    size_t wrap = area.wrap;
    const auto refresh = [&] {
        if (!area.ready || area.sql != options.sql || area.flavor != options.flavor || area.wrap != wrap || !SameText(area.text, text)) {
            LayoutArea(area, text, options, wrap);
        }
    };
    wrap = options.wrap ? (size_t)std::max(8.0f, (r.right - r.left - 2 * pad - 6 * m_s) / digitW) : 0;
    // Icerik disaridan degistiyse (yeni sorgu, baska kayit) geri alma gecmisi gecersizdir.
    if (area.ready && !SameText(area.text, text)) { area.undo.clear(); area.redo.clear(); }
    refresh();

    const float gutter = options.lineNumbers
        ? std::ceil(std::max<size_t>(2, std::to_wstring(area.lines.size()).size()) * digitW + 14 * m_s) : 0.0f;
    const D2D1_RECT_F inner = D2D1::RectF(r.left + pad + gutter, r.top + pad, r.right - pad, r.bottom - pad);
    const float innerH = std::max(1.0f, inner.bottom - inner.top);
    const auto lineOf = [&](int pos) {
        const auto after = std::upper_bound(area.lines.begin(), area.lines.end(), (size_t)std::max(0, pos),
                                            [](size_t p, const AreaLine& line) { return p < line.start; });
        return std::max(0, (int)(after - area.lines.begin()) - 1);
    };
    const auto caretFromMouse = [&] {
        const int line = std::clamp((int)((m_in->my - inner.top + area.scroll) / lineH), 0, (int)area.lines.size() - 1);
        const float shift = (m_focus == id) ? m_fieldOffset : 0.0f;
        return (int)area.lines[line].start +
               CaretFromX(text.substr(area.lines[line].start, area.lines[line].len), size, m_in->mx - inner.left + shift, mono);
    };

    const bool hadInput = m_in && (!m_in->keys.empty() || !m_in->chars.empty());
    bool changed = false;
    if (m_in) {
        if (hot && m_in->wheel != 0) area.scroll = std::max(0.0f, area.scroll - m_in->wheel * lineH * 3.0f);
        if (hot && m_in->down && m_dragField != id && PressIn(r)) {
            const int caret = caretFromMouse();
            SetFocus(id);
            m_dragField = id;
            m_caret = m_anchor = caret;
        } else if (m_dragField == id && m_in->down) {
            m_caret = caretFromMouse();
        }
        if (hot && m_in->dblClick && m_focus == id) {
            if (options.sql || options.readOnly) {
                const auto word = [](wchar_t c) { return c == L'_' || c == L'$' || iswalnum(c) != 0; };
                size_t from = (size_t)std::clamp(caretFromMouse(), 0, (int)text.size()), to = from;
                while (from > 0 && word(text[from - 1])) --from;
                while (to < text.size() && word(text[to])) ++to;
                m_anchor = (int)from;
                m_caret = (int)to;
            } else {
                m_anchor = 0;
                m_caret = (int)text.size();
            }
        }
    }

    const bool focused = (m_focus == id);
    if (focused && hadInput) {
        if (options.readOnly) {
            m_in->chars.clear();
            std::erase_if(m_in->keys, [](const UiKey& k) {
                const bool move = k.vk == VK_LEFT || k.vk == VK_RIGHT || k.vk == VK_UP || k.vk == VK_DOWN || k.vk == VK_HOME || k.vk == VK_END;
                return !move && !(k.ctrl && (k.vk == 'A' || k.vk == 'C'));
            });
            EditTextArea(text);
        } else {
            bool stepped = false;
            for (auto it = m_in->keys.begin(); it != m_in->keys.end();) {
                if (!it->ctrl || (it->vk != 'Z' && it->vk != 'Y')) { ++it; continue; }
                const bool redo = it->vk == 'Y' || it->shift;
                auto& from = redo ? area.redo : area.undo;
                auto& to = redo ? area.undo : area.redo;
                if (!from.empty()) {
                    to.push_back({ text, m_caret, m_anchor });
                    auto snap = std::move(from.back());
                    from.pop_back();
                    text = std::move(snap.text);
                    m_caret = snap.caret;
                    m_anchor = snap.anchor;
                    changed = true;
                }
                it = m_in->keys.erase(it);
                stepped = true;
            }
            const int oldCaret = m_caret, oldAnchor = m_anchor;
            std::wstring before = text;
            EditTextArea(text);
            if (!SameText(text, before)) {
                changed = true;
                if (!stepped) {
                    area.undo.push_back({ std::move(before), oldCaret, oldAnchor });
                    area.redo.clear();
                    size_t memory = 0;
                    for (const auto& item : area.undo) memory += item.text.size() * sizeof(wchar_t);
                    size_t drop = 0;
                    while (drop < area.undo.size() && (area.undo.size() - drop > 64 || memory > 16 * 1024 * 1024))
                        memory -= area.undo[drop++].text.size() * sizeof(wchar_t);
                    area.undo.erase(area.undo.begin(), area.undo.begin() + (ptrdiff_t)drop);
                }
            }
        }
        refresh();
    } else if (focused) {
        EditTextArea(text); // imleci gecerli araliga ceker
    }
    if (focused) {
        area.caret = m_caret;
        area.anchor = m_anchor;
    }

    const auto& lines = area.lines;
    const float totalContentH = lines.size() * lineH;
    const float maxScroll = std::max(0.0f, totalContentH - innerH);
    const int caretLine = focused ? lineOf(m_caret) : 0;
    const float caretX = !focused ? 0.0f
        : m_r.MeasureText(text.substr(lines[caretLine].start,
                                      std::min(lines[caretLine].len, (size_t)std::max(0, m_caret) - lines[caretLine].start)), size, false, mono);
    if (focused && m_in && (hadInput || m_in->down || changed)) {
        const float caretTop = caretLine * lineH;
        if (caretTop < area.scroll) area.scroll = caretTop;
        if (caretTop + lineH > area.scroll + innerH) area.scroll = caretTop + lineH - innerH;
    }
    area.scroll = std::clamp(area.scroll, 0.0f, maxScroll);
    if (focused) {
        const float width = std::max(20.f, inner.right - inner.left - 4 * m_s);
        if (caretX - m_fieldOffset > width) m_fieldOffset = caretX - width;
        if (caretX < m_fieldOffset) m_fieldOffset = caretX;
        m_fieldOffset = std::max(0.f, m_fieldOffset);
    }
    const float textLeft = inner.left - (focused ? m_fieldOffset : 0.f);

    const float rad = std::floor(4 * m_s);
    m_r.FillRound(r, rad, theme::Sunken);
    m_r.Stroke(r, focused ? theme::Ac() : (hot ? theme::BorderHi : theme::Border),
               std::max(1.0f, std::floor((focused ? 1.6f : 1.0f) * m_s)));

    if (text.empty() && !focused) {
        m_r.PushClip(inner);
        float py = inner.top;
        size_t pcur = 0;
        while (pcur <= placeholder.size()) {
            size_t pnl = placeholder.find(L'\n', pcur);
            std::wstring pline = (pnl == std::wstring::npos) ? placeholder.substr(pcur) : placeholder.substr(pcur, pnl - pcur);
            m_r.Text(pline, D2D1::RectF(inner.left, py, inner.right, py + lineH), theme::TextDim, size, Renderer::Align::Left, false, mono);
            py += lineH;
            if (pnl == std::wstring::npos) break;
            pcur = pnl + 1;
        }
        m_r.PopClip();
        return changed;
    }

    const int first = std::clamp((int)(area.scroll / lineH), 0, (int)lines.size() - 1);
    const int last = std::min((int)lines.size(), first + (int)(innerH / lineH) + 2);
    if (gutter > 0.0f) {
        const D2D1_RECT_F strip = D2D1::RectF(r.left + 1, inner.top, inner.left - std::floor(6 * m_s), inner.bottom);
        m_r.Line(strip.right, r.top + 3 * m_s, strip.right, r.bottom - 3 * m_s, theme::Border, 1.0f);
        m_r.PushClip(strip);
        for (int i = first; i < last; ++i) {
            const float ly = inner.top + i * lineH - area.scroll;
            m_r.Text(std::to_wstring(i + 1), D2D1::RectF(strip.left, ly, strip.right - std::floor(5 * m_s), ly + lineH),
                     focused && i == caretLine ? theme::Text : theme::TextDim, 10.0f * m_s, Renderer::Align::Right, false, mono);
        }
        m_r.PopClip();
    }

    m_r.PushClip(inner);
    const int selStart = std::min(m_caret, m_anchor);
    const int selEnd   = std::max(m_caret, m_anchor);
    const bool hasSel  = (focused && m_caret != m_anchor);
    auto span = std::partition_point(area.spans.begin(), area.spans.end(),
                                     [&](const db::Span& item) { return item.start + item.length <= lines[first].start; });

    for (int i = first; i < last; ++i) {
        const float ly = inner.top + i * lineH - area.scroll;
        const size_t lineStart = lines[i].start;
        const size_t lineEnd   = lineStart + lines[i].len;

        if (hasSel) {
            const int sLo = std::max(selStart, (int)lineStart);
            const int sHi = std::min(selEnd, (int)lineEnd);
            if (sLo < sHi) {
                const float x1 = textLeft + m_r.MeasureText(text.substr(lineStart, (size_t)sLo - lineStart), size, false, mono);
                const float x2 = textLeft + m_r.MeasureText(text.substr(lineStart, (size_t)sHi - lineStart), size, false, mono);
                m_r.Fill(D2D1::RectF(x1, ly, x2, ly + lineH), theme::Ac(), 0.35f);
            }
        }

        if (!options.sql) {
            const std::wstring line = text.substr(lineStart, lines[i].len);
            m_r.Text(line, D2D1::RectF(textLeft, ly, std::max(inner.right, textLeft + m_r.MeasureText(line, size, false, mono) + 1), ly + lineH),
                     theme::TextHi, size, Renderer::Align::Left, false, mono);
            continue;
        }
        while (span != area.spans.end() && span->start + span->length <= lineStart) ++span;
        float sx = textLeft;
        for (auto part = span; part != area.spans.end() && part->start < lineEnd && sx < inner.right; ++part) {
            const size_t from = std::max(part->start, lineStart), to = std::min(part->start + part->length, lineEnd);
            uint32_t color = theme::TextHi;
            switch (part->kind) {
            case db::Syntax::Keyword: color = 0x73BFF2; break;
            case db::Syntax::String:  color = 0xA8CB8B; break;
            case db::Syntax::Comment: color = theme::TextDim; break;
            case db::Syntax::Number:  color = 0xDEAD77; break;
            default: break;
            }
            const std::wstring segment = text.substr(from, to - from);
            const float sw = m_r.MeasureText(segment, size, false, mono);
            if (sx + sw >= inner.left && segment.find_first_not_of(L' ') != std::wstring::npos) {
                m_r.Text(segment, D2D1::RectF(sx, ly, sx + sw + 1, ly + lineH), color, size, Renderer::Align::Left, false, mono);
            }
            sx += sw;
        }
    }

    if (focused && m_caretOn) {
        const float caretY = inner.top + caretLine * lineH - area.scroll;
        if (caretY + lineH >= inner.top && caretY <= inner.bottom) {
            m_r.Line(textLeft + caretX, caretY + std::floor(1 * m_s), textLeft + caretX, caretY + lineH - std::floor(1 * m_s),
                     theme::TextHi, std::max(1.5f, std::floor(1.8f * m_s)));
        }
    }
    m_r.PopClip();

    if (maxScroll > 0.0f) {
        const float barThumbH = std::max(std::floor(20 * m_s), innerH * (innerH / totalContentH));
        const float thumbY = inner.top + (area.scroll / maxScroll) * (innerH - barThumbH);
        const float sbW = std::floor(3 * m_s);
        m_r.FillRound(D2D1::RectF(r.right - sbW - std::floor(3 * m_s), thumbY, r.right - std::floor(3 * m_s), thumbY + barThumbH),
                      sbW * 0.5f, 0x4A5568, 0.6f);
    }
    return changed;
}

// ------------------------------------------------------- sayi / renk -------
// Metin her karede sinirlanmis degerden yeniden uretilseydi kismi girdi
// aninda bozulurdu ("22" silinince "1", sonra "80801"). Odakliyken kalici
// tampon duzenlenir; deger yalnizca gecerliyse yazilir.

bool Ui::NumField(int id, const D2D1_RECT_F& r, int& value, int lo, int hi,
                  const std::wstring& placeholder) {
    const int before = value;
    // Odak gitti: gecerli her tus zaten yazildi; kalan (aralik disi/bos)
    // tampon atilir ve alan son gecerli degeri gosterir. Burada yazmak,
    // tampon baska bir kayda (baska host) aitse yanlis yere yazardi.
    if (m_editId == id && m_focus != id) {
        m_editId = 0;
        m_editBuf.clear();
    }

    bool enter = false;
    if (m_focus == id && m_in) {
        for (const UiKey& k : m_in->keys) if (k.vk == VK_RETURN) enter = true;
        std::wstring keep;
        for (wchar_t c : m_in->chars) if (IsDigitW(c)) keep.push_back(c);
        m_in->chars.swap(keep);
    }

    std::wstring tmp;
    if (m_editId != id) tmp = std::to_wstring(value);
    std::wstring& text = (m_editId == id) ? m_editBuf : tmp;
    Field(id, r, text, placeholder);

    if (m_focus == id) {
        if (m_editId != id) { m_editBuf = text; m_editId = id; }   // odak bu karede geldi
        std::wstring& b = m_editBuf;
        b.erase(std::remove_if(b.begin(), b.end(), [](wchar_t c) { return !IsDigitW(c); }), b.end());
        if (b.size() > 9) b.resize(9);
        long long v = 0;
        const bool ok = ParseDigits(b, v);
        if (ok && v >= lo && v <= hi) value = (int)v;
        if (enter) {
            if (ok) value = (int)std::clamp<long long>(v, lo, hi);
            b = std::to_wstring(value);
        }
    }
    return value != before;
}

bool Ui::HexColorField(int id, const D2D1_RECT_F& r, uint32_t& rgb,
                       const std::wstring& placeholder) {
    const uint32_t before = rgb;
    if (m_editId == id && m_focus != id) {   // odak gitti: yarim kalan metin atilir
        m_editId = 0;
        m_editBuf.clear();
    }

    bool enter = false;
    if (m_focus == id && m_in) {
        for (const UiKey& k : m_in->keys) if (k.vk == VK_RETURN) enter = true;
        std::wstring keep;
        for (wchar_t c : m_in->chars) if (c == L'#' || HexVal(c) >= 0) keep.push_back(c);
        m_in->chars.swap(keep);
    }

    std::wstring tmp;
    if (m_editId != id) tmp = FormatHex6(rgb);
    std::wstring& text = (m_editId == id) ? m_editBuf : tmp;
    Field(id, r, text, placeholder);

    if (m_focus == id) {
        if (m_editId != id) { m_editBuf = text; m_editId = id; }
        // '#' yalniz basta, en fazla alti onaltilik hane (yapistirma dahil)
        std::wstring clean;
        int digits = 0;
        for (wchar_t c : m_editBuf) {
            if (c == L'#' && clean.empty()) { clean.push_back(c); continue; }
            if (HexVal(c) >= 0 && digits < 6) { clean.push_back((wchar_t)towupper(c)); ++digits; }
        }
        m_editBuf.swap(clean);
        uint32_t v = 0;
        if (ParseHex6(m_editBuf, v)) rgb = v;
        if (enter) m_editBuf = FormatHex6(rgb);
    }
    return rgb != before;
}

// ---------------------------------------------------------------- onay -----

bool Ui::Check(int id, const D2D1_RECT_F& r, bool& value, const std::wstring& label) {
    const bool hot = Hot(r);
    const float box = std::floor(17 * m_s);
    const float cy = (r.top + r.bottom) * 0.5f;
    const D2D1_RECT_F b = D2D1::RectF(r.left, cy - box * 0.5f, r.left + box, cy + box * 0.5f);

    m_r.FillRound(b, std::floor(3 * m_s), value ? theme::Ac() : theme::Sunken);
    if (!value) m_r.Stroke(b, hot ? theme::BorderHi : theme::Border, std::max(1.0f, std::floor(1 * m_s)));
    if (value) {
        const float w = std::max(1.5f, std::floor(1.8f * m_s));
        m_r.Line(b.left + box * 0.24f, cy, b.left + box * 0.44f, cy + box * 0.22f, 0x0A0D11, w);
        m_r.Line(b.left + box * 0.44f, cy + box * 0.22f, b.left + box * 0.78f, cy - box * 0.24f, 0x0A0D11, w);
    }
    m_r.Text(label, D2D1::RectF(b.right + std::floor(10 * m_s), r.top, r.right, r.bottom),
             hot ? theme::TextHi : theme::Text, 12.5f * m_s);

    if (hot && m_in && m_in->clicked && PressIn(r)) {
        value = !value;
        SetFocus(0);
        return true;
    }
    (void)id;
    return false;
}

// ------------------------------------------------------- segment secici ----

bool Ui::Choice(int id, const D2D1_RECT_F& r, const std::vector<std::wstring>& items, int& index) {
    if (items.empty()) return false;
    const float rad = std::floor(4 * m_s);
    m_r.FillRound(r, rad, theme::Sunken);
    m_r.Stroke(r, theme::Border, std::max(1.0f, std::floor(1 * m_s)));

    const float pad = std::floor(2 * m_s);
    const float w = (r.right - r.left - pad * 2) / (float)items.size();
    bool changed = false;

    for (size_t i = 0; i < items.size(); ++i) {
        const D2D1_RECT_F seg = D2D1::RectF(r.left + pad + w * i, r.top + pad,
                                            r.left + pad + w * (i + 1), r.bottom - pad);
        const bool active = ((int)i == index);
        const bool hot = Hot(seg);
        if (active)     m_r.FillRound(seg, rad - 1, theme::Ac(), 0.20f);
        else if (hot)   m_r.FillRound(seg, rad - 1, theme::Elevated);
        m_r.Text(items[i], seg, active ? theme::AcHi() : (hot ? theme::TextHi : theme::TextMuted),
                 12.0f * m_s, Renderer::Align::Center, active);
        if (hot && m_in && m_in->clicked && !active && PressIn(seg)) {
            index = (int)i;
            changed = true;
            SetFocus(0);
        }
    }
    (void)id;
    return changed;
}

// --------------------------------------------------------------- metin -----

void Ui::Label(const D2D1_RECT_F& r, const std::wstring& s, uint32_t color, float sizePx,
               bool bold, Renderer::Align a, bool mono) {
    m_r.Text(s, r, color, sizePx, a, bold, mono);
}

void Ui::Caption(const D2D1_RECT_F& r, const std::wstring& s) {
    m_r.Text(s, r, theme::TextDim, 10.5f * m_s, Renderer::Align::Left, false, true);
}

void Ui::Separator(float x0, float x1, float y) {
    m_r.Fill(D2D1::RectF(x0, y, x1, y + 1), theme::Border);
}

void Ui::Badge(const D2D1_RECT_F& r, const std::wstring& text, uint32_t color) {
    m_r.FillRound(r, std::floor(3 * m_s), color, 0.18f);
    m_r.Text(text, r, color, 9.5f * m_s, Renderer::Align::Center, true, true);
}

} // namespace ft
