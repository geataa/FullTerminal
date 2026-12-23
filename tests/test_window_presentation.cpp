#include "ui/MainWindowInternal.h"
#include "transport/daemon/SessionDaemon.h"
#include <cassert>
#include <algorithm>
#include <thread>
#include <functional>
#include <iostream>
#include <filesystem>
#include <fstream>

namespace ft {
class WindowPresentationTest {
    static inline std::wstring copied;
    static bool Copy(HWND, const std::wstring& value) { copied = value; return true; }
    static uint32_t Pixel(Renderer& renderer, int x, int y) {
#if defined(_WIN32)
        Microsoft::WRL::ComPtr<ID3D11Texture2D> buffer, staging;
        assert(SUCCEEDED(renderer.m_swap->GetBuffer(0, IID_PPV_ARGS(&buffer))));
        D3D11_TEXTURE2D_DESC desc{}; buffer->GetDesc(&desc);
        assert(x >= 0 && y >= 0 && x < (int)desc.Width && y < (int)desc.Height);
        desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; desc.MiscFlags = 0;
        assert(SUCCEEDED(renderer.m_d3d->CreateTexture2D(&desc, nullptr, &staging)));
        renderer.m_d3dCtx->CopyResource(staging.Get(), buffer.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        assert(SUCCEEDED(renderer.m_d3dCtx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)));
        uint32_t pixel; memcpy(&pixel, (char*)map.pData + y * map.RowPitch + x * 4, 4);
        renderer.m_d3dCtx->Unmap(staging.Get(), 0);
        return pixel;
#else
        assert(x >= 0 && y >= 0 && x < (int)renderer.Width() && y < (int)renderer.Height());
        if (renderer.m_readbackBuf.size() == (size_t)renderer.Width() * renderer.Height()) {
            return renderer.m_readbackBuf[(size_t)(renderer.Height() - 1 - y) * renderer.Width() + (size_t)x];
        }
        uint32_t pixel = 0;
        glReadPixels(x, (int)renderer.Height() - 1 - y, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, &pixel);
        return pixel;
#endif
    }
    static void Settle(MainWindow& w) {
        w.UpdateQuakeAnimation();
        w.m_gridResizePending = false; w.SyncGridToArea();
        w.ClearToast(); w.Render(); w.Render();
    }
    static void CheckAlpha(MainWindow& w) {
        const auto& area = w.m_lay.term;
        const auto& fm = w.m_r.Metrics();
        auto alpha = [&](int row) { return Pixel(w.m_r, (int)(area.left + fm.cellW * 2.5f),
                                                       (int)(area.top + fm.cellH * (row + .5f))) >> 24; };
        const int expected = (int)std::lround(w.m_cfg.opacity * 255);
        assert(std::abs((int)alpha(1) - expected) <= 1); // explicit application background
        assert(std::abs((int)alpha(3) - expected) <= 1); // default background
    }
    static void SelectThemeThroughSettings(MainWindow& w, int index) {
        w.m_view = MainWindow::View::Settings;
        w.m_settingsTab = 0;
        const float scale = w.m_lay.scale;
        w.m_mainScroll = std::floor(250 * scale);
        w.Render(); // includes the same clipping/scroll calculation as the real UI
        const float left = w.m_lay.main.left + std::floor(190 * scale);
        const float right = std::min(w.m_lay.main.right - std::floor(22 * scale),
                                     w.m_lay.main.left + std::floor(682 * scale));
        const float pad = std::floor(2 * scale);
        float width = right - left;
        const bool second = index >= 5;
        if (second) width = std::floor(width * 4.f / 5.f);
        const float x = left + pad + (width - 2 * pad) / (second ? 4.f : 5.f) * ((second ? index-5 : index) + .5f);
        const float y = w.m_lay.main.top + std::floor(502 * scale) - w.m_mainScroll +
                        (second ? std::floor(38 * scale) : 0) + std::floor(17 * scale);
        const LPARAM point = MAKELPARAM((int)x, (int)y);
        w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, point); w.Render();
        w.WndProc(WM_LBUTTONUP, 0, point); w.Render();
        if (w.m_cfg.colorScheme != index) {
            w.SaveScreenshot(L"theme-click-failure.png");
            std::cerr << "Theme click failed at " << x << "," << y << " expected=" << index << " actual=" << w.m_cfg.colorScheme << "\n";
        }
        assert(w.m_cfg.colorScheme == index);
        Settings saved; saved.Load(w.m_dataDir); assert(saved.colorScheme == index);
        if (w.m_dpi == 96 && index == 2) {
            w.Render(); w.Render(); // populate both flip-chain buffers after the click
            assert(w.SaveScreenshot(L"theme-settings.png"));
        }
        w.m_view = MainWindow::View::Terminal;
        w.Render(); w.Render();
        const auto& area = w.m_lay.term; const auto& fm = w.m_r.Metrics();
        const auto pixel = Pixel(w.m_r, (int)(area.left + fm.cellW * 2.5f), (int)(area.top + fm.cellH * 3.5f));
        const uint32_t bg = index < 8 ? theme::Schemes[index].bg : w.m_cfg.customBgColor;
        for (int shift : {0,8,16})
            assert(std::abs(int((pixel >> shift) & 255) - int(std::lround(((bg >> shift) & 255) * w.m_cfg.opacity))) <= 1);
    }
    static void WordTests() {
        Screen s; s.Resize(12, 5); VtParser p(s);
        const std::string text = "abc/def-ghijkl xyz\r\n\xC3\xA7\xE4\xB8\xAD! Z";
        p.Feed(text.data(), text.size());
        int x0, x1; int64_t y0, y1;
        assert(s.WordRangeAt(1, 1, x0, y0, x1, y1));
        assert(s.TextInAbsRange(x0,y0,x1,y1) == "abc/def-ghijkl"); // soft wrap, punctuation kept
        assert(s.WordRangeAt(2, 2, x0, y0, x1, y1)); // second cell of a CJK glyph
        assert(s.TextInAbsRange(x0,y0,x1,y1) == "\xC3\xA7\xE4\xB8\xAD!");
        assert(!s.WordRangeAt(4, 2, x0,y0,x1,y1));
        assert(s.WordRangeAt(5, 2, x0,y0,x1,y1));
        assert(x0 == x1 && s.TextInAbsRange(x0,y0,x1,y1) == "Z");
        // Retained history is selectable, hard newlines still delimit tokens.
        const std::string lines = "\r\nrow3\r\nrow4\r\nrow5";
        p.Feed(lines.data(), lines.size()); s.ScrollViewLines(1);
        assert(s.WordRangeAt(1,1,x0,y0,x1,y1));
        assert(s.TextInAbsRange(x0,y0,x1,y1) == "abc/def-ghijkl");
    }
    static bool HasColor(Renderer& renderer, D2D1_RECT_F area, uint32_t rgb) {
#if defined(_WIN32)
        Microsoft::WRL::ComPtr<ID3D11Texture2D> buffer, staging;
        assert(SUCCEEDED(renderer.m_swap->GetBuffer(0, IID_PPV_ARGS(&buffer))));
        D3D11_TEXTURE2D_DESC desc{}; buffer->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        assert(SUCCEEDED(renderer.m_d3d->CreateTexture2D(&desc, nullptr, &staging)));
        renderer.m_d3dCtx->CopyResource(staging.Get(), buffer.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        assert(SUCCEEDED(renderer.m_d3dCtx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)));
        bool found = false;
        for (int y=(int)area.top; y<std::min((int)desc.Height,(int)area.bottom); ++y)
            for (int x=(int)area.left; x<std::min((int)desc.Width,(int)area.right); ++x) {
                uint32_t px; memcpy(&px, (char*)map.pData+y*map.RowPitch+x*4, 4);
                int delta = 0;
                for (int shift : {0,8,16}) delta += std::abs((int)((px>>shift)&255)-(int)((rgb>>shift)&255));
                if (delta < 25) found = true;
            }
        renderer.m_d3dCtx->Unmap(staging.Get(), 0);
        return found;
#else
        const int x0 = std::max(0, (int)area.left);
        const int y0 = std::max(0, (int)area.top);
        const int x1 = std::min((int)renderer.Width(), (int)area.right);
        const int y1 = std::min((int)renderer.Height(), (int)area.bottom);
        if (x1 <= x0 || y1 <= y0) return false;
        const bool useBuf = renderer.m_readbackBuf.size() == (size_t)renderer.Width() * renderer.Height();
        if (useBuf) {
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    const uint32_t px = renderer.m_readbackBuf[(size_t)(renderer.Height() - 1 - y) * renderer.Width() + (size_t)x];
                    int delta = 0;
                    for (int shift : {0,8,16}) delta += std::abs((int)((px>>shift)&255)-(int)((rgb>>shift)&255));
                    if (delta < 25) return true;
                }
            }
            return false;
        }
        const int w = x1 - x0, h = y1 - y0;
        std::vector<uint32_t> pixels((size_t)w * h, 0);
        glReadPixels(x0, (int)renderer.Height() - y1, w, h, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
        for (uint32_t px : pixels) {
            int delta = 0;
            for (int shift : {0,8,16}) delta += std::abs((int)((px>>shift)&255)-(int)((rgb>>shift)&255));
            if (delta < 25) return true;
        }
        return false;
#endif
    }
    static void SessionNamesAndColors(MainWindow& w) {
        w.m_tabs.clear(); w.m_tabLayouts.clear(); w.m_labelCache.clear();
        w.m_view = MainWindow::View::Terminal; w.m_cfg.opacity = 1.f; w.m_sidebarOpen = true;
        Host host; host.label = L"Raspberry Pi"; host.address = L"fixture.invalid";
        auto make = [&] {
            auto t = std::make_shared<TerminalTab>(); t->SetSshSession(host); t->SetSshStage(SshStage::Connected);
            return t;
        };
        auto first=make(), second=make(), third=make(), split=make();
        for (const auto& tab : {first, second, third}) {
            w.m_tabs.push_back(tab); w.m_tabLayouts.push_back(std::make_unique<PaneLayout>(tab));
        }
        w.m_tabLayouts[2]->SplitActive(SplitDirection::Vertical, split);
        w.ComputeLayout();
        assert(first->Title()==L"Raspberry Pi" && second->Title()==L"Raspberry Pi 1");
        assert(third->Title()==L"Raspberry Pi 2" && split->Title()==L"Raspberry Pi 3");
        second->SetCustomTitle(L"Production");
        const std::string text = "\x1b]0;C:\\Windows\\System32\\OpenSSH\\ssh.exe\x07"
            "Welcome to Ubuntu 24.04.4 LTS\r\n\r\n"
            " * Documentation: https://help.ubuntu.com\r\n\r\n"
            "System information\r\nSystem load: 0.44   Temperature: 51.4 C\r\n"
            "Memory usage: 50%   Processes: 256\r\n\r\n"
            "*** System restart required ***\r\n\r\n"
            "user@raspberrypi5:~$ ";
        for (size_t i=0; i<2; ++i) {
            w.m_active=i; Settle(w);
            VtParser parser(w.m_tabs[i]->screen()); parser.Feed(text.data(),text.size());
        }
        assert(first->Title()==L"Raspberry Pi" && first->screen().title.find(L"ssh.exe")!=std::wstring::npos);
        w.m_cfg.restoreSessions=true; assert(w.SaveSession());
        std::ifstream saved(std::filesystem::path(w.m_dataDir)/"session.json");
        const std::string json((std::istreambuf_iterator<char>(saved)),{});
        assert(json.find("Raspberry Pi 3")!=std::string::npos && json.find("autoTitle")!=std::string::npos);
        assert(json.find("Production")!=std::string::npos);
        // Reorder and reset a manual title without renumbering any automatic title.
        std::swap(w.m_tabs[0],w.m_tabs[1]); std::swap(w.m_tabLayouts[0],w.m_tabLayouts[1]);
        w.EnsureSessionTitles(); assert(second->Title()==L"Production");
        second->SetCustomTitle(L""); assert(second->Title()==L"Raspberry Pi 1");
        std::swap(w.m_tabs[0],w.m_tabs[1]); std::swap(w.m_tabLayouts[0],w.m_tabLayouts[1]);
        for (int scheme : {0,2,5,6}) {
            w.m_cfg.colorScheme=scheme; w.ApplyColorScheme();
            for (size_t i=0; i<2; ++i) {
                w.m_active=i; Settle(w);
                const auto before = w.m_tabs[i]->screen().TextInRange(0,0,79,10);
                const auto& fm=w.m_r.Metrics(); const auto& a=w.m_lay.term;
                const auto prompt = D2D1::RectF(a.left,a.top+10*fm.cellH,a.left+4*fm.cellW,a.top+11*fm.cellH);
                assert(HasColor(w.m_r,prompt,theme::Ansi[2]));
                w.m_cfg.highlightPlainText=false; Settle(w);
                assert(HasColor(w.m_r,prompt,theme::TermFg));
                w.m_cfg.highlightPlainText=true; Settle(w);
                assert(w.m_tabs[i]->screen().TextInRange(0,0,79,10)==before);
            }
        }
        // Fullscreen TUIs keep their default colors; highlights are never applied
        // in the alternate screen. Selection also keeps the terminal's own colors.
        w.m_active=0;
        VtParser alt(first->screen());
        const std::string enterAlt="\x1b[?1049h\x1b[Huser@host:~$ "; alt.Feed(enterAlt.data(),enterAlt.size());
        Settle(w);
        const auto& a=w.m_lay.term; const auto& fm=w.m_r.Metrics();
        assert(HasColor(w.m_r,D2D1::RectF(a.left,a.top,a.left+4*fm.cellW,a.top+fm.cellH),theme::TermFg));
        const std::string leaveAlt="\x1b[?1049l"; alt.Feed(leaveAlt.data(),leaveAlt.size());
        w.m_cfg.colorScheme=2; w.ApplyColorScheme(); w.m_active=0; Settle(w);
        ShowWindow(w.m_hwnd,SW_RESTORE);
        SetWindowPos(w.m_hwnd,nullptr,120,100,1280,820,SWP_NOZORDER|SWP_NOACTIVATE);
        Settle(w);
        assert(w.SaveScreenshot(L"ssh-theme-and-names.png"));
        std::cout << "PASS: Hub names/suffixes/manual overrides/persisted split names; uncolored SSH prompt pixels in 4 themes, 2 sessions\n";
    }
    static void SplitTabPreservesTitle(MainWindow& w) {
        w.m_tabs.clear(); w.m_tabLayouts.clear(); w.m_labelCache.clear();
        w.m_view = MainWindow::View::Terminal;
        Host host; host.label = L"Raspberry Pi"; host.address = L"fixture.invalid";
        auto make = [&] {
            auto t = std::make_shared<TerminalTab>(); t->SetSshSession(host); t->SetSshStage(SshStage::Connected);
            return t;
        };
        auto tabA = make(), tabB = make();
        for (const auto& tab : {tabA, tabB}) {
            w.m_tabs.push_back(tab);
            w.m_tabLayouts.push_back(std::make_unique<PaneLayout>(tab));
        }
        w.m_active = 0;
        w.ComputeLayout();
        Settle(w);
        assert(w.TabTitle(0) == L"Raspberry Pi" && w.TabTitle(1) == L"Raspberry Pi 1");

        // Rename Tab 0 through the UI modal flow, then split it twice and switch panes.
        w.StartRenameTab(0);
        w.m_renameTabText = L"Prod API";
        w.OnKeyDown(VK_RETURN, false);
        Settle(w);
        assert(w.TabTitle(0) == L"Prod API" && w.TabCustomTitle(0) == L"Prod API");
        assert(!w.m_labelCache.empty() && w.m_labelCache[0].src == L"Prod API");

        auto paneA2 = make();
        w.m_tabLayouts[0]->SplitActive(SplitDirection::Vertical, paneA2);
        w.m_tabs[0] = w.m_tabLayouts[0]->GetFocusedTab();
        assert(w.m_tabs[0] == paneA2);
        w.ComputeLayout();
        Settle(w);
        assert(w.TabTitle(0) == L"Prod API" && w.m_labelCache[0].src == L"Prod API");

        auto paneA3 = make();
        w.m_tabLayouts[0]->SplitActive(SplitDirection::Horizontal, paneA3);
        w.m_tabs[0] = w.m_tabLayouts[0]->GetFocusedTab();
        w.CyclePaneFocus(true);
        w.ComputeLayout();
        Settle(w);
        assert(w.TabTitle(0) == L"Prod API" && w.m_labelCache[0].src == L"Prod API");

        // Closing the original primary pane must still preserve the tab's assigned custom name.
        const uint32_t origPaneId = w.m_tabLayouts[0]->FindPaneIdByTab(tabA.get());
        assert(origPaneId != 0 && w.m_tabLayouts[0]->ClosePane(origPaneId));
        w.m_tabs[0] = w.m_tabLayouts[0]->GetFocusedTab();
        w.ComputeLayout();
        Settle(w);
        assert(w.TabTitle(0) == L"Prod API" && w.m_labelCache[0].src == L"Prod API");

        // Splitting an unrenamed tab must also keep its original tab title rather than jumping to the split pane's suffix.
        auto paneB2 = make();
        w.m_tabLayouts[1]->SplitActive(SplitDirection::Vertical, paneB2);
        w.m_tabs[1] = w.m_tabLayouts[1]->GetFocusedTab();
        assert(w.m_tabs[1] == paneB2);
        w.ComputeLayout();
        Settle(w);
        assert(w.TabTitle(1) == L"Raspberry Pi 1" && w.m_labelCache[1].src == L"Raspberry Pi 1");

        // Persisting session while a newly split pane is focused must still save the tab's customTitle.
        w.m_cfg.restoreSessions = true;
        assert(w.SaveSession());
        std::ifstream saved(std::filesystem::path(w.m_dataDir) / "session.json");
        const std::string json((std::istreambuf_iterator<char>(saved)), {});
        assert(json.find("Prod API") != std::string::npos);

        // Resetting custom title clears it cleanly across split panes.
        w.SetTabCustomTitle(0, L"");
        Settle(w);
        assert(w.TabCustomTitle(0).empty() && w.TabTitle(0) != L"Prod API");

#if !defined(_WIN32)
        // Verify real Linux terminal modifier shortcuts (Ctrl+Left, Ctrl+Right, Ctrl+Backspace, Ctrl+Delete)
        // end-to-end against an interactive bash readline PTY session!
        assert(ModifierCode() == 1);
        LinuxSetModifiers(MOD_CONTROL);
        assert(ModifierCode() == 5);
        assert(CsiFinal('D', ModifierCode(), false) == "\x1b[1;5D");
        assert(CsiFinal('C', ModifierCode(), false) == "\x1b[1;5C");
        assert(CsiTilde(3, ModifierCode()) == "\x1b[3;5~");
        LinuxSetModifiers(MOD_ALT);
        assert(ModifierCode() == 3);
        assert(CsiFinal('D', ModifierCode(), false) == "\x1b[1;3D");
        LinuxSetModifiers(0);

        ShellProfile bashProf;
        bashProf.id = L"test:bash";
        bashProf.name = L"Bash";
        bashProf.kind = ProfileKind::Custom;
        bashProf.rawCommand = L"/bin/bash --noprofile --norc -i";
        bashProf.env.push_back({L"PS1", L"$ "});
        bashProf.env.push_back({L"INPUTRC", L"/etc/inputrc"});
        auto liveBash = std::make_shared<TerminalTab>();
        std::wstring startErr;
        assert(liveBash->Start(bashProf, 80, 24, w.m_hwnd, WM_PTY_DATA, &startErr));
        w.m_tabs.clear(); w.m_tabLayouts.clear(); w.m_labelCache.clear();
        w.m_tabs.push_back(liveBash);
        w.m_tabLayouts.push_back(std::make_unique<PaneLayout>(liveBash));
        w.m_active = 0;
        w.m_view = MainWindow::View::Terminal;
        w.m_ui.SetFocus(0);
        w.ComputeLayout();
        Settle(w);

        auto pumpPty = [&](int waitMs) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
            while (std::chrono::steady_clock::now() < deadline) {
                liveBash->Pump();
                w.Tick();
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        };
        pumpPty(200);

        // Type: "echo alpha beta gamma"
        for (wchar_t ch : std::wstring(L"echo alpha beta gamma")) w.OnChar(ch, false);
        pumpPty(80);
        // Ctrl+Left jumps before "gamma"; Ctrl+Backspace deletes "beta "; Ctrl+Delete deletes "gamma"; type "OK" + Enter
        LinuxSetModifiers(MOD_CONTROL);
        w.OnKeyDown(VK_LEFT, false);
        w.OnKeyDown(VK_BACK, false);
        w.OnKeyDown(VK_DELETE, false);
        LinuxSetModifiers(0);
        w.OnKeyDown('O', false); w.OnChar(L'O', false);
        w.OnKeyDown('K', false); w.OnChar(L'K', false);
        w.OnKeyDown(VK_RETURN, false); w.OnChar(L'\r', false);

        bool sawEditedOutput = false;
        for (int attempt = 0; attempt < 40 && !sawEditedOutput; ++attempt) {
            pumpPty(40);
            const std::string dump = liveBash->screen().TextInRange(0, 0, 79, 23);
            if (dump.find("\nalpha OK") != std::string::npos || dump.find("alpha OK\n") != std::string::npos) {
                sawEditedOutput = true;
            }
        }
        liveBash->Close();
        assert(sawEditedOutput);

        // Verify per-tab Kubernetes YAML isolation across close & reopen (Tab 0=A, Tab 1=B, Tab 2=C):
        // Neither daemon reattach nor cold restart may overwrite A and B with the last-selected C.yaml!
        {
            const auto k8sFixtureDir = std::filesystem::path(w.m_dataDir) / "k8s-src";
            std::filesystem::create_directories(k8sFixtureDir);
            auto writeKube = [&](const char* file, const char* ctx) {
                const auto p = k8sFixtureDir / file;
                std::ofstream(p) << "apiVersion: v1\nkind: Config\ncurrent-context: " << ctx
                                 << "\nclusters:\n- name: " << ctx << "\n  cluster:\n    server: https://127.0.0.1:6443\n"
                                 << "contexts:\n- name: " << ctx << "\n  context:\n    cluster: " << ctx << "\n";
                return p.wstring();
            };
            K8sManager::Instance().Init(w.m_dataDir);
            assert(K8sManager::Instance().ImportYamlFile(writeKube("cluster-a.yaml", "ctx-a")));
            assert(K8sManager::Instance().ImportYamlFile(writeKube("cluster-b.yaml", "ctx-b")));
            assert(K8sManager::Instance().ImportYamlFile(writeKube("cluster-c.yaml", "ctx-c")));

            std::wstring pathA, pathB, pathC;
            for (const auto& kc : K8sManager::Instance().Kubeconfigs()) {
                const auto fn = std::filesystem::path(kc.path).filename().string();
                if (fn == "cluster-a.yaml") pathA = kc.path;
                else if (fn == "cluster-b.yaml") pathB = kc.path;
                else if (fn == "cluster-c.yaml") pathC = kc.path;
            }
            assert(!pathA.empty() && !pathB.empty() && !pathC.empty());

            w.m_profiles = { bashProf };
            w.m_cfg.restoreSessions = true;
            w.m_cfg.k8sAutoEnv = true;
            w.m_tabs.clear(); w.m_tabLayouts.clear(); w.m_labelCache.clear();
            for (int i = 0; i < 3; ++i) {
                auto t = std::make_shared<TerminalTab>();
                assert(t->Start(bashProf, 80, 24, w.m_hwnd, WM_PTY_DATA, &startErr));
                w.m_tabs.push_back(t);
                w.m_tabLayouts.push_back(std::make_unique<PaneLayout>(t));
            }
            pumpPty(180);

            w.m_active = 0; K8sManager::Instance().SetActiveKubeconfig(0);
            assert(w.ExportKubeconfigToTerminals(true, false, pathA) == 1);
            w.m_active = 1;
            assert(w.ExportKubeconfigToTerminals(true, false, pathB) == 1);
            w.m_active = 2;
            // Make cluster-c the global last-selected kubeconfig!
            for (size_t ki = 0; ki < K8sManager::Instance().Kubeconfigs().size(); ++ki) {
                if (K8sManager::Instance().Kubeconfigs()[ki].path == pathC) {
                    K8sManager::Instance().SetActiveKubeconfig(ki);
                    break;
                }
            }
            assert(w.ExportKubeconfigToTerminals(true, false, pathC) == 1);
            pumpPty(120);

            // 1) Detach + RestoreSession (daemon reattach path)
            assert(w.SaveSession());
            for (auto& lay : w.m_tabLayouts) for (auto& t : lay->GetAllTabs()) t->Detach();
            w.m_tabs.clear(); w.m_tabLayouts.clear();
            assert(w.RestoreSession() && w.m_tabs.size() == 3);
            assert(w.m_tabs[0]->KubeconfigPath() == pathA);
            assert(w.m_tabs[1]->KubeconfigPath() == pathB);
            assert(w.m_tabs[2]->KubeconfigPath() == pathC);

            // 2) Full cold restart (daemon stopped -> fresh bash processes spawned per tab)
            assert(w.SaveSession());
            for (auto& lay : w.m_tabLayouts) for (auto& t : lay->GetAllTabs()) t->Close();
            w.m_tabs.clear(); w.m_tabLayouts.clear();
            {
                auto req = json::Value::Object(); json::Value resp;
                req["action"] = "stop";
                SessionDaemon::Request(req, resp);
            }
            assert(w.RestoreSession() && w.m_tabs.size() == 3);
            assert(w.m_tabs[0]->KubeconfigPath() == pathA);
            assert(w.m_tabs[1]->KubeconfigPath() == pathB);
            assert(w.m_tabs[2]->KubeconfigPath() == pathC);

            pumpPty(180);
            assert(w.m_tabs.size() == 3);
            for (size_t i = 0; i < 3; ++i) {
                w.m_tabs[i]->Write("basename \"$KUBECONFIG\"\r");
            }
            bool gotA = false, gotB = false, gotC = false;
            for (int attempt = 0; attempt < 40 && !(gotA && gotB && gotC); ++attempt) {
                pumpPty(40);
                assert(w.m_tabs.size() == 3);
                gotA = w.m_tabs[0]->screen().TextInRange(0, 0, 79, 23).find("cluster-a.yaml") != std::string::npos;
                gotB = w.m_tabs[1]->screen().TextInRange(0, 0, 79, 23).find("cluster-b.yaml") != std::string::npos;
                gotC = w.m_tabs[2]->screen().TextInRange(0, 0, 79, 23).find("cluster-c.yaml") != std::string::npos;
            }
            for (auto& lay : w.m_tabLayouts) for (auto& t : lay->GetAllTabs()) t->Close();
            w.m_tabs.clear(); w.m_tabLayouts.clear();
            assert(gotA && gotB && gotC);
        }

        {
            auto req = json::Value::Object(); json::Value resp;
            req["action"] = "stop";
            SessionDaemon::Request(req, resp);
        }
#endif
        std::cout << "PASS: split panes preserve custom and primary tab titles; Ctrl+Arrow/Backspace/Delete jump and edit words in bash\n";
    }
    static void TabDragReorderTest(MainWindow& w) {
        w.m_tabs.clear(); w.m_tabLayouts.clear(); w.m_labelCache.clear();
        w.m_tabScroll = 0; w.m_active = 0; w.m_view = MainWindow::View::Terminal;
        w.m_renamingTab = false;
        Host host; host.label = L"Node"; host.address = L"fixture.invalid";
        auto make = [&](const wchar_t* title) {
            auto t = std::make_shared<TerminalTab>();
            t->SetSshSession(host);
            t->SetSshStage(SshStage::Connected);
            t->SetCustomTitle(title);
            return t;
        };
        auto alpha = make(L"Alpha");
        auto beta  = make(L"Prod Split");
        auto gamma = make(L"Gamma");
        auto delta = make(L"Delta");
        for (const auto& tab : {alpha, beta, gamma, delta}) {
            w.m_tabs.push_back(tab);
            w.m_tabLayouts.push_back(std::make_unique<PaneLayout>(tab));
        }
        auto betaSplit = make(L"");
        w.m_tabLayouts[1]->SplitActive(SplitDirection::Vertical, betaSplit);
        w.m_tabs[1] = w.m_tabLayouts[1]->GetFocusedTab();
        w.ComputeLayout();
        Settle(w);

        assert(w.m_lay.tabs.size() == 4);
        assert(!w.MoveTab(0, 0) && !w.MoveTab(0, 99) && !w.MoveTab(99, 0));

        auto slotCx = [&](size_t slot) {
            return (w.m_lay.tabs[slot].left + w.m_lay.tabs[slot].right) * 0.5f;
        };
        const float cx0 = slotCx(0), cx1 = slotCx(1), cx2 = slotCx(2), cx3 = slotCx(3);
        const int cy = (int)((w.m_lay.tabs[0].top + w.m_lay.tabs[0].bottom) * 0.5f);

        w.m_cfg.restoreSessions = true;

        // 1. Sub-threshold move does not trigger drag or reorder.
        w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((int)cx0, cy));
        assert(w.m_active == 0 && w.m_tabDragIndex == 0 && !w.m_tabDragging);
        w.WndProc(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((int)cx0 + 2, cy));
        assert(!w.m_tabDragging && w.m_tabs[0] == alpha);

        // 2. Drag Alpha (0) -> Beta (1) -> Gamma (2), render floating pill, then drop.
        w.WndProc(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((int)cx1, cy));
        assert(w.m_tabDragging && w.m_active == 1 && w.m_tabs[1] == alpha);
        w.WndProc(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((int)cx2, cy));
        assert(w.m_tabDragging && w.m_active == 2 && w.m_tabs[2] == alpha);
        w.Render();
        w.WndProc(WM_LBUTTONUP, 0, MAKELPARAM((int)cx2, cy));

        assert(w.m_tabDragIndex == -1 && !w.m_tabDragging);
        assert(w.m_active == 2 && w.m_tabs[2] == alpha);
        assert(w.m_tabs[0] == w.m_tabLayouts[0]->GetFocusedTab());
        assert(w.m_tabLayouts[0]->PaneCount() == 2 && w.TabCustomTitle(0) == L"Prod Split");
        assert(w.m_tabs[1] == gamma && w.m_tabs[3] == delta);

        // Verify persisted order and activeTab in session.json.
        {
            std::ifstream saved(std::filesystem::path(w.m_dataDir) / "session.json");
            const std::string raw((std::istreambuf_iterator<char>(saved)), {});
            bool ok = false;
            auto root = json::Value::parse(raw, &ok);
            assert(ok);
            assert(root["activeTab"].as_int() == 2);
            assert(root["tabs"].size() == 4);
            assert(root["tabs"][0]["customTitle"].as_string() == "Prod Split");
            assert(root["tabs"][1]["customTitle"].as_string() == "Gamma");
            assert(root["tabs"][2]["customTitle"].as_string() == "Alpha");
            assert(root["tabs"][3]["customTitle"].as_string() == "Delta");
        }

        // 3. Drag Delta (3) left to slot 0 and commit.
        w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((int)cx3, cy));
        w.WndProc(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((int)cx2, cy));
        w.WndProc(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((int)cx0, cy));
        w.WndProc(WM_LBUTTONUP, 0, MAKELPARAM((int)cx0, cy));
        assert(w.m_tabs[0] == delta && w.m_active == 0);
        assert(w.m_tabs[1] == w.m_tabLayouts[1]->GetFocusedTab() && w.TabCustomTitle(1) == L"Prod Split");
        assert(w.m_tabs[2] == gamma && w.m_tabs[3] == alpha);

        // 4. Mid-drag Esc cancels and restores original order.
        w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM((int)cx0, cy));
        w.WndProc(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((int)cx2, cy));
        assert(w.m_tabDragging && w.m_tabs[2] == delta);
        w.OnKeyDown(VK_ESCAPE, false);
        assert(w.m_tabDragIndex == -1 && !w.m_tabDragging);
        assert(w.m_tabs[0] == delta && w.m_active == 0);
        assert(w.m_tabs[2] == gamma && w.m_tabs[3] == alpha);

        // 5. Double-click still opens tab rename modal.
        w.WndProc(WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM((int)cx0, cy));
        assert(w.m_renamingTab && w.m_renameTabIdx == 0);
        w.OnKeyDown(VK_ESCAPE, false);
        assert(!w.m_renamingTab);

        std::cout << "PASS: drag-and-drop tab reordering, split-pane title preservation, Esc cancel, and session persistence\n";
    }
    static void SftpMouseNavigation(MainWindow& w) {
        const auto parent = std::filesystem::absolute("ui-sftp-fixture");
        std::filesystem::create_directories(parent / "child");
        w.m_sftp = std::make_unique<SftpController>(w.m_inv);
        w.m_sftp->SetLocalPath(parent.wstring());
        w.m_view = MainWindow::View::Sftp; w.Render();
        const int hitX = (int)w.m_lay.main.left + 90, hitY = (int)w.m_lay.main.top + 132 + 28 + 14;
        assert(w.SftpItemAtPoint(w.m_sftp.get(), false, hitX, hitY) == L"child");
        assert(w.SftpItemAtPoint(w.m_sftp.get(), false, hitX, (int)w.m_lay.main.top).empty());
        auto doubleClick = [&](int row) {
            const auto p = MAKELPARAM((int)(w.m_lay.main.left + 90), (int)(w.m_lay.main.top + 132 + row*28 + 14));
            w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, p); w.Render();
            w.WndProc(WM_LBUTTONUP, 0, p); w.Render();
            w.WndProc(WM_LBUTTONDBLCLK, MK_LBUTTON, p); w.Render();
            w.WndProc(WM_LBUTTONUP, 0, p); w.Render();
        };
        doubleClick(1); // '..', then child
        assert(std::filesystem::path(w.m_sftp->LocalPath()) == parent / "child");
        doubleClick(0);
        assert(std::filesystem::path(w.m_sftp->LocalPath()) == parent); // exactly one parent, never two
        w.m_view = MainWindow::View::Terminal;
    }
    static void NonTerminalSplitAndErrorOverlayAndHotkeyTest(MainWindow& w) {
        // 1. SFTP tab must disable Split and Broadcast and never trigger an error overlay
        w.NewSftpTab(nullptr);
        Settle(w);
        assert(w.Active() && w.Active()->IsSftp());
        assert(!w.CanSplitOrBroadcast());
        const size_t panesBefore = w.m_tabLayouts[w.m_active]->PaneCount();
        auto clickRect = [&](const D2D1_RECT_F& r) {
            const LPARAM pt = MAKELPARAM((int)((r.left + r.right) * 0.5f), (int)((r.top + r.bottom) * 0.5f));
            w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, pt); w.Render();
            w.WndProc(WM_LBUTTONUP, 0, pt); w.Render();
        };
        clickRect(w.m_lay.btnSplitV);
        clickRect(w.m_lay.btnSplitH);
        clickRect(w.m_lay.btnSync);
        w.SplitActiveTab(SplitDirection::Vertical);
        w.ToggleBroadcastMode();
        assert(w.m_tabLayouts[w.m_active]->PaneCount() == panesBefore);
        assert(!w.IsBroadcastMode());
        assert(w.m_error.empty());

        // 2. Error overlay must be closable via [X] button, click, and ESC
        w.m_error = L"Simulated session error";
        Settle(w);
        const D2D1_RECT_F errBox = w.ErrorOverlayRect();
        const D2D1_RECT_F closeBtn = D2D1::RectF(errBox.right - 36 * w.m_lay.scale, errBox.top + 8 * w.m_lay.scale,
                                                 errBox.right - 8 * w.m_lay.scale, errBox.top + 34 * w.m_lay.scale);
        clickRect(closeBtn);
        assert(w.m_error.empty());

        w.m_error = L"Simulated session error 2";
        Settle(w);
        w.OnKeyDown(VK_ESCAPE, false);
        assert(w.m_error.empty());

        // 3. Two-key Global Shortcut capture (Ctrl + P and Key1 + Key2)
        const int origVk = w.m_cfg.quakeHotkeyVk;
        const int origVk2 = w.m_cfg.quakeHotkeyVk2;
        const int origMods = w.m_cfg.quakeHotkeyMods;

        w.m_captureHotkey = true;
        w.m_captureMods = 0; w.m_captureFirstVk = 0; w.m_captureStep = 0;
        w.OnKeyDown(VK_CONTROL, false);
        assert(w.m_captureHotkey && (w.m_captureMods & MOD_CONTROL) != 0);
        w.OnKeyDown('P', false);
        assert(!w.m_captureHotkey);
        assert(w.m_cfg.quakeHotkeyVk == 'P' && (w.m_cfg.quakeHotkeyMods & MOD_CONTROL) != 0 && w.m_cfg.quakeHotkeyVk2 == 0);

        w.m_captureHotkey = true;
        w.m_captureMods = 0; w.m_captureFirstVk = 0; w.m_captureStep = 0;
        w.OnKeyDown('K', false);
        assert(w.m_captureHotkey && w.m_captureStep == 1 && w.m_captureFirstVk == 'K');
        w.OnKeyDown('L', false);
        assert(!w.m_captureHotkey);
        assert(w.m_cfg.quakeHotkeyVk == 'K' && w.m_cfg.quakeHotkeyVk2 == 'L');

        w.m_cfg.quakeHotkeyVk = origVk;
        w.m_cfg.quakeHotkeyVk2 = origVk2;
        w.m_cfg.quakeHotkeyMods = origMods;
        w.m_cfg.Save(w.m_dataDir);

        // Close the SFTP tab to restore previous state
        w.CloseTab(w.m_active);
        Settle(w);
    }
    static void StartupAndExternalSftpUploadTest(MainWindow& w) {
        // 1. Isolated Windows Startup Registry Test (never touches real HKCU Run key)
        const bool realBefore = IsLaunchAtStartupEnabled();
        assert(SetLaunchAtStartup(true));  // safe no-op when binary != FullTerminal.exe
        assert(IsLaunchAtStartupEnabled() == realBefore);

        const wchar_t* testSubKey = L"Software\\FullTerminal_RegressionTest\\Run";
        SetLaunchAtStartup(false, testSubKey);
        assert(!IsLaunchAtStartupEnabled(testSubKey));
        assert(SetLaunchAtStartup(true, testSubKey));
        assert(IsLaunchAtStartupEnabled(testSubKey));
#if defined(_WIN32)
        HKEY hk = nullptr;
        assert(RegOpenKeyExW(HKEY_CURRENT_USER, testSubKey, 0, KEY_READ, &hk) == ERROR_SUCCESS);
        wchar_t regVal[1024]{};
        DWORD regBytes = sizeof(regVal), regType = 0;
        assert(RegQueryValueExW(hk, L"FullTerminal", nullptr, &regType, reinterpret_cast<LPBYTE>(regVal), &regBytes) == ERROR_SUCCESS);
        RegCloseKey(hk);
        assert(std::wstring(regVal).find(L"--startup") != std::wstring::npos);
#else
        {
            const auto desktopFile = std::filesystem::temp_directory_path() /
                ("fullterminal-autostart-" + std::to_string((long)getuid())) /
                "Software/FullTerminal_RegressionTest/Run/fullterminal.desktop";
            std::ifstream in(desktopFile);
            const std::string txt((std::istreambuf_iterator<char>(in)), {});
            assert(txt.find("--startup") != std::string::npos);
        }
#endif
        assert(SetLaunchAtStartup(false, testSubKey));
        assert(!IsLaunchAtStartupEnabled(testSubKey));
#if defined(_WIN32)
        RegDeleteKeyW(HKEY_CURRENT_USER, testSubKey);
        RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\FullTerminal_RegressionTest");
#endif

        // 2. Startup Visor launch starts hidden in tray (does not cover desktop at login)
        w.SetStartupLaunch(true);
        w.EnterQuakeMode(!w.m_startupLaunch);
        assert(w.InQuake() && w.m_quakeState == MainWindow::QuakeState::Hidden);
        w.ExitQuakeMode();
        w.SetStartupLaunch(false);
        ShowWindow(w.m_hwnd, SW_RESTORE);
        Settle(w);

        // 3. External Drag-and-Drop onto SFTP immediately shows Upload HUD Banner
        struct DropMockRemote : RemoteSftpFileSystem {
            using RemoteSftpFileSystem::RemoteSftpFileSystem;
            std::vector<FileItem> List(const std::wstring&, std::wstring*) override { return {}; }
            std::wstring CurrentPath() const override { return L"/var/www"; }
            bool Upload(const std::wstring&, const std::wstring&, bool, std::wstring*, std::function<void(int)> prog) override {
                if (prog) prog(65);
                if (prog) prog(100);
                return true;
            }
        };
        const auto extDropFile = std::filesystem::absolute("ui-sftp-fixture/external-drop.tar.gz");
        std::filesystem::create_directories(extDropFile.parent_path());
        std::ofstream(extDropFile) << "archive-payload";
        Host h; h.address = L"prod.example.internal"; h.label = L"Prod";
        w.m_sftp = std::make_unique<SftpController>(w.m_inv,
            [&](const Host& host) { return std::make_shared<DropMockRemote>(host, w.m_inv); });
        w.m_sftp->ConnectRemote(h);
        for (int i = 0; i < 500 && w.m_sftp->Busy(); ++i) { w.m_sftp->Poll(); Sleep(1); }
        assert(w.m_sftp->RemoteState() == SftpConnectionState::Connected);
        w.m_view = MainWindow::View::Sftp;
        w.OnFilesDropped({extDropFile.wstring()}, POINT{520, 300});
        assert(w.m_sftp->HasTransferBanner());
        assert(w.m_sftp->CurrentTransfer().kind == TransferKind::Upload);
        w.Render(); // renders live in-progress or completed Upload HUD Banner
        for (int i = 0; i < 500 && w.m_sftp->Busy(); ++i) { w.m_sftp->Poll(); Sleep(1); }
        w.m_sftp->Poll();
        assert(w.m_sftp->HasTransferBanner());
        assert(w.m_sftp->CurrentTransfer().status == TransferStatus::Completed);
        w.Render();
        w.m_sftp->DismissTransferBanner();
        assert(!w.m_sftp->HasTransferBanner());
        w.m_view = MainWindow::View::Terminal;
        Settle(w);
    }
    static inline HWND m_dialog = nullptr;
    static void SftpModalSortAndSessionPolicyTest(MainWindow& w) {
        const auto modalDir = std::filesystem::absolute("ui-sftp-modal-fixture");
        std::error_code ec;
        std::filesystem::remove_all(modalDir, ec);
        std::filesystem::create_directories(modalDir);

        w.m_sftp = std::make_unique<SftpController>(w.m_inv);
        w.m_sftp->SetLocalPath(modalDir.wstring());
        w.m_view = MainWindow::View::Sftp;
        Settle(w);

        const float s = w.m_lay.scale;
        const float mid = std::floor((w.m_lay.main.left + w.m_lay.main.right) * 0.5f);
        const float leftL = w.m_lay.main.left;
        const float leftR = mid - 1.0f;
        const float pad = std::floor(14 * s);
        const float actY = w.m_lay.main.top + std::floor(10 * s) + std::floor(32 * s) + std::floor(30 * s);
        const float actMidY = actY + std::floor(12 * s);

        const std::wstring upAction = Tr(Msg::SftpUploadAction);
        const std::wstring newFileAction = L"+ " + std::wstring(TrText(L"File", L"Dosya"));
        const std::wstring newFolderAction = L"+ " + std::wstring(TrText(L"Folder", L"Klasör"));
        const float upW = std::max(std::floor(76 * s), w.m_r.MeasureText(upAction, 12.5f * s, true) + std::floor(20 * s));
        const float nfW = std::max(std::floor(68 * s), w.m_r.MeasureText(newFileAction, 12.5f * s) + std::floor(18 * s));
        const float ndW = std::max(std::floor(74 * s), w.m_r.MeasureText(newFolderAction, 12.5f * s) + std::floor(18 * s));

        const float nfCenterX = leftL + pad + upW + std::floor(6 * s) + nfW * 0.5f;
        const float ndCenterX = leftL + pad + upW + std::floor(6 * s) + nfW + std::floor(6 * s) + ndW * 0.5f;

        auto clickAt = [&](float x, float y) {
            const LPARAM pt = MAKELPARAM((int)x, (int)y);
            w.WndProc(WM_MOUSEMOVE, 0, pt);
            w.WndProc(WM_LBUTTONDOWN, MK_LBUTTON, pt); w.Render();
            w.WndProc(WM_LBUTTONUP, 0, pt); w.Render();
        };

        // 1. Clicking "+ Folder" must keep the modal open across Render() frames and create the folder on Enter
        clickAt(ndCenterX, actMidY);
        assert(w.m_sftpNewFolderPrompt);
        w.Render();
        assert(w.m_sftpNewFolderPrompt);
        for (wchar_t ch : std::wstring(L"created_folder")) w.WndProc(WM_CHAR, (WPARAM)ch, 0);
        w.OnKeyDown(VK_RETURN, false);
        w.Render();
        assert(!w.m_sftpNewFolderPrompt);
        assert(std::filesystem::is_directory(modalDir / "created_folder"));

        // 2. Clicking "+ File" must keep the modal open across Render() frames and create the file on Enter
        clickAt(nfCenterX, actMidY);
        assert(w.m_sftpNewFilePrompt);
        w.Render();
        assert(w.m_sftpNewFilePrompt);
        for (wchar_t ch : std::wstring(L"created_file.env")) w.WndProc(WM_CHAR, (WPARAM)ch, 0);
        w.OnKeyDown(VK_RETURN, false);
        w.Render();
        assert(!w.m_sftpNewFilePrompt);
        assert(std::filesystem::is_regular_file(modalDir / "created_file.env"));

        // 3. Clicking SFTP table column headers toggles sort field and ascending/descending order
        const float headLeft = leftL + pad;
        const float headRight = leftR - pad;
        const float headW = headRight - headLeft;
        const float headMidY = actY + std::floor(24 * s) + std::floor(8 * s) + std::floor(14 * s);
        const float colNameW = headW * 0.44f;
        const float colDateW = headW * 0.28f;
        const float colSizeW = headW * 0.14f;

        assert(w.m_sftp->LocalSortField() == SftpSortField::Name && w.m_sftp->LocalSortAsc());
        clickAt(headLeft + colNameW + 20.0f, headMidY);
        assert(w.m_sftp->LocalSortField() == SftpSortField::Date && w.m_sftp->LocalSortAsc());
        clickAt(headLeft + colNameW + 20.0f, headMidY);
        assert(w.m_sftp->LocalSortField() == SftpSortField::Date && !w.m_sftp->LocalSortAsc());
        clickAt(headLeft + colNameW + colDateW + 12.0f, headMidY);
        assert(w.m_sftp->LocalSortField() == SftpSortField::Size && w.m_sftp->LocalSortAsc());
        clickAt(headLeft + colNameW + colDateW + colSizeW + 12.0f, headMidY);
        assert(w.m_sftp->LocalSortField() == SftpSortField::Type && w.m_sftp->LocalSortAsc());
        clickAt(headLeft + 20.0f, headMidY);
        assert(w.m_sftp->LocalSortField() == SftpSortField::Name && w.m_sftp->LocalSortAsc());

        // 3b. Keyboard navigation keeps the selected row visible; Delete asks before touching the file
        for (int i = 0; i < 120; ++i) {
            wchar_t name[32]; swprintf(name, 32, L"key-%03d.txt", i);
            std::ofstream(modalDir / name) << i;
        }
        w.m_sftp->RefreshLocal();
        w.m_ui.SetFocus(0);
        w.m_sftpFocusRemote = false;
        w.Render();
        assert(w.HandleSftpKey(VK_END, false, false)); w.Render();
        assert(w.m_sftpSelLocal == L"key-119.txt" && w.m_sftpLocalScroll > 0.0f);
        const auto visible = [&](const wchar_t* name) {
            return std::any_of(w.m_sftpHitRows.begin(), w.m_sftpHitRows.end(), [&](const auto& row) { return row.name == name; });
        };
        assert(visible(L"key-119.txt") && !visible(L"key-000.txt"));
        assert(w.HandleSftpKey(VK_PRIOR, false, false)); w.Render();
        assert(w.m_sftpSelLocal < L"key-119.txt" && visible(w.m_sftpSelLocal.c_str()));
        assert(w.HandleSftpKey(VK_HOME, false, false)); w.Render();
        assert(w.m_sftpSelLocal == L".." && w.m_sftpLocalScroll == 0.0f);
#if defined(_WIN32) // answers the real confirmation box from a second thread
        const auto answer = [&](WPARAM button, const std::function<void()>& action) {
            const DWORD ui = GetCurrentThreadId();
            bool asked = false;
            std::thread user([&] {
                for (int i = 0; i < 2000 && !asked; ++i, Sleep(5)) {
                    EnumThreadWindows(ui, [](HWND h, LPARAM out) -> BOOL {
                        wchar_t cls[16]{};
                        GetClassNameW(h, cls, 16);
                        if (wcscmp(cls, L"#32770") != 0 || !IsWindowVisible(h)) return TRUE;
                        *reinterpret_cast<HWND*>(out) = h;
                        return FALSE;
                    }, reinterpret_cast<LPARAM>(&m_dialog));
                    if (m_dialog) { asked = true; PostMessageW(m_dialog, WM_COMMAND, button, 0); m_dialog = nullptr; }
                }
            });
            action();
            user.join();
            assert(asked);
        };
        w.m_sftpSelLocal = L"key-007.txt";
        answer(IDCANCEL, [&] { w.HandleSftpKey(VK_DELETE, false, false); });
        assert(std::filesystem::exists(modalDir / "key-007.txt") && w.m_sftpSelLocal == L"key-007.txt");
        answer(IDOK, [&] { w.HandleSftpKey(VK_DELETE, false, false); });
        assert(!std::filesystem::exists(modalDir / "key-007.txt") && w.m_sftpSelLocal.empty());
#endif
        w.Render();

        // 4. Settings sessionPolicyVersion migration & explicit user preference preservation
        const auto policyDir = std::filesystem::absolute("ui-session-policy-fixture");
        std::filesystem::remove_all(policyDir, ec);
        std::filesystem::create_directories(policyDir);
        {
            std::ofstream ini(policyDir / "settings.ini");
            ini << "restoreSessions = 0\nrunInBackground = 1\n";
        }
        Settings migrated;
        migrated.Load(policyDir.wstring());
        assert(migrated.restoreSessions == true && migrated.sessionPolicyVersion == 1);
        migrated.restoreSessions = false;
        migrated.Save(policyDir.wstring());
        Settings explicitOff;
        explicitOff.Load(policyDir.wstring());
        assert(explicitOff.restoreSessions == false && explicitOff.sessionPolicyVersion == 1);

        std::filesystem::remove_all(modalDir, ec);
        std::filesystem::remove_all(policyDir, ec);
        w.m_view = MainWindow::View::Terminal;
        Settle(w);
    }
