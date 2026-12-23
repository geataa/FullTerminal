#define _CRT_RAND_S

#include "ui/MainWindowInternal.h"
#include "transport/daemon/SessionDaemon.h"

namespace ft {

// ----------------------------------------------------------------- kurma ---

const wchar_t* MainWindow::ClassName() { return kClassName; }

size_t MainWindow::DefaultProfileIndex() const {
    for (size_t i = 0; i < m_profiles.size(); ++i) {
        if (!m_cfg.defaultProfile.empty() && m_profiles[i].id == m_cfg.defaultProfile) return i;
    }
    return 0;
}

#if defined(_WIN32)
bool MainWindow::Create(HINSTANCE inst, std::wstring* err) {
    m_inst = inst;

    if (!ConPty::Available()) {
        if (err) *err = L"Bu Windows surumunde ConPTY yok. Windows 10 1809 veya ustu gerekiyor.";
        return false;
    }

    m_dataDir = PortableDataDir();
    m_cfg.Load(m_dataDir);
    I18n::Init(m_cfg.language);
    m_inv.Load(m_dataDir);
    m_knownHosts.Load();
    m_sftp = std::make_unique<SftpController>(m_inv);
    m_snippets.Load(m_dataDir);
    m_tunnels.Load(m_dataDir);
    K8sManager::Instance().Init(m_dataDir);
    ApplyColorScheme();
    theme::SetAccent(Accent());   // simge asagida bu renkle uretiliyor

    m_profiles = DiscoverShellProfiles();
    if (m_profiles.empty()) {
        if (err) *err = TrText(L"No shells found.", L"Hiçbir kabuk bulunamadı.");
        return false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &MainWindow::WndProcStatic;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                   LR_DEFAULTCOLOR);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc)) {
        if (err) *err = TrText(L"Failed to register window class.", L"Pencere sınıfı kaydedilemedi.");
        return false;
    }

    const UINT dpi = DpiFor(nullptr);
    const float s = dpi / 96.0f;

    m_hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, kClassName, L"FullTerminal", WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, (int)(1320 * s), (int)(800 * s),
                             nullptr, nullptr, inst, this);
    if (!m_hwnd) {
        if (err) *err = TrText(L"Failed to create window.", L"Pencere oluşturulamadı.");
        return false;
    }

    m_dpi = DpiFor(m_hwnd);
    m_ui.SetOwner(m_hwnd);
    EnableRoundedCorners(m_hwnd);
    EnableWindowTransparency(m_hwnd);
    ChangeWindowMessageFilterEx(m_hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, 0x0049 /* WM_COPYGLOBALDATA */, MSGFLT_ALLOW, nullptr);
    DragAcceptFiles(m_hwnd, TRUE);

    m_icon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    if (!m_icon) m_icon = MakeAppIcon(32, theme::Ac());
    if (m_icon) {
        SendMessageW(m_hwnd, WM_SETICON, ICON_BIG, (LPARAM)m_icon);
        SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)m_icon);
    }

    // Cerceve olculeri olusturma aninda onbelleklenir; WM_NCCALCSIZE'in etkili
    // olmasi icin bir kere frame degisikligi bildirmek sart.
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    if (!m_r.Init(m_hwnd, m_dpi, err)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
        return false;
    }
    if (!m_cfg.fontFamily.empty()) m_r.SetFontFamily(m_cfg.fontFamily);
    m_r.SetFontSizePt(m_cfg.fontPt);

    ComputeLayout();
    RefreshHubNodes();

    if (!RestoreSession()) {
        NewTab(DefaultProfileIndex());
    }
    if (const int locked = m_inv.LockedSecretCount(); locked > 0) {
        Toast(std::to_wstring(locked) + L" " + TrText(L"saved passwords could not be decrypted for this Windows user (portable_data from another machine?). Re-enter in Hosts.",
                                                      L"kayıtlı parola bu Windows kullanıcısında çözülemedi (portable_data başka makineden mi geldi?). Hostlarda yeniden gir."));
    }

    SetTimer(m_hwnd, kBlinkTimer, kBlinkMs, nullptr);
    m_fpsStart = NowTicks();

    // Global kisayol YALNIZCA Guake modunda kaydedilir; kapaliyken F12 gibi
    // bir tusu sistem genelinde calmak tarayicinin gelistirici aracini bile bozar.
    if (m_cfg.launchAtStartup) {
        SetLaunchAtStartup(true);
    } else if (IsLaunchAtStartupEnabled()) {
        m_cfg.launchAtStartup = true;
        SetLaunchAtStartup(true);
    }
    if (m_cfg.quakeMode) {
        m_cfg.quakeMode = false;
        EnterQuakeMode(!m_startupLaunch);
    }

    return true;
}

void MainWindow::Show(int nCmdShow) {
    if (InQuake()) return;   // EnterQuakeMode pencereyi zaten kendisi indiriyor
    if (m_startupLaunch && (m_cfg.minimizeToTray || m_cfg.runInBackground)) {
        HideToTray();
        return;
    }
    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
}

LRESULT CALLBACK MainWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}
#endif

bool MainWindow::TerminalHasKeyboard() const {
    if (m_view != View::Terminal || m_ui.Focus() != ID_NONE || m_renamingTab ||
        m_sftpNewFolderPrompt || m_sftpNewFilePrompt || m_sftpRenamePrompt) return false;
    if (m_active < m_tabs.size() && m_tabs[m_active] && (m_tabs[m_active]->IsSftp() || m_tabs[m_active]->IsDatabase())) return false;
    return true;
}

uint32_t MainWindow::Accent() const {
    return theme::AccentChoices[std::clamp(m_cfg.accentChoice, 0, 4)];
}

bool MainWindow::ClickIn(const D2D1_RECT_F& r) const {
    return m_ui.Clicked(r);
}

bool MainWindow::DblClickIn(const D2D1_RECT_F& r) const {
    return m_ui.DblClicked(r);
}

void MainWindow::Toast(const std::wstring& text) {
    m_toast = text;
    m_toastUntil = NowTicks() + TickFreq() * 2;
    m_dirty = true;
}

// --------------------------------------------------------------- mesajlar --

#if defined(_WIN32)
LRESULT MainWindow::WndProc(UINT msg, WPARAM wp, LPARAM lp) {
    // Explorer yeniden baslarsa tepsi simgeleri silinir; arka planda/Guake'de
    // calisan bir uygulama icin tek geri donus yolu o simge.
    static const UINT kTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (kTaskbarCreated && msg == kTaskbarCreated) {
        if (m_trayVisible) { m_trayVisible = false; AddTrayIcon(); }
        return 0;
    }

    switch (msg) {
    case WM_USER + 777:
        m_dirty = true;
        return 0;

    case WM_NCCALCSIZE:
        if (wp == TRUE) {
            if (IsZoomed(m_hwnd)) {
                auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                const int cx = MetricFor(SM_CXSIZEFRAME, m_dpi) + MetricFor(SM_CXPADDEDBORDER, m_dpi);
                const int cy = MetricFor(SM_CYSIZEFRAME, m_dpi) + MetricFor(SM_CXPADDEDBORDER, m_dpi);
                p->rgrc[0].left += cx; p->rgrc[0].right -= cx;
                p->rgrc[0].top += cy;  p->rgrc[0].bottom -= cy;
            }
            return 0;
        }
        break;

    case WM_HOTKEY:
        if (wp == kQuakeHotKeyId) {
            QuakeToggle();
            return 0;
        }
        break;

    case WM_SUMMON:   // ikinci kopya calistirildi
        if (InQuake()) {
            if (m_quakeState == QuakeState::Visible) ForceForeground();
            else QuakeShow();
        } else {
            RestoreFromTray();
        }
        return 0;

    case WM_QUAKE_CMD:
        switch ((int)wp) {
        case QC_ENTER:   EnterQuakeMode(); break;
        case QC_EXIT:    ExitQuakeMode(); break;
        case QC_REAPPLY: QuakeReapply(); break;
        case QC_FULL:    if (InQuake()) { m_quakeFull = !m_quakeFull; QuakeReapply(); } break;
        case QC_HIDE:    if (InQuake()) QuakeHide(); break;
        default: break;
        }
        return 0;

    case WM_COPYDATA:
        return OnCopyData(reinterpret_cast<HWND>(wp), reinterpret_cast<const COPYDATASTRUCT*>(lp));

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wp);
        POINT pt{};
        DragQueryPoint(hDrop, &pt);
        UINT fileCount = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> droppedFiles;
        std::vector<wchar_t> pathBuf(32768, 0);
        for (UINT i = 0; i < fileCount; ++i) {
            if (DragQueryFileW(hDrop, i, pathBuf.data(), static_cast<UINT>(pathBuf.size()))) {
                droppedFiles.emplace_back(pathBuf.data());
            }
        }
        DragFinish(hDrop);
        if (!droppedFiles.empty()) {
            OnFilesDropped(droppedFiles, pt);
        }
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && m_tabDragging) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        // Guake: alt kenar yukseklik tutamagi
        if (LOWORD(lp) == HTCLIENT && m_quakeState == QuakeState::Visible) {
            POINT pt{}; GetCursorPos(&pt); ScreenToClient(m_hwnd, &pt);
            RECT rc{}; GetClientRect(m_hwnd, &rc);
            if (m_quakeResizing || pt.y >= rc.bottom - QuakeGrip()) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                return TRUE;
            }
        }
        // OSC 8 / URL Baglanti imleci: Ctrl basiliyken baglanti uzerindeyse el imleci
        if (LOWORD(lp) == HTCLIENT && (GetKeyState(VK_CONTROL) & 0x8000) != 0 && m_view == View::Terminal) {
            POINT pt{}; GetCursorPos(&pt); ScreenToClient(m_hwnd, &pt);
            int col = 0, row = 0;
            if (CellFromPoint(pt.x, pt.y, col, row)) {
                if (auto* t = Active()) {
                    if (!t->screen().GetLinkAt(col, row).empty()) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        return TRUE;
                    }
                }
            }
        }
        break;

    case WM_SYSCOMMAND:
        // Tek basina Alt veya F10: gorunmez sistem menusune girilip siradaki
        // tus yutulmasin. Alt+Bosluk (lp == ' ') menuyu acmaya devam eder.
        if ((wp & 0xFFF0) == SC_KEYMENU && lp == 0) return 0;
        if (InQuake()) {
            const UINT sc = (UINT)(wp & 0xFFF0);
            if (sc == SC_MINIMIZE) { QuakeHide(); return 0; }
            if (sc == SC_MAXIMIZE) { PostQuake(QC_FULL); return 0; }
            if (sc == SC_MOVE || sc == SC_SIZE || sc == SC_RESTORE) return 0;
        }
        break;

    case WM_NCHITTEST: {
        if (InQuake()) {
            return HTCLIENT;   // surukleme/boyut yok; alt kenar tutamagini biz yonetiyoruz
        }
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(m_hwnd, &pt);
        RECT rc{}; GetClientRect(m_hwnd, &rc);
        const int b = (int)(6 * m_lay.scale);
        if (!IsZoomed(m_hwnd)) {
            const bool L = pt.x < b, R = pt.x >= rc.right - b;
            const bool T = pt.y < b, B = pt.y >= rc.bottom - b;
            if (T && L) return HTTOPLEFT;
            if (T && R) return HTTOPRIGHT;
            if (B && L) return HTBOTTOMLEFT;
            if (B && R) return HTBOTTOMRIGHT;
            if (L) return HTLEFT;
            if (R) return HTRIGHT;
            if (T) return HTTOP;
            if (B) return HTBOTTOM;
        }
        // Cekmece veya modal diyaloglar tum istemci alanini kaplar: baslik altinda kalsa bile
        // surukleme/cift tik/pencere dugmesi olmasin, tik modal veya cekmeceye gitsin.
        if (m_tabDragIndex >= 0 || DrawerUp() || m_renamingTab || m_sftpRenamePrompt || m_sftpNewFolderPrompt || m_sftpNewFilePrompt) return HTCLIENT;
        if (pt.y < m_lay.titleH) {
            if (HitRect(m_lay.btnMin, pt.x, pt.y) || HitRect(m_lay.btnMax, pt.x, pt.y) ||
                HitRect(m_lay.btnClose, pt.x, pt.y) || HitRect(m_lay.btnQuake, pt.x, pt.y) ||
                HitRect(m_lay.newTab, pt.x, pt.y) || HitRect(m_lay.menuBtn, pt.x, pt.y) ||
                HitRect(m_lay.overflow, pt.x, pt.y) ||
                HitRect(m_lay.btnSplitV, pt.x, pt.y) || HitRect(m_lay.btnSplitH, pt.x, pt.y) ||
                HitRect(m_lay.btnSync, pt.x, pt.y) || HitTab(pt.x, pt.y) >= 0) {
                return HTCLIENT;
            }
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            // Guake penceresi simge durumuna inmez (Win+D vb.); gizlenmis sayilir.
            // QuakeShow simge durumundaysa once geri yukler.
            if (InQuake()) {
                ShowWindow(m_hwnd, SW_HIDE);
                m_quakeState = QuakeState::Hidden;
                m_quakeFrac = 0.0f;
                return 0;
            }
            if (m_cfg.minimizeToTray) { HideToTray(); return 0; }
            // Simge boyutuyla izgara 8x2'ye inip gorunur icerik yok olurdu;
            // geri yuklemede ayni boyut gelir, Resize hic calismaz.
            return 0;
        }
        OnResize();
        return 0;

    case WM_DPICHANGED: {
        m_dpi = HIWORD(wp);
        m_r.SetDpi(m_dpi);
        if (InQuake()) {
            // Onerilen dikdortgen normal pencere icindir; Guake geometrisini
            // calisma alanindan kendimiz hesapliyoruz.
            if (m_quakeState == QuakeState::Visible) PostQuake(QC_REAPPLY);
        } else {
            RECT* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(m_hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        OnResize();
        return 0;
    }

    case WM_DWMCOMPOSITIONCHANGED:
    case WM_THEMECHANGED:
        EnableWindowTransparency(m_hwnd);
        m_dirty = true;
        return 0;

    case WM_PTY_DATA: m_dirty = true; return 0;

    case WM_HUB_NODES: {
        std::unique_ptr<HubProbeResult> res(reinterpret_cast<HubProbeResult*>(lp));
        m_hubProbing = false;
        if (res && res->gen == m_hubGen) {
            m_slowNodes = std::move(res->nodes);
            m_hubNodes = m_fastNodes;
            m_hubNodes.insert(m_hubNodes.end(), m_slowNodes.begin(), m_slowNodes.end());
            m_dirty = true;
        }
        if (m_hubProbeQueued) { m_hubProbeQueued = false; StartHubProbe(); }
        return 0;
    }

    // Oturum kapanisi/yeniden baslatma WM_CLOSE gondermez; surec burada biter.
    case WM_QUERYENDSESSION:
        m_cfg.Save(m_dataDir);
        m_inv.Save(m_dataDir);
        SaveSession();
        return TRUE;
    case WM_ENDSESSION:
        if (wp) {
            m_cfg.Save(m_dataDir);
            m_inv.Save(m_dataDir);
            SaveSession();
        }
        return 0;

    case WM_TRAY:
        if (InQuake()) {
            // Tek tik goster/odakla. Tepsiye tiklamak gorev cubugunu one getirir;
            // "odak kaybinda gizle" aciksa pencere az once gizlenmistir; bu tik
            // onu geri cagirmasin, kullanici zaten gizlemek istedi.
            if (LOWORD(lp) == WM_LBUTTONUP) {
                const bool justAutoHidden = m_lastAutoHide &&
                    (NowTicks() - m_lastAutoHide) < TickFreq() * 2 / 5;
                if (!justAutoHidden) {
                    if (m_quakeState == QuakeState::Visible) ForceForeground();
                    else QuakeShow();
                }
            } else if (LOWORD(lp) == WM_RBUTTONUP) {
                ShowTrayMenu();
            }
            return 0;
        }
        if (LOWORD(lp) == WM_LBUTTONDBLCLK || LOWORD(lp) == WM_LBUTTONUP) RestoreFromTray();
        else if (LOWORD(lp) == WM_RBUTTONUP) ShowTrayMenu();
        return 0;

    case WM_TIMER:
        if (wp == kBlinkTimer) {
            m_cursorOn = m_cfg.cursorBlink ? !m_cursorOn : true;
            m_ui.SetCaretVisible(m_cursorOn);
            m_dirty = true;
        }
        return 0;

    case WM_SETFOCUS:  m_focused = true;  ResetCursorBlink(); return 0;
    case WM_KILLFOCUS:
        if (m_tabDragIndex >= 0) EndTabDrag(true);
        m_focused = false;
        m_dirty = true;
        return 0;
    case WM_ACTIVATE:
        m_focused = (LOWORD(wp) != WA_INACTIVE);
        if (m_focused) ResetCursorBlink();
        m_dirty = true; break;

    case WM_ACTIVATEAPP:
        // WM_KILLFOCUS degil: kendi mesaj kutumuz, dosya diyalogumuz veya
        // acilir menumuz odagi alinca Guake gizlenmemeli. ACTIVATEAPP yalnizca
        // BASKA bir uygulama one gecince FALSE gelir.
        if (!wp && InQuake() && m_cfg.quakeHideOnLoseFocus && !m_quakeResizing && !m_captureHotkey &&
            (m_quakeState == QuakeState::Visible || m_quakeState == QuakeState::DroppingDown)) {
            m_lastAutoHide = NowTicks();
            QuakeHide();
        }
        break;

    case WM_CAPTURECHANGED:
        if (m_tabDragIndex >= 0 && (HWND)lp != m_hwnd) {
            EndTabDrag(true);
        }
        if (m_quakeResizing && (HWND)lp != m_hwnd) {
            m_quakeResizing = false;
            m_cfg.Save(m_dataDir);
            m_dirty = true;
        }
        if (m_mouseBtn >= 0 && (HWND)lp != m_hwnd) {
            // Yakalama elden gitti: uygulamada dugme basili kalmasin.
            const int b = m_mouseBtn;
            m_mouseBtn = -1;
            SendMouseReport(b, false, false, m_mouseCol, m_mouseRow);
        }
        break;

    case WM_CHAR:
        OnChar((wchar_t)wp, false);
        return 0;

    case WM_SYSCHAR:
        // Alt+Bosluk: DefWindowProc sistem menusunu acar (Tasi/Boyut/Kapat).
        // Kisayol yakalama tusu aldiysa (m_swallowChar) menu acilmaz.
        if (wp == L' ') {
            if (m_swallowChar) { m_swallowChar = false; return 0; }
            break;
        }
        OnChar((wchar_t)wp, true);   // Alt+harf: Meta, ESC onekiyle gider
        return 0;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        // Alt+F4 terminale ESC[1;3S olarak gitmesin; WM_CLOSE yolundan gecsin
        // (Guake'de gizler, confirmClose sorusu orada).
        if (msg == WM_SYSKEYDOWN && wp == VK_F4 && !m_captureHotkey &&
            !(GetKeyState(VK_CONTROL) & 0x8000)) {
            m_swallowChar = false;
            if (!(lp & (1 << 30))) PostMessageW(m_hwnd, WM_CLOSE, 0, 0);   // tekrar degil
            return 0;
        }
        OnKeyDown(wp, msg == WM_SYSKEYDOWN);
        if (msg == WM_SYSKEYDOWN && wp != VK_F10 && wp != VK_MENU) return 0;
        break;

    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (m_quakeResizing) {
            // Ekran koordinatiyla: pencere buyudukce istemci koordinati kayar.
            POINT sp{}; GetCursorPos(&sp);
            const int workH = m_quakeWork.bottom - m_quakeWork.top;
            if (workH > 0) {
                const int h = std::clamp((int)(sp.y - m_quakeRect.top), workH / 5, workH);
                if (h != m_quakeRect.bottom - m_quakeRect.top) {
                    m_quakeRect.bottom = m_quakeRect.top + h;
                    m_quakeVisH = h;
                    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, m_quakeRect.right - m_quakeRect.left, h,
                                 SWP_NOMOVE | SWP_NOACTIVATE);
                }
                m_cfg.quakeHeightPercent = std::clamp((h * 100 + workH / 2) / workH, 20, 100);
                m_quakeFull = false;
            }
            m_dirty = true;
            return 0;
        }
        if (m_tabDragIndex >= 0) {
            m_in.mx = (float)x; m_in.my = (float)y;
            UpdateTabDrag((float)x);
            return 0;
        }
        m_in.mx = (float)x; m_in.my = (float)y;
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, m_hwnd, 0 };
        TrackMouseEvent(&tme);

        if (DrawerUp()) {
            // Cekmece acik: alttaki baslik/sekme vurgusu ve secim guncellenmez.
            m_hoverTab = m_hoverBtn = m_hoverClose = -1;
            m_dirty = true;
            return 0;
        }

        if (m_mouseBtn >= 0 || MouseReporting((wp & MK_SHIFT) != 0)) {
            if (auto* t = Active()) {
                const int mode = t->screen().MouseMode();
                // 1002: yalniz basiliyken, 1003: her harekette; ayni hucrede tekrar yok
                const bool drag = (m_mouseBtn >= 0) && mode >= 1002;
                const bool any  = (m_mouseBtn < 0) && mode == 1003;
                int col = 0, row = 0;
                if (drag) CellFromPointClamped(x, y, col, row);
                const bool inside = drag || (any && CellFromPoint(x, y, col, row));
                if (inside && (col != m_mouseCol || row != m_mouseRow)) {
                    SendMouseReport(drag ? m_mouseBtn : 3, true, true, col, row);
                }
            }
        }

        const int oldTab = m_hoverTab, oldBtn = m_hoverBtn, oldX = m_hoverClose;
        m_hoverTab = HitTab(x, y);
        m_hoverClose = HitTabClose(x, y);
        m_hoverBtn = HitRect(m_lay.btnClose, x, y) ? BTN_CLOSE
                   : HitRect(m_lay.btnMax, x, y)   ? BTN_MAX
                   : HitRect(m_lay.btnMin, x, y)   ? BTN_MIN
                   : HitRect(m_lay.btnQuake, x, y) ? BTN_QUAKE
                   : HitRect(m_lay.newTab, x, y)   ? BTN_NEWTAB
                   : HitRect(m_lay.overflow, x, y) ? BTN_OVERFLOW
                   : HitRect(m_lay.menuBtn, x, y)  ? BTN_MENU : -1;
        if (oldTab != m_hoverTab || oldBtn != m_hoverBtn || oldX != m_hoverClose) m_dirty = true;
        // Ayni pill icinde metinden kapatma kutusuna gecmek yukaridakilerin
        // hicbirini degistirmez; baslik cubugunda her hareket kare istiyor.
        if (y < (int)m_lay.titleH) m_dirty = true;
        if (m_view != View::Terminal || HitRect(m_lay.side, x, y) || DrawerUp() || m_agentFleetOpen ||
            !m_error.empty() || m_renamingTab || m_sftpRenamePrompt || m_sftpNewFolderPrompt || m_sftpNewFilePrompt ||
            (Active() && (Active()->IsSftp() || Active()->IsDatabase() || Active()->ShowSshLoading()))) m_dirty = true;
        if (InQuake() && y >= (int)m_lay.status.top) m_dirty = true;   // tutamak vurgusu

        if (m_selecting) {
            int col, row;
            if (CellFromPoint(x, y, col, row)) {
                if (auto* t = Active()) {
                    m_sel.x1 = col;
                    m_sel.y1 = t->screen().ViewRowToAbs(row);
                    m_dirty = true;
                }
            }
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_hoverTab = -1; m_hoverBtn = -1;
        m_hoverClose = -1; m_pressClose = -1;
        // Bekleyen bir tik henuz cizimde tuketilmediyse konumu silme: tiklayip
        // hemen pencereden cikan (veya LEAVE'i tiktan sonra kuyruga giren) fare
        // tiki kaybettiriyordu. Konum, tik islenen karenin sonunda temizlenir.
        if (m_in.clicked || m_in.dblClick) m_leavePending = true;
        else m_in.mx = m_in.my = -1.0f;
        m_dirty = true;
        return 0;

    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        SetFocus(m_hwnd);
        ResetCursorBlink();
        m_swallowChar = false;
        m_in.mx = (float)x; m_in.my = (float)y;
        m_in.px = m_in.py = -1.0f;   // asagida arayuze dusmezse hicbir widget'a ait degil
        m_in.down = true;
        m_dirty = true;

        if (m_quakeState == QuakeState::Visible) {
            RECT rc{}; GetClientRect(m_hwnd, &rc);
            if (y >= rc.bottom - QuakeGrip()) {
                m_quakeResizing = true;
                m_in.down = false;
                SetCapture(m_hwnd);
                return 0;
            }
        }

        // Cekmece veya modal pencereler (sekme adlandirma vb.) kalicidir: alttaki
        // baslik dugmeleri, sekmeler ve terminal tik almaz.
        if (DrawerUp() || m_agentFleetOpen || m_renamingTab || m_sftpRenamePrompt || m_sftpNewFolderPrompt || m_sftpNewFilePrompt) {
            m_in.px = (float)x; m_in.py = (float)y;
            return 0;
        }
        if (!m_error.empty()) {
            if (HitRect(ErrorOverlayRect(), x, y)) {
                m_in.px = (float)x; m_in.py = (float)y;
                return 0;
            }
            // Hata popup'i acikken disariya tiklaninca da popup kapansin
            m_error.clear();
        }

        // Guake'de kapat/kucult pencereyi gizler: gorev cubugu dugmesi yok,
        // kapanan bir acilir konsol kisayolla geri gelemezdi.
        if (HitRect(m_lay.btnClose, x, y)) {
            if (InQuake()) QuakeHide(); else PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (HitRect(m_lay.btnMin, x, y)) {
            if (InQuake()) QuakeHide(); else ShowWindow(m_hwnd, SW_MINIMIZE);
            return 0;
        }
        if (HitRect(m_lay.btnMax, x, y)) {
            if (InQuake()) PostQuake(QC_FULL);
            else ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        }
        if (HitRect(m_lay.btnQuake, x, y)) { PostQuake(InQuake() ? QC_EXIT : QC_ENTER); return 0; }
        if (HitRect(m_lay.menuBtn, x, y))  { m_sidebarOpen = !m_sidebarOpen; ComputeLayout(); SyncGridToArea(); return 0; }
        if (HitRect(m_lay.newTab, x, y)) {
            POINT p{ (LONG)m_lay.newTab.left, (LONG)m_lay.newTab.bottom };
            ClientToScreen(m_hwnd, &p);
            ShowProfileMenu(p);
            return 0;
        }
        if (HitRect(m_lay.btnSplitV, x, y) || HitRect(m_lay.btnSplitH, x, y) || HitRect(m_lay.btnSync, x, y)) {
            m_in.px = (float)x; m_in.py = (float)y;
            return 0;
        }
        // Kapatma yikici: mouse-DOWN'da yalniz kaydedilir, mouse-UP'ta calisir.
        if (const int c = HitTabClose(x, y); c >= 0) {
            m_pressClose = c;
            return 0;
        }

        // Tasma cipi: tum sekmelerin listesi
        if (m_lay.hidden > 0 && HitRect(m_lay.overflow, x, y)) {
            std::vector<std::wstring> items;
            items.reserve(m_tabs.size());
            for (size_t i = 0; i < m_tabs.size(); ++i) {
                if (!m_tabs[i]) continue;
                std::wstring line = (i == m_active) ? L"\u2022 " : L"   ";
                const std::wstring& bd = m_tabs[i]->profile().badge;
                if (!bd.empty()) line += L"[" + bd + L"] ";
                line += Trunc(TabTitle(i), 56);
                items.push_back(MenuEscape(line));
            }
            POINT pm{ (LONG)m_lay.overflow.left, (LONG)m_lay.overflow.bottom };
            ClientToScreen(m_hwnd, &pm);
            const int sel = ShowListMenu(pm, items);
            if (sel >= 0 && (size_t)sel < m_tabs.size()) {
                SelectTab((size_t)sel);
                SetView(View::Terminal);
            }
            return 0;
        }

        const int t = HitTab(x, y);
        if (t >= 0) {
            SelectTab((size_t)t);
            SetView(View::Terminal);
            BeginTabDrag((size_t)t, (float)x);
            return 0;
        }

        if (m_view == View::Terminal) {
            if (auto* tab = Active(); tab && (tab->IsSftp() || tab->IsDatabase() || tab->ShowSshLoading())) {
                m_in.px = static_cast<float>(x);
                m_in.py = static_cast<float>(y);
                return 0;
            }

            // Ajan Onay Seridine tiklandiysa basisi UI widget'ina aktar
            if (HitAgentRibbon(x, y)) {
                m_in.px = static_cast<float>(x);
                m_in.py = static_cast<float>(y);
                return 0;
            }

            if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active] && m_tabLayouts[m_active]->PaneCount() > 1) {
                auto panes = m_tabLayouts[m_active]->ComputeLayout(m_lay.term);
                uint32_t hitId = m_tabLayouts[m_active]->HitTestPane(panes, (float)x, (float)y);
                if (hitId != 0 && hitId != m_tabLayouts[m_active]->GetFocusedPaneId()) {
                    m_tabLayouts[m_active]->SetFocusedPane(hitId);
                    m_tabs[m_active] = m_tabLayouts[m_active]->GetFocusedTab();
                    m_dirty = true;
                }
            }
            int col, row;
            if (CellFromPoint(x, y, col, row)) {
                m_ui.SetFocus(ID_NONE);
                if (auto* tab = Active()) {
                    if ((wp & MK_CONTROL) != 0) {
                        std::string url = tab->screen().GetLinkAt(col, row);
                        if (!url.empty()) {
                            ShellExecuteW(nullptr, L"open", Utf8ToWide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                            Toast(std::wstring(TrText(L"Opening link: ", L"Bağlantı açılıyor: ")) + Trunc(Utf8ToWide(url), 35));
                            return 0;
                        }
                    }
                }
                if (MouseReporting((wp & MK_SHIFT) != 0)) {
                    // Uygulama fareyi istedi (vim, htop, mc); Shift+surukle yerel secim.
                    ClearSelection();
                    m_mouseBtn = 0;
                    SendMouseReport(0, true, false, col, row);
                    SetCapture(m_hwnd);
                    return 0;
                }
                if (auto* tab = Active()) {
                    m_selecting = true;
                    m_sel.active = true;
                    m_sel.alt = tab->screen().IsAltBuffer();
                    m_sel.x0 = m_sel.x1 = col;
                    m_sel.y0 = m_sel.y1 = tab->screen().ViewRowToAbs(row);
                    SetCapture(m_hwnd);
                }
                return 0;
            }
        }
        m_in.px = (float)x; m_in.py = (float)y;   // basis anlik-mod arayuzune ait
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        m_in.mx = (float)x; m_in.my = (float)y;
        m_in.px = (float)x; m_in.py = (float)y;
        m_in.dblClick = true;
        m_in.clicked = true;
        m_dirty = true;

        if (DrawerUp() || m_agentFleetOpen || m_renamingTab || m_sftpRenamePrompt || m_sftpNewFolderPrompt || m_sftpNewFilePrompt ||
            (!m_error.empty() && HitRect(ErrorOverlayRect(), x, y))) {
            m_in.px = (float)x; m_in.py = (float)y;
            return 0;
        }

        if (y < (int)m_lay.titleH) {
            if (m_tabDragIndex >= 0) EndTabDrag(false);
            int hit = HitTab(x, y);
            if (hit >= 0 && (size_t)hit < m_tabs.size()) {
                StartRenameTab((size_t)hit);
                return 0;
            }
        }

        // Cift tikin ikinci basisi WM_LBUTTONDOWN olarak gelmez; arayuz
        // dugmesi ikinci tiki da alabilsin diye basis noktasi burada kaydedilir.
        int col, row;
        const bool inTerm = (m_view == View::Terminal) && Active() && !Active()->IsSftp() && !Active()->IsDatabase() &&
                            !HitAgentRibbon(x, y) && CellFromPoint(x, y, col, row);
        if (DrawerUp() || (y >= (int)m_lay.titleH && !inTerm)) {
            m_in.px = (float)x; m_in.py = (float)y;
        } else if (inTerm && MouseReporting((wp & MK_SHIFT) != 0)) {
            // Uygulama ikinci basisi da gormeli (cift tik secimi vb.)
            m_mouseBtn = 0;
            SendMouseReport(0, true, false, col, row);
            SetCapture(m_hwnd);
        } else if (inTerm) {
            m_in.clicked = m_in.dblClick = m_in.down = false;
            m_in.px = m_in.py = -1;
            m_selecting = false;
            m_ui.SetFocus(ID_NONE);
            auto& sc = Active()->screen();
            ClearSelection();
            if (sc.WordRangeAt(col, row, m_sel.x0, m_sel.y0, m_sel.x1, m_sel.y1)) {
                m_sel.active = true; m_sel.alt = sc.IsAltBuffer();
                CopySelection(); // Double click always copies, independent of drag-copy preference.
            }
            ResetCursorBlink();
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (m_quakeResizing) {
            m_quakeResizing = false;
            ReleaseCapture();
            m_cfg.Save(m_dataDir);
            m_dirty = true;
            return 0;
        }
        if (m_tabDragIndex >= 0) {
            m_in.mx = (float)GET_X_LPARAM(lp);
            m_in.my = (float)GET_Y_LPARAM(lp);
            EndTabDrag(true);
            return 0;
        }
        m_in.down = false;
        m_in.clicked = true;
        // Tik, birakildigi yerde degerlendirilir. Araya giren bir WM_MOUSELEAVE
        // (-1,-1) veya baska bir hareket mx/my'yi bayatlatmis olabilir.
        m_in.mx = (float)GET_X_LPARAM(lp);
        m_in.my = (float)GET_Y_LPARAM(lp);
        m_dirty = true;
        if (m_mouseBtn == 0) {
            int col, row;
            CellFromPointClamped(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), col, row);
            m_mouseBtn = -1;                 // ReleaseCapture'in CAPTURECHANGED'i tekrar gondermesin
            SendMouseReport(0, false, false, col, row);
            ReleaseCapture();
            return 0;
        }
        if (m_pressClose >= 0) {
            const int ux = GET_X_LPARAM(lp), uy = GET_Y_LPARAM(lp);
            const int c = m_pressClose;
            m_pressClose = -1;
            if (HitTabClose(ux, uy) == c && (size_t)c < m_tabs.size()) {
                CloseTab((size_t)c);
                Toast(TrText(L"Tab closed", L"Sekme kapatıldı"));
            }
            return 0;
        }
        if (m_selecting) {
            m_selecting = false;
            ReleaseCapture();
            if (m_sel.x0 == m_sel.x1 && m_sel.y0 == m_sel.y1) ClearSelection();
            else if (m_cfg.copyOnSelect) CopySelection();
        }
        return 0;
    }

    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        const int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
        if (DrawerUp() || m_renamingTab || m_sftpRenamePrompt || m_sftpNewFolderPrompt || m_sftpNewFilePrompt) return 0;   // modal altindaki sekme kapanmasin, yapistirilmasin
        if (m_tabDragIndex >= 0) { EndTabDrag(false); return 0; }
        const int btn = (msg == WM_MBUTTONDOWN) ? 1 : 2;
        if (m_view == View::Terminal && m_mouseBtn < 0 && MouseReporting((wp & MK_SHIFT) != 0)) {
            int col, row;
            if (CellFromPoint(mx, my, col, row)) {
                m_mouseBtn = btn;
                SendMouseReport(btn, true, false, col, row);
                SetCapture(m_hwnd);
                return 0;
            }
        }
        if (msg == WM_RBUTTONDOWN) {
            if (m_view == View::Terminal && HitRect(m_lay.term, mx, my)) {
                if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
                    auto panes = m_tabLayouts[m_active]->ComputeLayout(m_lay.term);
                    uint32_t hitId = m_tabLayouts[m_active]->HitTestPane(panes, (float)mx, (float)my);
                    if (hitId != 0 && hitId != m_tabLayouts[m_active]->GetFocusedPaneId()) {
                        m_tabLayouts[m_active]->SetFocusedPane(hitId);
                        m_tabs[m_active] = m_tabLayouts[m_active]->GetFocusedTab();
                        m_dirty = true;
                    }
                }
            }
            break;
        }
        if (my < (int)m_lay.titleH) {
            // MIKRO kademede baslik gorunmuyor: hangi oturumu oldurdugunu
            // goremezsin, o yuzden orta tik orada kapatmaz.
            if (m_lay.tabTier > 0) {
                const int mt = HitTab(mx, my);
                if (mt >= 0 && (size_t)mt < m_tabs.size()) {
                    CloseTab((size_t)mt);
                    Toast(TrText(L"Tab closed", L"Sekme kapatıldı"));
                }
            }
            return 0;   // baslik cubugunda asla yapistirma
        }
        if (m_view == View::Terminal) {
            if (Active() && Active()->IsDatabase()) return 0;
            PasteClipboard();
        }
        return 0;
    }

    case WM_MBUTTONUP:
    case WM_RBUTTONUP: {
        const int btn = (msg == WM_MBUTTONUP) ? 1 : 2;
        if (m_mouseBtn == btn) {
            int col, row;
            CellFromPointClamped(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), col, row);
            m_mouseBtn = -1;
            SendMouseReport(btn, false, false, col, row);
            ReleaseCapture();
            return 0;
        }
        if (msg == WM_MBUTTONUP && !DrawerUp()) {
            const int mx = GET_X_LPARAM(lp);
            const int my = GET_Y_LPARAM(lp);
            if ((m_view == View::Terminal && HitRect(m_lay.term, mx, my) && Active() && Active()->IsDatabase()) ||
                (m_view == View::Databases && HitRect(m_lay.main, mx, my))) {
                m_in.mx = (float)mx; m_in.my = (float)my;
                m_in.mclicked = true;
                m_dirty = true;
                return 0;
            }
        }
        if (msg == WM_RBUTTONUP && !DrawerUp()) {
            const int mx = GET_X_LPARAM(lp);
            const int my = GET_Y_LPARAM(lp);
            POINT pt{ mx, my };
            ClientToScreen(m_hwnd, &pt);

            if (my < (int)m_lay.titleH) {
                int hit = HitTab(mx, my);
                if (hit >= 0 && (size_t)hit < m_tabs.size()) {
                    ShowTabContextMenu((size_t)hit, pt);
                    return 0;
                }
            }
            if (m_view == View::Terminal && HitRect(m_lay.term, mx, my)) {
                if (Active() && Active()->IsDatabase()) {
                    m_in.mx = (float)mx; m_in.my = (float)my;
                    m_in.rclicked = true;
                    m_dirty = true;
                    return 0;
                }
                if (auto* tab = Active(); tab && tab->IsSftp()) {
                    ShowSftpContextMenu(pt, mx, my);
                } else {
                    ShowTerminalContextMenu(pt);
                }
                return 0;
            }
            if (m_view == View::Databases && HitRect(m_lay.main, mx, my)) {
                m_in.mx = (float)mx; m_in.my = (float)my;
                m_in.rclicked = true;
                m_dirty = true;
                return 0;
            }
            if (m_view == View::Sftp && HitRect(m_lay.main, mx, my)) {
                ShowSftpContextMenu(pt, mx, my);
                return 0;
            }
        }
        break;
    }

    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta == 0) return 0;
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(m_hwnd, &pt);
        if (DrawerUp()) { m_dirty = true; return 0; }   // alttaki terminal kaymasin
        // Hassas dokunmatik yuzey/pinch cok sayida kucuk delta yollar;
        // WHEEL_DELTA kesirleri biriktirilir (yon degisince sifirlanir).
        const bool ctrl  = (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) != 0;
        const bool shift = (GET_KEYSTATE_WPARAM(wp) & MK_SHIFT) != 0;

        if (m_agentFleetOpen) {
            const float step = (float)delta * 50.0f / (float)WHEEL_DELTA * m_lay.scale;
            m_fleetScroll = std::max(0.0f, m_fleetScroll - step);
            m_dirty = true;
            return 0;
        }
        if (m_view == View::Terminal && !HitRect(m_lay.side, pt.x, pt.y)) {
            if (auto* tab = Active(); tab && tab->IsDatabase()) {
                m_in.wheel += delta / WHEEL_DELTA;
                m_in.wheelShift = m_in.wheelShift || shift;
                m_dirty = true;
            } else if (auto* tab = Active(); tab && tab->IsSftp()) {
                const float mid = std::floor((m_lay.term.left + m_lay.term.right) * 0.5f);
                const float step = (float)delta * 50.0f / (float)WHEEL_DELTA * m_lay.scale;
                if (pt.x < mid) {
                    m_sftpLocalScroll = std::max(0.0f, m_sftpLocalScroll - step);
                } else {
                    m_sftpRemoteScroll = std::max(0.0f, m_sftpRemoteScroll - step);
                }
                m_dirty = true;
            } else {
                SendWheel(delta, shift, ctrl, pt);
            }
        } else if (m_view == View::Databases && !m_dbEditing && !HitRect(m_lay.side, pt.x, pt.y)) {
            m_in.wheel += delta / WHEEL_DELTA;
        } else if (m_view == View::KnownHosts && !HitRect(m_lay.side, pt.x, pt.y)) {
            const float step = (float)delta * 50.0f / (float)WHEEL_DELTA * m_lay.scale;
            m_knownHostsScroll = std::max(0.0f, m_knownHostsScroll - step);
        } else if (m_view == View::Sftp && !HitRect(m_lay.side, pt.x, pt.y)) {
            const float mid = std::floor((m_lay.main.left + m_lay.main.right) * 0.5f);
            const float step = (float)delta * 50.0f / (float)WHEEL_DELTA * m_lay.scale;
            if (pt.x < mid) {
                m_sftpLocalScroll = std::max(0.0f, m_sftpLocalScroll - step);
            } else {
                m_sftpRemoteScroll = std::max(0.0f, m_sftpRemoteScroll - step);
            }
        } else if (m_view == View::Snippets && !HitRect(m_lay.side, pt.x, pt.y)) {
            const float step = (float)delta * 50.0f / (float)WHEEL_DELTA * m_lay.scale;
            m_snippetScroll = std::max(0.0f, m_snippetScroll - step);
        } else if (m_view == View::PortForward && !HitRect(m_lay.side, pt.x, pt.y)) {
            const float step = (float)delta * 50.0f / (float)WHEEL_DELTA * m_lay.scale;
            m_tunnelScroll = std::max(0.0f, m_tunnelScroll - step);
        } else if (m_view == View::Logs && !HitRect(m_lay.side, pt.x, pt.y)) {
            const float step = (float)delta * 50.0f / (float)WHEEL_DELTA * m_lay.scale;
            m_logsScroll = std::max(0.0f, m_logsScroll - step);
        } else {
            m_wheelTarget = 0;
            m_wheelAccum = 0;
            const float step = (float)delta * 60.0f / (float)WHEEL_DELTA * m_lay.scale;
            if (HitRect(m_lay.side, pt.x, pt.y)) m_sideScroll = std::max(0.0f, m_sideScroll - step);
            else                                 m_mainScroll = std::max(0.0f, m_mainScroll - step);
        }
        m_dirty = true;
        return 0;
    }

    case WM_MOUSEHWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta != 0 && !DrawerUp() && m_view == View::Terminal && Active() && Active()->IsDatabase()) {
            m_in.hwheel += (delta > 0) ? 1 : -1;
            m_dirty = true;
            return 0;
        }
        break;
    }

    case WM_ERASEBKGND: return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(m_hwnd, &ps);
        m_dirty = true;
        Render();
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case TRAY_SHOW:
            if (InQuake()) { if (m_quakeState == QuakeState::Visible) ForceForeground(); else QuakeShow(); }
            else RestoreFromTray();
            return 0;
        case TRAY_HIDE:  if (InQuake()) QuakeHide(); return 0;
        case TRAY_NEW:
            if (InQuake()) { if (m_quakeState != QuakeState::Visible) QuakeShow(); }
            else RestoreFromTray();
            NewTab(DefaultProfileIndex());
            return 0;
        case TRAY_QUAKE: PostQuake(InQuake() ? QC_EXIT : QC_ENTER); return 0;
        case TRAY_STARTUP:
            m_cfg.launchAtStartup = !m_cfg.launchAtStartup;
            SetLaunchAtStartup(m_cfg.launchAtStartup);
            m_cfg.Save(m_dataDir);
            Toast(Tr(m_cfg.launchAtStartup ? Msg::ToastStartupOn : Msg::ToastStartupOff));
            return 0;
        case TRAY_QUIT:  m_reallyQuit = true; PostMessageW(m_hwnd, WM_CLOSE, 0, 0); return 0;
        default: break;
        }
        break;

    case WM_CLOSE:
        m_cfg.Save(m_dataDir);
        m_inv.Save(m_dataDir);
        // Alt+F4 bir acilir konsolu kapatmaz, gizler (Guake davranisi).
        if (InQuake() && !m_reallyQuit) {
            QuakeHide();
            return 0;
        }
        if (m_cfg.runInBackground && !m_reallyQuit) {
            HideToTray();
            return 0;
        }
        // Buradan sonrasi gercek cikis: tum oturumlar olur. Gizleme yollari
        // (Guake, tepsi) oturumlari yasattigi icin yukarida soru sormadan doner.
        for (const auto& tab : m_tabs) if (auto* db=tab->Database(); db && (db->busy || db->HasUnsaved())) {
            if(m_closePrompting)return 0;
            m_closePrompting=true;
            const int answer=MessageBoxW(m_hwnd,TrText(L"Database work is still open. Exit, discard unsaved SQL and roll back uncommitted transactions?",L"Veritabanında çalışma açık. Kaydedilmemiş SQL silinip tamamlanmamış işlemler geri alınarak çıkılsın mı?"),L"FullTerminal",MB_OKCANCEL|MB_ICONWARNING|MB_DEFBUTTON2);
            m_closePrompting=false;
            if(answer!=IDOK){m_reallyQuit=false;return 0;}
            break;
        }
        if (m_cfg.confirmClose && !m_cfg.restoreSessions) {
            if (m_closePrompting) return 0;   // soru zaten acik (tepsi Cikis ikinci kez)
            size_t live = 0;
            for (const auto& layout : m_tabLayouts) if (layout)
                for (const auto& t : layout->GetAllTabs()) if (t && t->Alive()) ++live;
            if (live > 0) {
                if (InQuake()) {
                    if (m_quakeState != QuakeState::Visible) {
                        QuakeShow();
                        // Modal kutu acikken Tick donmez; inisi hemen bitir.
                        m_quakeAnimStart = NowTicks() - TickFreq() * 10;
                        UpdateQuakeAnimation();
                    }
                } else if (!IsWindowVisible(m_hwnd) || IsIconic(m_hwnd)) {
                    RestoreFromTray();
                }
                m_closePrompting = true;
                wchar_t msgText[256];
                swprintf_s(msgText, TrText(L"There are %zu active sessions. All will be closed. Exit?", L"%zu açık oturum var. Hepsi kapatılacak. Çıkılsın mı?"), live);
                const int r = MessageBoxW(m_hwnd, msgText, L"FullTerminal",
                                          MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_SETFOREGROUND);
                m_closePrompting = false;
                if (r != IDYES) {
                    m_reallyQuit = false;   // yoksa sonraki Alt+F4 gizlemek yerine cikardi
                    return 0;
                }
            }
        }
        if (m_cfg.restoreSessions && !SaveSession()) {
            Toast(TrText(L"Session layout could not be saved. Check portable_data permissions.", L"Oturum düzeni kaydedilemedi. portable_data yazma iznini kontrol et."));
            return 0;
        }
        DestroyWindow(m_hwnd);
        return 0;

    case WM_DESTROY:
        if (m_httpJob) { CloseHandle(m_httpJob); m_httpJob = nullptr; }
        if (m_httpProcess) { CloseHandle(m_httpProcess); m_httpProcess = nullptr; }
        if (SaveSession() && m_cfg.restoreSessions) {
            for (auto& layout : m_tabLayouts) if (layout)
                for (auto& tab : layout->GetAllTabs()) if (tab && !tab->IsSftp() && !tab->IsDatabase()) tab->Detach();
        }
        UnregisterQuakeHotkey();
        KillTimer(m_hwnd, kBlinkTimer);
        RemoveTrayIcon();
        m_tabLayouts.clear();
        m_tabs.clear();
        m_r.Shutdown();
        if (m_icon) { DestroyIcon(m_icon); m_icon = nullptr; }
        m_hwnd = nullptr;
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(m_hwnd, msg, wp, lp);
}
#endif // _WIN32

