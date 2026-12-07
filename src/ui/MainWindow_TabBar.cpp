#include "ui/MainWindowInternal.h"

namespace ft {

void MainWindow::DrawChrome() {
    const Layout& L = m_lay;
    m_r.Fill(L.title, theme::Surface);
    m_r.Fill(D2D1::RectF(L.title.left, L.title.bottom - 1, L.title.right, L.title.bottom), theme::Border);

    uint32_t rail = theme::Ac();
    m_r.Fill(L.rail, rail);

    const float s = L.scale;
    const bool hotMenu = (m_hoverBtn == BTN_MENU);
    if (hotMenu && L.newTab.bottom > L.newTab.top) {
        const D2D1_RECT_F mr = D2D1::RectF(L.menuBtn.left + std::floor(4 * s), L.newTab.top,
                                           L.menuBtn.right - std::floor(4 * s), L.newTab.bottom);
        m_r.FillRound(mr, std::floor((mr.bottom - mr.top) * 0.5f), theme::Elevated);
    }
    const float mx = (L.menuBtn.left + L.menuBtn.right) * 0.5f;
    const float my = (L.menuBtn.top + L.menuBtn.bottom) * 0.5f;
    const uint32_t mc = hotMenu ? theme::TextHi : theme::TextMuted;
    const float lw = std::max(1.0f, std::floor(1.4f * s));
    for (int i = -1; i <= 1; ++i) {
        m_r.Line(mx - 6 * s, my + i * 5 * s, mx + 6 * s, my + i * 5 * s, mc, lw);
    }

    DrawTabStrip();
    DrawWindowButtons();
}

void MainWindow::DrawTabStrip() {
    const Layout& L = m_lay;
    const float s = L.scale;
    auto dp = [s](float v) { return std::floor(v * s); };

    const float padL     = dp(12.0f);
    const float padR     = dp(10.0f);
    const float badgeGap = dp(8.0f);
    const float closeGap = dp(6.0f);
    const float fBadge   = 9.5f * s;
    const float fTitle   = 12.0f * s;

    const bool activeDrag = m_tabDragging && m_tabDragIndex >= 0 &&
                            (size_t)m_tabDragIndex < m_tabs.size() && !L.tabs.empty();

    auto drawTabPill = [&](size_t ti, const D2D1_RECT_F& r, const D2D1_RECT_F& cb, bool isDragged) {
        if (ti >= m_tabs.size() || !m_tabs[ti]) return;
        const float w = r.right - r.left;
        if (w <= 1.0f) return;

        const float rad = std::floor((r.bottom - r.top) * 0.5f);  // tam kapsul
        const bool cur   = (ti == m_active);
        const bool live  = cur && (m_view == View::Terminal);
        const bool hover = !isDragged && ((int)ti == m_hoverTab);

        const ShellProfile& p = m_tabs[ti]->profile();
        const uint32_t userAc = theme::Ac();
        const auto& agent = m_tabs[ti]->GetAgentStatus();
        const bool isBlocked = agent.isBlocked();
        const bool isWorking = agent.isWorking();

        if (isDragged) {
            // Alttaki kapsulleri kapatmak icin opak yuzey zemini + vurgulu cerceve
            m_r.FillRound(r, rad, theme::Surface, 0.96f);
            const uint32_t dragBase = isBlocked ? 0xFF5252u : userAc;
            m_r.FillRound(r, rad, dragBase, 0.30f);
            m_r.StrokeRound(r, rad, dragBase, std::max(1.5f, std::floor(1.8f * s)), 1.0f);
            m_r.Line(r.left + rad * 0.4f, r.bottom - 1.0f, r.right - rad * 0.4f, r.bottom - 1.0f,
                     dragBase, std::max(1.5f, std::floor(2.0f * s)));
        } else if (isBlocked) {
            // Ajan onay bekliyor: dikkat ceken kirmizi/turuncu vurus
            m_r.FillRound(r, rad, 0xFF5252, cur ? 0.35f : 0.22f);
            m_r.Ring((r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f, rad, 0xFF5252, 1.5f * s, 0.8f);
        } else if (cur) {
            // Aktif sekme: kullanicinin sectigi Vurgu Rengini (theme::Ac()) gururla yansit
            m_r.FillRound(r, rad, userAc, live ? 0.25f : 0.18f);
            m_r.StrokeRound(r, rad, userAc, std::max(1.0f, std::floor(1.6f * s)), 0.90f);
            // Kapsul tabaninda vurgu cizgisi
            m_r.Line(r.left + rad * 0.4f, r.bottom - 1.0f, r.right - rad * 0.4f, r.bottom - 1.0f,
                     userAc, std::max(1.5f, std::floor(2.0f * s)));
        } else if (hover) {
            m_r.FillRound(r, rad, theme::Elevated);
        }

        // Rozet kutusuz, profil renginde mono metin, daima tam alfa:
        const uint32_t badgeBase = p.accent ? p.accent : userAc;
        const uint32_t badgeCol = (cur || isDragged) ? theme::Mix(badgeBase, 0xFFFFFF, 0.30f) : badgeBase;

        const std::wstring& badge = p.badge;
        float badgeW = 0.0f;
        if (!badge.empty()) {
            if (ti < m_labelCache.size()) {
                LabelCache& lc = m_labelCache[ti];
                const std::wstring& fam = m_r.Metrics().family;
                if (lc.bw < 0.0f || lc.bpx != fBadge || lc.bsrc != badge || lc.bfam != fam) {
                    lc.bsrc = badge;
                    lc.bpx = fBadge;
                    lc.bfam = fam;
                    lc.bw = m_r.MeasureText(badge, fBadge, true, true);
                }
                badgeW = lc.bw;
            } else {
                badgeW = m_r.MeasureText(badge, fBadge, true, true);
            }
        }

        m_r.PushClip(r);

        // MIKRO kademe: yalniz rozet, ortalanmis.
        if (L.tabTier == 0) {
            if (isBlocked) {
                m_r.Disc(r.right - dp(6.0f), r.top + dp(6.0f), dp(3.0f), 0xFF5252);
            } else if (isWorking) {
                m_r.Disc(r.right - dp(6.0f), r.top + dp(6.0f), dp(2.5f), 0x00E676);
            }
            if (!badge.empty()) {
                const float room = w - dp(8.0f);
                const std::wstring lab = (badgeW <= room)
                    ? badge : ElideTail(m_r, badge, room, fBadge, true, true);
                m_r.Text(lab, r, badgeCol, fBadge, Renderer::Align::Center, true, true);
            }
            m_r.PopClip();
            return;
        }

        float x = r.left + padL;
        if (isBlocked) {
            const float dotR = dp(3.5f);
            const float dotCy = (r.top + r.bottom) * 0.5f;
            m_r.Disc(x + dotR, dotCy, dotR, 0xFF5252, 1.0f);
            m_r.Ring(x + dotR, dotCy, dotR + dp(2.0f), 0xFF5252, 1.0f, 0.6f);
            x += dotR * 2.0f + badgeGap;
        } else if (isWorking) {
            const float dotR = dp(3.0f);
            const float dotCy = (r.top + r.bottom) * 0.5f;
            m_r.Disc(x + dotR, dotCy, dotR, 0x00E676, 0.95f);
            x += dotR * 2.0f + badgeGap;
        }

        if (!badge.empty()) {
            m_r.Text(badge, D2D1::RectF(x, r.top, r.right - padR, r.bottom),
                     badgeCol, fBadge, Renderer::Align::Left, true, true);
            x += badgeW + badgeGap;
        }

        float textRight = r.right - padR;

        if (cb.right > cb.left) {
            textRight = cb.left - closeGap;   // yuva daima ayrilir, baslik ziplamaz
            if (!isDragged && (cur || hover)) { // suruklenirken x gizlenir
                const bool hotX = (m_hoverClose == (int)ti);
                const bool downX = (m_pressClose == (int)ti);
                if (hotX) m_r.FillRound(cb, dp(4.0f), theme::Red, downX ? 0.34f : 0.20f);
                const float ccx = (cb.left + cb.right) * 0.5f;
                const float ccy = (cb.top + cb.bottom) * 0.5f;
                const float k = dp(3.5f);
                const float xw = std::max(1.0f, dp(1.2f));
                const uint32_t xc = hotX ? theme::TextHi
                                  : (cur ? theme::TextMuted : theme::TextDim);
                m_r.Line(ccx - k, ccy - k, ccx + k, ccy + k, xc, xw);
                m_r.Line(ccx + k, ccy - k, ccx - k, ccy + k, xc, xw);
            }
        }

        if (textRight > x) {
            const float titleW = textRight - x;
            bool anyRecording = m_tabs[ti]->IsRecording();
            if (!anyRecording && ti < m_tabLayouts.size() && m_tabLayouts[ti]) {
                for (const auto& paneTab : m_tabLayouts[ti]->GetAllTabs()) {
                    if (paneTab && paneTab->IsRecording()) {
                        anyRecording = true;
                        break;
                    }
                }
            }
            // Olcum daima semibold: sekme aktiflesince kirpma noktasi kaymasin.
            std::wstring lab;
            if (ti < m_labelCache.size()) {
                LabelCache& lc = m_labelCache[ti];
                std::wstring src = TabTitle(ti);
                if (anyRecording) {
                    src = L"🔴 REC " + src;
                }
                if (lc.w != titleW || lc.px != fTitle || lc.src != src) {
                    lc.src = src;
                    lc.w = titleW;
                    lc.px = fTitle;
                    lc.out = FitTitle(m_r, src, titleW, fTitle, true);
                }
                lab = lc.out;
            } else {
                std::wstring src = TabTitle(ti);
                if (anyRecording) {
                    src = L"🔴 REC " + src;
                }
                lab = FitTitle(m_r, src, titleW, fTitle, true);
            }
            if (!lab.empty()) {
                const uint32_t tc = (live || cur || isDragged) ? theme::TextHi
                                  : hover ? theme::Text : theme::TextMuted;
                m_r.Text(lab, D2D1::RectF(x, r.top, textRight, r.bottom),
                         tc, fTitle, Renderer::Align::Left, cur || isDragged);
            }
        }

        m_r.PopClip();
    };

    for (size_t i = 0; i < L.tabs.size(); ++i) {
        const size_t ti = L.tabFirst + i;
        if (ti >= m_tabs.size() || !m_tabs[ti]) continue;

        const D2D1_RECT_F& r = L.tabs[i];
        if (r.right - r.left <= 1.0f) continue;

        if (activeDrag && (int)ti == m_tabDragIndex) {
            const float rad = std::floor((r.bottom - r.top) * 0.5f);
            m_r.FillRound(r, rad, theme::Ac(), 0.08f);
            m_r.StrokeRound(r, rad, theme::Ac(), std::max(1.0f, std::floor(1.2f * s)), 0.40f);
            continue;
        }

        const D2D1_RECT_F cb = (i < L.tabClose.size()) ? L.tabClose[i]
                                                       : D2D1::RectF(0, 0, 0, 0);
        drawTabPill(ti, r, cb, false);
    }

    if (activeDrag) {
        const float pillW = L.tabs[0].right - L.tabs[0].left;
        const float stripMinL = L.tabs.front().left;
        const float stripMaxR = L.tabs.back().right;
        const float dragLeft = std::floor(std::clamp(m_tabDragCurX - m_tabDragGrabOffX, stripMinL,
                                                     std::max(stripMinL, stripMaxR - pillW)));
        const D2D1_RECT_F dragRect = D2D1::RectF(dragLeft, L.tabs[0].top, dragLeft + pillW, L.tabs[0].bottom);
        D2D1_RECT_F dragCb = D2D1::RectF(0, 0, 0, 0);
        if (L.tabTier == 2) {
            const float closeW = dp(16.0f);
            const float cPadR  = dp(10.0f);
            const float cy = (dragRect.top + dragRect.bottom) * 0.5f;
            const float cR = dragRect.right - cPadR;
            dragCb = D2D1::RectF(cR - closeW, cy - closeW * 0.5f, cR, cy + closeW * 0.5f);
        }
        drawTabPill((size_t)m_tabDragIndex, dragRect, dragCb, true);
    }

    // Tasma cipi
    if (L.hidden > 0 && L.overflow.right > L.overflow.left) {
        const float orad = std::floor((L.overflow.bottom - L.overflow.top) * 0.5f);
        const bool hotOv = (m_hoverBtn == BTN_OVERFLOW);
        if (hotOv) m_r.FillRound(L.overflow, orad, theme::Elevated);
        m_r.Text(L"+" + std::to_wstring(L.hidden), L.overflow,
                 hotOv ? theme::TextHi : theme::TextMuted,
                 11.0f * s, Renderer::Align::Center, true);
    }

    // Yeni sekme dugmesi: pill'lerin kardesi
    if (L.newTab.right > L.newTab.left) {
        const float nrad = std::floor((L.newTab.bottom - L.newTab.top) * 0.5f);
        const bool hoverNew = (m_hoverBtn == BTN_NEWTAB);
        if (hoverNew) m_r.FillRound(L.newTab, nrad, theme::Elevated);
        DrawIcon(Icon::Plus, L.newTab, hoverNew ? theme::TextHi : theme::TextMuted);
    }

    // Split Panes, Multi-tasking Broadcast & Fleet Toolbar (saga dayali, btnQuake solunda)
    const bool canSplitOrBroadcast = CanSplitOrBroadcast();
    if (L.btnSync.right > L.btnSync.left) {
        const std::wstring syncText = (canSplitOrBroadcast && m_broadcastMode) ? L"📡 SYNC" : (L"📡 " + std::wstring(Tr(Msg::ToolbarBroadcast)));
        if (m_ui.Button(7512, L.btnSync, syncText, canSplitOrBroadcast && m_broadcastMode, false, canSplitOrBroadcast)) {
            ToggleBroadcastMode();
        }
    }

    if (L.btnSplitH.right > L.btnSplitH.left) {
        const std::wstring splitHText = L"⬒ " + std::wstring(Tr(Msg::ActionSplitH));
        if (m_ui.Button(7511, L.btnSplitH, splitHText.c_str(), false, false, canSplitOrBroadcast)) {
            SplitActiveTab(ft::SplitDirection::Horizontal);
        }
    }

    if (L.btnSplitV.right > L.btnSplitV.left) {
        const std::wstring splitVText = L"◫ " + std::wstring(Tr(Msg::ActionSplitV));
        if (m_ui.Button(7510, L.btnSplitV, splitVText.c_str(), false, false, canSplitOrBroadcast)) {
            SplitActiveTab(ft::SplitDirection::Vertical);
        }
    }
}

void MainWindow::DrawWindowButtons() {
    const Layout& L = m_lay;
    const float s = L.scale;
    const float w = std::max(1.0f, std::floor(1.2f * s));
    auto center = [](const D2D1_RECT_F& r, float& x, float& y) {
        x = (r.left + r.right) * 0.5f; y = (r.top + r.bottom) * 0.5f;
    };
    float x, y;

    // Guake dugmesi: ust cizgiden inen ok. Mod acikken vurgu renginde ve
    // ok yukari doner (tiklamak normal pencereye dondurur).
    const bool quake = InQuake();
    if (m_hoverBtn == BTN_QUAKE) m_r.Fill(L.btnQuake, theme::Elevated);
    else if (quake) m_r.Fill(L.btnQuake, theme::Ac(), 0.14f);
    center(L.btnQuake, x, y);
    const uint32_t qc = quake ? theme::AcHi() : ((m_hoverBtn == BTN_QUAKE) ? theme::TextHi : theme::TextMuted);
    m_r.Line(x - 6 * s, y - 5 * s, x + 6 * s, y - 5 * s, qc, w);
    if (quake) {
        m_r.Line(x - 4 * s, y + 3 * s, x, y - 1 * s, qc, w);
        m_r.Line(x, y - 1 * s, x + 4 * s, y + 3 * s, qc, w);
    } else {
        m_r.Line(x - 4 * s, y - 1 * s, x, y + 3 * s, qc, w);
        m_r.Line(x, y + 3 * s, x + 4 * s, y - 1 * s, qc, w);
    }

    if (m_hoverBtn == BTN_MIN) m_r.Fill(L.btnMin, theme::Elevated);
    center(L.btnMin, x, y);
    m_r.Line(x - 5 * s, y, x + 5 * s, y, theme::Text, w);

    if (m_hoverBtn == BTN_MAX) m_r.Fill(L.btnMax, theme::Elevated);
    center(L.btnMax, x, y);
    if (quake) {
        // Guake: tam yukseklik anahtari, dikey cift ok
        m_r.Line(x, y - 6 * s, x, y + 6 * s, m_quakeFull ? theme::AcHi() : theme::Text, w);
        const uint32_t ac = m_quakeFull ? theme::AcHi() : theme::Text;
        m_r.Line(x - 3 * s, y - 3 * s, x, y - 6 * s, ac, w);
        m_r.Line(x, y - 6 * s, x + 3 * s, y - 3 * s, ac, w);
        m_r.Line(x - 3 * s, y + 3 * s, x, y + 6 * s, ac, w);
        m_r.Line(x, y + 6 * s, x + 3 * s, y + 3 * s, ac, w);
    } else if (IsZoomed(m_hwnd)) {
        m_r.Stroke(D2D1::RectF(x - 5 * s, y - 3 * s, x + 3 * s, y + 5 * s), theme::Text, w);
        m_r.Line(x - 3 * s, y - 5 * s, x + 5 * s, y - 5 * s, theme::Text, w);
        m_r.Line(x + 5 * s, y - 5 * s, x + 5 * s, y + 3 * s, theme::Text, w);
    } else {
        m_r.Stroke(D2D1::RectF(x - 5 * s, y - 5 * s, x + 5 * s, y + 5 * s), theme::Text, w);
    }

    if (m_hoverBtn == BTN_CLOSE) m_r.Fill(L.btnClose, theme::Red, 0.85f);
    center(L.btnClose, x, y);
    const uint32_t xc = (m_hoverBtn == BTN_CLOSE) ? 0xFFFFFF : theme::Text;
    m_r.Line(x - 5 * s, y - 5 * s, x + 5 * s, y + 5 * s, xc, w);
    m_r.Line(x + 5 * s, y - 5 * s, x - 5 * s, y + 5 * s, xc, w);
}

int MainWindow::HitTab(int px, int py) const {
    if (py < 0 || py >= (int)m_lay.titleH) return -1;
    for (size_t i = 0; i < m_lay.tabs.size(); ++i) {
        const D2D1_RECT_F& r = m_lay.tabs[i];
        if (r.right <= r.left) continue;
        if (px >= r.left && px < r.right) return (int)(m_lay.tabFirst + i);
    }
    return -1;
}

int MainWindow::HitTabClose(int px, int py) const {
    const float padY = 4.0f * m_lay.scale;   // 16dp hedef Fitts sinirinda
    for (size_t i = 0; i < m_lay.tabClose.size(); ++i) {
        const D2D1_RECT_F& c = m_lay.tabClose[i];
        if (c.right <= c.left) continue;
        if (px >= c.left && px < c.right &&
            py >= c.top - padY && py < c.bottom + padY) {
            return (int)(m_lay.tabFirst + i);
        }
    }
    return -1;
}

bool MainWindow::MoveTab(size_t from, size_t to, bool saveSession) {
    if (from >= m_tabs.size() || to >= m_tabs.size() || from == to) return false;

    auto rotateElem = [from, to](auto& vec) {
        if (from < to) {
            std::rotate(vec.begin() + (ptrdiff_t)from,
                        vec.begin() + (ptrdiff_t)from + 1,
                        vec.begin() + (ptrdiff_t)to + 1);
        } else {
            std::rotate(vec.begin() + (ptrdiff_t)to,
                        vec.begin() + (ptrdiff_t)from,
                        vec.begin() + (ptrdiff_t)from + 1);
        }
    };

    rotateElem(m_tabs);
    if (from < m_tabLayouts.size() && to < m_tabLayouts.size()) {
        rotateElem(m_tabLayouts);
    }
    if (from < m_labelCache.size() && to < m_labelCache.size()) {
        rotateElem(m_labelCache);
    }

    auto remapIdx = [from, to](size_t& idx) {
        if (idx == from) idx = to;
        else if (from < to && idx > from && idx <= to) --idx;
        else if (from > to && idx >= to && idx < from) ++idx;
    };

    remapIdx(m_active);
    if (m_renamingTab) {
        remapIdx(m_renameTabIdx);
    }

    m_hoverClose = -1;
    m_pressClose = -1;
    ComputeLayout();
    m_dirty = true;
    if (saveSession) {
        SaveSession();
    }
    return true;
}

void MainWindow::BeginTabDrag(size_t index, float mouseX) {
    if (index >= m_tabs.size() || m_tabs.size() <= 1) return;
    m_tabDragIndex = (int)index;
    m_tabDragOrigin = (int)index;
    m_tabDragging = false;
    m_tabDragMoved = false;
    m_tabDragStartX = mouseX;
    m_tabDragCurX = mouseX;
    m_tabDragScrollTick = 0;
    m_tabDragGrabOffX = (index >= m_lay.tabFirst && (index - m_lay.tabFirst) < m_lay.tabs.size())
        ? (mouseX - m_lay.tabs[index - m_lay.tabFirst].left)
        : 0.0f;
    SetCapture(m_hwnd);
}

void MainWindow::UpdateTabDrag(float mouseX) {
    if (m_tabDragIndex < 0 || (size_t)m_tabDragIndex >= m_tabs.size() ||
        m_tabs.size() <= 1 || m_lay.tabs.empty()) {
        EndTabDrag(false);
        return;
    }

    const float threshold = std::max(5.0f, std::floor(6.0f * m_lay.scale));
    if (!m_tabDragging) {
        if (std::fabs(mouseX - m_tabDragStartX) < threshold) return;
        m_tabDragging = true;
        m_hoverClose = -1;
        m_pressClose = -1;
    }

    m_tabDragCurX = mouseX;

    const float pillW = m_lay.tabs[0].right - m_lay.tabs[0].left;
    const float stripMinL = m_lay.tabs.front().left;
    const float stripMaxR = m_lay.tabs.back().right;
    const float rawLeft = mouseX - m_tabDragGrabOffX;
    const float dragLeft = std::clamp(rawLeft, stripMinL, std::max(stripMinL, stripMaxR - pillW));
    const float dragCenter = dragLeft + pillW * 0.5f;

    size_t bestSlot = 0;
    float bestDist = 1e30f;
    for (size_t k = 0; k < m_lay.tabs.size(); ++k) {
        const float cx = (m_lay.tabs[k].left + m_lay.tabs[k].right) * 0.5f;
        const float d = std::fabs(dragCenter - cx);
        if (d < bestDist) {
            bestDist = d;
            bestSlot = k;
        }
    }

    size_t targetIdx = std::min(m_tabs.size() - 1, m_lay.tabFirst + bestSlot);

    if (m_lay.hidden > 0) {
        const int64_t now = NowTicks();
        const int64_t freq = TickFreq();
        const double elapsedMs = (m_tabDragScrollTick == 0 || freq <= 0)
            ? 1000.0
            : (double)(now - m_tabDragScrollTick) * 1000.0 / (double)freq;
        if (elapsedMs >= 140.0) {
            if (rawLeft < stripMinL - pillW * 0.25f &&
                m_lay.tabFirst > 0 && targetIdx == m_lay.tabFirst) {
                targetIdx = m_lay.tabFirst - 1;
                m_tabDragScrollTick = now;
            } else if (rawLeft + pillW > stripMaxR + pillW * 0.25f &&
                       (m_lay.tabFirst + m_lay.tabs.size()) < m_tabs.size() &&
                       targetIdx == m_lay.tabFirst + m_lay.tabs.size() - 1) {
                targetIdx = m_lay.tabFirst + m_lay.tabs.size();
                m_tabDragScrollTick = now;
            }
        }
    }

    if (targetIdx != (size_t)m_tabDragIndex) {
        if (MoveTab((size_t)m_tabDragIndex, targetIdx, false)) {
            m_tabDragIndex = (int)targetIdx;
            m_tabDragMoved = true;
        }
    }

    m_hoverTab = m_tabDragIndex;
    m_dirty = true;
}

void MainWindow::EndTabDrag(bool commit) {
    if (m_tabDragIndex < 0) return;

    const bool wasDragging = m_tabDragging;
    const bool moved = m_tabDragMoved;
    const int cur = m_tabDragIndex;
    const int orig = m_tabDragOrigin;

    m_tabDragIndex = -1;
    m_tabDragOrigin = -1;
    m_tabDragging = false;
    m_tabDragMoved = false;
    m_tabDragScrollTick = 0;

    ReleaseCapture();
    m_in.down = false;

    if (!commit && wasDragging && moved && cur >= 0 && orig >= 0 && cur != orig &&
        (size_t)cur < m_tabs.size() && (size_t)orig < m_tabs.size()) {
        MoveTab((size_t)cur, (size_t)orig, false);
    } else if (commit && moved) {
        SaveSession();
    }
    m_dirty = true;
}

} // namespace ft