public:
    static void Run() {
        WordTests();
        MainWindow w;
        w.m_dataDir = PortableDataDir();
        w.m_cfg.opacity = .5f; w.m_cfg.colorScheme = 2;
        w.m_cfg.quakeAnimDurationMs = 0;
        w.m_cfg.quakeHotkeyVk = VK_F24;
        w.m_cfg.quakeHotkeyMods = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
        w.m_clipboardWrite = &Copy; // Exercise UI copy dispatch without touching the user's clipboard.
        w.m_dpi = 96; w.m_sidebarOpen = false; w.m_focused = true;
        w.m_inst = GetModuleHandleW(nullptr);
        WNDCLASSW cls{}; cls.hInstance = w.m_inst;
        cls.lpszClassName = L"FullTerminal.PresentationRegression";
        cls.style = CS_DBLCLKS; cls.lpfnWndProc = MainWindow::WndProcStatic;
        assert(RegisterClassW(&cls));
        assert(CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, cls.lpszClassName, L"FullTerminal regression",
            WS_OVERLAPPEDWINDOW, 100, 100, 960, 640, nullptr, nullptr, w.m_inst, &w));
        w.m_ui.SetOwner(w.m_hwnd);
        std::wstring err; assert(w.m_r.Init(w.m_hwnd, 96, &err));