// ------------------------------------------------------------------ akis ---

bool MainWindow::Tick() {
    if (!m_hwnd) return false;
    SyncMcpHttp();

    if (m_sftp) m_sftp->Poll();
    for (auto& layout : m_tabLayouts) if (layout)
        for (auto& tab : layout->GetAllTabs()) if (tab && tab->Sftp()) tab->Sftp()->Poll();
    UpdateQuakeAnimation();
    UpdateDrawerAnimation();
    if (m_gridResizePending) { m_gridResizePending = false; SyncGridToArea(); }

    bool changed = false;
    const auto replayNow = NowTicks();
    if (m_view == View::Replay && m_replayTick && m_replay.IsPlaying())
        changed |= m_replay.Update((double)(replayNow - m_replayTick) / TickFreq(), m_replayScreen, m_replayParser);
    m_replayTick = replayNow;
    if (m_quakeState == QuakeState::DroppingDown || m_quakeState == QuakeState::SlidingUp ||
        (m_drawerProgress > 0.0f && m_drawerProgress < 1.0f)) {
        changed = true;
    }

    for (auto& layout : m_tabLayouts) {
        if (!layout) continue;
        for (auto& t : layout->GetAllTabs()) {
            if (t) {
                t->SetScrollbackLimit(m_cfg.scrollbackLines);
                if (t->Pump()) changed = true;
            }
        }
    }

    SaveDatabaseHistory();
    // Disa aktarma ilerlemesi yalniz sayac degistigi icin saniyede birkac kez cizilir.
    if (auto* tab = Active(); tab && tab->Database() && tab->Database()->Exporting() && GetTickCount64() - m_dbProgressTick > 200) {
        m_dbProgressTick = GetTickCount64();
        changed = true;
    }
    for (size_t i=m_tabs.size(); i-- > 0;) {
        if (auto* db=m_tabs[i]->Database(); db && db->closeRequested && !db->busy) { CloseTab(i); changed=true; }
    }
    for (size_t i = m_tabLayouts.size(); i-- > 0; ) {
        auto& layout = m_tabLayouts[i];
        if (!layout) continue;
        auto allTabs = layout->GetAllTabs();
        for (auto& t : allTabs) {
            if (t && t->Exited()) {
                if (layout->PaneCount() > 1) {
                    uint32_t pid = layout->FindPaneIdByTab(t.get());
                    if (pid != 0) {
                        t->Close();
                        layout->ClosePane(pid);
                        if (i < m_tabs.size()) m_tabs[i] = layout->GetFocusedTab();
                        SyncGridToArea();
                        changed = true;
                    }
                } else {
                    CloseTab(i);
                    changed = true;
                    break;
                }
            }
        }
    }
    if (m_tabs.empty() && m_hwnd) {
        if (InQuake()) {
            // Guake: son sekmede "exit" konsolu kapatmaz; yeni bir sekme
            // hazirlanir ve konsol gizlenir. Profil hic baslamiyorsa dongude
            // denemeyi surdurmeyelim, hata kaplamasi gorunsun.
            if (!m_respawnTried) {
                m_respawnTried = true;
                if (NewTab(DefaultProfileIndex()) && m_quakeState != QuakeState::Hidden) QuakeHide();
                changed = true;
            }
        } else if (!m_cfg.runInBackground) {
            PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
            return false;
        }
    } else if (!m_tabs.empty()) {
        m_respawnTried = false;
    }

    if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
        for (const auto& tab : m_tabLayouts[m_active]->GetAllTabs()) {
            if (tab && tab->GetSshStage() == SshStage::Connecting) {
                changed = true;
                break;
            }
        }
    } else if (auto* t = Active()) {
        if (t->GetSshStage() == SshStage::Connecting) changed = true;
    }
    if (auto* t = Active()) {
        const uint64_t rev = t->screen().Revision();
        if (rev != m_lastRevision) { m_lastRevision = rev; changed = true; }
        if (t->BellPending() && m_cfg.bellSound) MessageBeep(MB_OK);
    }
    if (m_toastUntil && NowTicks() > m_toastUntil) { m_toast.clear(); m_toastUntil = 0; changed = true; }

    SftpController* sftpLive = nullptr;
    if (m_view == View::Sftp) {
        sftpLive = m_sftp.get();
    } else if (m_view == View::Terminal && Active() && Active()->IsSftp()) {
        sftpLive = Active()->Sftp();
    }
    if (sftpLive && (sftpLive->Busy() ||
        (sftpLive->HasTransferBanner() && sftpLive->CurrentTransfer().status == TransferStatus::InProgress))) {
        changed = true;
    }

    if (changed) m_dirty = true;
    if (!m_dirty) return false;
    if (!IsWindowVisible(m_hwnd)) { m_dirty = false; return false; } // tepside, cizmeye gerek yok

    Render();
    return true;
}

void MainWindow::OnResize() {
    if (!m_hwnd || IsIconic(m_hwnd)) return;   // simge boyutu yerlesimi bozmasin
    RECT rc{}; GetClientRect(m_hwnd, &rc);
    m_r.Resize(rc.right - rc.left, rc.bottom - rc.top);
    ComputeLayout();
    // Style/placement changes can synchronously emit several intermediate WM_SIZEs.
    // The next Tick resizes PTYs once, after the final window layout is known.
    m_gridResizePending = true;
    EnableWindowTransparency(m_hwnd);
    m_dirty = true;
}

void MainWindow::ResetCursorBlink() {
    m_cursorOn = true;
    m_ui.SetCaretVisible(true);
    if (m_hwnd) SetTimer(m_hwnd, kBlinkTimer, kBlinkMs, nullptr);
    m_dirty = true;
}

void MainWindow::SetView(View v) {
    if (m_view == v) return;
    if (v != View::Terminal) m_error.clear();
    m_view = v;
    if (!CanSplitOrBroadcast()) m_broadcastMode = false;
    m_ui.SetFocus(ID_NONE);
    m_mainScroll = 0.0f;
    m_snippetScroll = 0.0f;
    m_tunnelScroll = 0.0f;
    m_logsScroll = 0.0f;
    if (v == View::Hosts && m_hubNodes.empty() && m_lastHubScan == 0) {
        RefreshHubNodes();
    }
    m_dirty = true;
}