#if !defined(_WIN32)
        w.m_r.m_retainFrame = true;
#endif
        EnableWindowTransparency(w.m_hwnd);
        auto tab = std::make_shared<TerminalTab>();
        w.m_tabs.push_back(tab); w.m_tabLayouts.push_back(std::make_unique<PaneLayout>(tab));
        w.m_active = 0; w.m_view = MainWindow::View::Terminal;
        w.ApplyColorScheme(); w.OnResize(); Settle(w);
        VtParser parser(tab->screen());
        const std::string content = "\x1b[32mword/with-punctuation X\r\n\x1b[48;2;40;50;60m      \x1b[0m\r\n\x1b[?25l";
        parser.Feed(content.data(), content.size());
        const auto fg = tab->screen().pen().fg;
        const uint32_t schemeBg = theme::TermBg;
        Settle(w); CheckAlpha(w);
        assert(!tab->screen().CursorVisible());
        // Normal/maximized/Visor/full-height/normal all use the same surface alpha.
        for (int round = 0; round < 2; ++round) {
            ShowWindow(w.m_hwnd, SW_MAXIMIZE); Settle(w); CheckAlpha(w);
            w.EnterQuakeMode(); Settle(w); CheckAlpha(w);
            w.m_quakeFull = true; w.QuakeReapply(); Settle(w); CheckAlpha(w);
            w.ExitQuakeMode(); Settle(w); CheckAlpha(w);
            ShowWindow(w.m_hwnd, SW_RESTORE); Settle(w); CheckAlpha(w);
            assert(theme::TermBg == schemeBg && tab->screen().pen().fg == fg);
            assert(!tab->screen().CursorVisible());
        }
        for (float opacity : {.30f, .85f, 1.f}) {
            w.m_cfg.opacity = opacity; Settle(w); CheckAlpha(w);
        }
        w.m_cfg.opacity = .5f;
        // Select through actual mouse-down/render/mouse-up/render, not by calling ApplyColorScheme.
        for (UINT dpi : {96u, 144u}) {
            w.m_dpi = dpi; w.m_r.SetDpi(dpi); w.OnResize(); Settle(w);
            for (int scheme : {0, 2, 5, 7, 1, 6, 3, 4}) SelectThemeThroughSettings(w, scheme);
        }
        w.m_dpi = 96; w.m_r.SetDpi(96); w.OnResize(); Settle(w);
        auto point = [&](int col, int row) {
            const auto& fm = w.m_r.Metrics();
            return MAKELPARAM((int)(w.m_lay.term.left + (col+.5f)*fm.cellW),
                              (int)(w.m_lay.term.top + (row+.5f)*fm.cellH));
        };
        w.WndProc(WM_LBUTTONDBLCLK, MK_LBUTTON, point(4,0));
        assert(copied == L"word/with-punctuation" && w.m_sel.active);
        w.WndProc(WM_LBUTTONUP, 0, point(4,0));
        assert(w.m_sel.active);
        w.WndProc(WM_LBUTTONDBLCLK, MK_LBUTTON, point(22,0));
        assert(copied == L"X" && w.m_sel.x0 == w.m_sel.x1);
        w.WndProc(WM_LBUTTONUP, 0, point(22,0)); assert(w.m_sel.active);
        w.WndProc(WM_LBUTTONDBLCLK, MK_LBUTTON, point(21,0));
        assert(!w.m_sel.active && copied == L"X");
        w.ClearSelection();
        // A steady block cursor remains solid during the blink-off phase.
        tab->screen().SetCursorVisible(true); tab->screen().SetCursor(8,3);
        w.m_cfg.cursorStyle = 2; w.m_cursorOn = false; w.m_focused = true;
        Settle(w);
        const auto& fm = w.m_r.Metrics();
        assert((Pixel(w.m_r, (int)(w.m_lay.term.left+8.5f*fm.cellW),
                            (int)(w.m_lay.term.top+3.5f*fm.cellH)) >> 24) == 255);
        w.m_cursorOn = false; w.WndProc(WM_SETFOCUS, 0, 0); assert(w.m_cursorOn);
        SftpMouseNavigation(w); Settle(w);
        NonTerminalSplitAndErrorOverlayAndHotkeyTest(w);
        StartupAndExternalSftpUploadTest(w);
        SftpModalSortAndSessionPolicyTest(w);
        assert(w.SaveScreenshot(L"window-presentation.png"));
        SessionNamesAndColors(w);
        SplitTabPreservesTitle(w);
        TabDragReorderTest(w);
        DestroyWindow(w.m_hwnd);
        std::cout << "PASS: real window modes, GPU alpha, cursor, word selection/copy dispatch, Unicode/wrap/history\n";
    }
};
}
int main(int argc, char** argv) {
    if (argc >= 2 && std::string_view(argv[1]) == "--daemon") {
        return ft::SessionDaemon::RunStandalone();
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ft::WindowPresentationTest::Run();
    CoUninitialize();
}