void MainWindow::ComputeLayout() {
    EnsureSessionTitles();
    RECT rc{};
    if (m_hwnd) GetClientRect(m_hwnd, &rc);
    const float W = (float)(rc.right - rc.left);
    const float H = (float)(rc.bottom - rc.top);

    Layout& L = m_lay;
    L.scale = m_dpi / 96.0f;
    L.titleH = std::floor(theme::TitleBarH * L.scale);
    L.statusH = std::floor(26.0f * L.scale);
    L.railW = std::floor(theme::AccentRailW * L.scale);
    L.sideW = m_sidebarOpen ? std::floor(212 * L.scale) : 0.0f;

    L.rail   = D2D1::RectF(0, 0, L.railW, H);
    L.title  = D2D1::RectF(L.railW, 0, W, L.titleH);
    L.status = D2D1::RectF(L.railW, H - L.statusH, W, H);
    L.side   = D2D1::RectF(L.railW, L.titleH, L.railW + L.sideW, H - L.statusH);
    L.main   = D2D1::RectF(L.side.right, L.titleH, W, H - L.statusH);

    const float padX = std::floor(theme::TermPadX * L.scale);
    const float padY = std::floor(theme::TermPadY * L.scale);
    L.term = D2D1::RectF(L.main.left + padX, L.main.top + padY,
                         L.main.right - padX, L.main.bottom - padY);
    if (L.term.right < L.term.left) L.term.right = L.term.left;
    if (L.term.bottom < L.term.top) L.term.bottom = L.term.top;

    const float bw = std::floor(46 * L.scale);
    L.btnClose = D2D1::RectF(W - bw, 0, W, L.titleH);
    L.btnMax   = D2D1::RectF(W - bw * 2, 0, W - bw, L.titleH);
    L.btnMin   = D2D1::RectF(W - bw * 3, 0, W - bw * 2, L.titleH);
    // Guake dugmesi pencere dugmelerinin solunda; sekme seridi bundan once biter.
    L.btnQuake = D2D1::RectF(W - bw * 4, 0, W - bw * 3, L.titleH);

    const float mb = std::floor(36 * L.scale);
    L.menuBtn = D2D1::RectF(L.railW, 0, L.railW + mb, L.titleH);

    // ------------------------------------------------------- sekme seridi --
    // Pill genislikleri TEKDUZE: konum yalnizca (i, n, W) fonksiyonu. Aktife
    // ayricalikli genislik verilseydi tiklanan sekme imlecin altindan kacar,
    // kapatma dugmesiyle birlesince yanlis oturumu oldururdu.
    const float tabH  = std::floor(26.0f * L.scale);
    const float tTop  = std::floor((L.titleH - tabH) * 0.5f);
    const float tBot  = tTop + tabH;
    const float gap   = std::floor(6.0f  * L.scale);
    const float edge  = std::floor(6.0f  * L.scale);
    const float newW  = std::floor(30.0f * L.scale);
    const float chipW = std::floor(34.0f * L.scale);

    const float wIdeal    = std::floor(192.0f * L.scale);
    const float wFull     = std::floor(120.0f * L.scale);
    const float wCompact  = std::floor( 98.0f * L.scale);
    const float wMicro    = std::floor( 48.0f * L.scale);
    const float wMicroMax = std::floor( 56.0f * L.scale);

    const float stripL = L.menuBtn.right + edge;
    const float btnGap = std::floor(6.0f * L.scale);
    const std::wstring syncBtnLabel = (CanSplitOrBroadcast() && m_broadcastMode) ? L"📡 SYNC" : (L"📡 " + std::wstring(Tr(Msg::ToolbarBroadcast)));
    const float wSync = std::max(std::floor(68.0f * L.scale),
        (m_r.Ready() ? m_r.MeasureText(syncBtnLabel, 11.5f * L.scale, true) : 50.0f) + std::floor(18.0f * L.scale));
    const std::wstring splitHText = L"⬒ " + std::wstring(Tr(Msg::ActionSplitH));
    const float wSplitH = std::max(std::floor(66.0f * L.scale),
        (m_r.Ready() ? m_r.MeasureText(splitHText, 11.5f * L.scale, true) : 50.0f) + std::floor(18.0f * L.scale));
    const std::wstring splitVText = L"◫ " + std::wstring(Tr(Msg::ActionSplitV));
    const float wSplitV = std::max(std::floor(66.0f * L.scale),
        (m_r.Ready() ? m_r.MeasureText(splitVText, 11.5f * L.scale, true) : 50.0f) + std::floor(18.0f * L.scale));
    const float measuredToolsW = wSync + wSplitH + wSplitV + btnGap * 2 + std::floor(12.0f * L.scale);
    const float toolsW = (W >= std::floor(700.0f * L.scale)) ? measuredToolsW : 0.0f;
    const float stripR = std::max(stripL, L.btnQuake.left - edge - newW - gap - toolsW);

    L.tabs.clear();
    L.tabClose.clear();
    L.tabFirst = 0;
    L.hidden = 0;
    L.tabTier = 2;
    L.overflow = D2D1::RectF(0, 0, 0, 0);

    const size_t n = m_tabs.size();
    if (m_labelCache.size() != n) m_labelCache.resize(n);

    float packRight = stripL - gap;   // n == 0 ise "+" tam stripL'de baslar

    if (n > 0 && stripR > stripL) {
        float avail = stripR - stripL;
        size_t vis = n;

        float w = std::floor((avail - gap * (float)(n - 1)) / (float)n);
        if (w > wIdeal) w = wIdeal;

        if (w < wMicro) {              // taban asildi: "+N" cipi ve pencere
            avail = std::max(0.0f, avail - chipW - gap);
            const float slot = wMicro + gap;
            vis = (size_t)std::max(0.0f, std::floor((avail + gap) / slot));
            if (vis > n) vis = n;
            w = wMicro;
            L.hidden = (int)(n - vis);
        }

        L.tabTier = (w >= wFull) ? 2 : (w >= wCompact) ? 1 : 0;
        if (L.tabTier == 0) w = std::min(w, wMicroMax);

        // Kaydirma penceresi kalici durumdan turer, m_active'den degil:
        // gorunur bir sekmeye tiklamak seridi hic oynatmaz.
        if (vis >= n) {
            m_tabScroll = 0;
        } else {
            if (m_tabScroll + vis > n)              m_tabScroll = n - vis;
            if (m_active < m_tabScroll)             m_tabScroll = m_active;
            else if (m_active >= m_tabScroll + vis) m_tabScroll = m_active - vis + 1;
        }
        L.tabFirst = m_tabScroll;

        const float closeW = std::floor(16.0f * L.scale);
        const float cPadR  = std::floor(10.0f * L.scale);
        float x = stripL;
        for (size_t k = 0; k < vis; ++k) {
            const float right = std::min(x + w, stripR);
            if (right - x < wMicro * 0.5f) { L.hidden = (int)(n - (L.tabFirst + k)); break; }

            L.tabs.push_back(D2D1::RectF(x, tTop, right, tBot));

            D2D1_RECT_F cb = D2D1::RectF(0, 0, 0, 0);
            if (L.tabTier == 2) {
                const float cy = (tTop + tBot) * 0.5f;
                const float cR = right - cPadR;
                cb = D2D1::RectF(cR - closeW, cy - closeW * 0.5f, cR, cy + closeW * 0.5f);
            }
            L.tabClose.push_back(cb);
            x = right + gap;
        }
        if (!L.tabs.empty()) packRight = L.tabs.back().right;

        if (L.hidden > 0) {   // hicbir pill sigmasa bile cip cizilir
            const float cx0 = std::min(packRight + gap, std::max(stripL, stripR - chipW));
            L.overflow = D2D1::RectF(cx0, tTop, std::min(cx0 + chipW, stripR), tBot);
            packRight = L.overflow.right;
        }
    }

    const float maxNewX = L.btnQuake.left - edge - newW - toolsW;
    const float nx = std::min(packRight + gap, std::max(stripL, maxNewX));
    L.newTab = D2D1::RectF(nx, tTop, std::min(nx + newW, maxNewX + newW), tBot);
    if (L.newTab.right < L.newTab.left) L.newTab.right = L.newTab.left;

    // Split Panes & Broadcast / Sync Toolbar dugmeleri (btnQuake solunda)
    const float limitR = L.btnQuake.left - std::floor(10.0f * L.scale);
    const float btnH = std::floor(26.0f * L.scale);
    const float btnTop = std::floor((L.titleH - btnH) * 0.5f);
    const float btnBot = btnTop + btnH;
    const float minLeft = (L.newTab.right > L.newTab.left) ? (L.newTab.right + btnGap) : (L.menuBtn.right + std::floor(10.0f * L.scale));

    float curR = limitR;

    // 1. Coklu / Sync
    if (curR - wSync >= minLeft) {
        L.btnSync = D2D1::RectF(curR - wSync, btnTop, curR, btnBot);
        curR -= wSync + btnGap;
    } else {
        L.btnSync = D2D1::RectF(0, 0, 0, 0);
    }

    // 2. Yatay Bol (Split Horizontal)
    if (curR - wSplitH >= minLeft) {
        L.btnSplitH = D2D1::RectF(curR - wSplitH, btnTop, curR, btnBot);
        curR -= wSplitH + btnGap;
    } else {
        L.btnSplitH = D2D1::RectF(0, 0, 0, 0);
    }

    // 3. Dikey Bol (Split Vertical)
    if (curR - wSplitV >= minLeft) {
        L.btnSplitV = D2D1::RectF(curR - wSplitV, btnTop, curR, btnBot);
        curR -= wSplitV + btnGap;
    } else {
        L.btnSplitV = D2D1::RectF(0, 0, 0, 0);
    }
}

void MainWindow::SyncGridToArea() {
    if (!m_r.Ready() || !m_hwnd || IsIconic(m_hwnd)) return;
    const FontMetrics& fm = m_r.Metrics();
    // Tek hucreden kucuk alan (simge durumu, gecici 0x0) PTY'yi 8x2'ye
    // indirir; ekran icerigi kirpilir ve kabuklar yeniden cizer.
    if (fm.cellW <= 0.0f || fm.cellH <= 0.0f ||
        m_lay.term.right - m_lay.term.left < fm.cellW ||
        m_lay.term.bottom - m_lay.term.top < fm.cellH) return;

    for (size_t ti = 0; ti < m_tabLayouts.size(); ++ti) {
        auto& layout = m_tabLayouts[ti];
        if (!layout) continue;
        auto panes = layout->ComputeLayout(m_lay.term);
        for (auto& pane : panes) {
            if (!pane.tab) continue;
            const float pw = pane.area.right - pane.area.left;
            const float ph = pane.area.bottom - pane.area.top;
            const int cols = std::max(8, (int)(pw / fm.cellW));
            const int rows = std::max(2, (int)(ph / fm.cellH));
            pane.tab->Resize(cols, rows);
        }
    }
    ClearSelection();
}

// ----------------------------------------------------------------- ikonlar --

void MainWindow::DrawIcon(Icon ic, const D2D1_RECT_F& r, uint32_t color) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float w = r.right - r.left;
    const float u = w / 18.0f;                       // birim
    const float th = std::max(1.0f, std::floor(1.5f * m_lay.scale));

    switch (ic) {
    case Icon::Terminal:
        m_r.Line(cx - 6 * u, cy - 4 * u, cx - 1 * u, cy, color, th);
        m_r.Line(cx - 1 * u, cy, cx - 6 * u, cy + 4 * u, color, th);
        m_r.Line(cx + 1 * u, cy + 4 * u, cx + 6 * u, cy + 4 * u, color, th);
        break;
    case Icon::Hosts:
        m_r.Stroke(D2D1::RectF(cx - 7 * u, cy - 7 * u, cx + 7 * u, cy - 1 * u), color, th);
        m_r.Stroke(D2D1::RectF(cx - 7 * u, cy + 1 * u, cx + 7 * u, cy + 7 * u), color, th);
        m_r.Disc(cx - 4 * u, cy - 4 * u, 1.2f * u, color);
        m_r.Disc(cx - 4 * u, cy + 4 * u, 1.2f * u, color);
        break;
    case Icon::Key:
        m_r.Ring(cx - 4.2f * u, cy - 3.4f * u, 2.7f * u, color, th);
        m_r.Line(cx - 2.4f * u, cy - 1.6f * u, cx + 6.5f * u, cy + 7.2f * u, color, th);
        m_r.Line(cx + 2.4f * u, cy + 3.1f * u, cx + 4.6f * u, cy + 0.9f * u, color, th);
        m_r.Line(cx + 4.2f * u, cy + 4.9f * u, cx + 6.0f * u, cy + 3.1f * u, color, th);
        break;
    case Icon::Forward:
        m_r.Line(cx - 7 * u, cy + 4 * u, cx + 1 * u, cy + 4 * u, color, th);
        m_r.Line(cx + 1 * u, cy + 4 * u, cx + 1 * u, cy - 4 * u, color, th);
        m_r.Line(cx + 1 * u, cy - 4 * u, cx + 6 * u, cy - 4 * u, color, th);
        m_r.Line(cx + 3 * u, cy - 6.5f * u, cx + 6.5f * u, cy - 4 * u, color, th);
        m_r.Line(cx + 3 * u, cy - 1.5f * u, cx + 6.5f * u, cy - 4 * u, color, th);
        break;
    case Icon::Snippet:
        m_r.Text(L"{ }", r, color, 13.0f * m_lay.scale, Renderer::Align::Center, true, true);
        break;
    case Icon::Shield:
        m_r.Ring(cx, cy, 6.5f * u, color, th);
        m_r.Line(cx - 3 * u, cy, cx - 0.8f * u, cy + 2.6f * u, color, th);
        m_r.Line(cx - 0.8f * u, cy + 2.6f * u, cx + 3.4f * u, cy - 2.4f * u, color, th);
        break;
    case Icon::Clock:
        m_r.Ring(cx, cy, 6.5f * u, color, th);
        m_r.Line(cx, cy, cx, cy - 3.6f * u, color, th);
        m_r.Line(cx, cy, cx + 3 * u, cy + 1 * u, color, th);
        break;
    case Icon::Gear:
        m_r.Ring(cx, cy, 5.4f * u, color, th);
        m_r.Ring(cx, cy, 2.2f * u, color, th);
        for (int i = 0; i < 4; ++i) {
            const float a = (float)i * 3.14159265f / 2.0f + 0.39f;
            m_r.Line(cx + std::cos(a) * 5.4f * u, cy + std::sin(a) * 5.4f * u,
                     cx + std::cos(a) * 7.6f * u, cy + std::sin(a) * 7.6f * u, color, th);
        }
        break;
    case Icon::Plus:
        m_r.Line(cx - 5 * u, cy, cx + 5 * u, cy, color, th);
        m_r.Line(cx, cy - 5 * u, cx, cy + 5 * u, color, th);
        break;
    case Icon::Search:
        m_r.Ring(cx - 1 * u, cy - 1 * u, 4.8f * u, color, th);
        m_r.Line(cx + 2.4f * u, cy + 2.4f * u, cx + 6.4f * u, cy + 6.4f * u, color, th);
        break;
    case Icon::Sftp:
    case Icon::Folder:
        m_r.Stroke(D2D1::RectF(cx - 6 * u, cy - 3 * u, cx + 6 * u, cy + 5 * u), color, th);
        m_r.Line(cx - 6 * u, cy - 3 * u, cx - 2 * u, cy - 3 * u, color, th);
        m_r.Line(cx - 2 * u, cy - 5 * u, cx + 2 * u, cy - 5 * u, color, th);
        m_r.Line(cx + 2 * u, cy - 5 * u, cx + 3 * u, cy - 3 * u, color, th);
        break;
    case Icon::Refresh:
        m_r.Ring(cx, cy, 4.8f * u, color, th);
        m_r.Line(cx + 3.0f * u, cy - 3.5f * u, cx + 5.5f * u, cy - 1.0f * u, color, th);
        break;
    case Icon::Download:
        m_r.Line(cx, cy - 5 * u, cx, cy + 3 * u, color, th);
        m_r.Line(cx - 3 * u, cy, cx, cy + 3 * u, color, th);
        m_r.Line(cx + 3 * u, cy, cx, cy + 3 * u, color, th);
        m_r.Line(cx - 5 * u, cy + 5 * u, cx + 5 * u, cy + 5 * u, color, th);
        break;
    case Icon::Upload:
        m_r.Line(cx, cy + 3 * u, cx, cy - 5 * u, color, th);
        m_r.Line(cx - 3 * u, cy - 2 * u, cx, cy - 5 * u, color, th);
        m_r.Line(cx + 3 * u, cy - 2 * u, cx, cy - 5 * u, color, th);
        m_r.Line(cx - 5 * u, cy + 5 * u, cx + 5 * u, cy + 5 * u, color, th);
        break;
    }
}

// ----------------------------------------------------------------- cizim ---

void MainWindow::Render() {
    if (!m_r.Begin()) return;
    m_dirty = false;
    m_ui.Begin(m_in, m_lay.scale);
    m_sftpHitRows.clear();

    // Cekmece aciksa alttaki her sey fare girdisini "disarida" gorur; ayni
    // tik once alttaki widget'i tetikleyip sonra cekmeceye ulasmasin.
    std::unique_ptr<PointerMask> underDrawer;
    if (DrawerUp()) underDrawer = std::make_unique<PointerMask>(m_in, true);

    DrawChrome();
    if (m_sidebarOpen) DrawSidebar();

    bool isSftpActive = (m_view == View::Sftp);
    if (m_view == View::Terminal) {
        if (auto* t = Active(); t && (t->IsSftp() || t->IsDatabase())) isSftpActive = true;
    }

    const bool transparent = (m_view == View::Terminal) && (!isSftpActive) && (m_cfg.opacity < 0.999f);
    if (!transparent) {
        m_r.Fill(m_lay.main, theme::Base);
    } else {
        // Dolgu halkasi terminalle ayni alfayla: yoksa terminalin etrafinda
        // tamamen saydam bir cerceve kalir. Her piksel tek kez doldurulur.
        const D2D1_RECT_F& M = m_lay.main;
        const D2D1_RECT_F& T = m_lay.term;
        const float a = m_cfg.opacity;
        m_r.Fill(D2D1::RectF(M.left, M.top, M.right, T.top), theme::TermBg, a);
        m_r.Fill(D2D1::RectF(M.left, T.bottom, M.right, M.bottom), theme::TermBg, a);
        m_r.Fill(D2D1::RectF(M.left, T.top, T.left, T.bottom), theme::TermBg, a);
        m_r.Fill(D2D1::RectF(T.right, T.top, M.right, T.bottom), theme::TermBg, a);
    }

    switch (m_view) {
    case View::Terminal: {
        const bool overOverlay = m_agentFleetOpen ||
            (!m_error.empty() && (HitRect(ErrorOverlayRect(), (int)m_in.mx, (int)m_in.my) ||
                                  HitRect(ErrorOverlayRect(), (int)m_in.px, (int)m_in.py)));
        std::unique_ptr<PointerMask> underOverlay;
        if (overOverlay) underOverlay = std::make_unique<PointerMask>(m_in, true);
        if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
            auto panes = m_tabLayouts[m_active]->ComputeLayout(m_lay.term);
            const bool multiPane = panes.size() > 1;
            for (const auto& pane : panes) {
                if (!pane.tab) continue;
                if (pane.tab->IsDatabase()) {
                    DrawDatabaseWorkspace(pane.area, *pane.tab->Database());
                } else if (pane.tab->IsSftp()) {
                    DrawSftpScreen(pane.area, pane.tab->Sftp());
                } else if (pane.tab->ShowSshLoading()) {
                    DrawSshStageView(pane.tab.get(), pane.area);
                } else {
                    const bool paneFocused = pane.isFocused && m_focused;
                    m_r.DrawTerminal(pane.tab->screen(), pane.area, paneFocused,
                                     paneFocused && (!m_cfg.cursorBlink || m_cursorOn),
                                     m_cfg.cursorStyle ? m_cfg.cursorStyle : pane.tab->CursorStyle(),
                                     pane.isFocused ? ViewSelection() : Selection{},
                                     m_cfg.opacity, m_cfg.highlightPlainText);
                }
                if (multiPane) {
                    const uint32_t bCol = m_broadcastMode ? 0x00E5FF : (pane.isFocused ? Accent() : theme::Border);
                    const float bTh = m_broadcastMode ? 2.0f : (pane.isFocused ? 2.0f : 1.0f);
                    m_r.Stroke(pane.area, bCol, bTh);

                    if (m_broadcastMode) {
                        const float s = m_lay.scale;
                        D2D1_RECT_F syncBadge = D2D1::RectF(pane.area.right - 86.0f * s, pane.area.top + 4.0f * s,
                                                           pane.area.right - 6.0f * s, pane.area.top + 22.0f * s);
                        m_r.FillRound(syncBadge, std::floor(4.0f * s), 0x001B2E, 0.92f);
                        m_r.Stroke(syncBadge, 0x00E5FF, 1.0f);
                        m_r.Text(L"📡 SYNC", syncBadge, 0x00E5FF, 9.5f * s, Renderer::Align::Center, true);
                    }
                }
                if (!pane.tab->IsSftp() && !pane.tab->IsDatabase()) {
                    DrawAgentApprovalRibbon(pane.tab.get(), pane.area, pane.isFocused, pane.id);
                }
            }
            if (m_tabLayouts[m_active]->IsZoomed()) {
                const float s = m_lay.scale;
                D2D1_RECT_F zoomBadge = D2D1::RectF(m_lay.term.right - 92.0f * s, m_lay.term.top + 6.0f * s,
                                                   m_lay.term.right - 6.0f * s, m_lay.term.top + 26.0f * s);
                m_r.Fill(zoomBadge, theme::Surface, 0.9f);
                m_r.Stroke(zoomBadge, Accent(), 1.0f);
                m_r.Text(L"[ ZOOMED ]", zoomBadge, Accent(), 11.0f * s, Renderer::Align::Center);
            }
        } else if (auto* t = Active()) {
            if (t->IsDatabase()) {
                DrawDatabaseWorkspace(m_lay.term, *t->Database());
            } else if (t->IsSftp()) {
                DrawSftpScreen(m_lay.term, t->Sftp());
            } else if (t->ShowSshLoading()) {
                DrawSshStageView(t, m_lay.term);
            } else {
                m_r.DrawTerminal(t->screen(), m_lay.term, m_focused, !m_cfg.cursorBlink || m_cursorOn,
                                 m_cfg.cursorStyle ? m_cfg.cursorStyle : t->CursorStyle(),
                                 ViewSelection(), m_cfg.opacity, m_cfg.highlightPlainText);
            }
            if (!t->IsSftp() && !t->IsDatabase()) {
                DrawAgentApprovalRibbon(t, m_lay.term, true, 1);
            }
        } else {
            m_r.Fill(m_lay.term, theme::TermBg, m_cfg.opacity);
        }
        underOverlay.reset();
        DrawOverlay();
        break;
    }
    case View::Databases:   DrawDatabaseConnections(m_lay.main); break;
    case View::Hosts:       DrawHostsScreen(m_lay.main); break;
    case View::Sftp:        DrawSftpScreen(m_lay.main); break;
    case View::Keychain:    DrawIdentitiesScreen(m_lay.main); break;
    case View::KnownHosts:  DrawKnownHostsScreen(m_lay.main); break;
    case View::Settings:    DrawSettingsScreen(m_lay.main); break;
    case View::PortForward: DrawPortForwardScreen(m_lay.main); break;
    case View::Snippets:    DrawSnippetsScreen(m_lay.main); break;
    case View::Logs:        DrawLogsScreen(m_lay.main); break;
    case View::Replay:      DrawReplayScreen(m_lay.main); break;
    }

    DrawStatusBar();
    if (InQuake()) {
        // Alt kenar: masaustunden ayiran cizgi + yukseklik tutamagi
        const float s = m_lay.scale;
        const float W = m_lay.status.right, H = m_lay.status.bottom;
        m_r.Fill(D2D1::RectF(0, H - 1, W, H), theme::BorderHi);
        const bool hot = m_quakeResizing ||
            (m_in.my >= H - (float)QuakeGrip() && m_in.my < H && m_quakeState == QuakeState::Visible);
        const float gw = std::floor(44 * s), gh = std::max(2.0f, std::floor(3 * s));
        const float cx = std::floor(W * 0.5f);
        const D2D1_RECT_F pill = D2D1::RectF(cx - gw * 0.5f, H - gh - std::floor(2 * s),
                                             cx + gw * 0.5f, H - std::floor(2 * s));
        m_r.FillRound(pill, gh * 0.5f, hot ? theme::Ac() : theme::BorderHi, hot ? 1.0f : 0.8f);
    }
    underDrawer.reset();   // gercek fare durumu yalnizca cekmeceye
    if (m_drawerProgress > 0.001f) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        D2D1_RECT_F fullClient{ 0.0f, 0.0f, (float)(rc.right - rc.left), (float)(rc.bottom - rc.top) };
        DrawSlideDrawer(fullClient);
    }
    if (m_renamingTab) {
        DrawRenameTabModal();
    }
    m_ui.End();
    m_r.End();
    if (m_leavePending) {           // tik tuketildi; ertelenen WM_MOUSELEAVE simdi uygulanir
        m_leavePending = false;
        m_in.mx = m_in.my = -1.0f;
        m_dirty = true;
    }
    if (m_sftpPickUploadPending) {
        SftpController* target = m_sftpPickUploadPending;
        m_sftpPickUploadPending = nullptr;
        if (IsLiveSftpController(target)) {
            PickAndUploadExternalFiles(target);
        }
    }
    if (m_sftpRequest.action != SftpAction::None) RunSftpRequest(std::exchange(m_sftpRequest, {}));

    ++m_frameCount;
    const int64_t now = NowTicks();
    if (now - m_fpsStart >= TickFreq()) {
        m_fps = (double)m_frameCount * (double)TickFreq() / (double)(now - m_fpsStart);
        m_frameCount = 0;
        m_fpsStart = now;
    }
}


// ------------------------------------------------------------ durum/uyari --

void MainWindow::DrawStatusBar() {
    const Layout& L = m_lay;
    const float s = L.scale;
    m_r.Fill(L.status, theme::Surface);
    m_r.Fill(D2D1::RectF(L.status.left, L.status.top, L.status.right, L.status.top + 1), theme::Border);

    const float fs = 11.0f * s;
    const float padd = std::floor(12 * s);
    auto* t = Active();

    std::wstring left;
    if (!m_toast.empty()) {
        left = m_toast;
    } else if (t) {
        const ShellProfile& p = t->profile();
        const std::wstring tabCustom = (m_active < m_tabs.size()) ? TabCustomTitle(m_active) : L"";
        left = !tabCustom.empty() ? tabCustom : t->Title();
        if (t->SshPending()) left += L"   · " + t->GetCurrentSshStep();
        if (p.kind == ProfileKind::Wsl && p.wslVersion) left += L"  WSL" + std::to_wstring(p.wslVersion);
        left += L"   " + std::to_wstring(t->screen().Cols()) + L"x" + std::to_wstring(t->screen().Rows());
        if (t->screen().IsAltBuffer()) left += L"   alt";
        if (t->screen().ViewOffset() > 0) left += L"   " + std::wstring(TrText(L"up ", L"yukari ")) + std::to_wstring(t->screen().ViewOffset());

        const auto& agent = t->GetAgentStatus();
        if (agent.isBlocked()) {
            left += L"   | 🔴 " + std::wstring(Tr(Msg::AgentApprovalTitle));
            if (!agent.matchedPattern.empty()) {
                left += L" (" + Utf8ToWide(agent.matchedPattern) + L")";
            }
        } else if (agent.isWorking()) {
            left += L"   | ⚡ " + Utf8ToWide(AgentDetector::KindToString(agent.kind)) + L" " + Tr(Msg::FleetWorking);
        } else if (agent.isIdle()) {
            left += L"   | ⚪ " + Utf8ToWide(AgentDetector::KindToString(agent.kind)) + L" " + Tr(Msg::FleetIdle);
        }

        if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active] && m_tabLayouts[m_active]->PaneCount() > 1) {
            left += L"   | [" + std::wstring(TrText(L"Pane: ", L"Panel: ")) + std::to_wstring(m_tabLayouts[m_active]->PaneCount()) + L"]";
            if (m_tabLayouts[m_active]->IsZoomed()) left += L" (Zoom)";
        }
        if (!t->KubeconfigPath().empty()) {
            left += L"   | ☸️ " + std::filesystem::path(t->KubeconfigPath()).filename().wstring();
        }
    }
    if (m_toast.empty() && m_view==View::Terminal && Active() && Active()->Database()) {
        const auto* db=Active()->Database();
        const std::wstring dbTitle = (m_active < m_tabs.size()) ? TabTitle(m_active) : Active()->Title();
        left=dbTitle+L"  |  "+db::EngineName(db->Connection().engine)+(db->transaction?L"  |  Pending transaction":L"");
    }
    m_r.Text(left, D2D1::RectF(L.status.left + padd, L.status.top, L.status.right, L.status.bottom),
             m_toast.empty() ? theme::TextMuted : theme::AcHi(), fs, Renderer::Align::Left, false, true);

    const float btnW = std::floor(154 * s);
    const float btnH = std::floor(20 * s);
    const float btnTop = (L.status.top + L.status.bottom) * 0.5f - btnH * 0.5f;
    m_drawerBtn = D2D1::RectF(L.status.right - btnW - padd, btnTop, L.status.right - padd, btnTop + btnH);
    if (m_ui.Button(9199, m_drawerBtn, m_drawerOpen ? Tr(Msg::StatusCloseDrawer) : Tr(Msg::StatusMenuDrawer), m_drawerOpen)) {
        ToggleSlideDrawer();
    }

    // Hizli Dil Degistirme Butonu [🌐 EN / TR / RU / UK ...]
    const float langBtnW = std::floor(74 * s);
    const D2D1_RECT_F langBtn = D2D1::RectF(m_drawerBtn.left - langBtnW - std::floor(8 * s), btnTop,
                                           m_drawerBtn.left - std::floor(8 * s), btnTop + btnH);
    std::wstring langLabel = std::wstring(L"🌐 ") + I18n::CurrentBadge();
    if (m_ui.Button(9198, langBtn, langLabel.c_str())) {
        I18n::CycleLanguage();
        m_cfg.language = I18n::CurrentCode();
        m_cfg.Save(m_dataDir);
        Toast(Tr(Msg::ToastLangChanged));
        m_dirty = true;
    }

    // Hizli Saydamlik Butonu [💧 %85 / %100 ...]
    const float opBtnW = std::floor(76 * s);
    const D2D1_RECT_F opBtn = D2D1::RectF(langBtn.left - opBtnW - std::floor(8 * s), btnTop,
                                          langBtn.left - std::floor(8 * s), btnTop + btnH);
    const int curPct = (int)std::round(m_cfg.opacity * 100.0f);
    wchar_t opLabel[32];
    swprintf_s(opLabel, L"💧 %%%d", curPct);
    if (m_ui.Button(9197, opBtn, opLabel)) {
        // Hizli gecis: 100% -> 85% -> 70% -> 50% -> 100%
        if (curPct >= 95)       m_cfg.opacity = 0.85f;
        else if (curPct >= 80)  m_cfg.opacity = 0.70f;
        else if (curPct >= 65)  m_cfg.opacity = 0.50f;
        else if (curPct >= 45)  m_cfg.opacity = 0.30f;
        else                    m_cfg.opacity = 1.0f;
        m_cfg.Save(m_dataDir);
        wchar_t tbuf[64];
        swprintf_s(tbuf, L"%s: %%%d", Tr(Msg::Opacity), (int)std::round(m_cfg.opacity * 100.0f));
        Toast(tbuf);
        m_dirty = true;
    }

    wchar_t buf[200];
    swprintf_s(buf, L"%s: %zu  |  %zu %s   %.0f FPS   %s %.0f",
               Tr(Msg::StatusInfrastructure),
               m_hubNodes.size(),
               m_tabs.size(),
               Tr(Msg::StatusSessions),
               m_fps, m_r.Metrics().family.c_str(), m_cfg.fontPt);
    m_r.Text(buf, D2D1::RectF(L.status.left, L.status.top, opBtn.left - padd, L.status.bottom),
             theme::TextDim, fs, Renderer::Align::Right, false, true);

#if !defined(_WIN32)
    // Normal (kucultulmus) pencere kipinde sag-alt boyutlandirma tutamagi (resize grip)
    if (!InQuake() && m_hwnd && !IsZoomed(m_hwnd)) {
        const float gx = L.status.right - std::floor(3.0f * s);
        const float gy = L.status.bottom - std::floor(3.0f * s);
        for (int i = 0; i < 3; ++i) {
            const float d = std::floor((3.0f + i * 3.5f) * s);
            m_r.Line(gx - d, gy, gx, gy - d, theme::BorderHi, std::max(1.0f, std::floor(1.0f * s)));
        }
    }
#endif
}

D2D1_RECT_F MainWindow::ErrorOverlayRect() const {
    const float s = m_lay.scale;
    const D2D1_RECT_F& a = m_lay.term;
    return D2D1::RectF(a.left + 20 * s, a.top + 20 * s,
                       std::min(a.right - 20 * s, a.left + 660 * s),
                       a.top + 112 * s);
}

void MainWindow::DrawOverlay() {
    if (m_agentFleetOpen) {
        DrawAgentFleetDrawer(m_lay.term);
    }
    if (m_error.empty()) return;
    const float s = m_lay.scale;
    const D2D1_RECT_F box = ErrorOverlayRect();
    m_r.FillRound(box, 6 * s, theme::Surface);
    m_r.Stroke(box, theme::Red, std::max(1.0f, std::floor(1.0f * s)));
    m_r.Fill(D2D1::RectF(box.left, box.top, box.left + 3 * s, box.bottom), theme::Red);
    m_r.Text(TrText(L"Failed to start session", L"Oturum başlatılamadı"),
             D2D1::RectF(box.left + 18 * s, box.top + 8 * s, box.right - 46 * s, box.top + 38 * s),
             theme::TextHi, 14.0f * s, Renderer::Align::Left, true);
    m_r.Text(m_error,
             D2D1::RectF(box.left + 18 * s, box.top + 38 * s, box.right - 46 * s, box.bottom - 10 * s),
             theme::TextMuted, 12.0f * s);
    const D2D1_RECT_F closeBtn = D2D1::RectF(box.right - 36 * s, box.top + 8 * s, box.right - 8 * s, box.top + 34 * s);
    if (m_ui.Button(9098, closeBtn, L"✕", false, false) || ClickIn(box)) {
        m_error.clear();
        m_dirty = true;
    }
}

// --------------------------------------------------------------- oturum kaliciligi ----

static ft::json::Value SerializePaneNode(const ft::PaneNode* node) {
    ft::json::Value obj = ft::json::Value::Object();
    if (!node) return obj;
    obj["id"] = (int64_t)node->id;
    obj["isSplit"] = node->isSplit;
    if (node->isSplit) {
        obj["dir"] = (node->dir == ft::SplitDirection::Vertical) ? "v" : "h";
        obj["ratio"] = (double)node->ratio;
        obj["first"] = SerializePaneNode(node->first.get());
        obj["second"] = SerializePaneNode(node->second.get());
    } else {
        if (node->tab) {
            if (node->tab->IsDatabase()) {
                obj["type"]="database";
                obj["databaseProfile"]=WideToUtf8(node->tab->Database()->Connection().id);
                obj["databaseName"]=WideToUtf8(node->tab->Database()->Connection().database);
                obj["databaseConnectionName"]=WideToUtf8(node->tab->Database()->Connection().name);
            } else if (node->tab->IsSftp()) {
                obj["type"] = "sftp";
                if (node->tab->Sftp()) {
                    if (node->tab->Sftp()->ConnectedHost()) {
                        obj["hostId"] = WideToUtf8(node->tab->Sftp()->ConnectedHost()->id);
                    }
                    obj["localPath"] = WideToUtf8(node->tab->Sftp()->LocalPath());
                    obj["remotePath"] = WideToUtf8(node->tab->Sftp()->RemotePath());
                }
            } else if (!node->tab->GetSshHost().address.empty()) {
                obj["type"] = "ssh";
                obj["hostId"] = WideToUtf8(node->tab->GetSshHost().id);
                obj["hostAddr"] = WideToUtf8(node->tab->GetSshHost().address);
                obj["hostPort"] = (int64_t)node->tab->GetSshHost().port;
                obj["hostUser"] = WideToUtf8(node->tab->GetSshHost().username);
            } else {
                obj["type"] = "terminal";
                obj["profileId"] = WideToUtf8(node->tab->profile().id);
                obj["profileName"] = WideToUtf8(node->tab->profile().name);
            }
            obj["customTitle"] = WideToUtf8(node->tab->CustomTitle());
            obj["autoTitle"] = WideToUtf8(node->tab->AutoTitle());
            obj["sessionId"] = node->tab->SessionId();
            obj["profileName"] = WideToUtf8(node->tab->profile().name);
            obj["badge"] = WideToUtf8(node->tab->profile().badge);
            obj["profileId"] = WideToUtf8(node->tab->profile().id);
            obj["profileKind"] = (int64_t)node->tab->profile().kind;
            obj["profileAccent"] = (int64_t)node->tab->profile().accent;
            obj["wslDistro"] = WideToUtf8(node->tab->profile().wslDistro);
            if (!node->tab->KubeconfigPath().empty()) {
                obj["kubeconfig"] = WideToUtf8(node->tab->KubeconfigPath());
            }
        }
    }
    return obj;
}

bool MainWindow::SaveSession() {
    EnsureSessionTitles();
    if (m_dataDir.empty()) return false;
    std::wstring path = m_dataDir + FT_PATH_SEP L"session.json";
    if (!m_cfg.restoreSessions) { DeleteFileW(path.c_str()); return true; }

    const bool hasSidebarSftp = (m_sftp && m_sftp->ConnectedHost() != nullptr);
    if (m_tabs.empty() && !hasSidebarSftp) {
        DeleteFileW(path.c_str());
        return true;
    }

    ft::json::Value root = ft::json::Value::Object();
    root["version"] = 1;
    root["activeTab"] = (int64_t)m_active;
    root["view"] = (int64_t)(m_view == View::Replay ? View::Logs : m_view);
    if (m_sftp) {
        root["sftpLocalPath"] = WideToUtf8(m_sftp->LocalPath());
        root["sftpRemotePath"] = WideToUtf8(m_sftp->RemotePath());
        if (m_sftp->ConnectedHost()) {
            root["sftpHostId"] = WideToUtf8(m_sftp->ConnectedHost()->id);
        }
    }

    ft::json::Value tabsArr = ft::json::Value::Array();
    for (size_t i = 0; i < m_tabs.size(); ++i) {
        ft::json::Value tabObj = ft::json::Value::Object();
        if (i < m_tabLayouts.size() && m_tabLayouts[i]) {
            tabObj["focusedPaneId"] = (int64_t)m_tabLayouts[i]->GetFocusedPaneId();
            tabObj["isZoomed"] = m_tabLayouts[i]->IsZoomed();
            tabObj["layout"] = SerializePaneNode(m_tabLayouts[i]->Root());
        }
        if (m_tabs[i]) {
            tabObj["customTitle"] = WideToUtf8(TabCustomTitle(i));
        }
        tabsArr.push_back(tabObj);
    }
    root["tabs"] = tabsArr;

    std::string serialized = root.dump();
    const std::wstring temporary = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream ofs(std::filesystem::path(temporary), std::ios::trunc | std::ios::binary);
    if (ofs.is_open()) {
        ofs.write(serialized.data(), serialized.size());
    }
    ofs.close();
    const bool ok = !ofs.fail() && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(temporary.c_str());
    return ok;
}

std::shared_ptr<TerminalTab> MainWindow::RestoreTabFromNode(const ft::json::Value& nodeVal, int cols, int rows) {
    std::string type = nodeVal["type"].as_string("terminal");
    std::string customTitle = nodeVal["customTitle"].as_string();
    const std::string sessionId = nodeVal["sessionId"].as_string();
    K8sManager::Instance().RefreshIfChanged();
    const std::wstring savedKube = K8sManager::Instance().ResolveKubeconfigPath(
        Utf8ToWide(nodeVal["kubeconfig"].as_string()));
    if(type=="database") {
        if(!m_dbLoaded){m_dbLoaded=true;db::LoadProfiles(m_dataDir,m_dbProfiles,m_dbError);m_dbDrivers=db::InstalledDrivers();}
        const auto id=Utf8ToWide(nodeVal["databaseProfile"].as_string());
        for(const auto& p:m_dbProfiles)if(p.id==id){
            auto profile=p;
            if(nodeVal.has("databaseName"))profile.database=Utf8ToWide(nodeVal["databaseName"].as_string());
            if(nodeVal.has("databaseConnectionName"))profile.name=Utf8ToWide(nodeVal["databaseConnectionName"].as_string());
            auto tab=std::make_shared<TerminalTab>();tab->StartDatabase(profile,false);if(tab->Database())tab->Database()->history=db::LoadHistory(m_dataDir,profile.id);tab->SetCustomTitle(Utf8ToWide(customTitle));tab->SetAutoTitle(Utf8ToWide(nodeVal["autoTitle"].as_string()));return tab;
        }
        return nullptr;
    }
    if (!sessionId.empty() && type != "sftp") {
        bool daemonAlive = true;
        {
            ft::json::Value descReq = ft::json::Value::Object(), descResp;
            descReq["action"] = "describe";
            descReq["id"] = sessionId;
            if (!SessionDaemon::Request(descReq, descResp, false) || !descResp["success"].as_bool()) {
                daemonAlive = false;
            } else if (descResp.has("alive") && descResp["alive"].is_bool()) {
                daemonAlive = descResp["alive"].as_bool();
            } else {
                ft::json::Value listReq = ft::json::Value::Object(), listResp;
                listReq["action"] = "list";
                if (SessionDaemon::Request(listReq, listResp, false) && listResp["sessions"].is_array()) {
                    daemonAlive = false;
                    for (const auto& s : listResp["sessions"].arrVal) {
                        if (s["id"].as_string() == sessionId && s["alive"].as_bool()) {
                            daemonAlive = true;
                            break;
                        }
                    }
                }
            }
            if (!daemonAlive) {
                ft::json::Value killReq = ft::json::Value::Object(), killResp;
                killReq["action"] = "kill";
                killReq["id"] = sessionId;
                SessionDaemon::Request(killReq, killResp, false);
            }
        }
        if (daemonAlive) {
            ShellProfile p;
            p.id = Utf8ToWide(nodeVal["profileId"].as_string());
            p.name = Utf8ToWide(nodeVal["profileName"].as_string("Terminal"));
            p.badge = Utf8ToWide(nodeVal["badge"].as_string("PTY"));
            const auto kind = nodeVal["profileKind"].as_int((int)ProfileKind::Custom);
            if (kind >= 0 && kind <= (int)ProfileKind::Custom) p.kind = (ProfileKind)kind;
            p.accent = (uint32_t)nodeVal["profileAccent"].as_int();
            p.wslDistro = Utf8ToWide(nodeVal["wslDistro"].as_string());
            if (!savedKube.empty() && type != "ssh") {
                p.env = K8sManager::Instance().TerminalEnvForPath(savedKube, p.kind == ProfileKind::Wsl);
            }
            auto tab = std::make_shared<TerminalTab>();
            if (!savedKube.empty() && type != "ssh") {
                tab->SetKubeconfigPath(savedKube);
            }
            if (type == "ssh") {
                if (const Host* h = m_inv.FindHost(Utf8ToWide(nodeVal["hostId"].as_string()))) tab->SetSshSession(*h);
                else {
                    Host fallback; fallback.address = Utf8ToWide(nodeVal["hostAddr"].as_string());
                    fallback.username = Utf8ToWide(nodeVal["hostUser"].as_string());
                    fallback.port = (int)nodeVal["hostPort"].as_int(22);
                    if (!fallback.address.empty()) tab->SetSshSession(fallback);
                }
            }
            std::wstring err;
            if (tab->Resume(p, sessionId, cols, rows, m_hwnd, WM_PTY_DATA, &err)) {
                tab->SetCustomTitle(Utf8ToWide(customTitle));
                tab->SetAutoTitle(Utf8ToWide(nodeVal["autoTitle"].as_string()));
                return tab;
            }
        }
    }

    if (type == "sftp") {
        std::string hostId = nodeVal["hostId"].as_string();
        const Host* h = !hostId.empty() ? m_inv.FindHost(Utf8ToWide(hostId)) : nullptr;
        const std::wstring localP = Utf8ToWide(nodeVal["localPath"].as_string());
        const std::wstring remoteP = Utf8ToWide(nodeVal["remotePath"].as_string());
        auto tab = std::make_shared<TerminalTab>();
        tab->StartSftp(h, m_inv, m_hwnd, WM_PTY_DATA, localP, remoteP);
        tab->SetAutoTitle(Utf8ToWide(nodeVal["autoTitle"].as_string()));
        if (!customTitle.empty()) tab->SetCustomTitle(Utf8ToWide(customTitle));
        return tab;
    }

    if (type == "ssh") {
        std::string hostId = nodeVal["hostId"].as_string();
        Host resolvedHost;
        bool found = false;
        if (!hostId.empty()) {
            if (const Host* h = m_inv.FindHost(Utf8ToWide(hostId))) {
                resolvedHost = *h;
                found = true;
            }
        }
        if (!found) {
            resolvedHost.address = Utf8ToWide(nodeVal["hostAddr"].as_string());
            resolvedHost.port = (int)nodeVal["hostPort"].as_int(22);
            resolvedHost.username = Utf8ToWide(nodeVal["hostUser"].as_string());
            resolvedHost.label = resolvedHost.Target();
            if (!resolvedHost.address.empty()) found = true;
        }

        if (found) {
            if (!resolvedHost.identityId.empty()) {
                if (const Identity* id = m_inv.FindIdentity(resolvedHost.identityId)) {
                    if (resolvedHost.password.empty()) resolvedHost.password = id->password;
                    if (resolvedHost.username.empty()) resolvedHost.username = id->username;
                    resolvedHost.kind = id->kind;
                    if (resolvedHost.keyPath.empty()) resolvedHost.keyPath = id->keyPath;
                    if (resolvedHost.publicKeyPath.empty()) resolvedHost.publicKeyPath = id->publicKeyPath;
                    if (resolvedHost.certPath.empty()) resolvedHost.certPath = id->certPath;
                }
            }

            std::wstring cmdErr;
            const std::wstring cmd = m_inv.BuildSshCommand(resolvedHost, &cmdErr);
            if (!cmd.empty()) {
                ShellProfile p;
                p.id = L"host:" + resolvedHost.id;
                p.name = resolvedHost.Display();
                p.badge = resolvedHost.production ? L"PROD" : L"SSH";
                p.accent = resolvedHost.production ? theme::Red : (resolvedHost.accent ? resolvedHost.accent : theme::Ac());
                p.rawCommand = cmd;
                p.startDir = UserHomeDir();
                p.kind = ProfileKind::Custom;

                auto tab = std::make_shared<TerminalTab>();
                tab->SetSshSession(resolvedHost);
                std::wstring err;
                if (tab->Start(p, cols, rows, m_hwnd, WM_PTY_DATA, &err)) {
                    if (resolvedHost.kind == AuthKind::Password && !resolvedHost.password.empty()) {
                        tab->SetAutoPassword(resolvedHost.password, TrimWs(resolvedHost.username), TrimWs(resolvedHost.address));
                    }
                    if (!customTitle.empty()) tab->SetCustomTitle(Utf8ToWide(customTitle));
                    tab->SetAutoTitle(Utf8ToWide(nodeVal["autoTitle"].as_string()));
                    return tab;
                }
            }
        }
    }

    // Normal terminal
    std::string pid = nodeVal["profileId"].as_string();
    std::string pname = nodeVal["profileName"].as_string();
    size_t profIdx = DefaultProfileIndex();
    for (size_t i = 0; i < m_profiles.size(); ++i) {
        if (!pid.empty() && WideToUtf8(m_profiles[i].id) == pid) {
            profIdx = i;
            break;
        }
        if (!pname.empty() && WideToUtf8(m_profiles[i].name) == pname) {
            profIdx = i;
            break;
        }
    }
    if (profIdx >= m_profiles.size()) profIdx = 0;

    ShellProfile p = m_profiles.empty() ? ShellProfile{} : m_profiles[profIdx];
    const std::string savedBadge = nodeVal["badge"].as_string();
    if (!savedBadge.empty()) p.badge = Utf8ToWide(savedBadge);
    if (nodeVal.has("profileAccent") && nodeVal["profileAccent"].as_int() != 0) {
        p.accent = (uint32_t)nodeVal["profileAccent"].as_int();
    }
    if (!pname.empty() && savedBadge == "K8S") {
        p.name = Utf8ToWide(pname);
    }
    if (!savedKube.empty()) {
        p.env.erase(std::remove_if(p.env.begin(), p.env.end(), [](const auto& kv) {
            return _wcsicmp(kv.first.c_str(), L"KUBECONFIG") == 0 ||
                   _wcsicmp(kv.first.c_str(), L"WSLENV") == 0;
        }), p.env.end());
        const auto kenv = K8sManager::Instance().TerminalEnvForPath(savedKube, p.kind == ProfileKind::Wsl);
        p.env.insert(p.env.end(), kenv.begin(), kenv.end());
    } else {
        ApplyK8sEnv(p);
    }
    auto tab = std::make_shared<TerminalTab>();
    if (!savedKube.empty()) {
        tab->SetKubeconfigPath(savedKube);
    }
    std::wstring err;
    tab->Start(p, cols, rows, m_hwnd, WM_PTY_DATA, &err);
    if (!customTitle.empty()) tab->SetCustomTitle(Utf8ToWide(customTitle));
    tab->SetAutoTitle(Utf8ToWide(nodeVal["autoTitle"].as_string()));
    return tab;
}

std::unique_ptr<PaneNode> MainWindow::RestorePaneNode(const ft::json::Value& nodeVal, uint32_t& maxId, int cols, int rows) {
    if (!nodeVal.is_object()) return nullptr;
    auto node = std::make_unique<PaneNode>();
    node->id = (uint32_t)nodeVal["id"].as_int(1);
    if (node->id > maxId) maxId = node->id;
    node->isSplit = nodeVal["isSplit"].as_bool(false);

    if (node->isSplit) {
        std::string d = nodeVal["dir"].as_string("v");
        node->dir = (d == "h") ? SplitDirection::Horizontal : SplitDirection::Vertical;
        node->ratio = (float)nodeVal["ratio"].as_double(0.5);
        if (node->ratio < 0.1f || node->ratio > 0.9f) node->ratio = 0.5f;

        node->first = RestorePaneNode(nodeVal["first"], maxId, cols, rows);
        node->second = RestorePaneNode(nodeVal["second"], maxId, cols, rows);
    } else {
        node->tab = RestoreTabFromNode(nodeVal, cols, rows);
    }
    return node;
}

bool MainWindow::RestoreSession() {
    if (!m_cfg.restoreSessions || m_dataDir.empty() || !m_r.Ready()) return false;
    std::wstring path = m_dataDir + FT_PATH_SEP L"session.json";

    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
#if !defined(_WIN32)
    if (!ifs.is_open()) {
        // Eski Linux surumleri dosyayi yanlislikla "<dir>\\session.json" adiyla yaziyordu
        path = m_dataDir + L"\\session.json";
        ifs.open(std::filesystem::path(path), std::ios::binary);
    }
#endif
    if (!ifs.is_open()) return false;

    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (content.empty()) return false;

    bool ok = false;
    ft::json::Value root = ft::json::Value::parse(content, &ok);
    if (!ok || !root.is_object() || !root.has("tabs")) return false;

    const auto& tabsArr = root["tabs"];
    const bool hasSavedSftp = root.has("sftpHostId") && !root["sftpHostId"].as_string().empty();
    if (!tabsArr.is_array() || (tabsArr.size() == 0 && !hasSavedSftp)) return false;

    const FontMetrics& fm = m_r.Metrics();
    int cols = (fm.cellW > 0.0f) ? (int)((m_lay.term.right - m_lay.term.left) / fm.cellW) : 80;
    int rows = (fm.cellH > 0.0f) ? (int)((m_lay.term.bottom - m_lay.term.top) / fm.cellH) : 24;
    cols = std::clamp(cols, 80, 500);
    rows = std::clamp(rows, 24, 200);

    m_tabs.clear();
    m_tabLayouts.clear();
    m_labelCache.clear();

    for (size_t i = 0; i < tabsArr.size(); ++i) {
        const auto& tabVal = tabsArr[i];
        if (!tabVal.is_object()) continue;

        uint32_t maxId = 1;
        std::unique_ptr<PaneNode> rootNode;
        if (tabVal.has("layout")) {
            rootNode = RestorePaneNode(tabVal["layout"], maxId, cols, rows);
        }

        if (!rootNode) {
            auto singleTab = RestoreTabFromNode(tabVal, cols, rows);
            rootNode = std::make_unique<PaneNode>(1, singleTab);
        }

        uint32_t focusedId = (uint32_t)tabVal["focusedPaneId"].as_int(1);
        auto layout = std::make_unique<PaneLayout>();
        layout->SetRoot(std::move(rootNode), focusedId, maxId + 1);

        if (tabVal["isZoomed"].as_bool(false)) {
            layout->ToggleZoom();
        }

        auto activeTabInPane = layout->GetFocusedTab();
        if (tabVal.has("customTitle")) {
            std::string ct = tabVal["customTitle"].as_string();
            if (!ct.empty()) {
                const std::wstring wct = Utf8ToWide(ct);
                layout->SetCustomTitle(wct);
                if (auto primary = layout->GetPrimaryTab()) {
                    primary->SetCustomTitle(wct);
                } else if (activeTabInPane) {
                    activeTabInPane->SetCustomTitle(wct);
                }
            }
        }
        if (layout->CustomTitle().empty()) {
            for (const auto& paneTab : layout->GetAllTabs()) {
                if (paneTab && !paneTab->CustomTitle().empty()) {
                    layout->SetCustomTitle(paneTab->CustomTitle());
                    break;
                }
            }
        }

        if (!activeTabInPane) continue;
        m_tabs.push_back(activeTabInPane);
        m_tabLayouts.push_back(std::move(layout));
    }

    if (m_tabs.empty() && hasSavedSftp) {
        NewTab(DefaultProfileIndex());
    }
    if (m_tabs.empty()) return false;

    if (m_sftp) {
        if (root.has("sftpLocalPath")) {
            const std::wstring lp = Utf8ToWide(root["sftpLocalPath"].as_string());
            if (!lp.empty()) m_sftp->SetLocalPath(lp);
        }
        if (hasSavedSftp) {
            const std::wstring hid = Utf8ToWide(root["sftpHostId"].as_string());
            const std::wstring rp = Utf8ToWide(root["sftpRemotePath"].as_string());
            if (const Host* sh = m_inv.FindHost(hid)) {
                m_sftp->ConnectRemote(*sh, rp);
                m_sftpSelectingHost = false;
            }
        }
    }

    size_t act = (size_t)root["activeTab"].as_int(0);
    m_active = std::min(act, m_tabs.size() - 1);
    int vw = (int)root["view"].as_int(0);
    m_view = (vw >= 0 && vw <= (int)View::Databases && vw != (int)View::Replay) ? static_cast<View>(vw) : View::Terminal;

    ClearSelection();
    ComputeLayout();
    m_dirty = true;
    return true;
}

// --------------------------------------------------------------- oturum ----

TerminalTab* MainWindow::Active() {

    if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
        return m_tabLayouts[m_active]->GetFocusedTab().get();
    }
    if (m_active < m_tabs.size()) return m_tabs[m_active].get();
    return nullptr;
}

std::wstring MainWindow::TabCustomTitle(size_t tabIdx) const {
    if (tabIdx < m_tabLayouts.size() && m_tabLayouts[tabIdx]) {
        if (!m_tabLayouts[tabIdx]->CustomTitle().empty()) {
            return m_tabLayouts[tabIdx]->CustomTitle();
        }
        for (const auto& paneTab : m_tabLayouts[tabIdx]->GetAllTabs()) {
            if (paneTab && !paneTab->CustomTitle().empty()) {
                return paneTab->CustomTitle();
            }
        }
    }
    if (tabIdx < m_tabs.size() && m_tabs[tabIdx]) {
        return m_tabs[tabIdx]->CustomTitle();
    }
    return L"";
}

std::wstring MainWindow::TabTitle(size_t tabIdx) const {
    const std::wstring custom = TabCustomTitle(tabIdx);
    if (!custom.empty()) return custom;
    if (tabIdx < m_tabLayouts.size() && m_tabLayouts[tabIdx]) {
        if (auto primary = m_tabLayouts[tabIdx]->GetPrimaryTab()) {
            return primary->Title();
        }
        if (auto focused = m_tabLayouts[tabIdx]->GetFocusedTab()) {
            return focused->Title();
        }
    }
    if (tabIdx < m_tabs.size() && m_tabs[tabIdx]) {
        return m_tabs[tabIdx]->Title();
    }
    return L"Terminal";
}

void MainWindow::SetTabCustomTitle(size_t tabIdx, const std::wstring& title) {
    if (tabIdx < m_tabLayouts.size() && m_tabLayouts[tabIdx]) {
        m_tabLayouts[tabIdx]->SetCustomTitle(title);
        for (auto& paneTab : m_tabLayouts[tabIdx]->GetAllTabs()) {
            if (paneTab) paneTab->SetCustomTitle(L"");
        }
        if (!title.empty()) {
            if (auto primary = m_tabLayouts[tabIdx]->GetPrimaryTab()) {
                primary->SetCustomTitle(title);
            } else if (tabIdx < m_tabs.size() && m_tabs[tabIdx]) {
                m_tabs[tabIdx]->SetCustomTitle(title);
            }
        }
        return;
    }
    if (tabIdx < m_tabs.size() && m_tabs[tabIdx]) {
        m_tabs[tabIdx]->SetCustomTitle(title);
    }
}

void MainWindow::EnsureSessionTitles() {
    std::vector<TerminalTab*> sessions;
    auto add = [&](TerminalTab* tab) {
        if (tab && std::find(sessions.begin(), sessions.end(), tab) == sessions.end()) sessions.push_back(tab);
    };
    for (const auto& layout : m_tabLayouts)
        if (layout) for (const auto& tab : layout->GetAllTabs()) add(tab.get());
    for (const auto& tab : m_tabs) add(tab.get());

    // Reserve both the automatic name and user overrides, including hidden split
    // panes. Closing or selecting a session must never renumber existing names.
    std::vector<std::wstring> used;
    for (const auto& layout : m_tabLayouts) {
        if (layout && !layout->CustomTitle().empty()) {
            used.push_back(layout->CustomTitle());
        }
    }
    for (const auto* tab : sessions) {
        if (!tab->AutoTitle().empty()) used.push_back(tab->AutoTitle());
        if (!tab->CustomTitle().empty()) used.push_back(tab->CustomTitle());
    }
    for (auto* tab : sessions) {
        if (!tab->AutoTitle().empty()) continue;
        const auto base = tab->BaseTitle();
        auto title = base;
        unsigned suffix = 0;
        while (std::any_of(used.begin(), used.end(), [&](const auto& name) { return _wcsicmp(name.c_str(), title.c_str()) == 0; }))
            title = base + L" " + std::to_wstring(++suffix);
        tab->SetAutoTitle(title);
        used.push_back(title);
    }
}

bool MainWindow::NewTab(size_t profileIndex) {
    if (profileIndex >= m_profiles.size() || !m_r.Ready()) return false;
    if (m_profiles[profileIndex].kind == ProfileKind::Wsl) {
        // The + menu and Hub must use the same WSL launch path and canonical
        // distro identity, never a decorated display label or stale arguments.
        const auto p = m_profiles[profileIndex];
        ConnectionNode node; node.type = NodeType::Wsl;
        node.id = WideToUtf8(p.id); node.name = WideToUtf8(p.wslDistro);
        return LaunchNode(node);
    }

    const FontMetrics& fm = m_r.Metrics();
    const int cols = std::max(8, (int)((m_lay.term.right - m_lay.term.left) / fm.cellW));
    const int rows = std::max(2, (int)((m_lay.term.bottom - m_lay.term.top) / fm.cellH));

    ShellProfile p = m_profiles[profileIndex];
    const bool k8sEnv = ApplyK8sEnv(p);

    auto tab = std::make_shared<TerminalTab>();
    std::wstring err;
    if (!tab->Start(p, cols, rows, m_hwnd, WM_PTY_DATA, &err)) {
        m_error = err;
        SetView(View::Terminal);
        m_dirty = true;
        return false;
    }
    m_error.clear();
    m_tabs.push_back(tab);
    m_tabLayouts.push_back(std::make_unique<ft::PaneLayout>(tab));
    m_active = m_tabs.size() - 1;
    ClearSelection();
    ComputeLayout();
    SetView(View::Terminal);
    m_dirty = true;
    if (k8sEnv) Toast(TrText(L"K8s environment loaded: ", L"K8s ortami yuklendi: ") + K8sManager::Instance().KubeContextSummary());
    SaveSession();
    return true;
}

void MainWindow::NewSftpTab(const Host* host) {
    if (!m_r.Ready()) return;
    m_error.clear();
    m_broadcastMode = false;
    auto tab = std::make_shared<TerminalTab>();
    tab->StartSftp(host, m_inv, m_hwnd, WM_PTY_DATA);
    m_tabs.push_back(tab);
    m_tabLayouts.push_back(std::make_unique<ft::PaneLayout>(tab));
    m_active = m_tabs.size() - 1;
    ClearSelection();
    ComputeLayout();
    SetView(View::Terminal);
    m_dirty = true;
    if (host) {
        Toast(TrText(L"SFTP tab opened: ", L"SFTP sekmesi açıldı: ") + host->Display());
    } else {
        Toast(TrText(L"SFTP File Explorer opened", L"SFTP Dosya Gezgini açıldı"));
    }
    SaveSession();
}

bool MainWindow::NewK8sTab() {
    if (!m_r.Ready()) return false;
    K8sManager::Instance().RefreshIfChanged();
    size_t defProf = DefaultProfileIndex();
    if (defProf >= m_profiles.size()) defProf = 0;
    ShellProfile p = m_profiles.empty() ? ShellProfile{} : m_profiles[defProf];
    p.badge = L"K8S";
    p.accent = 0x326CE5;

    p.env.erase(std::remove_if(p.env.begin(), p.env.end(), [](const auto& kv) {
        return _wcsicmp(kv.first.c_str(), L"KUBECONFIG") == 0 ||
               _wcsicmp(kv.first.c_str(), L"WSLENV") == 0;
    }), p.env.end());
    const auto env = K8sManager::Instance().TerminalEnv(p.kind == ProfileKind::Wsl);
    p.env.insert(p.env.end(), env.begin(), env.end());

    std::wstring ctxSummary = K8sManager::Instance().KubeContextSummary();
    if (!ctxSummary.empty()) {
        p.name = L"K8s: " + ctxSummary;
    } else {
        p.name = L"Kubernetes Shell";
    }

    const FontMetrics& fm = m_r.Metrics();
    const int cols = std::max(8, (int)((m_lay.term.right - m_lay.term.left) / fm.cellW));
    const int rows = std::max(2, (int)((m_lay.term.bottom - m_lay.term.top) / fm.cellH));

    auto tab = std::make_shared<TerminalTab>();
    std::wstring err;
    if (!tab->Start(p, cols, rows, m_hwnd, WM_PTY_DATA, &err)) {
        m_error = err;
        SetView(View::Terminal);
        m_dirty = true;
        return false;
    }
    m_error.clear();
    m_tabs.push_back(tab);
    m_tabLayouts.push_back(std::make_unique<ft::PaneLayout>(tab));
    m_active = m_tabs.size() - 1;
    ClearSelection();
    ComputeLayout();
    SetView(View::Terminal);
    m_dirty = true;
    Toast(TrText(L"Kubernetes terminal opened: ", L"Kubernetes terminali açıldı: ") + (ctxSummary.empty() ? L"kubectl" : ctxSummary));
    SaveSession();
    return true;
}

bool MainWindow::ApplyK8sEnv(ShellProfile& p) const {
    K8sManager::Instance().RefreshIfChanged();
    p.env.erase(std::remove_if(p.env.begin(), p.env.end(), [](const auto& kv) {
        return _wcsicmp(kv.first.c_str(), L"KUBECONFIG") == 0 ||
               _wcsicmp(kv.first.c_str(), L"WSLENV") == 0;
    }), p.env.end());
    if (!m_cfg.k8sAutoEnv) return false;
    const auto env = K8sManager::Instance().TerminalEnv(p.kind == ProfileKind::Wsl);
    if (env.empty()) return false;
    p.env.insert(p.env.end(), env.begin(), env.end());
    return true;
}

size_t MainWindow::ExportKubeconfigToTerminals(bool onlyActiveTab, bool onlyIdlePrompt, const std::wstring& explicitPath) {
    K8sManager& km = K8sManager::Instance();
    km.RefreshIfChanged();
    if (km.KubeconfigCount() == 0 && explicitPath.empty()) return 0;

    std::wstring targetPath = km.ResolveKubeconfigPath(explicitPath);
    if (targetPath.empty() && onlyActiveTab && Active() && !Active()->KubeconfigPath().empty()) {
        targetPath = km.ResolveKubeconfigPath(Active()->KubeconfigPath());
    }
    if (targetPath.empty()) {
        targetPath = km.KubeconfigEnvValue(false);
    }
    if (targetPath.empty()) return 0;

    auto isEligibleLocalShell = [](TerminalTab* tab, bool requireIdlePrompt) -> bool {
        if (!tab || !tab->Alive() || tab->IsSftp() || tab->IsDatabase()) return false;
        if (!tab->GetSshHost().address.empty()) return false;
        const ShellProfile& sp = tab->profile();
        if (sp.id.rfind(L"host:", 0) == 0 || sp.id.rfind(L"k8s:", 0) == 0 || sp.badge == L"DKR") return false;
        if (tab->screen().IsAltBuffer()) return false;

        if (requireIdlePrompt) {
            const Screen& sc = tab->screen();
            const int cx = sc.CursorX();
            const int cy = sc.CursorY();
            if (cx <= 0 || cy < 0 || cy >= sc.Rows()) return false;
            const std::string after = sc.TextInRange(cx, cy, std::max(cx, sc.Cols() - 1), cy);
            for (char ch : after) {
                if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') return false;
            }
            const std::string prevCell = sc.TextInRange(cx - 1, cy, cx - 1, cy);
            if (prevCell != " ") return false;
            std::string line = sc.CursorLineText();
            while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
            if (line.empty()) return false;
            const char last = line.back();
            const bool stdPrompt = (last == '$' || last == '#' || last == '%' || last == '>');
            const bool utfPrompt = (line.size() >= 3 &&
                line.compare(line.size() - 3, 3, "\xe2\x9d\xaf") == 0); // ❯
            if (!stdPrompt && !utfPrompt) return false;
        }
        return true;
    };

    std::vector<TerminalTab*> targets;
    if (onlyActiveTab) {
        if (m_broadcastMode && m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
            for (const auto& t : m_tabLayouts[m_active]->GetAllTabs()) {
                if (isEligibleLocalShell(t.get(), onlyIdlePrompt)) targets.push_back(t.get());
            }
        } else if (auto* cur = Active(); isEligibleLocalShell(cur, onlyIdlePrompt)) {
            targets.push_back(cur);
        }
    } else {
        for (const auto& layout : m_tabLayouts) {
            if (!layout) continue;
            for (const auto& t : layout->GetAllTabs()) {
                if (t && isEligibleLocalShell(t.get(), onlyIdlePrompt) &&
                    std::find(targets.begin(), targets.end(), t.get()) == targets.end()) {
                    targets.push_back(t.get());
                }
            }
        }
    }

    size_t sent = 0;
    for (TerminalTab* tab : targets) {
        const bool fish = (tab->profile().kind == ProfileKind::Fish);
        const std::string cmd = K8sManager::ShellExportCommandForPath(targetPath, fish);
        if (cmd.empty()) continue;
        tab->SetKubeconfigPath(targetPath);
        tab->Write(cmd + "\n");
        tab->screen().ScrollViewToBottom();
        ++sent;
    }
    if (sent > 0) {
        SaveSession();
        m_dirty = true;
    }
    return sent;
}

bool MainWindow::ImportYamlViaDialog() {
    std::vector<std::wstring> files;
    if (!PickYamlFiles(m_hwnd, files) || files.empty()) return false;

    size_t okCount = 0;
    std::wstring lastErr;
    for (const auto& f : files) {
        std::wstring ierr;
        if (K8sManager::Instance().ImportYamlFile(f, &ierr)) {
            ++okCount;
        } else if (!ierr.empty()) {
            lastErr = ierr;
        }
    }

    if (okCount == 0) {
        Toast(std::wstring(TrText(L"Failed to import YAML: ", L"YAML içe aktarılamadı: ")) +
              (lastErr.empty() ? std::wstring(TrText(L"no valid resources or kubeconfig", L"geçerli kaynak veya kubeconfig yok")) : lastErr));
        m_dirty = true;
        return false;
    }

    RefreshHubNodes();
    const std::wstring ctx = K8sManager::Instance().KubeContextSummary();
    std::wstring msg = (okCount > 1)
        ? (std::to_wstring(okCount) + L" " + TrText(L"YAML files imported", L"YAML dosyası eklendi"))
        : std::wstring(TrText(L"YAML file imported", L"YAML dosyası eklendi"));
    if (!ctx.empty()) {
        msg += L"  |  " + ctx;
    }
    Toast(msg);
    m_dirty = true;
    return true;
}

bool MainWindow::ConnectHost(const Host& h) {
    Host resolvedHost = h;
    if (!resolvedHost.identityId.empty()) {
        if (const Identity* id = m_inv.FindIdentity(resolvedHost.identityId)) {
            if (resolvedHost.password.empty()) resolvedHost.password = id->password;
            if (resolvedHost.username.empty()) resolvedHost.username = id->username;
            resolvedHost.kind = id->kind;
            if (resolvedHost.keyPath.empty()) resolvedHost.keyPath = id->keyPath;
            if (resolvedHost.publicKeyPath.empty()) resolvedHost.publicKeyPath = id->publicKeyPath;
            if (resolvedHost.certPath.empty()) resolvedHost.certPath = id->certPath;
        }
    }

    std::wstring cmdErr;
    const std::wstring cmd = m_inv.BuildSshCommand(resolvedHost, &cmdErr);
    if (cmd.empty()) {
        // Bos komutun iki nedeni var: ssh.exe yok ya da adres/kullanici gecersiz.
        // Hepsine "ssh.exe bulunamadi" demek yanlis adresli hostta yaniltiyordu.
        if (FindSshExe().empty()) {
            m_error = TrText(L"Windows OpenSSH client (ssh.exe) not found. Install via Settings > Apps > Optional features.",
                             L"Windows OpenSSH istemcisi (ssh.exe) bulunamadı. Ayarlar > Uygulamalar > İsteğe bağlı özellikler üzerinden kurabilirsin.");
        } else {
            m_error = cmdErr.empty() ? TrText(L"Failed to generate SSH command.", L"SSH komutu oluşturulamadı.") : cmdErr;
        }
        SetView(View::Terminal);
        m_dirty = true;
        return false;
    }
    if (!m_r.Ready()) return false;

    ShellProfile p;
    p.id = L"host:" + resolvedHost.id;
    p.name = resolvedHost.Display();
    p.badge = resolvedHost.production ? L"PROD" : L"SSH";
    p.accent = resolvedHost.production ? theme::Red : (resolvedHost.accent ? resolvedHost.accent : theme::Ac());
    p.rawCommand = cmd;
    p.startDir = UserHomeDir();
    p.kind = ProfileKind::Custom;

    const FontMetrics& fm = m_r.Metrics();
    const int cols = std::max(8, (int)((m_lay.term.right - m_lay.term.left) / fm.cellW));
    const int rows = std::max(2, (int)((m_lay.term.bottom - m_lay.term.top) / fm.cellH));

    m_sshLogScroll = -1.0f;
    auto tab = std::make_shared<TerminalTab>();
    tab->SetSshSession(resolvedHost);
    std::wstring err;
    if (!tab->Start(p, cols, rows, m_hwnd, WM_PTY_DATA, &err)) {
        m_error = err;
        SetView(View::Terminal);
        m_dirty = true;
        return false;
    }

    std::wstring pw = resolvedHost.password;
    std::wstring user = TrimWs(resolvedHost.username);
    AuthKind kind = resolvedHost.kind;
    if (!pw.empty() && kind == AuthKind::Password) {
        tab->SetAutoPassword(pw, user, TrimWs(resolvedHost.address));
    }
    SecureZeroMemory(pw.data(), pw.size() * sizeof(wchar_t));

    m_error.clear();
    m_tabs.push_back(tab);
    m_tabLayouts.push_back(std::make_unique<ft::PaneLayout>(tab));
    m_active = m_tabs.size() - 1;
    ClearSelection();
    ComputeLayout();
    SetView(View::Terminal);
    m_dirty = true;
    SaveSession();
    return true;
}

bool MainWindow::QuickConnect(const std::wstring& text) {
    std::wstring t = TrimWs(text);
    if (t.rfind(L"ssh ", 0) == 0) t = TrimWs(t.substr(4));
    if (t.empty()) return false;

    Host h;
    h.port = 22;
    h.kind = AuthKind::Agent;

    // "ssh -p 2222 -l root -J bastion host" bicimi: bilinen secenekleri once ayikla.
    // Eskiden "-p 2222 root" kullanici adina karisiyordu; ssh insasi artik '-' ile
    // baslayan alanlari (dogru olarak) reddettigi icin bunlari biz ayristirmaliyiz.
    {
        std::vector<std::wstring> words;
        size_t i = 0;
        while (i < t.size()) {
            while (i < t.size() && iswspace(t[i])) ++i;
            size_t j = i;
            while (j < t.size() && !iswspace(t[j])) ++j;
            if (j > i) words.push_back(t.substr(i, j - i));
            i = j;
        }
        std::wstring rest;
        for (size_t k = 0; k < words.size(); ++k) {
            const std::wstring& w = words[k];
            const bool hasNext = k + 1 < words.size();
            if (w == L"-p" && hasNext)      { h.port = std::clamp(_wtoi(words[++k].c_str()), 1, 65535); }
            else if (w == L"-l" && hasNext) { h.username = words[++k]; }
            else if (w == L"-J" && hasNext) { h.jumpHost = words[++k]; }
            else if (w.size() > 2 && w.rfind(L"-p", 0) == 0 && iswdigit(w[2])) { h.port = std::clamp(_wtoi(w.c_str() + 2), 1, 65535); }
            else if (!w.empty() && w[0] == L'-') {
                Toast(std::wstring(TrText(L"Quick connect only recognizes -p, -l, and -J options: ", L"Hızlı bağlantı yalnızca -p, -l ve -J seçeneklerini tanır: ")) + w);
                return false;
            } else if (rest.empty()) { rest = w; }
            else {
                Toast(TrText(L"Quick connect expects a single target (user@host[:port])", L"Hızlı bağlantı tek bir hedef bekler (kullanıcı@host[:port])"));
                return false;
            }
        }
        t = rest;
        if (t.empty()) return false;
    }

    const size_t at = t.find(L'@');
    if (at != std::wstring::npos) { h.username = t.substr(0, at); t = t.substr(at + 1); }
    const size_t colon = t.find(L':');
    if (colon != std::wstring::npos) {
        h.port = std::clamp(_wtoi(t.substr(colon + 1).c_str()), 1, 65535);
        t = t.substr(0, colon);
    }
    h.address = t;
    if (h.address.empty()) return false;
    h.label = h.Target();
    return ConnectHost(h);
}

// Yerel kabuklar, SSH ve K8s hemen (surec baslatmaz); docker/wsl sorgusu
// saniyeler surebilir, UI donmasin diye arka is parcaciginda. Onceki tarama
// sonucu yenisi gelene kadar gorunur kalir.
void MainWindow::RefreshHubNodes(bool probeSlow) {
    m_fastNodes = m_inv.FastNodes();
    m_hubNodes = m_fastNodes;
    m_hubNodes.insert(m_hubNodes.end(), m_slowNodes.begin(), m_slowNodes.end());
    m_lastHubScan = NowTicks();
    m_dirty = true;
    if (probeSlow) {
        if (m_hubProbing) m_hubProbeQueued = true;
        else StartHubProbe();
    }
}

void MainWindow::StartHubProbe() {
    if (!m_hwnd) return;
    m_hubProbing = true;
    const uint64_t gen = ++m_hubGen;
    const HWND hwnd = m_hwnd;
    try {
        std::thread([hwnd, gen] {
            // Is parcacigindan kacan istisna std::terminate olur; bos sonuc da
            // gonderilir ki m_hubProbing takili kalip sonraki taramalar durmasin.
            HubProbeResult* res = nullptr;
            try {
                res = new HubProbeResult{ gen, Inventory::ProbeSlowNodes() };
            } catch (...) {
                res = new (std::nothrow) HubProbeResult{};
                if (res) res->gen = gen;
            }
            if (res && !PostMessageW(hwnd, WM_HUB_NODES, 0, reinterpret_cast<LPARAM>(res))) delete res;
        }).detach();
    } catch (...) {
        m_hubProbing = false;   // is parcacigi acilamadi; hizli dugumler yine gorunur
    }
}

bool MainWindow::LaunchNode(const ConnectionNode& node) {
    if (!m_r.Ready()) return false;

    if (node.type == NodeType::SshHost) {
        if (Host* h = m_inv.FindHost(Utf8ToWide(node.id))) {
            return ConnectHost(*h);
        }
        // Host silinmis: eski kart hedefine (portsuz) baglanmak yerine listeyi
        // tazele. Dikkat: node m_hubNodes icinde olabilir, yenilemeden sonra kullanma.
        RefreshHubNodes(false);
        Toast(TrText(L"Host not found; list refreshed", L"Host bulunamadı; liste yenilendi"));
        return false;
    }

    ShellProfile p;
    p.id = Utf8ToWide(node.id);
    p.name = Utf8ToWide(node.name);
    p.startDir = UserHomeDir();

    if (node.type == NodeType::Wsl) {
        p.kind = ProfileKind::Wsl;
        p.badge = L"WSL";
        p.accent = 0x22C55E; // Emerald Green
        p.wslDistro = Utf8ToWide(node.name);
        const auto distro = p.wslDistro;
        p.rawCommand = ResolveTool(L"wsl.exe") + L" -d " +
            (distro.find_first_of(L" \t\"") == std::wstring::npos ? distro : QuoteArg(distro));
    } else if (node.type == NodeType::DockerContainer) {
        p.kind = ProfileKind::Custom;
        p.badge = L"DKR";
        p.accent = 0x0EA5E9; // Docker Sky Blue
        p.rawCommand = ResolveTool(L"docker.exe") + L" exec -it " + Utf8ToWide(node.name) + L" sh";
    } else if (node.type == NodeType::Local) {
        bool found = false;
        for (const auto& prof : m_profiles) {
            if (prof.id == Utf8ToWide(node.id)) {
                p = prof;
                found = true;
                break;
            }
        }
        if (!found) {
            p.rawCommand = Utf8ToWide(node.target);
            p.badge = L"LOCAL";
            p.accent = theme::Ac();
        }
    } else if (node.type == NodeType::K8sPod) {
        p.kind = ProfileKind::Custom;
        p.badge = L"K8S";
        p.accent = 0x326CE5; // Kubernetes Blue
        p.rawCommand = Utf8ToWide(node.target);
        if (p.rawCommand.empty()) {
            // Hedef yalnizca K8sManager::ExecCommand'den gelir (dogrulanmis, tirnakli).
            // Gorunen addan komut uydurmak "(konteyner)" ekli adlarda ve
            // Deployment'larda yanlis kaynaga gider.
            Toast(TrText(L"Cannot open terminal to this Kubernetes resource (not a kubectl exec target)", L"Bu Kubernetes kaynağına terminal açılamaz (kubectl exec hedefi değil)"));
            return false;
        }
        for (const wchar_t* pre : { L"kubectl.exe ", L"kubectl " }) {
            const size_t n = wcslen(pre);
            if (p.rawCommand.compare(0, n, pre) == 0) {
                p.rawCommand = ResolveTool(L"kubectl.exe") + L" " + p.rawCommand.substr(n);
                break;
            }
        }
    } else {
        p.rawCommand = Utf8ToWide(node.target);
        p.badge = L"SHELL";
        p.accent = theme::Ac();
    }

    p.name = Utf8ToWide(node.name); // The visible Hub name is the session's base name.
    // SSH disindaki her yerel sekme eklenen kubeconfig'leri gorur.
    const bool k8sEnv = ApplyK8sEnv(p);

    const FontMetrics& fm = m_r.Metrics();
    const int cols = std::max(8, (int)((m_lay.term.right - m_lay.term.left) / fm.cellW));
    const int rows = std::max(2, (int)((m_lay.term.bottom - m_lay.term.top) / fm.cellH));

    auto tab = std::make_shared<TerminalTab>();
    std::wstring err;
    if (!tab->Start(p, cols, rows, m_hwnd, WM_PTY_DATA, &err)) {
        m_error = err;
        SetView(View::Terminal);
        m_dirty = true;
        return false;
    }

    m_error.clear();
    m_tabs.push_back(tab);
    m_tabLayouts.push_back(std::make_unique<ft::PaneLayout>(tab));
    m_active = m_tabs.size() - 1;
    ClearSelection();
    ComputeLayout();
    SetView(View::Terminal);
    m_dirty = true;
    if (k8sEnv) Toast(std::wstring(TrText(L"Session started: ", L"Oturum başlatıldı: ")) + p.name + L"  |  " +
                      TrText(L"K8s environment loaded: ", L"K8s ortamı yüklendi: ") + K8sManager::Instance().KubeContextSummary());
    else        Toast(std::wstring(TrText(L"Session started: ", L"Oturum başlatıldı: ")) + p.name);
    SaveSession();
    return true;
}

void MainWindow::CloseTab(size_t index) {
    if (index >= m_tabs.size() || !m_tabs[index]) return;
    if (m_tabDragIndex >= 0) {
        EndTabDrag(false);
    }
    if (auto* db = m_tabs[index]->Database()) {
        if (db->busy) { db->closeRequested=true; db->Cancel(); Toast(TrText(L"Cancelling database operation before closing...",L"Kapatmadan önce veritabanı işlemi iptal ediliyor...")); return; }
        db->closeRequested=false;
        if (db->HasUnsaved() && MessageBoxW(m_hwnd, TrText(L"Close this connection? Unsaved SQL will be discarded and pending transactions rolled back.",L"Bağlantı kapatılsın mı? Kaydedilmemiş SQL silinecek, bekleyen işlemler geri alınacak."), L"FullTerminal", MB_OKCANCEL|MB_ICONQUESTION)!=IDOK) return;
        SaveDatabaseHistory();
        for(const auto& doc:db->documents)ForgetDatabaseAreas(doc);
    }
    if (index < m_tabLayouts.size() && m_tabLayouts[index]) {
        for (auto& t : m_tabLayouts[index]->GetAllTabs()) {
            if (t) t->Close();
        }
        m_tabLayouts.erase(m_tabLayouts.begin() + (ptrdiff_t)index);
    } else {
        if (m_tabs[index]) m_tabs[index]->Close();
    }
    m_tabs.erase(m_tabs.begin() + (ptrdiff_t)index);
    if (index < m_labelCache.size()) {
        m_labelCache.erase(m_labelCache.begin() + (ptrdiff_t)index);
    }
    // Aktifin SOLUNDAKI bir sekme kapatilinca aktif indeks kaymali,
    // yoksa sessizce baska bir oturuma gecilir.
    if (m_tabs.empty())                 m_active = 0;
    else if (index < m_active)          --m_active;
    else if (m_active >= m_tabs.size()) m_active = m_tabs.size() - 1;

    m_hoverTab = -1;
    m_hoverClose = -1;
    m_pressClose = -1;
    m_error.clear();
    if (!CanSplitOrBroadcast()) m_broadcastMode = false;
    ClearSelection();
    ComputeLayout();
    m_dirty = true;
    SaveSession();
}

void MainWindow::SelectTab(size_t index) {
    if (index >= m_tabs.size()) return;
    if (index != m_active) {
        m_ui.SetFocus(ID_NONE);
        ClearSelection();   // ayni sekmeye tik secimi silmesin
        m_error.clear();
    }
    m_active = index;
    if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
        m_tabs[m_active] = m_tabLayouts[m_active]->GetFocusedTab();
    }
    if (!CanSplitOrBroadcast()) m_broadcastMode = false;
    m_lastRevision = 0;
    // Yalnizca kaydirma penceresini duzeltir; genislikler m_active'den
    // bagimsiz oldugu icin gorunur bir sekme secilince serit oynamaz.
    ComputeLayout();
    m_dirty = true;
    SaveSession();
}

bool MainWindow::CanSplitOrBroadcast() const {
    if (m_view != View::Terminal) return false;
    if (m_active >= m_tabs.size() || !m_tabs[m_active]) return false;
    const auto* tab = m_tabs[m_active].get();
    return !tab->IsSftp() && !tab->IsDatabase();
}

void MainWindow::SplitActiveTab(ft::SplitDirection dir) {
    if (!CanSplitOrBroadcast()) return;
    if (m_active >= m_tabLayouts.size() || !m_tabLayouts[m_active] || !m_r.Ready()) return;

    ShellProfile p;
    Host sshHost;
    bool isSsh = false;
    std::wstring inheritedKube;
    if (auto* cur = Active()) {
        p = cur->profile();
        inheritedKube = cur->KubeconfigPath();
        if (!cur->GetSshHost().address.empty()) {
            sshHost = cur->GetSshHost();
            isSsh = true;
        }
    } else if (DefaultProfileIndex() < m_profiles.size()) {
        p = m_profiles[DefaultProfileIndex()];
    } else {
        return;
    }

    if (!isSsh && p.id.rfind(L"host:", 0) != 0) {
        K8sManager::Instance().RefreshIfChanged();
        const std::wstring resolvedKube = K8sManager::Instance().ResolveKubeconfigPath(inheritedKube);
        if (!resolvedKube.empty()) {
            p.env.erase(std::remove_if(p.env.begin(), p.env.end(), [](const auto& kv) {
                return _wcsicmp(kv.first.c_str(), L"KUBECONFIG") == 0 ||
                       _wcsicmp(kv.first.c_str(), L"WSLENV") == 0;
            }), p.env.end());
            const auto kenv = K8sManager::Instance().TerminalEnvForPath(resolvedKube, p.kind == ProfileKind::Wsl);
            p.env.insert(p.env.end(), kenv.begin(), kenv.end());
            inheritedKube = resolvedKube;
        } else {
            inheritedKube.clear();
            ApplyK8sEnv(p);
        }
    }

    const FontMetrics& fm = m_r.Metrics();
    const int cols = std::max(8, (int)((m_lay.term.right - m_lay.term.left) / (fm.cellW * 2)));
    const int rows = std::max(2, (int)((m_lay.term.bottom - m_lay.term.top) / (fm.cellH * 2)));

    auto newTab = std::make_shared<TerminalTab>();
    if (!inheritedKube.empty() && !isSsh) {
        newTab->SetKubeconfigPath(inheritedKube);
    }
    if (isSsh) {
        newTab->SetSshSession(sshHost);
    }
    std::wstring err;
    if (!newTab->Start(p, cols, rows, m_hwnd, WM_PTY_DATA, &err)) {
        m_error = err;
        m_dirty = true;
        return;
    }
    if (isSsh && sshHost.kind == AuthKind::Password && !sshHost.password.empty()) {
        newTab->SetAutoPassword(sshHost.password, TrimWs(sshHost.username), TrimWs(sshHost.address));
    }

    if (m_tabLayouts[m_active]->CustomTitle().empty()) {
        const std::wstring existingCustom = TabCustomTitle(m_active);
        if (!existingCustom.empty()) {
            m_tabLayouts[m_active]->SetCustomTitle(existingCustom);
        }
    }
    m_tabLayouts[m_active]->SplitActive(dir, newTab);
    m_tabs[m_active] = m_tabLayouts[m_active]->GetFocusedTab();

    SyncGridToArea();
    ComputeLayout();
    m_dirty = true;
    SaveSession();
    Toast(dir == ft::SplitDirection::Vertical ? TrText(L"Split pane vertical (Ctrl+Shift+D)", L"Panel dikey bolundu (Ctrl+Shift+D)")
                                              : TrText(L"Split pane horizontal (Ctrl+Shift+E)", L"Panel yatay bolundu (Ctrl+Shift+E)"));
}

void MainWindow::TogglePaneZoom() {
    if (!CanSplitOrBroadcast()) return;
    if (m_active >= m_tabLayouts.size() || !m_tabLayouts[m_active]) return;
    m_tabLayouts[m_active]->ToggleZoom();
    SyncGridToArea();
    m_dirty = true;
    Toast(m_tabLayouts[m_active]->IsZoomed() ? TrText(L"Pane zoomed (Ctrl+Shift+Z)", L"Panel tam ekran (Zoom: Ctrl+Shift+Z)")
                                            : TrText(L"Pane normal view", L"Panel normal gorunume dondu"));
}

void MainWindow::CloseActivePaneOrTab() {
    if (m_active >= m_tabLayouts.size() || !m_tabLayouts[m_active]) {
        if (m_active < m_tabs.size()) CloseTab(m_active);
        return;
    }
    auto& layout = m_tabLayouts[m_active];
    if (layout->PaneCount() > 1) {
        if (auto focused = layout->GetFocusedTab()) {
            focused->Close();
        }
        layout->CloseActive();
        m_tabs[m_active] = layout->GetFocusedTab();
        SyncGridToArea();
        ComputeLayout();
        m_dirty = true;
        SaveSession();
        Toast(TrText(L"Pane closed", L"Panel kapatildi"));
    } else {
        CloseTab(m_active);
        Toast(TrText(L"Tab closed", L"Sekme kapatildi"));
    }
}


void MainWindow::CyclePaneFocus(bool forward) {
    if (m_active >= m_tabLayouts.size() || !m_tabLayouts[m_active]) return;
    m_tabLayouts[m_active]->CycleFocus(forward);
    m_tabs[m_active] = m_tabLayouts[m_active]->GetFocusedTab();
    m_dirty = true;
}

D2D1_RECT_F MainWindow::GetFocusedPaneArea() const {
    if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active] &&
        m_tabLayouts[m_active]->PaneCount() > 1 && !m_tabLayouts[m_active]->IsZoomed()) {
        auto panes = const_cast<ft::PaneLayout*>(m_tabLayouts[m_active].get())->ComputeLayout(m_lay.term);
        uint32_t fId = m_tabLayouts[m_active]->GetFocusedPaneId();
        for (const auto& p : panes) {
            if (p.id == fId) return p.area;
        }
    }
    return m_lay.term;
}

void MainWindow::ShowProfileMenu(POINT screenPt) {
    m_profiles = DiscoverShellProfiles();
    enum ActionKind {
        ActNone,
        ActProfile,
        ActSsh,
        ActSftpEmpty,
        ActSftpHost,
        ActK8s,
        ActDocker,
        ActHub, ActDatabases
    };
    struct ActionItem {
        ActionKind kind = ActNone;
        size_t index = 0;
    };

    std::vector<std::wstring> items;
    std::vector<ActionItem> actions;

    auto add = [&](const std::wstring& label, ActionKind k, size_t idx = 0) {
        items.push_back(label);
        actions.push_back({ k, idx });
    };

    // 1. Yerel Kabuk Profilleri
    for (size_t i = 0; i < m_profiles.size(); ++i) {
        std::wstring label = m_profiles[i].name;
        if (m_profiles[i].kind == ProfileKind::Wsl && m_profiles[i].wslDefault) label += L"  " + std::wstring(Tr(Msg::DefaultTag));
        add(label, ActProfile, i);
    }

    // 2. Kayıtlı SSH Sunucuları
    const auto& hosts = m_inv.hosts();
    if (!hosts.empty()) {
        add(L"---", ActNone);
        for (size_t i = 0; i < hosts.size(); ++i) {
            add(L"🌐  SSH: " + hosts[i].Display(), ActSsh, i);
        }
    }

    // 3. SFTP Gezgini Seçenekleri
    add(L"---", ActNone);
    add(Tr(Msg::MenuNewSftpExplorer), ActSftpEmpty);
    for (size_t i = 0; i < hosts.size(); ++i) {
        add(L"📂  SFTP: " + hosts[i].Display(), ActSftpHost, i);
    }

    // 4. Docker Konteynerleri
    std::vector<ConnectionNode> dockerNodes;
    for (const auto& nd : m_hubNodes) {
        if (nd.type == NodeType::DockerContainer) {
            dockerNodes.push_back(nd);
        }
    }
    if (!dockerNodes.empty()) {
        add(L"---", ActNone);
        for (size_t i = 0; i < dockerNodes.size(); ++i) {
            add(L"🐳  Docker: " + Utf8ToWide(dockerNodes[i].name), ActDocker, i);
        }
    }

    // 5. Kubernetes Kubeconfig Terminali
    K8sManager::Instance().RefreshIfChanged();
    if (K8sManager::Instance().KubeconfigCount() > 0) {
        add(L"---", ActNone);
        const std::wstring ctx = K8sManager::Instance().KubeContextSummary();
        add(L"☸️  Kubernetes Shell" + (ctx.empty() ? std::wstring() : (L" (" + ctx + L")")), ActK8s, 0);
    }

    // 6. Sistemler & Hub
    add(L"---", ActNone);
    add(Tr(Msg::MenuOpenHub), ActHub);
    add(TrText(L"Databases / SQL",L"Veritabanları / SQL"), ActDatabases);

    const int sel = ShowListMenu(screenPt, items);
    if (sel >= 0 && (size_t)sel < actions.size()) {
        const auto& act = actions[sel];
        switch (act.kind) {
        case ActProfile:
            NewTab(act.index);
            break;
        case ActSsh:
            if (act.index < hosts.size()) {
                ConnectHost(hosts[act.index]);
            }
            break;
        case ActSftpEmpty:
            NewSftpTab(nullptr);
            break;
        case ActSftpHost:
            if (act.index < hosts.size()) {
                NewSftpTab(&hosts[act.index]);
            }
            break;
        case ActK8s:
            NewK8sTab();
            break;
        case ActDocker:
            if (act.index < dockerNodes.size()) {
                LaunchNode(dockerNodes[act.index]);
            }
            break;
        case ActDatabases: SetView(View::Databases); break;
        case ActHub:
            SetView(View::Hosts);
            break;
        default:
            break;
        }
    }
}

int MainWindow::ShowListMenu(POINT screenPt, const std::vector<std::wstring>& items) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return -1;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i] == L"---") {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        } else {
            AppendMenuW(menu, MF_STRING, (UINT_PTR)(i + 1), items[i].c_str());
        }
    }
    const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                          screenPt.x, screenPt.y, m_hwnd, nullptr);
    DestroyMenu(menu);
    m_dirty = true;
    return cmd > 0 ? cmd - 1 : -1;
}

void MainWindow::ShowTerminalContextMenu(POINT screenPt) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    const bool hasLayout = (m_active < m_tabLayouts.size() && m_tabLayouts[m_active]);
    const bool isMultiPane = hasLayout && m_tabLayouts[m_active]->PaneCount() > 1;
    const bool isZoomed = hasLayout && m_tabLayouts[m_active]->IsZoomed();
    const bool hasSelection = m_sel.active;

    enum CtxCmd {
        CmdSplitV = 101,
        CmdSplitH,
        CmdBroadcast,
        CmdZoom,
        CmdClosePane,
        CmdCopy,
        CmdPaste,
        CmdClear,
        CmdFleet
    };

    const std::wstring splitVMenu = L"◫  " + std::wstring(Tr(Msg::ActionSplitV)) + L"\tCtrl+Shift+D";
    const std::wstring splitHMenu = L"⬒  " + std::wstring(Tr(Msg::ActionSplitH)) + L"\tCtrl+Shift+E";
    const std::wstring bcastMenu = m_broadcastMode
        ? (L"✔  📡 " + std::wstring(Tr(Msg::ToolbarBroadcast)) + L" (ON)\tCtrl+Shift+I")
        : (L"📡 " + std::wstring(Tr(Msg::ToolbarBroadcast)) + L" (OFF)\tCtrl+Shift+I");
    AppendMenuW(menu, MF_STRING, CmdSplitV, splitVMenu.c_str());
    AppendMenuW(menu, MF_STRING, CmdSplitH, splitHMenu.c_str());
    AppendMenuW(menu, MF_STRING | (m_broadcastMode ? MF_CHECKED : 0), CmdBroadcast, bcastMenu.c_str());

    if (isMultiPane) {
        const std::wstring zoomLabel = isZoomed
            ? (std::wstring(Tr(Msg::MenuZoomOut)) + L"\tCtrl+Shift+Z")
            : (std::wstring(Tr(Msg::MenuZoomIn)) + L"\tCtrl+Shift+Z");
        const std::wstring closePaneLabel = std::wstring(Tr(Msg::MenuCloseActivePane)) + L"\tCtrl+Shift+W";
        AppendMenuW(menu, MF_STRING | (isZoomed ? MF_CHECKED : 0), CmdZoom, zoomLabel.c_str());
        AppendMenuW(menu, MF_STRING, CmdClosePane, closePaneLabel.c_str());
    } else {
        const std::wstring closeTabLabel = std::wstring(Tr(Msg::MenuCloseActiveTab)) + L"\tCtrl+Shift+W";
        AppendMenuW(menu, MF_STRING, CmdClosePane, closeTabLabel.c_str());
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const std::wstring copyLabel = std::wstring(Tr(Msg::MenuCopy)) + L"\tCtrl+Shift+C";
    const std::wstring pasteLabel = std::wstring(Tr(Msg::MenuPaste)) + L"\tCtrl+Shift+V";
    const std::wstring clearLabel = Tr(Msg::MenuClearTerminal);
    AppendMenuW(menu, MF_STRING | (hasSelection ? 0 : MF_GRAYED), CmdCopy, copyLabel.c_str());
    AppendMenuW(menu, MF_STRING, CmdPaste, pasteLabel.c_str());
    AppendMenuW(menu, MF_STRING, CmdClear, clearLabel.c_str());

    // Snippets & Kubernetes YAML alt menüsü
    HMENU snipMenu = CreatePopupMenu();
    const auto& allSnippets = m_snippets.AllSnippets();
    std::map<std::wstring, HMENU> catMenus;

    for (size_t i = 0; i < allSnippets.size(); ++i) {
        const auto& snp = allSnippets[i];
        std::wstring cat = snp.category.empty() ? std::wstring(Tr(Msg::CustomColors)) : snp.category;
        if (snp.isYaml) cat = Tr(Msg::MenuSnippetsK8s);
        if (catMenus.find(cat) == catMenus.end()) {
            catMenus[cat] = CreatePopupMenu();
        }
        HMENU targetMenu = catMenus[cat];
        UINT_PTR cmdBase = 5000 + i * 2;
        if (snp.isYaml) {
            HMENU itemSub = CreatePopupMenu();
            const std::wstring applyLabel = Tr(Msg::MenuApplyYaml);
            const std::wstring exportLabel = Tr(Msg::MenuExportYaml);
            AppendMenuW(itemSub, MF_STRING, cmdBase, applyLabel.c_str());
            AppendMenuW(itemSub, MF_STRING, cmdBase + 1, exportLabel.c_str());
            AppendMenuW(targetMenu, MF_POPUP, (UINT_PTR)itemSub, snp.title.c_str());
        } else {
            AppendMenuW(targetMenu, MF_STRING, cmdBase, snp.title.c_str());
        }
    }

    if (!catMenus.empty()) {
        for (const auto& [catName, hSub] : catMenus) {
            AppendMenuW(snipMenu, MF_POPUP, (UINT_PTR)hSub, catName.c_str());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        const std::wstring snipMenuTitle = Tr(Msg::MenuSnippetsK8s);
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)snipMenu, snipMenuTitle.c_str());
    } else {
        DestroyMenu(snipMenu);
    }

    // Kubernetes Kubeconfig alt menüsü (yerel terminaller için anlık export & küme değişimi)
    K8sManager::Instance().RefreshIfChanged();
    const auto& k8sConfigs = K8sManager::Instance().Kubeconfigs();
    const bool isLocalTerm = Active() && !Active()->IsSftp() && !Active()->IsDatabase() &&
                             Active()->GetSshHost().address.empty() &&
                             Active()->profile().id.rfind(L"host:", 0) != 0;
    std::wstring activeTabKube;
    if (isLocalTerm) {
        activeTabKube = K8sManager::Instance().ResolveKubeconfigPath(Active()->KubeconfigPath());
        if (activeTabKube.empty() && !k8sConfigs.empty() && m_cfg.k8sAutoEnv) {
            activeTabKube = k8sConfigs[0].path;
        }
        HMENU k8sMenu = CreatePopupMenu();
        const std::wstring addYamlLbl = TrText(L"+ Add YAML / Kubeconfig File...", L"+ YAML / Kubeconfig Dosyası Ekle...");
        if (!k8sConfigs.empty()) {
            const std::wstring expActiveLbl = TrText(L"📤 Export Active KUBECONFIG Here", L"📤 Aktif KUBECONFIG'i Bu Terminale Export Et");
            AppendMenuW(k8sMenu, MF_STRING, 4000, expActiveLbl.c_str());
            AppendMenuW(k8sMenu, MF_SEPARATOR, 0, nullptr);
            for (size_t ki = 0; ki < k8sConfigs.size(); ++ki) {
                const auto& kc = k8sConfigs[ki];
                std::wstring fname = std::filesystem::path(kc.path).filename().wstring();
                std::wstring curCtx = kc.currentContext.empty() ? L"default" : Utf8ToWide(kc.currentContext);
                std::wstring itemLbl = fname + L"  [" + curCtx + L"]";
                const bool checked = !activeTabKube.empty()
                    ? (_wcsicmp(kc.path.c_str(), activeTabKube.c_str()) == 0)
                    : (ki == 0);
                AppendMenuW(k8sMenu, MF_STRING | (checked ? MF_CHECKED : 0), 4100 + ki, MenuEscape(itemLbl).c_str());
            }
            AppendMenuW(k8sMenu, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(k8sMenu, MF_STRING, 4001, addYamlLbl.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)k8sMenu, L"☸️ Kubernetes (KUBECONFIG)");
    }

    SetForegroundWindow(m_hwnd);
    const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                          screenPt.x, screenPt.y, m_hwnd, nullptr);
    DestroyMenu(menu);

    if (cmd == 4000) {
        const std::wstring target = !activeTabKube.empty() ? activeTabKube : K8sManager::Instance().KubeconfigEnvValue(false);
        const size_t n = ExportKubeconfigToTerminals(true, false, target);
        if (n > 0) {
            Toast(std::wstring(TrText(L"KUBECONFIG exported: ", L"KUBECONFIG terminale aktarıldı: ")) +
                  K8sManager::Instance().KubeContextSummaryForPath(target));
        } else {
            Toast(TrText(L"Cannot export while alternate screen (vim/htop) is active",
                         L"Tam ekran uygulama (vim/htop) açıkken export yapılamaz"));
        }
        return;
    }
    if (cmd == 4001) {
        ImportYamlViaDialog();
        return;
    }
    if (cmd >= 4100 && cmd < 5000) {
        const size_t ki = (size_t)(cmd - 4100);
        if (ki < k8sConfigs.size()) {
            const std::wstring chosenPath = k8sConfigs[ki].path;
            K8sManager::Instance().SetActiveKubeconfig(ki);
            const size_t n = ExportKubeconfigToTerminals(true, false, chosenPath);
            const std::wstring ctx = K8sManager::Instance().KubeContextSummaryForPath(chosenPath);
            Toast((n > 0 ? TrText(L"Active cluster exported: ", L"Aktif küme terminale export edildi: ")
                         : TrText(L"Active cluster selected: ", L"Aktif küme seçildi: ")) + ctx);
            m_dirty = true;
        }
        return;
    }

    if (cmd >= 5000) {
        size_t snpIdx = (size_t)(cmd - 5000) / 2;
        int subCmd = (cmd - 5000) % 2;
        if (snpIdx < allSnippets.size()) {
            const auto& snp = allSnippets[snpIdx];
            if (subCmd == 1 && snp.isYaml) {
                std::wstring outPath;
                if (m_snippets.ExportYaml(snp, m_dataDir + FT_PATH_SEP L"k8s", outPath)) {
                    Toast(std::wstring(TrText(L"YAML exported: ", L"YAML dışa aktarıldı: ")) + outPath);
                } else {
                    Toast(TrText(L"YAML export failed", L"YAML aktarımı başarısız"));
                }
            } else {
                std::string toSend;
                if (snp.isYaml) {
                    toSend = "cat << 'EOF' | kubectl apply -f -\n" + WideToUtf8(snp.yamlContent) + "\nEOF\n";
                } else {
                    toSend = WideToUtf8(snp.command) + "\n";
                }
                if (m_broadcastMode) {
                    BroadcastInput(toSend);
                } else if (auto* t = Active()) {
                    t->Write(toSend);
                }
                Toast(std::wstring(TrText(L"Command sent to terminal: ", L"Komut terminale gönderildi: ")) + snp.title);
            }
        }
        return;
    }

    switch (cmd) {
    case CmdSplitV:
        SplitActiveTab(ft::SplitDirection::Vertical);
        break;
    case CmdSplitH:
        SplitActiveTab(ft::SplitDirection::Horizontal);
        break;
    case CmdBroadcast:
        ToggleBroadcastMode();
        break;
    case CmdZoom:
        TogglePaneZoom();
        break;
    case CmdClosePane:
        CloseActivePaneOrTab();
        break;
    case CmdCopy:
        CopySelection();
        break;
    case CmdPaste:
        PasteClipboard();
        break;
    case CmdClear:
        if (auto* t = Active()) {
            t->screen().Clear();
            m_dirty = true;
        }
        break;
    default:
        break;
    }
}


void MainWindow::StartRenameTab(size_t tabIdx) {
    if (tabIdx >= m_tabs.size() || !m_tabs[tabIdx]) return;
    m_renamingTab = true;
    m_renameTabIdx = tabIdx;
    const std::wstring ct = TabCustomTitle(tabIdx);
    m_renameTabText = ct.empty() ? TabTitle(tabIdx) : ct;
    m_ui.SetFocus(ID_TAB_RENAME);
    m_ui.SelectAll();
    m_in.clicked = false;
    m_in.px = m_in.py = -1.0f;
    m_dirty = true;
}

void MainWindow::ShowTabContextMenu(size_t tabIdx, POINT screenPt) {
    if (tabIdx >= m_tabs.size() || !m_tabs[tabIdx]) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    enum TabCmd {
        CmdRename = 201,
        CmdCopyTitle,
        CmdResetTitle,
        CmdClose,
        CmdCloseOthers,
        CmdCloseRight
    };

    AppendMenuW(menu, MF_STRING, CmdRename, Tr(Msg::MenuRenameTab));
    AppendMenuW(menu, MF_STRING, CmdCopyTitle, Tr(Msg::MenuCopyTabTitle));
    if (!TabCustomTitle(tabIdx).empty()) {
        AppendMenuW(menu, MF_STRING, CmdResetTitle, Tr(Msg::MenuResetTabTitle));
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const std::wstring closeText = L"✕  " + std::wstring(Tr(Msg::ActionCloseTab));
    AppendMenuW(menu, MF_STRING, CmdClose, closeText.c_str());
    if (m_tabs.size() > 1) {
        AppendMenuW(menu, MF_STRING, CmdCloseOthers, Tr(Msg::MenuCloseOtherTabs));
        if (tabIdx + 1 < m_tabs.size()) {
            AppendMenuW(menu, MF_STRING, CmdCloseRight, Tr(Msg::MenuCloseRightTabs));
        }
    }

    SetForegroundWindow(m_hwnd);
    const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                          screenPt.x, screenPt.y, m_hwnd, nullptr);
    DestroyMenu(menu);

    switch (cmd) {
    case CmdRename:
        StartRenameTab(tabIdx);
        break;
    case CmdCopyTitle:
        ClipboardSetText(m_hwnd, TabTitle(tabIdx));
        Toast(Tr(Msg::ToastCopied));
        break;
    case CmdResetTitle:
        SetTabCustomTitle(tabIdx, L"");
        SaveSession();
        Toast(Tr(Msg::ToastTabReset));
        m_dirty = true;
        break;
    case CmdClose:
        CloseTab(tabIdx);
        break;
    case CmdCloseOthers: {
        auto keepTab = m_tabs[tabIdx];
        auto keepLayout = (tabIdx < m_tabLayouts.size()) ? std::move(m_tabLayouts[tabIdx]) : nullptr;
        m_tabs.clear();
        m_tabLayouts.clear();
        m_tabs.push_back(keepTab);
        if (keepLayout) m_tabLayouts.push_back(std::move(keepLayout));
        else {
            m_tabLayouts.push_back(std::make_unique<PaneLayout>(keepTab));
        }
        SelectTab(0);
        ComputeLayout();
        m_dirty = true;
        break;
    }
    case CmdCloseRight: {
        while (m_tabs.size() > tabIdx + 1) {
            CloseTab(m_tabs.size() - 1);
        }
        break;
    }
    default:
        break;
    }
}

void MainWindow::OpenRemoteFile(const std::wstring& remoteFileName, bool link) {
    SftpController* sftp = m_sftp.get();
    if (m_view == View::Terminal && Active() && Active()->IsSftp()) {
        sftp = Active()->Sftp();
    }
    if (!sftp || !sftp->RemoteFs() || sftp->RemoteState() != SftpConnectionState::Connected) {
        Toast(Tr(Msg::ToastNotConnected));
        return;
    }
    wchar_t tempDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring destDir = std::wstring(tempDir) + L"FullTerminal_preview";
    CreateDirectoryW(destDir.c_str(), nullptr);
    std::wstring destFile = destDir + FT_PATH_SEP + remoteFileName;

    std::wstring error;
    if (link) {
        if (!sftp->OpenRemoteLink(remoteFileName, destFile, &error)) Toast(error);
        return;
    }
    Toast(std::wstring(TrText(L"Downloading and opening file: ", L"Dosya indiriliyor ve açılıyor: ")) + remoteFileName);
    if (!sftp->PreviewFile(remoteFileName, destFile, &error)) Toast(error);
}

std::wstring MainWindow::SftpItemAtPoint(SftpController* ctrl, bool remote, int x, int y) const {
    if (!ctrl) return {};
    const auto& path = remote ? ctrl->RemotePath() : ctrl->LocalPath();
    for (const auto& row : m_sftpHitRows)
        if (row.controller == ctrl && row.remote == remote && row.path == path && HitRect(row.rect, x, y)) return row.name;
    return {};
}

void MainWindow::ShowSftpContextMenu(POINT screenPt, int clientX, int clientY) {
    SftpController* sftp = m_sftp.get();
    D2D1_RECT_F sftpArea = m_lay.main;
    if (m_view == View::Terminal && Active() && Active()->IsSftp()) {
        sftp = Active()->Sftp();
        sftpArea = m_lay.term;
        if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active])
            for (const auto& pane : m_tabLayouts[m_active]->ComputeLayout(m_lay.term))
                if (pane.tab.get() == Active()) { sftpArea = pane.area; break; }
    }
    if (!sftp) return;
    const float mid = std::floor((sftpArea.left + sftpArea.right) * 0.5f);
    const bool isRemote = (clientX >= mid);

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    enum SftpCmd {
        CmdOpen = 301,
        CmdTransfer,     // Yükle veya İndir
        CmdUploadExternal,
        CmdRename,
        CmdDelete,
        CmdCopyPath,
        CmdNewFile,
        CmdNewFolder,
        CmdRefresh
    };

    const std::wstring selItem = SftpItemAtPoint(sftp, isRemote, clientX, clientY);
    m_sftpFocusRemote = isRemote;
    (isRemote ? m_sftpSelRemote : m_sftpSelLocal) = selItem;
    m_dirty = true;
    const auto items = isRemote ? sftp->RemoteItems() : sftp->LocalItems();
    const auto selected = std::find_if(items.begin(), items.end(), [&](const auto& item) { return item.name == selItem; });
    const bool hasSel = selected != items.end() && selItem != L"..";
    const bool isDirectory = hasSel && selected->isDir;

    if (hasSel) {
        const std::wstring openLabel = std::wstring(Tr(Msg::SftpMenuOpen));
        AppendMenuW(menu, MF_STRING, CmdOpen, openLabel.c_str());
        if (isRemote) {
            const std::wstring dlLabel = std::wstring(Tr(Msg::SftpMenuDownload));
            AppendMenuW(menu, MF_STRING, CmdTransfer, dlLabel.c_str());
        } else {
            const bool canUpload = sftp->RemoteState() == SftpConnectionState::Connected;
            const std::wstring upLabel = std::wstring(Tr(Msg::SftpMenuUpload));
            AppendMenuW(menu, MF_STRING | (canUpload ? 0 : MF_GRAYED), CmdTransfer, upLabel.c_str());
        }
        const std::wstring renLabel = std::wstring(Tr(Msg::SftpMenuRename));
        const std::wstring delLabel = std::wstring(Tr(Msg::SftpMenuDelete));
        const std::wstring cpLabel = std::wstring(Tr(Msg::SftpMenuCopyPath));
        AppendMenuW(menu, MF_STRING, CmdRename, renLabel.c_str());
        AppendMenuW(menu, MF_STRING, CmdDelete, delLabel.c_str());
        AppendMenuW(menu, MF_STRING, CmdCopyPath, cpLabel.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    const std::wstring newFileLabel = std::wstring(TrText(L"📄  New File...", L"📄  Yeni Dosya..."));
    const std::wstring newFolderLabel = std::wstring(Tr(Msg::SftpMenuNewFolder));
    const std::wstring refreshLabel = std::wstring(Tr(Msg::SftpMenuRefresh));
    if (isRemote && sftp->RemoteState() == SftpConnectionState::Connected) {
        const std::wstring extUpLabel = std::wstring(TrText(L"Upload External Files...", L"Dışarıdan Dosya Yükle..."));
        AppendMenuW(menu, MF_STRING | (sftp->Busy() ? MF_GRAYED : 0), CmdUploadExternal, extUpLabel.c_str());
    }
    const bool canCreateHere = !isRemote || (sftp->RemoteState() == SftpConnectionState::Connected && !sftp->Busy());
    AppendMenuW(menu, MF_STRING | (canCreateHere ? 0 : MF_GRAYED), CmdNewFile, newFileLabel.c_str());
    AppendMenuW(menu, MF_STRING | (canCreateHere ? 0 : MF_GRAYED), CmdNewFolder, newFolderLabel.c_str());
    AppendMenuW(menu, MF_STRING, CmdRefresh, refreshLabel.c_str());

    SetForegroundWindow(m_hwnd);
    const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                          screenPt.x, screenPt.y, m_hwnd, nullptr);
    DestroyMenu(menu);

    switch (cmd) {
    case CmdOpen:
        if (isRemote) {
            OpenRemoteEntry(sftp, *selected);
        } else if (isDirectory) {
            sftp->LocalNavigateDown(selItem);
        } else {
            std::wstring fullPath = sftp->LocalPath();
            if (!fullPath.empty() && fullPath.back() != L'\\' && fullPath.back() != L'/') fullPath += FT_PATH_SEP;
            fullPath += selItem;
            ShellExecuteW(nullptr, L"open", fullPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        break;
    case CmdTransfer:
        RunSftpRequest({ isRemote ? SftpAction::Download : SftpAction::Upload, sftp, isRemote, selItem });
        break;
    case CmdUploadExternal:
        PickAndUploadExternalFiles(sftp);
        break;
    case CmdRename:
        m_sftpRenamePrompt = true;
        m_sftpRenameIsRemote = isRemote;
        m_sftpRenameOld = selItem;
        m_sftpRenameNew = selItem;
        m_ui.SetFocus(ID_SFTP_RENAME);
        m_in.clicked = false;
        m_in.px = m_in.py = -1.0f;
        m_dirty = true;
        break;
    case CmdDelete:
        RunSftpRequest({ SftpAction::Delete, sftp, isRemote, selItem });
        break;
    case CmdCopyPath: {
        std::wstring p;
        if (isRemote) {
            const std::wstring base = sftp->RemotePath();
            p = (base.empty() || base == L"/") ? (L"/" + selItem) : (base + L"/" + selItem);
        } else {
            std::wstring base = sftp->LocalPath();
            if (!base.empty() && base.back() != L'\\' && base.back() != L'/') base += FT_PATH_SEP;
            p = base + selItem;
        }
        ClipboardSetText(m_hwnd, p);
        Toast(std::wstring(TrText(L"Path copied: ", L"Yol kopyalandı: ")) + selItem);
        break;
    }
    case CmdNewFile:
        m_sftpNewFilePrompt = true;
        m_sftpNewFileIsRemote = isRemote;
        m_sftpNewFileName.clear();
        m_ui.SetFocus(ID_SFTP_NEW_FILE);
        m_in.clicked = false;
        m_in.px = m_in.py = -1.0f;
        m_dirty = true;
        break;
    case CmdNewFolder:
        m_sftpNewFolderPrompt = true;
        m_sftpNewFolderIsRemote = isRemote;
        m_sftpNewFolderName.clear();
        m_ui.SetFocus(ID_SFTP_NEW_FOLDER);
        m_in.clicked = false;
        m_in.px = m_in.py = -1.0f;
        m_dirty = true;
        break;
    case CmdRefresh:
        if (isRemote) sftp->RefreshRemote();
        else sftp->RefreshLocal();
        break;
    default:
        break;
    }
}

bool MainWindow::HandleSftpKey(WPARAM vk, bool ctrl, bool shift) {
    (void)shift;
    SftpController* sftp = nullptr;
    if (m_view == View::Sftp) {
        sftp = m_sftp.get();
    } else if (m_view == View::Terminal && Active() && Active()->IsSftp()) {
        sftp = Active()->Sftp();
    }
    if (!sftp) return false;

    if (m_sftpNewFilePrompt) {
        if (vk == VK_ESCAPE) {
            m_sftpNewFilePrompt = false;
            m_ui.SetFocus(ID_NONE);
            m_dirty = true;
            return true;
        }
        if (vk == VK_RETURN) {
            if (!m_in.chars.empty()) Render();
            if (!m_sftpNewFileName.empty()) {
                std::wstring err;
                const std::wstring createdName = m_sftpNewFileName;
                const bool ok = m_sftpNewFileIsRemote
                    ? sftp->CreateRemoteFile(createdName, &err)
                    : sftp->CreateLocalFile(createdName, &err);
                if (!ok && !err.empty()) Toast(err);
                else if (ok) (m_sftpNewFileIsRemote ? m_sftpSelRemote : m_sftpSelLocal) = createdName;
                m_sftpNewFilePrompt = false;
                m_sftpNewFileName.clear();
                m_ui.SetFocus(ID_NONE);
                m_dirty = true;
                return true;
            }
        }
        return false;
    }

    if (m_sftpNewFolderPrompt) {
        if (vk == VK_ESCAPE) {
            m_sftpNewFolderPrompt = false;
            m_ui.SetFocus(ID_NONE);
            m_dirty = true;
            return true;
        }
        if (vk == VK_RETURN) {
            if (!m_in.chars.empty()) Render();
            if (!m_sftpNewFolderName.empty()) {
                std::wstring err;
                const std::wstring createdName = m_sftpNewFolderName;
                const bool ok = m_sftpNewFolderIsRemote
                    ? sftp->CreateRemoteFolder(createdName, &err)
                    : sftp->CreateLocalFolder(createdName, &err);
                if (!ok && !err.empty()) Toast(err);
                else if (ok) (m_sftpNewFolderIsRemote ? m_sftpSelRemote : m_sftpSelLocal) = createdName;
                m_sftpNewFolderPrompt = false;
                m_sftpNewFolderName.clear();
                m_ui.SetFocus(ID_NONE);
                m_dirty = true;
                return true;
            }
        }
        return false;
    }

    if (m_sftpRenamePrompt) {
        if (vk == VK_ESCAPE) {
            m_sftpRenamePrompt = false;
            m_ui.SetFocus(ID_NONE);
            m_dirty = true;
            return true;
        }
        if (vk == VK_RETURN) {
            if (!m_in.chars.empty()) Render();
            if (!m_sftpRenameNew.empty()) {
                std::wstring err;
                const bool ok = m_sftpRenameIsRemote
                    ? sftp->RenameRemoteItem(m_sftpRenameOld, m_sftpRenameNew, &err)
                    : sftp->RenameLocalItem(m_sftpRenameOld, m_sftpRenameNew, &err);
                if (!ok && !err.empty()) Toast(err);
                m_sftpRenamePrompt = false;
                m_sftpRenameOld.clear();
                m_sftpRenameNew.clear();
                m_ui.SetFocus(ID_NONE);
                m_dirty = true;
                return true;
            }
        }
        return false;
    }

    if (m_ui.Focus() != ID_NONE || m_renamingTab || ctrl) return false;

    const bool remoteConnected = (sftp->RemoteState() == SftpConnectionState::Connected && !m_sftpSelectingHost);
    const bool remote = m_sftpFocusRemote && remoteConnected;

    if (vk == VK_TAB && remoteConnected) {
        m_sftpFocusRemote = !m_sftpFocusRemote;
        m_dirty = true;
        return true;
    }
    if (vk == VK_F5) {
        if (remote) sftp->RefreshRemote();
        else sftp->RefreshLocal();
        m_dirty = true;
        return true;
    }
    if (vk == VK_BACK) {
        if (remote) {
            if (!sftp->Busy()) { sftp->RemoteNavigateUp(); m_sftpRemoteScroll = 0.0f; }
        } else {
            sftp->LocalNavigateUp();
            m_sftpLocalScroll = 0.0f;
        }
        m_dirty = true;
        return true;
    }

    const auto& items = remote ? sftp->GetFilteredRemote(m_sftpRemoteFilter)
                               : sftp->GetFilteredLocal(m_sftpLocalFilter);
    if (items.empty()) return false;

    std::wstring& sel = remote ? m_sftpSelRemote : m_sftpSelLocal;
    auto it = std::find_if(items.begin(), items.end(), [&](const FileItem& fi) { return fi.name == sel; });

    if (vk == VK_DOWN || vk == VK_UP || vk == VK_NEXT || vk == VK_PRIOR || vk == VK_HOME || vk == VK_END) {
        const int last = (int)items.size() - 1, page = std::max(1, m_sftpPageRows - 1);
        int row = it == items.end() ? -1 : (int)(it - items.begin());
        switch (vk) {
        case VK_DOWN:  row = row + 1; break;
        case VK_UP:    row = row < 0 ? last : row - 1; break;
        case VK_NEXT:  row = std::max(row, 0) + page; break;
        case VK_PRIOR: row = row - page; break;
        case VK_HOME:  row = 0; break;
        default:       row = last; break;
        }
        sel = items[(size_t)std::clamp(row, 0, last)].name;
        m_sftpFollowSelection = true;
        m_dirty = true;
        return true;
    }
    if (vk == VK_RETURN && it != items.end()) {
        if (remote) {
            if (!sftp->Busy()) OpenRemoteEntry(sftp, *it);
        } else if (it->isDir) {
            if (it->name == L"..") sftp->LocalNavigateUp();
            else sftp->LocalNavigateDown(it->name);
            m_sftpLocalScroll = 0.0f;
        } else {
            std::wstring fullPath = sftp->LocalPath();
            if (!fullPath.empty() && fullPath.back() != L'\\' && fullPath.back() != L'/') fullPath += FT_PATH_SEP;
            fullPath += it->name;
            ShellExecuteW(nullptr, L"open", fullPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        m_dirty = true;
        return true;
    }
    if (vk == VK_F2 && it != items.end() && it->name != L"..") {
        m_sftpRenamePrompt = true;
        m_sftpRenameIsRemote = remote;
        m_sftpRenameOld = it->name;
        m_sftpRenameNew = it->name;
        m_ui.SetFocus(ID_SFTP_RENAME);
        m_dirty = true;
        return true;
    }
    if (vk == VK_DELETE && it != items.end() && it->name != L"..") {
        if (!remote || !sftp->Busy()) RunSftpRequest({ SftpAction::Delete, sftp, remote, it->name });
        return true;
    }
    return false;
}

bool MainWindow::IsLiveSftpController(const SftpController* sftp) const {
    if (!sftp) return false;
    if (sftp == m_sftp.get()) return true;
    for (const auto& layout : m_tabLayouts) {
        if (!layout) continue;
        for (const auto& tab : layout->GetAllTabs()) {
            if (tab && tab->Sftp() == sftp) return true;
        }
    }
    return false;
}

void MainWindow::PickAndUploadExternalFiles(SftpController* sftp) {
    if (!IsLiveSftpController(sftp) || sftp->RemoteState() != SftpConnectionState::Connected) {
        Toast(Tr(Msg::ToastNotConnected));
        return;
    }
    if (sftp->Busy()) {
        Toast(TrText(L"Please wait for the current SFTP operation to finish.",
                     L"Lütfen devam eden SFTP işleminin bitmesini bekleyin."));
        return;
    }

    std::vector<wchar_t> fileBuf(65536, 0);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
    const std::wstring dlgTitle = TrText(L"Select Files to Upload to Server", L"Sunucuya Yüklenecek Dosyaları Seçin");
    ofn.lpstrTitle = dlgTitle.c_str();
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (!GetOpenFileNameW(&ofn)) return;

    fileBuf.back() = L'\0';
    if (fileBuf.size() >= 2) fileBuf[fileBuf.size() - 2] = L'\0';
    std::vector<std::wstring> selected;
    const wchar_t* const bufEnd = fileBuf.data() + fileBuf.size();
    const wchar_t* p = fileBuf.data();
    if (p >= bufEnd) return;
    std::wstring first(p, wcsnlen(p, static_cast<size_t>(bufEnd - p)));
    if (first.empty()) return;

    p += first.size() + 1;
    if (p >= bufEnd || *p == L'\0') {
        selected.push_back(std::move(first));
    } else {
        std::wstring dir = std::move(first);
        if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += FT_PATH_SEP;
        while (p < bufEnd && *p != L'\0') {
            std::wstring name(p, wcsnlen(p, static_cast<size_t>(bufEnd - p)));
            if (name.empty()) break;
            selected.push_back(dir + name);
            p += name.size() + 1;
        }
    }

    if (!IsLiveSftpController(sftp) || sftp->RemoteState() != SftpConnectionState::Connected) {
        Toast(Tr(Msg::ToastNotConnected));
        m_dirty = true;
        return;
    }
    if (sftp->Busy()) {
        Toast(TrText(L"Please wait for the current SFTP operation to finish.",
                     L"Lütfen devam eden SFTP işleminin bitmesini bekleyin."));
        m_dirty = true;
        return;
    }

    if (!selected.empty()) {
        m_sftpSelectingHost = false;
        if (ConfirmSftpUpload(sftp, selected)) {
            std::wstring error;
            if (!sftp->UploadFiles(selected, &error)) Toast(error);
        }
        m_dirty = true;
    }
}

// Ayni adli dosya/klasor sunucuda varsa sorar. Pencere acikken klasor degisirse ya da
// oturum kapanirsa onay gecersizdir.
bool MainWindow::ConfirmSftpUpload(SftpController* sftp, const std::vector<std::wstring>& localPaths) {
    const auto existing = sftp->ExistingRemote(localPaths);
    if (existing.empty()) return true;
    std::wstring message = TrText(L"Already on the server:", L"Sunucuda zaten var:");
    for (size_t i = 0; i < existing.size() && i < 8; ++i) message += L"\n  • " + existing[i];
    if (existing.size() > 8) message += L"\n  … +" + std::to_wstring(existing.size() - 8);
    message += TrText(L"\n\nOverwrite? Folders are merged; files with the same name are replaced.",
                      L"\n\nÜzerine yazılsın mı? Klasörler birleştirilir, aynı adlı dosyaların yerine yenisi geçer.");
    const std::wstring path = sftp->RemotePath();
    const bool yes = MessageBoxW(m_hwnd, message.c_str(), L"FullTerminal", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK;
    m_dirty = true;
    return yes && IsLiveSftpController(sftp) && sftp->RemotePath() == path;
}

void MainWindow::RunSftpRequest(SftpRequest request) {
    SftpController* const sftp = request.controller;
    if (!IsLiveSftpController(sftp) || request.name.empty() || request.name == L"..") return;
    const std::wstring name = request.name;
    const std::wstring localPath = sftp->LocalPath(), remotePath = sftp->RemotePath();
    auto confirm = [&](const std::wstring& message) {
        const bool yes = MessageBoxW(m_hwnd, message.c_str(), L"FullTerminal", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK;
        // Pencere acikken gelen bir liste yenilemesi baska bir klasoru gosteriyor olabilir.
        return yes && IsLiveSftpController(sftp) && sftp->LocalPath() == localPath && sftp->RemotePath() == remotePath;
    };
    m_dirty = true;
    std::wstring error;
    switch (request.action) {
    case SftpAction::Delete: {
        const auto items = request.remote ? sftp->RemoteItems() : sftp->LocalItems();
        const auto item = std::find_if(items.begin(), items.end(), [&](const FileItem& f) { return f.name == name; });
        if (item == items.end()) return;
        const std::wstring place = request.remote ? TrText(L"on the server", L"sunucudaki") : TrText(L"on this computer", L"bu bilgisayardaki");
        std::wstring message;
        if (item->isLink) message = I18n::CurrentLang() == LangId::Tr
            ? L"“" + name + L"” bağlantısı silinsin mi? Gösterdiği dosya ya da klasör silinmez."
            : L"Delete the link “" + name + L"”? The file or folder it points to is kept.";
        else if (item->isDir) message = I18n::CurrentLang() == LangId::Tr
            ? L"“" + name + L"” klasörü (" + place + L") içindeki her şeyle birlikte kalıcı olarak silinsin mi?\n\nBu işlem geri alınamaz."
            : L"Permanently delete the folder “" + name + L"” " + place + L" and everything in it?\n\nThis cannot be undone.";
        else message = I18n::CurrentLang() == LangId::Tr
            ? L"“" + name + L"” dosyası (" + place + L") kalıcı olarak silinsin mi?\n\nBu işlem geri alınamaz."
            : L"Permanently delete the file “" + name + L"” " + place + L"?\n\nThis cannot be undone.";
        if (!confirm(message)) return;
        const bool ok = request.remote ? sftp->DeleteRemoteItem(name, item->isDir, &error) : sftp->DeleteLocalItem(name, item->isDir, &error);
        if (!ok) Toast(error);
        else (request.remote ? m_sftpSelRemote : m_sftpSelLocal).clear();
        return;
    }
    case SftpAction::Upload:
        if (ConfirmSftpUpload(sftp, { name }) && sftp->LocalPath() == localPath && !sftp->UploadSelected(name, &error)) Toast(error);
        return;
    case SftpAction::Download:
        if (sftp->ExistsLocally(name) && !confirm(L"“" + name + L"” " + TrText(
                L"already exists in the local folder. Overwrite?\n\nFolders are merged; files with the same name are replaced.",
                L"yerel klasörde zaten var. Üzerine yazılsın mı?\n\nKlasörler birleştirilir, aynı adlı dosyaların yerine yenisi geçer."))) return;
        if (!sftp->DownloadSelected(name, &error)) Toast(error);
        return;
    case SftpAction::None: return;
    }
}

void MainWindow::OpenRemoteEntry(SftpController* sftp, const FileItem& item) {
    if (item.name == L"..") { sftp->RemoteNavigateUp(); m_sftpRemoteScroll = 0.0f; }
    else if (item.isDir && !item.isLink) { sftp->RemoteNavigateDown(item.name); m_sftpRemoteScroll = 0.0f; }
    else OpenRemoteFile(item.name, item.isLink);
}

void MainWindow::OnFilesDropped(const std::vector<std::wstring>& files, POINT pt) {
    if (files.empty()) return;

    SftpController* activeSftp = nullptr;
    if (m_view == View::Sftp) {
        activeSftp = m_sftp.get();
    } else if (m_view == View::Terminal) {
        if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
            for (const auto& pane : m_tabLayouts[m_active]->ComputeLayout(m_lay.term)) {
                if (pane.tab && pane.tab->IsSftp() && HitRect(pane.area, pt.x, pt.y)) {
                    activeSftp = pane.tab->Sftp();
                    break;
                }
            }
        }
        if (!activeSftp && Active() && Active()->IsSftp()) {
            activeSftp = Active()->Sftp();
        }
    }

    if (activeSftp) {
        if (activeSftp->RemoteState() == SftpConnectionState::Connected) {
            std::wstring error;
            m_sftpSelectingHost = false;
            if (ConfirmSftpUpload(activeSftp, files) && !activeSftp->UploadFiles(files, &error)) Toast(error);
            m_dirty = true;
            return;
        } else {
            Toast(Tr(Msg::ToastNotConnected));
            m_dirty = true;
            return;
        }
    }

    // Kubernetes YAML dosyasi suruklendiyse otomatik ice aktar
    auto isYaml = [](const std::wstring& fname) {
        const size_t dot = fname.rfind(L'.');
        if (dot == std::wstring::npos) return false;
        std::wstring ext = fname.substr(dot);
        for (auto& c : ext) c = (wchar_t)towlower(c);
        return ext == L".yaml" || ext == L".yml" || ext == L".kubeconfig" || ext == L".conf";
    };

    bool anyYaml = false;
    for (const auto& f : files) {
        if (isYaml(f)) { anyYaml = true; break; }
    }
    if (anyYaml) {
        size_t imported = 0;
        for (const auto& f : files) {
            if (isYaml(f)) {
                std::wstring ierr;
                if (K8sManager::Instance().ImportYamlFile(f, &ierr)) {
                    imported++;
                }
            }
        }
        if (imported > 0) {
            RefreshHubNodes();
            Toast(std::to_wstring(imported) + L" " + TrText(L"Kubernetes YAML / Kubeconfig files imported.", L"adet Kubernetes YAML / Kubeconfig dosyası içe aktarıldı."));
            m_dirty = true;
            return;
        }
    }

    if (m_view == View::Terminal) {
        if (auto* t = Active()) {
            std::string textToPaste;
            for (size_t i = 0; i < files.size(); ++i) {
                if (i > 0) textToPaste += " ";
                std::string u8 = WideToUtf8(files[i]);
#if defined(_WIN32)
                if (u8.find(' ') != std::string::npos) {
                    textToPaste += "\"" + u8 + "\"";
                } else {
                    textToPaste += u8;
                }
#else
                // POSIX kabuk: bosluk, $, `, ", ', *, ? ... iceren yol tek tirnakla korunur
                if (u8.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/._-+,:@%") != std::string::npos) {
                    std::string q = "'";
                    for (char c : u8) {
                        if (c == '\'') q += "'\\''";
                        else q += c;
                    }
                    textToPaste += q + "'";
                } else {
                    textToPaste += u8;
                }
#endif
            }
            if (m_broadcastMode) {
                BroadcastInput(textToPaste);
            } else {
                t->Write(textToPaste);
            }
            m_dirty = true;
        }
    }
}

void MainWindow::DrawRenameTabModal() {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const float W = (float)(rc.right - rc.left);
    const float H = (float)(rc.bottom - rc.top);
    const float s = m_lay.scale;

    D2D1_RECT_F fullClient = D2D1::RectF(0, 0, W, H);
    m_r.Fill(fullClient, 0x88000000);

    const float dw = std::floor(400 * s), dh = std::floor(150 * s);
    const float dx = std::floor((W - dw) * 0.5f);
    const float dy = std::floor((H - dh) * 0.5f);
    const D2D1_RECT_F dR = D2D1::RectF(dx, dy, dx + dw, dy + dh);

    // Diyalog disina tiklanirsa iptal edip modali kapat
    if (m_in.clicked && m_in.px >= 0.0f && !HitRect(dR, (int)m_in.px, (int)m_in.py) && !HitRect(dR, (int)m_in.mx, (int)m_in.my)) {
        m_renamingTab = false;
        m_ui.SetFocus(ID_NONE);
        m_dirty = true;
        return;
    }

    m_r.FillRound(dR, 8 * s, theme::Surface);
    m_r.Stroke(dR, theme::AcHi());

    m_r.Text(Tr(Msg::TabRenameTitle), D2D1::RectF(dx + 16 * s, dy + 14 * s, dx + dw - 16 * s, dy + 34 * s),
             theme::TextHi, 13.5f * s, Renderer::Align::Left, true);

    m_ui.Field(ID_TAB_RENAME, D2D1::RectF(dx + 16 * s, dy + 44 * s, dx + dw - 16 * s, dy + 76 * s),
               m_renameTabText, Tr(Msg::TabRenamePlaceholder));

    const float saveW = std::max(std::floor(80 * s), m_r.MeasureText(Tr(Msg::ActionSave), 12.5f * s, true) + std::floor(22 * s));
    const float cancelW = std::max(std::floor(76 * s), m_r.MeasureText(Tr(Msg::ActionCancel), 12.5f * s) + std::floor(22 * s));
    const float resetW = std::max(std::floor(80 * s), m_r.MeasureText(Tr(Msg::ActionReset), 12.5f * s) + std::floor(22 * s));
    const float saveLeft = dx + dw - 16 * s - saveW;
    const float cancelRight = saveLeft - std::floor(8 * s);
    const float cancelLeft = cancelRight - cancelW;

    // İptal Butonu
    if (m_ui.Button(9880, D2D1::RectF(cancelLeft, dy + std::floor(96 * s), cancelRight, dy + std::floor(128 * s)), Tr(Msg::ActionCancel))) {
        m_renamingTab = false;
        m_ui.SetFocus(ID_NONE);
        m_dirty = true;
        return;
    }

    // Sıfırla Butonu
    if (m_ui.Button(9881, D2D1::RectF(dx + 16 * s, dy + std::floor(96 * s), std::min(cancelLeft - std::floor(8 * s), dx + 16 * s + resetW), dy + std::floor(128 * s)), Tr(Msg::ActionReset))) {
        if (m_renameTabIdx < m_tabs.size() && m_tabs[m_renameTabIdx]) {
            SetTabCustomTitle(m_renameTabIdx, L"");
            Toast(Tr(Msg::ToastTabReset));
            SaveSession();
        }
        m_renamingTab = false;
        m_ui.SetFocus(ID_NONE);
        m_dirty = true;
        return;
    }

    // Kaydet Butonu
    if (m_ui.Button(9882, D2D1::RectF(saveLeft, dy + std::floor(96 * s), dx + dw - 16 * s, dy + std::floor(128 * s)), Tr(Msg::ActionSave), true)) {
        if (m_renameTabIdx < m_tabs.size() && m_tabs[m_renameTabIdx]) {
            SetTabCustomTitle(m_renameTabIdx, m_renameTabText);
            Toast(Tr(Msg::ToastTabSaved));
            SaveSession();
        }
        m_renamingTab = false;
        m_ui.SetFocus(ID_NONE);
        m_dirty = true;
        return;
    }
}

// ----------------------------------------------------------------- tepsi ---

void MainWindow::AddTrayIcon() {
    if (!m_hwnd) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = m_icon ? m_icon : LoadIconW(nullptr, IDI_APPLICATION);
    if (m_cfg.quakeMode) {
        const std::wstring tip = L"FullTerminal - Visor (" +
            HotkeyName(m_cfg.quakeHotkeyVk, m_cfg.quakeHotkeyMods, m_cfg.quakeHotkeyVk2) + L")";
        wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    } else {
        wcscpy_s(nid.szTip, L"FullTerminal - arka planda calisiyor");
    }
    // Zaten varsa yalnizca ipucunu guncelle (Visor'a gecis, kisayol degisimi).
    if (m_trayVisible) { Shell_NotifyIconW(NIM_MODIFY, &nid); return; }
    m_trayVisible = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
}

void MainWindow::RemoveTrayIcon() {
    if (!m_trayVisible || !m_hwnd) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    m_trayVisible = false;
}

void MainWindow::HideToTray() {
    AddTrayIcon();
#if !defined(_WIN32)
    // Tepsi yoneticisi yoksa (orn. eklentisiz GNOME) pencere geri getirilemez sekilde
    // kaybolmasin: gorev cubuguna kucult.
    if (!m_trayVisible) { ShowWindow(m_hwnd, SW_MINIMIZE); return; }
#endif
    ShowWindow(m_hwnd, SW_HIDE);
}

void MainWindow::RestoreFromTray() {
    if (InQuake()) { QuakeShow(); return; }
    ShowWindow(m_hwnd, SW_SHOW);
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    ForceForeground();
    if (!m_cfg.minimizeToTray) RemoveTrayIcon();
    m_dirty = true;
}

void MainWindow::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const bool quake = InQuake();
    AppendMenuW(menu, MF_STRING, TRAY_SHOW, Tr(Msg::TrayShow));
    if (quake) {
        AppendMenuW(menu, MF_STRING | (m_quakeState == QuakeState::Hidden ? MF_GRAYED : 0),
                    TRAY_HIDE, Tr(Msg::TrayHide));
    }
    AppendMenuW(menu, MF_STRING, TRAY_NEW, Tr(Msg::TrayNewSession));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (quake ? MF_CHECKED : 0), TRAY_QUAKE,
                quake ? Tr(Msg::TrayVisorToggleOff) : Tr(Msg::TrayVisorToggleOn));
    AppendMenuW(menu, MF_STRING | (m_cfg.launchAtStartup ? MF_CHECKED : 0),
                TRAY_STARTUP, Tr(Msg::LaunchAtStartup));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, TRAY_QUIT, Tr(Msg::TrayQuit));

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(m_hwnd);
    const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                          pt.x, pt.y, m_hwnd, nullptr);
    DestroyMenu(menu);
    if (cmd) PostMessageW(m_hwnd, WM_COMMAND, (WPARAM)cmd, 0);
}

// ----------------------------------------------------------------- girdi ---

// alt: WM_SYSCHAR (sol Alt basili, Ctrl yok). AltGr (TR Q'da @ # [ ...)
// Ctrl+Alt olarak WM_CHAR ile gelir, oneksiz yazilir.
void MainWindow::OnChar(wchar_t ch, bool alt) {
    ResetCursorBlink();
    if (m_swallowChar) { m_swallowChar = false; return; }


    if (!TerminalHasKeyboard()) {
        if (alt) return;   // Alt+harf metin alanina yazilmasin
        m_in.chars.push_back(ch);
        m_dirty = true;
        return;
    }

    auto* t = Active();
    if (!t) return;
    if (t->Dead()) return;   // bitmis surece yazilmaz; Enter/Esc/Ctrl+D OnKeyDown'da kapatir

    // Meta: xterm/readline kurali, Alt+x = ESC x (Alt+b/f kelime atlama, Alt+. son arguman)
    const std::string pfx = alt ? std::string("\x1b") : std::string();

    auto sendInput = [this, t](const std::string& bytes) {
        if (m_broadcastMode) {
            BroadcastInput(bytes.data(), bytes.size());
        } else {
            t->Write(bytes);
            t->screen().ScrollViewToBottom();
        }
    };

    if (ch == L'\r') { sendInput(pfx + "\r"); m_dirty = true; return; }
    if (ch == L'\t') { sendInput(pfx + "\t"); return; }
    if (ch == 0x1B)  { sendInput(pfx + "\x1b"); return; }
    // Not: 0x08 burada yalnizca Ctrl+H'den gelir (Backspace OnKeyDown'da 0x7F
    // olarak gider); ^H oldugu gibi iletilir (emacs yardim oneki, stty erase).

    std::wstring w;
    if (ch >= 0xD800 && ch <= 0xDBFF) { m_highSurrogate = ch; m_highSurrogateAlt = alt; return; }
    bool meta = alt;
    if (ch >= 0xDC00 && ch <= 0xDFFF) {
        if (!m_highSurrogate) return;
        w.push_back(m_highSurrogate);
        w.push_back(ch);
        meta = m_highSurrogateAlt;   // cift icin tek onek
        m_highSurrogate = 0;
    } else {
        m_highSurrogate = 0;
        w.push_back(ch);
    }

    std::string utf8 = WideToUtf8(w);
    if (!utf8.empty()) {
        if (meta) utf8.insert(0, "\x1b");
        sendInput(utf8);
        m_dirty = true;
    }
}

void MainWindow::OnKeyDown(WPARAM vk, bool alt) {
    ResetCursorBlink();
    // Bayrak yalnizca BU tusun uretecegi WM_CHAR icin. Ok, F tuslari gibi
    // karakter uretmeyen bir tus bayragi acik birakirsa bir sonraki tusun
    // karakteri yutuluyordu ("exit" -> "xit").
    m_swallowChar = false;
    if (vk == VK_ESCAPE && m_tabDragIndex >= 0) {
        EndTabDrag(false);
        return;
    }
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const int mods = ModifierCode();
    if (!m_renamingTab && !DrawerUp() && DatabaseKey(vk,ctrl,shift)) { m_swallowChar=true; m_dirty=true; return; }

    if (m_renamingTab) {
        if (vk == VK_RETURN) {
            if (!m_in.chars.empty()) Render();
            if (m_renameTabIdx < m_tabs.size() && m_tabs[m_renameTabIdx]) {
                SetTabCustomTitle(m_renameTabIdx, m_renameTabText);
                Toast(Tr(Msg::ToastTabSaved));
                SaveSession();
            }
            m_renamingTab = false;
            m_ui.SetFocus(ID_NONE);
            m_dirty = true;
            return;
        }
        if (vk == VK_ESCAPE) {
            m_renamingTab = false;
            m_ui.SetFocus(ID_NONE);
            m_dirty = true;
            return;
        }
    }

    if (vk == VK_ESCAPE && !m_captureHotkey) {
        if (!m_error.empty()) {
            m_error.clear();
            m_dirty = true;
            return;
        }
        if (m_agentFleetOpen) {
            m_agentFleetOpen = false;
            m_dirty = true;
            return;
        }
        if (m_sftpNewFilePrompt) {
            m_sftpNewFilePrompt = false;
            m_ui.SetFocus(ID_NONE);
            m_dirty = true;
            return;
        }
        if (m_sftpNewFolderPrompt) {
            m_sftpNewFolderPrompt = false;
            m_ui.SetFocus(ID_NONE);
            m_dirty = true;
            return;
        }
        if (m_sftpRenamePrompt) {
            m_sftpRenamePrompt = false;
            m_ui.SetFocus(ID_NONE);
            m_dirty = true;
            return;
        }
    }

    // Ayarlar > Guake > "Degistir": siradaki 1 veya 2 tus birlesimi yeni kisayol olur.
    if (m_captureHotkey) {
        m_swallowChar = true;
        if (vk == VK_ESCAPE) {
            m_captureHotkey = false;
            m_captureMods = 0;
            m_captureFirstVk = 0;
            m_captureStep = 0;
            m_dirty = true;
            if (InQuake()) RegisterQuakeHotkey(false);
            Toast(L"Kisayol degistirilmedi");
            return;
        }
        if (IsModifierVk(vk)) {
            if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) m_captureMods |= MOD_CONTROL;
            else if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU)     m_captureMods |= MOD_ALT;
            else if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT)  m_captureMods |= MOD_SHIFT;
            else if (vk == VK_LWIN || vk == VK_RWIN)                        m_captureMods |= MOD_WIN;
            m_dirty = true;
            // Eger kullanici once 1. tusa basip 2. tus olarak bir modifier'a (orn. P -> Ctrl) bastiysa tamamla
            if (m_captureStep == 1 && m_captureFirstVk != 0 && m_captureMods != 0) {
                const int oldVk = m_cfg.quakeHotkeyVk, oldVk2 = m_cfg.quakeHotkeyVk2, oldMods = m_cfg.quakeHotkeyMods;
                m_cfg.quakeHotkeyVk = m_captureFirstVk;
                m_cfg.quakeHotkeyVk2 = 0;
                m_cfg.quakeHotkeyMods = m_captureMods;
                m_captureHotkey = false;
                m_captureMods = 0;
                m_captureFirstVk = 0;
                m_captureStep = 0;
                const bool ok = RegisterQuakeHotkey(true);
                if (!ok) {
                    m_cfg.quakeHotkeyVk = oldVk;
                    m_cfg.quakeHotkeyVk2 = oldVk2;
                    m_cfg.quakeHotkeyMods = oldMods;
                }
                if (InQuake()) { if (!ok) RegisterQuakeHotkey(false); }
                else UnregisterQuakeHotkey();
                m_cfg.Save(m_dataDir);
            }
            return;
        }

        int hm = m_captureMods;
        if (ctrl)  hm |= MOD_CONTROL;
        if (alt || (GetKeyState(VK_MENU) & 0x8000)) hm |= MOD_ALT;
        if (shift) hm |= MOD_SHIFT;
        if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) hm |= MOD_WIN;

        const bool fkey = (vk >= VK_F1 && vk <= VK_F24) || vk == VK_PAUSE || vk == VK_SCROLL || vk == VK_OEM_3;

        int newVk  = (int)vk;
        int newVk2 = 0;

        if (m_captureStep == 1 && m_captureFirstVk != 0) {
            if ((int)vk == m_captureFirstVk) return; // basili tutma tekrari
            newVk  = m_captureFirstVk;
            newVk2 = (int)vk;
        } else if (hm == 0 && !fkey) {
            // Modifier olmadan normal bir tusa basildi: 2. tusu bekle!
            m_captureFirstVk = (int)vk;
            m_captureStep = 1;
            m_dirty = true;
            Toast(TrText(L"1st key selected. Now press the 2nd key (or Ctrl/Alt/Shift/Win)...",
                         L"1. tuş seçildi. Şimdi 2. tuşa (veya Ctrl/Alt/Shift/Win) basın..."));
            return;
        }

        m_captureHotkey = false;
        m_captureMods = 0;
        m_captureFirstVk = 0;
        m_captureStep = 0;
        m_dirty = true;

        const int oldVk = m_cfg.quakeHotkeyVk, oldVk2 = m_cfg.quakeHotkeyVk2, oldMods = m_cfg.quakeHotkeyMods;
        m_cfg.quakeHotkeyVk = newVk;
        m_cfg.quakeHotkeyVk2 = newVk2;
        m_cfg.quakeHotkeyMods = hm;
        // Mod kapaliyken de musaitligi simdi dene: kullanici acinca surpriz olmasin.
        const bool ok = RegisterQuakeHotkey(true);
        if (!ok) {
            m_cfg.quakeHotkeyVk = oldVk;
            m_cfg.quakeHotkeyVk2 = oldVk2;
            m_cfg.quakeHotkeyMods = oldMods;
        }
        if (InQuake()) { if (!ok) RegisterQuakeHotkey(false); }
        else UnregisterQuakeHotkey();
        m_cfg.Save(m_dataDir);
        return;
    }

    // Guake: F11 gecici tam yukseklik (Guake'deki tam ekran tusu)
    if (vk == VK_F11 && InQuake() && !ctrl && !alt && !shift) {
        m_swallowChar = true;
        PostQuake(QC_FULL);
        return;
    }

    if (ctrl && shift) {
        switch (vk) {
        case 'T': m_swallowChar = true; NewTab(DefaultProfileIndex()); return;
        case 'W':
            m_swallowChar = true;
            CloseActivePaneOrTab();
            return;
        case 'D':
            m_swallowChar = true;
            SplitActiveTab(ft::SplitDirection::Vertical);
            return;
        case 'E':
        case 'O':
            m_swallowChar = true;
            SplitActiveTab(ft::SplitDirection::Horizontal);
            return;
        case 'Z':
            m_swallowChar = true;
            TogglePaneZoom();
            return;
        case 'Y':
            if (ApproveFocusedAgent(true)) {
                m_swallowChar = true;
                return;
            }
            break;
        case 'N':
            if (ApproveFocusedAgent(false)) {
                m_swallowChar = true;
                return;
            }
            break;
        case 'P': {
            m_swallowChar = true;
            POINT pt{ static_cast<LONG>(m_lay.term.left + 40.0f * m_lay.scale),
                      static_cast<LONG>(m_lay.term.top + 40.0f * m_lay.scale) };
            ClientToScreen(m_hwnd, &pt);
            ShowSwarmMenu(pt);
            return;
        }
        case 'C':
            // Bir metin alani odakliysa kisayol alana ait; terminal calmasin.
            if (!TerminalHasKeyboard()) break;
            m_swallowChar = true; CopySelection(); return;
        case 'V':
            if (!TerminalHasKeyboard()) break;
            m_swallowChar = true; PasteClipboard(); return;
        case 'B': m_swallowChar = true; m_sidebarOpen = !m_sidebarOpen; ComputeLayout(); SyncGridToArea(); m_dirty = true; return;
        case 'H': m_swallowChar = true; SetView(View::Hosts); return;
        case 'S': m_swallowChar = true; SetView(View::Settings); return;
        case 'I':
            m_swallowChar = true;
            ToggleBroadcastMode();
            return;
        case 'A':
            m_swallowChar = true;
            ToggleAgentFleetDrawer();
            return;
        case 'F':
            m_swallowChar = true;
            FixFailedCommandWithAgent();
            return;
        case 'R':
            m_swallowChar = true;
            ToggleSessionRecording();
            return;
        case VK_UP:
            if (Active() && Active()->screen().JumpToPreviousCommand()) {
                m_swallowChar = true;
                m_dirty = true;
                return;
            }
            break;
        case VK_DOWN:
            if (Active() && Active()->screen().JumpToNextCommand()) {
                m_swallowChar = true;
                m_dirty = true;
                return;
            }
            break;
        case 'Q': m_swallowChar = true; m_reallyQuit = true; PostMessageW(m_hwnd, WM_CLOSE, 0, 0); return;
        default: break;
        }
    }
    if (ctrl && alt) {
        if (vk == VK_LEFT || vk == VK_UP) {
            m_swallowChar = true;
            CyclePaneFocus(false);
            return;
        }
        if (vk == VK_RIGHT || vk == VK_DOWN) {
            m_swallowChar = true;
            CyclePaneFocus(true);
            return;
        }
    }
    if (ctrl && vk == VK_TAB) {
        m_swallowChar = true;
        if (!m_tabs.empty()) {
            const size_t n = m_tabs.size();
            SelectTab(shift ? (m_active + n - 1) % n : (m_active + 1) % n);
            SetView(View::Terminal);
        }
        return;
    }
    if (alt && vk >= '1' && vk <= '9') {
        // Ardindan gelen WM_SYSCHAR rakami yeni sekmeye yazmasin (sekme yoksa da).
        m_swallowChar = true;
        const size_t idx = (size_t)(vk - '1');
        if (idx < m_tabs.size()) { SelectTab(idx); SetView(View::Terminal); }
        return;
    }
    // Cekmece: Ctrl+Shift+M. Duz Ctrl+M terminalde CR (^M) demek, calinmamali.
    if (ctrl && shift && vk == 'M') {
        m_swallowChar = true;
        ToggleSlideDrawer();
        return;
    }
    if (vk == VK_ESCAPE && m_agentFleetOpen) {
        m_swallowChar = true;
        m_agentFleetOpen = false;
        m_dirty = true;
        return;
    }
    if (vk == VK_ESCAPE && m_drawerOpen) {
        m_swallowChar = true;
        ToggleSlideDrawer();
        return;
    }
    // Not: Guake kisayolu RegisterHotKey ile global; kayitliyken WM_KEYDOWN
    // olarak hic gelmez. Mod kapaliyken ayni tus (F12) terminale gitmeli.

    if (vk == VK_ESCAPE && (m_sftpNewFilePrompt || m_sftpNewFolderPrompt || m_sftpRenamePrompt)) {
        m_sftpNewFilePrompt = false;
        m_sftpNewFolderPrompt = false;
        m_sftpRenamePrompt = false;
        m_ui.SetFocus(ID_NONE);
        m_dirty = true;
        return;
    }

    if (vk == VK_ESCAPE && m_ui.Focus() != ID_NONE) {
        m_ui.SetFocus(ID_NONE);
        m_dirty = true;
        return;
    }

    if (!TerminalHasKeyboard()) {
        if (HandleSftpKey(vk, ctrl, shift)) {
            m_swallowChar = (vk == VK_RETURN || vk == VK_ESCAPE || vk == VK_TAB || vk == VK_BACK);
            return;
        }
        if (vk == VK_RETURN && m_ui.Focus() == ID_QUICK) {
            m_swallowChar = true;
            QuickConnect(m_quick);
            return;
        }
        // Degistiriciler tusla birlikte saklanir: cizim aninda GetKeyState
        // okumak yaris yaratirdi.
        m_in.keys.push_back(UiKey{ (int)vk, ctrl, shift });
        m_dirty = true;
        return;
    }

    if (ctrl && !shift && !alt && vk == VK_INSERT) { m_swallowChar = true; CopySelection(); return; }
    if (shift && !ctrl && !alt && vk == VK_INSERT) { m_swallowChar = true; PasteClipboard(); return; }

    // Standart terminal yazi tipi yakinlastirma kisayollari: Ctrl++ / Ctrl+- / Ctrl+0
    if (ctrl && !alt) {
        const bool zoomIn  = (vk == VK_ADD || vk == 0xBB);
        const bool zoomOut = (vk == VK_SUBTRACT || (vk == 0xBD && !shift));
        const bool zoomRst = ((vk == '0' || vk == VK_NUMPAD0) && !shift);
        if (zoomIn || zoomOut || zoomRst) {
            m_swallowChar = true;
            const float pt0 = m_cfg.fontPt;
            if (zoomRst)      m_cfg.fontPt = 11.0f;
            else if (zoomIn)  m_cfg.fontPt = std::clamp(m_cfg.fontPt + 1.0f, 6.0f, 32.0f);
            else if (zoomOut) m_cfg.fontPt = std::clamp(m_cfg.fontPt - 1.0f, 6.0f, 32.0f);
            if (m_cfg.fontPt != pt0) {
                m_r.SetFontSizePt(m_cfg.fontPt);
                SyncGridToArea();
                m_cfg.Save(m_dataDir);
                m_dirty = true;
            }
            return;
        }
    }

    // Alternatif ekranda scrollback yok: ana ekran gecmisi uygulamanin
    // ustune binmesin, tus uygulamaya gitsin (asagidaki CSI 5;2~ / 6;2~).
    const bool altScreen = Active() && Active()->screen().IsAltBuffer();
    if (shift && !ctrl && !alt && !altScreen) {
        if (vk == VK_PRIOR) { if (auto* t = Active()) { t->screen().ScrollViewLines(t->screen().Rows() - 1); m_dirty = true; } return; }
        if (vk == VK_NEXT)  { if (auto* t = Active()) { t->screen().ScrollViewLines(-(t->screen().Rows() - 1)); m_dirty = true; } return; }
        if (vk == VK_HOME)  { if (auto* t = Active()) { t->screen().ScrollViewLines(1000000); m_dirty = true; } return; }
        if (vk == VK_END)   { if (auto* t = Active()) { t->screen().ScrollViewToBottom(); m_dirty = true; } return; }
    }

    auto* t = Active();
    if (!t) return;

    // Hatayla biten surec (ssh baglanamadi vb.): sekme mesaji okunabilsin diye
    // acik kalir; Enter/Esc/Ctrl+D kapatir, baska tus PTY'ye gitmez.
    if (t->Dead()) {
        if (vk == VK_RETURN || vk == VK_ESCAPE || (ctrl && !shift && vk == 'D')) {
            m_swallowChar = true;
            CloseTab(m_active);
        }
        return;
    }

    const bool app = t->screen().AppCursorKeys();

    std::string seq;
    switch (vk) {
    case VK_UP:    seq = CsiFinal('A', mods, app); break;
    case VK_DOWN:  seq = CsiFinal('B', mods, app); break;
    case VK_RIGHT: seq = CsiFinal('C', mods, app); break;
    case VK_LEFT:  seq = CsiFinal('D', mods, app); break;
    case VK_HOME:  seq = CsiFinal('H', mods, app); break;
    case VK_END:   seq = CsiFinal('F', mods, app); break;
    case VK_PRIOR: seq = CsiTilde(5, mods); break;
    case VK_NEXT:  seq = CsiTilde(6, mods); break;
    case VK_INSERT:seq = CsiTilde(2, mods); break;
    case VK_DELETE:seq = CsiTilde(3, mods); break;
    case VK_BACK:
#if defined(_WIN32)
        seq = ctrl ? std::string("\x08") : std::string("\x7f");
        if (alt) seq.insert(0, "\x1b");   // Alt+Backspace: kelime sil (Meta-DEL)
#else
        // Linux (bash/readline, zsh, fish): Ctrl+Backspace ve Alt+Backspace onceki kelimeyi siler (\x1b\x7f = backward-kill-word)
        seq = (ctrl || alt) ? std::string("\x1b\x7f") : std::string("\x7f");
#endif
        break;
    case VK_TAB:   if (shift) seq = "\x1b[Z"; break;
    case VK_SPACE:
        // Ctrl+Space = NUL (PSReadLine MenuComplete, emacs set-mark).
        // AltGr (Ctrl+Alt) bosluk uretiyorsa dokunulmaz.
        if (ctrl && !alt && !(GetKeyState(VK_MENU) & 0x8000)) seq.assign(1, '\0');
        break;
    case '2':
        if (ctrl && !shift && !alt && !(GetKeyState(VK_MENU) & 0x8000)) seq.assign(1, '\0');
        break;
    case 0xBF: // VK_OEM_2 ('/'): Ctrl+/ = 0x1F (^_, bash/zsh undo)
        if (ctrl && !alt && !(GetKeyState(VK_MENU) & 0x8000)) seq.assign(1, '\x1f');
        break;
    case VK_F1: case VK_F2: case VK_F3: case VK_F4: {
        const char f = (char)('P' + (vk - VK_F1));
        seq = (mods <= 1) ? std::string("\x1bO") + f : "\x1b[1;" + std::to_string(mods) + f;
        break;
    }
    case VK_F5:  seq = CsiTilde(15, mods); break;
    case VK_F6:  seq = CsiTilde(17, mods); break;
    case VK_F7:  seq = CsiTilde(18, mods); break;
    case VK_F8:  seq = CsiTilde(19, mods); break;
    case VK_F9:  seq = CsiTilde(20, mods); break;
    case VK_F10: seq = CsiTilde(21, mods); break;
    case VK_F11: seq = CsiTilde(23, mods); break;
    case VK_F12: seq = CsiTilde(24, mods); break;
    default: break;
    }

    if (!seq.empty()) {
        m_swallowChar = true;
        if (m_broadcastMode) {
            BroadcastInput(seq.data(), seq.size());
        } else {
            t->Write(seq);
            t->screen().ScrollViewToBottom();
        }
        m_dirty = true;
    }
}

// ------------------------------------------------------------------ secim --

bool MainWindow::CellFromPoint(int px, int py, int& col, int& row) const {
    if(m_active<m_tabs.size() && m_tabs[m_active] && (m_tabs[m_active]->IsDatabase() || m_tabs[m_active]->IsSftp() || m_tabs[m_active]->ShowSshLoading()))return false;
    if (!m_r.Ready()) return false;
    const D2D1_RECT_F a = GetFocusedPaneArea();
    if (px < a.left || px >= a.right || py < a.top || py >= a.bottom) return false;
    const FontMetrics& fm = m_r.Metrics();
    col = (int)((px - a.left) / fm.cellW);
    row = (int)((py - a.top) / fm.cellH);
    return true;
}

void MainWindow::CellFromPointClamped(int px, int py, int& col, int& row) const {
    // Yakalama altinda pencere disina surukleme: en yakin hucreye kirpilir.
    col = row = 0;
    if (!m_r.Ready()) return;
    const D2D1_RECT_F a = GetFocusedPaneArea();
    const FontMetrics& fm = m_r.Metrics();
    const TerminalTab* t = (m_active < m_tabs.size()) ? m_tabs[m_active].get() : nullptr;
    const int cols = t ? t->screen().Cols() : 1;
    const int rows = t ? t->screen().Rows() : 1;
    col = std::clamp((int)std::floor((px - a.left) / fm.cellW), 0, std::max(0, cols - 1));
    row = std::clamp((int)std::floor((py - a.top) / fm.cellH), 0, std::max(0, rows - 1));
}

void MainWindow::ClearSelection() {
    if (m_sel.active) m_dirty = true;
    m_sel = AbsSelection{};
}

// Mutlak satirlardaki secim, cizim icin o anki gorunume cevrilir; gorunumun
// disinda kalan uclar kenara kirpilir.
Selection MainWindow::ViewSelection() {
    Selection v;
    auto* t = Active();
    if (!t || !m_sel.active || m_sel.alt != t->screen().IsAltBuffer()) return v;
    const Screen& sc = t->screen();

    int x0 = m_sel.x0, x1 = m_sel.x1;
    int64_t y0 = m_sel.y0, y1 = m_sel.y1;
    if (y1 < y0 || (y1 == y0 && x1 < x0)) { std::swap(x0, x1); std::swap(y0, y1); }

    int r0 = sc.AbsToViewRow(y0);
    int r1 = sc.AbsToViewRow(y1);
    const int rows = sc.Rows();
    if (r1 < 0 || r0 >= rows) return v;
    if (r0 < 0)     { r0 = 0; x0 = 0; }
    if (r1 >= rows) { r1 = rows - 1; x1 = sc.Cols() - 1; }

    v.active = true;
    v.x0 = x0; v.y0 = r0;
    v.x1 = x1; v.y1 = r1;
    return v;
}

void MainWindow::CopySelection() {
    auto* t = Active();
    if (!t || !m_sel.active || m_sel.alt != t->screen().IsAltBuffer()) return;
    int x0 = m_sel.x0, x1 = m_sel.x1;
    int64_t y0 = m_sel.y0, y1 = m_sel.y1;
    if (y1 < y0 || (y1 == y0 && x1 < x0)) { std::swap(x0, x1); std::swap(y0, y1); }
    const std::string text = t->screen().TextInAbsRange(x0, y0, x1, y1);
    if (text.empty()) return;

    if (m_clipboardWrite(m_hwnd, Utf8ToWide(text))) Toast(Tr(Msg::ToastCopied));
}

void MainWindow::PasteClipboard() {
    auto* t = Active();
    if (!t || t->Dead()) return;
    const std::wstring w = ClipboardGetText(m_hwnd);
    if (w.empty()) return;

    // Pano guvenilmez: ESC/C0/C1 kontrolleri atilir. Aksi halde gomulu bir
    // "ESC[201~" bracketed paste'i erken bitirip gerisini yazilmis gibi
    // calistirirdi; U+009B tek baytlik CSI'dir. Satir sonlari CR'ye esitlenir.
    std::wstring f;
    f.reserve(w.size());
    bool stripped = false;
    for (size_t i = 0; i < w.size(); ++i) {
        const wchar_t c = w[i];
        if (c == L'\r') {
            f.push_back(L'\r');
            if (i + 1 < w.size() && w[i + 1] == L'\n') ++i;
        } else if (c == L'\n') {
            f.push_back(L'\r');
        } else if (c == L'\t') {
            f.push_back(c);
        } else if (c < 0x20 || c == 0x7F || (c >= 0x80 && c <= 0x9F)) {
            stripped = true;
        } else {
            f.push_back(c);
        }
    }
    if (f.empty()) return;

    // Tek bir CR bile komutu calistirir: yalniz LF degil, her satir sonu uyarir.
    const size_t breaks = (size_t)std::count(f.begin(), f.end(), L'\r');
    if (m_cfg.pasteGuard && breaks > 0) {
        const int lines = (int)breaks + (f.back() == L'\r' ? 0 : 1);
        wchar_t msg[256];
        swprintf_s(msg, TrText(L"%d lines of text will be pasted; line breaks execute commands immediately. Continue?",
                               L"%d satırlık metin yapıştırılacak; satır sonları komutları hemen çalıştırır. Devam edilsin mi?"), lines);
        if (MessageBoxW(m_hwnd, msg, TrText(L"Paste Protection", L"Yapıştırma koruması"),
                        MB_ICONWARNING | MB_OKCANCEL | MB_DEFBUTTON2) != IDOK) {
            return;
        }
    }

    const std::string clean = WideToUtf8(f);
    if (clean.empty()) return;

    auto writePaste = [this, t](const std::string& str) {
        if (m_broadcastMode) {
            BroadcastInput(str.data(), str.size());
        } else {
            t->Write(str);
            t->screen().ScrollViewToBottom();
        }
    };

    if (t->screen().BracketedPaste()) {
        writePaste("\x1b[200~" + clean + "\x1b[201~");
    } else {
        writePaste(clean);
    }
    if (stripped) Toast(L"Yapistirilan metinden kontrol karakterleri temizlendi");
    m_dirty = true;
}

// ------------------------------------------------------------ fare raporu --

bool MainWindow::MouseReporting(bool shiftHeld) {
    if (shiftHeld || m_view != View::Terminal || DrawerUp()) return false;
    auto* t = Active();
    return t && !t->Dead() && t->screen().MouseMode() != 0;
}

// button: 0 sol, 1 orta, 2 sag, 3 dugmesiz hareket, 64/65 tekerlek.
// col/row 0 tabanli hucre.
void MainWindow::SendMouseReport(int button, bool press, bool motion, int col, int row) {
    auto* t = Active();
    if (!t) return;
    t->screen().ScrollViewToBottom();   // gorunum satirlari ekran satirlariyla ayni olsun

    int b = button;
    if (motion) b += 32;
    if (GetKeyState(VK_MENU) & 0x8000)    b += 8;
    if (GetKeyState(VK_CONTROL) & 0x8000) b += 16;
    const int x = col + 1, y = row + 1;

    std::string seq;
    if (t->screen().MouseSgr()) {
        seq = "\x1b[<" + std::to_string(b) + ";" + std::to_string(x) + ";" +
              std::to_string(y) + (press ? "M" : "m");
    } else {
        // X10: birakma dugmesi 3. ConPTY girdisi UTF-8: 0x7F ustu tek bayt
        // gecersiz dizi olur (U+FFFD), bu yuzden Windows Terminal gibi 95'te kes.
        if (!press) b = (b & ~3) | 3;
        if (x > 95 || y > 95) return;
        seq = "\x1b[M";
        seq.push_back((char)(32 + std::min(b, 223)));
        seq.push_back((char)(32 + x));
        seq.push_back((char)(32 + y));
    }
    t->Write(seq);
    m_mouseCol = col;
    m_mouseRow = row;
}

// Tekerlek: fare modu -> uygulamaya 64/65; alternatif ekran (less, vim,
// htop) -> ok tuslari; aksi halde scrollback. Ctrl+tekerlek yazi boyutu.
void MainWindow::SendWheel(int delta, bool shiftHeld, bool ctrlHeld, POINT pt) {
    auto* t = Active();
    if (t && t->GetSshStage() == SshStage::Failed) {
        const float step = (float)delta * 30.0f / (float)WHEEL_DELTA * m_lay.scale;
        m_sshLogScroll = std::max(0.0f, (m_sshLogScroll < 0.0f ? 0.0f : m_sshLogScroll) - step);
        m_dirty = true;
        return;
    }
    int target = 1;                                   // scrollback
    if (ctrlHeld) target = 2;                         // yakinlastirma
    else if (t && MouseReporting(shiftHeld)) target = 3;
    else if (t && t->screen().IsAltBuffer()) target = 4;
    if (target != m_wheelTarget || (m_wheelAccum > 0) != (delta > 0)) m_wheelAccum = 0;
    m_wheelTarget = target;

    UINT lpn = 3;                                     // satir / centik
    if (target == 1 || target == 4) {
        UINT sys = 3;
        if (SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &sys, 0)) lpn = sys;
        if (lpn == WHEEL_PAGESCROLL) lpn = (UINT)std::max(1, t ? t->screen().Rows() - 1 : 1);
        if (lpn == 0) return;
    } else {
        lpn = 1;                                      // rapor ve yazi boyutu: centik basina bir
    }

    m_wheelAccum += delta * (int)lpn;
    const int steps = m_wheelAccum / WHEEL_DELTA;     // isaretli
    m_wheelAccum -= steps * WHEEL_DELTA;
    if (steps == 0) return;

    if (target == 2) {
        const float pt0 = m_cfg.fontPt;
        m_cfg.fontPt = std::clamp(m_cfg.fontPt + (float)steps, 6.0f, 32.0f);
        if (m_cfg.fontPt != pt0) {
            m_r.SetFontSizePt(m_cfg.fontPt);
            SyncGridToArea();
        }
        return;
    }
    if (!t) return;
    if (target == 4 && t->Dead()) return;             // bitmis surece tus yazilmaz
    if (target == 3) {
        int col, row;
        CellFromPointClamped(pt.x, pt.y, col, row);
        const int n = std::min(std::abs(steps), 10);
        for (int i = 0; i < n; ++i) SendMouseReport(steps > 0 ? 64 : 65, true, false, col, row);
        return;
    }
    if (target == 4) {
        const bool app = t->screen().AppCursorKeys();
        const char* key = (steps > 0) ? (app ? "\x1bOA" : "\x1b[A") : (app ? "\x1bOB" : "\x1b[B");
        std::string seq;
        const int n = std::min(std::abs(steps), 60);
        for (int i = 0; i < n; ++i) seq += key;
        t->Write(seq);
        return;
    }
    t->screen().ScrollViewLines(steps);
    if (m_selecting) {
        // Surukleyerek secerken kaydirma: secimin ucu imlecin yeni satirina.
        int col, row;
        CellFromPointClamped(pt.x, pt.y, col, row);
        m_sel.x1 = col;
        m_sel.y1 = t->screen().ViewRowToAbs(row);
    }
}

// ------------------------------------------------------------ hit testing --

bool MainWindow::HitRect(const D2D1_RECT_F& r, int px, int py) const {
    return px >= r.left && px < r.right && py >= r.top && py < r.bottom;
}

// Gorunur indeksi model indeksine cevirir. Dikeyde tum baslik cubugu,

} // namespace ft
