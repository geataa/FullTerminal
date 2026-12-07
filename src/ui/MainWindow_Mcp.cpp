#include "ui/MainWindowInternal.h"
#if !defined(_WIN32)
#include <sys/prctl.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#include <thread>
#endif
#include "mcp/McpBridge.h"
#include "mcp/Json.h"
#include "database/Database.h"
#include <algorithm>
#include <cctype>
#include <sstream>

namespace ft {

LRESULT MainWindow::OnCopyData(HWND fromHwnd, const COPYDATASTRUCT* cds) {
#if defined(_WIN32)
    (void)fromHwnd;
    constexpr size_t mapCapacity = 4 * 1024 * 1024;
    if (!cds || cds->dwData != FT_IPC_MAGIC || !cds->lpData || cds->cbData == 0 || cds->cbData > mapCapacity) {
        return 0;
    }

    std::string payload(static_cast<const char*>(cds->lpData), cds->cbData);
    bool ok = false;
    json::Value envelope = json::Value::parse(payload, &ok);
    if (!ok || !envelope.is_object()) {
        return 0;
    }

    const std::string mapNameU8 = envelope["map"].as_string();
    if (mapNameU8.rfind("Local\\FullTerminal_Ipc_", 0) != 0 || mapNameU8.size() > 180) return 0;
    const std::wstring mapName = Utf8ToWide(mapNameU8);

    HANDLE hMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, mapName.c_str());
    if (!hMap) return 0;

    void* pBuf = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, mapCapacity);
    if (!pBuf) {
        CloseHandle(hMap);
        return 0;
    }

    json::Value resp = json::Value::Object();
    try {
        HandleMcpRequest(envelope["req"], resp);
    } catch (const std::exception& e) {
        resp["success"] = false;
        resp["error"] = std::string("Exception: ") + e.what();
    } catch (...) {
        resp["success"] = false;
        resp["error"] = "Unknown exception in FullTerminal GUI.";
    }

    std::string respStr = resp.dump();
    if (respStr.size() > mapCapacity - sizeof(uint32_t))
        respStr = "{\"success\":false,\"error\":\"GUI response exceeds IPC limit. Request fewer lines.\"}";
    const uint32_t len = static_cast<uint32_t>(respStr.size());

    memcpy(pBuf, &len, sizeof(uint32_t));
    memcpy(static_cast<char*>(pBuf) + sizeof(uint32_t), respStr.data(), len);

    UnmapViewOfFile(pBuf);
    CloseHandle(hMap);
    return 1;
#else
    (void)fromHwnd;
    (void)cds;
    return 0;
#endif
}

void MainWindow::HandleMcpRequest(const json::Value& req, json::Value& resp) {
    if (!req.is_object()) {
        resp["success"] = false;
        resp["error"] = "Invalid request format: expected JSON object.";
        return;
    }

    const std::string action = req["action"].as_string();
    const std::string subAction = req["sub_action"].as_string();
    Settings permissions; permissions.Load(m_dataDir);
    bool writes = false;
    bool needsExec = false;
    if (action == "split" || action == "prompt" || action == "swarm" || action == "k8s_push") {
        writes = true;
        needsExec = true;
    } else if (action == "record") {
        writes = (subAction != "status");
        needsExec = writes;
    } else if (action == "sync") {
        writes = true;
    } else if (action == "tunnel") {
        if (subAction == "start") {
            writes = true;
            needsExec = true;
        } else if (subAction == "stop") {
            writes = true;
        }
    } else if (action == "workspace") {
        if (subAction == "navigate") {
            writes = true;
        } else if (subAction == "open_tab") {
            writes = true;
            std::string k = req["kind"].as_string("shell");
            for (auto& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (k != "sftp" && k != "database") {
                needsExec = true;
            }
        }
    }
    if (!permissions.mcpEnabled || (writes && permissions.mcpReadOnly) || (needsExec && !permissions.mcpAllowRun)) {
        resp["success"] = false; resp["error"] = "MCP operation is disabled by settings."; return;
    }
    if (action == "list") {
        HandleMcpList(resp);
    } else if (action == "split") {
        HandleMcpSplit(req, resp);
    } else if (action == "prompt") {
        HandleMcpPrompt(req, resp);
    } else if (action == "read") {
        HandleMcpRead(req, resp);
    } else if (action == "focus") {
        HandleMcpFocus(req, resp);
    } else if (action == "sync") {
        HandleMcpSync(req, resp);
    } else if (action == "tunnel") {
        HandleMcpTunnel(req, resp);
    } else if (action == "workspace") {
        HandleMcpWorkspace(req, resp);
    } else if (action == "k8s_push") {
        HandleMcpK8sPush(req, resp);
    } else if (action == "swarm") {
        HandleMcpSwarm(req, resp);
    } else if (action == "record") {
        HandleMcpRecord(req, resp);
    } else {
        resp["success"] = false;
        resp["error"] = "Unknown MCP action: '" + action + "'. Valid actions: list, split, prompt, read, focus, sync, tunnel, workspace, k8s_push, swarm, record.";
    }
}

void MainWindow::HandleMcpList(json::Value& resp) {
    resp["success"] = true;
    resp["active_tab"] = static_cast<int64_t>(m_active);
    uint32_t activePane = 0;
    if (m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
        activePane = m_tabLayouts[m_active]->GetFocusedPaneId();
    }
    resp["active_pane"] = static_cast<int64_t>(activePane);

    json::Value tabsArr = json::Value::Array();
    for (size_t t = 0; t < m_tabLayouts.size(); ++t) {
        if (!m_tabLayouts[t]) continue;
        json::Value tObj = json::Value::Object();
        tObj["tab_id"] = static_cast<int64_t>(t);
        tObj["is_active"] = (t == m_active);

        std::wstring tabTitle = L"Tab " + std::to_wstring(t + 1);
        if (t < m_tabs.size() && m_tabs[t]) {
            tabTitle = TabTitle(t);
        }
        tObj["title"] = WideToUtf8(tabTitle);

        auto paneInfos = m_tabLayouts[t]->ComputeLayout(m_lay.term);
        json::Value panesArr = json::Value::Array();
        for (const auto& pi : paneInfos) {
            if (!pi.tab) continue;
            json::Value pObj = json::Value::Object();
            pObj["pane_id"] = static_cast<int64_t>(pi.id);
            pObj["is_focused"] = pi.isFocused;
            pObj["title"] = WideToUtf8(pi.tab->Title());
            pObj["profile"] = WideToUtf8(pi.tab->profile().name);
            pObj["alive"] = pi.tab->Alive();
            pObj["exited"] = pi.tab->Exited();
            pObj["dead"] = pi.tab->Dead();

            // Canli ajan durumunu al
            const auto& as = pi.tab->GetAgentStatus();
            json::Value asObj = json::Value::Object();
            asObj["state"] = AgentDetector::StateToString(as.state);
            asObj["kind"] = AgentDetector::KindToString(as.kind);
            asObj["rule_id"] = as.ruleId;
            asObj["matched_pattern"] = as.matchedPattern;
            asObj["detail"] = as.detail;
            pObj["agent_status"] = asObj;

            // Panel geometri koordinatlari
            json::Value geo = json::Value::Object();
            geo["left"] = static_cast<double>(pi.area.left);
            geo["top"] = static_cast<double>(pi.area.top);
            geo["right"] = static_cast<double>(pi.area.right);
            geo["bottom"] = static_cast<double>(pi.area.bottom);
            pObj["geometry"] = geo;

            panesArr.push_back(pObj);
        }
        tObj["panes"] = panesArr;
        tabsArr.push_back(tObj);
    }
    resp["tabs"] = tabsArr;
}

void MainWindow::HandleMcpSplit(const json::Value& req, json::Value& resp) {
    if (!m_r.Ready()) {
        resp["success"] = false;
        resp["error"] = "Renderer is not ready.";
        return;
    }

    if (m_tabs.empty() || m_tabLayouts.empty()) {
        if (!NewTab(DefaultProfileIndex())) {
            resp["success"] = false;
            resp["error"] = "Failed to create initial tab.";
            return;
        }
    }

    int64_t reqTab = req["tab_id"].as_int(-1);
    size_t targetTabIdx = (reqTab >= 0 && static_cast<size_t>(reqTab) < m_tabLayouts.size())
                          ? static_cast<size_t>(reqTab) : m_active;

    if (targetTabIdx >= m_tabLayouts.size() || !m_tabLayouts[targetTabIdx]) {
        resp["success"] = false;
        resp["error"] = "Target tab not found.";
        return;
    }

    SelectTab(targetTabIdx);
    if (Active() && Active()->IsDatabase()) {
        resp["success"]=false; resp["error"]="Database connections use SQL/table subtabs and cannot be split into terminal panes."; return;
    }

    const std::string dirStr = req["direction"].as_string("vertical");
    const SplitDirection dir = (dirStr == "horizontal") ? SplitDirection::Horizontal : SplitDirection::Vertical;

    const std::string sys = req["system"].as_string();
    ShellProfile p;
    Host sshHost;
    bool isSsh = false;

    auto LowerStr = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    const std::string lowSys = LowerStr(sys);

    if (sys.empty() || sys == "local") {
        if (auto* cur = Active()) p = cur->profile();
        else if (DefaultProfileIndex() < m_profiles.size()) p = m_profiles[DefaultProfileIndex()];
    } else if (lowSys.rfind("wsl:", 0) == 0 || lowSys.rfind("wsl/", 0) == 0) {
        const std::string distro = sys.substr(4);
        p.id = Utf8ToWide(sys);
        p.name = Utf8ToWide(distro);
        p.kind = ProfileKind::Wsl;
        p.badge = L"WSL";
        p.accent = 0x22C55E;
        p.wslDistro = Utf8ToWide(distro);
        p.rawCommand = ResolveTool(L"wsl.exe") + L" -d " + Utf8ToWide(distro);
        p.startDir = UserHomeDir();
    } else if (lowSys.rfind("docker:", 0) == 0 || lowSys.rfind("docker/", 0) == 0) {
        const std::string dName = sys.substr(7);
        p.id = Utf8ToWide(sys);
        p.name = L"Docker: " + Utf8ToWide(dName);
        p.kind = ProfileKind::Custom;
        p.badge = L"DKR";
        p.accent = 0x0EA5E9;
        p.rawCommand = ResolveTool(L"docker.exe") + L" exec -it " + Utf8ToWide(dName) + L" sh";
        p.startDir = UserHomeDir();
    } else if (const Host* foundHost = m_inv.FindHost(Utf8ToWide(sys))) {
        sshHost = *foundHost;
        isSsh = true;
    } else {
        bool foundProf = false;
        for (const auto& prof : m_profiles) {
            if (_wcsicmp(prof.id.c_str(), Utf8ToWide(sys).c_str()) == 0 ||
                _wcsicmp(prof.name.c_str(), Utf8ToWide(sys).c_str()) == 0) {
                p = prof;
                foundProf = true;
                break;
            }
        }
        if (!foundProf) {
            if (sys.find('@') != std::string::npos) {
                const size_t at = sys.find('@');
                sshHost.username = Utf8ToWide(sys.substr(0, at));
                sshHost.address = Utf8ToWide(sys.substr(at + 1));
                isSsh = true;
            } else {
                if (DefaultProfileIndex() < m_profiles.size()) p = m_profiles[DefaultProfileIndex()];
            }
        }
    }

    if (isSsh) {
        std::wstring cmdErr;
        const std::wstring cmd = m_inv.BuildSshCommand(sshHost, &cmdErr);
        if (cmd.empty()) {
            resp["success"] = false;
            resp["error"] = "Failed to build SSH command: " + WideToUtf8(cmdErr);
            return;
        }
        p.id = L"host:" + sshHost.id;
        p.name = sshHost.Display();
        p.badge = sshHost.production ? L"PROD" : L"SSH";
        p.accent = sshHost.production ? theme::Red : (sshHost.accent ? sshHost.accent : theme::Ac());
        p.rawCommand = cmd;
        p.startDir = UserHomeDir();
        p.kind = ProfileKind::Custom;
    }

    const FontMetrics& fm = m_r.Metrics();
    const int cols = std::max(8, static_cast<int>((m_lay.term.right - m_lay.term.left) / (fm.cellW * 2)));
    const int rows = std::max(2, static_cast<int>((m_lay.term.bottom - m_lay.term.top) / (fm.cellH * 2)));

    auto newTab = std::make_shared<TerminalTab>();
    if (isSsh) newTab->SetSshSession(sshHost);

    std::wstring startErr;
    if (!newTab->Start(p, cols, rows, m_hwnd, WM_PTY_DATA, &startErr)) {
        resp["success"] = false;
        resp["error"] = "Failed to start pane process: " + WideToUtf8(startErr);
        return;
    }

    if (m_tabLayouts[targetTabIdx]->CustomTitle().empty()) {
        const std::wstring existingCustom = TabCustomTitle(targetTabIdx);
        if (!existingCustom.empty()) {
            m_tabLayouts[targetTabIdx]->SetCustomTitle(existingCustom);
        }
    }
    m_tabLayouts[targetTabIdx]->SplitActive(dir, newTab);
    m_tabs[targetTabIdx] = m_tabLayouts[targetTabIdx]->GetFocusedTab();
    const uint32_t newPaneId = m_tabLayouts[targetTabIdx]->FindPaneIdByTab(newTab.get());

    const std::string initialCmd = req["command"].as_string();
    if (!initialCmd.empty()) {
        std::string cmdToSend = initialCmd;
        if (cmdToSend.back() != '\n') cmdToSend += "\n";
        newTab->Write(cmdToSend);
    }

    SetView(View::Terminal);
    SyncGridToArea();
    ComputeLayout();
    m_dirty = true;

    resp["success"] = true;
    resp["tab_id"] = static_cast<int64_t>(targetTabIdx);
    resp["pane_id"] = static_cast<int64_t>(newPaneId);
    resp["title"] = WideToUtf8(newTab->Title());
    resp["system"] = sys.empty() ? "local" : sys;
    resp["direction"] = (dir == SplitDirection::Horizontal) ? "horizontal" : "vertical";
}

void MainWindow::HandleMcpPrompt(const json::Value& req, json::Value& resp) {
    const int64_t tabId = req["tab_id"].as_int(-1);
    const int64_t paneId = req["pane_id"].as_int(0);
    std::string input = req["input"].as_string();
    const bool appendNewline = req.has("append_newline") ? req["append_newline"].as_bool(true) : true;

    const size_t tabIdx = (tabId >= 0 && static_cast<size_t>(tabId) < m_tabLayouts.size())
                          ? static_cast<size_t>(tabId) : m_active;

    if (tabIdx >= m_tabLayouts.size() || !m_tabLayouts[tabIdx]) {
        resp["success"] = false;
        resp["error"] = "Target tab not found.";
        return;
    }

    std::shared_ptr<TerminalTab> targetTab;
    uint32_t finalPaneId = 0;
    if (paneId <= 0) {
        targetTab = m_tabLayouts[tabIdx]->GetFocusedTab();
        finalPaneId = m_tabLayouts[tabIdx]->GetFocusedPaneId();
    } else {
        for (const auto& t : m_tabLayouts[tabIdx]->GetAllTabs()) {
            if (m_tabLayouts[tabIdx]->FindPaneIdByTab(t.get()) == static_cast<uint32_t>(paneId)) {
                targetTab = t;
                finalPaneId = static_cast<uint32_t>(paneId);
                break;
            }
        }
    }

    if (!targetTab) {
        resp["success"] = false;
        resp["error"] = "Target pane not found.";
        return;
    }

    if (appendNewline && (input.empty() || input.back() != '\n')) {
        input += "\n";
    }

    if(targetTab->IsDatabase()) {resp["success"]=false;resp["error"]="This is a database connection, not a terminal input target.";return;}
    targetTab->Write(input);

    resp["success"] = true;
    resp["tab_id"] = static_cast<int64_t>(tabIdx);
    resp["pane_id"] = static_cast<int64_t>(finalPaneId);
    resp["bytes_written"] = static_cast<int64_t>(input.size());
}

void MainWindow::HandleMcpRead(const json::Value& req, json::Value& resp) {
    const int64_t tabId = req["tab_id"].as_int(-1);
    const int64_t paneId = req["pane_id"].as_int(0);
    const int64_t tailLines = std::clamp<int64_t>(req["tail_lines"].as_int(25), 1, 500);

    const size_t tabIdx = (tabId >= 0 && static_cast<size_t>(tabId) < m_tabLayouts.size())
                          ? static_cast<size_t>(tabId) : m_active;

    if (tabIdx >= m_tabLayouts.size() || !m_tabLayouts[tabIdx]) {
        resp["success"] = false;
        resp["error"] = "Target tab not found.";
        return;
    }

    std::shared_ptr<TerminalTab> targetTab;
    uint32_t finalPaneId = 0;
    if (paneId <= 0) {
        targetTab = m_tabLayouts[tabIdx]->GetFocusedTab();
        finalPaneId = m_tabLayouts[tabIdx]->GetFocusedPaneId();
    } else {
        for (const auto& t : m_tabLayouts[tabIdx]->GetAllTabs()) {
            if (m_tabLayouts[tabIdx]->FindPaneIdByTab(t.get()) == static_cast<uint32_t>(paneId)) {
                targetTab = t;
                finalPaneId = static_cast<uint32_t>(paneId);
                break;
            }
        }
    }

    if (!targetTab) {
        resp["success"] = false;
        resp["error"] = "Target pane not found.";
        return;
    }

    const std::vector<std::string> lines = targetTab->screen().GetTailLines(static_cast<int>(tailLines));
    const AgentDetectionResult as = AgentDetector::Instance().Detect(lines, targetTab->Title(), targetTab->screen().IsAltBuffer());

    std::ostringstream oss;
    json::Value linesArr = json::Value::Array();
    for (size_t i = 0; i < lines.size(); ++i) {
        linesArr.push_back(lines[i]);
        oss << lines[i];
        if (i + 1 < lines.size()) oss << "\n";
    }

    resp["success"] = true;
    resp["tab_id"] = static_cast<int64_t>(tabIdx);
    resp["pane_id"] = static_cast<int64_t>(finalPaneId);
    resp["title"] = WideToUtf8(targetTab->Title());
    resp["lines"] = linesArr;
    resp["text"] = oss.str();
    resp["alive"] = targetTab->Alive();
    resp["exited"] = targetTab->Exited();
    resp["dead"] = targetTab->Dead();
    resp["exit_code"] = static_cast<int64_t>(targetTab->ExitCode());

    json::Value asObj = json::Value::Object();
    asObj["state"] = AgentDetector::StateToString(as.state);
    asObj["kind"] = AgentDetector::KindToString(as.kind);
    asObj["rule_id"] = as.ruleId;
    asObj["matched_pattern"] = as.matchedPattern;
    asObj["detail"] = as.detail;
    resp["agent_status"] = asObj;
}

void MainWindow::HandleMcpFocus(const json::Value& req, json::Value& resp) {
    const int64_t tabId = req["tab_id"].as_int(-1);
    const int64_t paneId = req["pane_id"].as_int(0);

    if (tabId >= 0 && static_cast<size_t>(tabId) < m_tabLayouts.size()) {
        SelectTab(static_cast<size_t>(tabId));
    }
    if (paneId > 0 && m_active < m_tabLayouts.size() && m_tabLayouts[m_active]) {
        m_tabLayouts[m_active]->SetFocusedPane(static_cast<uint32_t>(paneId));
        m_tabs[m_active] = m_tabLayouts[m_active]->GetFocusedTab();
    }

    SetView(View::Terminal);
    m_dirty = true;

    if (InQuake()) {
        if (m_quakeState != QuakeState::Visible) QuakeShow();
        ForceForeground();
    } else {
        RestoreFromTray();
        ForceForeground();
    }

    resp["success"] = true;
    resp["tab_id"] = static_cast<int64_t>(m_active);
    resp["pane_id"] = static_cast<int64_t>(m_tabLayouts.empty() ? 0 : m_tabLayouts[m_active]->GetFocusedPaneId());
}

void MainWindow::HandleMcpSync(const json::Value& req, json::Value& resp) {
    const std::string scope = req["scope"].as_string("all");
    if (scope != "all" && scope != "vault" && scope != "snippets" &&
        scope != "k8s" && scope != "tunnels" && scope != "databases") {
        resp["success"] = false;
        resp["error"] = "Unknown sync scope: '" + scope + "'.";
        return;
    }

    if (scope == "vault" || scope == "all") {
        Host editedSnapshot;
        bool preserveEdited = false;
        if (m_hostDirty && !m_selHost.empty()) {
            if (const Host* cur = m_inv.FindHost(m_selHost)) {
                editedSnapshot = *cur;
                preserveEdited = true;
            }
        }
        m_inv.Load(m_dataDir);
        if (preserveEdited) {
            if (Host* reloaded = m_inv.FindHost(m_selHost)) {
                *reloaded = std::move(editedSnapshot);
            }
        }
        m_knownHosts.Load();
        RefreshHubNodes(false);
    }
    if (scope == "snippets" || scope == "all") {
        m_snippets.Load(m_dataDir);
    }
    if (scope == "k8s" || scope == "all") {
        K8sManager::Instance().Rescan(m_dataDir);
        RefreshHubNodes(false);
    }
    if (scope == "tunnels" || scope == "all") {
        m_tunnels.ReloadPreservingRunning(m_dataDir);
    }
    if (scope == "databases" || scope == "all") {
        m_dbLoaded = true;
        m_dbError.clear();
        db::LoadProfiles(m_dataDir, m_dbProfiles, m_dbError);
    }

    const std::string toastMsg = req["toast"].as_string();
    if (!toastMsg.empty()) {
        Toast(Utf8ToWide(toastMsg));
    }
    m_dirty = true;
    resp["success"] = true;
    resp["scope"] = scope;
}

void MainWindow::HandleMcpTunnel(const json::Value& req, json::Value& resp) {
    const std::string subAction = req["sub_action"].as_string("status");
    if (subAction == "status") {
        m_tunnels.CheckStatus();
        json::Value rulesArr = json::Value::Array();
        for (const auto& r : m_tunnels.Rules()) {
            json::Value item = json::Value::Object();
            item["id"] = WideToUtf8(r.id);
            item["name"] = WideToUtf8(r.name);
            item["running"] = r.running;
            item["pid"] = static_cast<int64_t>(r.pid);
            item["last_error"] = WideToUtf8(r.lastError);
            rulesArr.push_back(item);
        }
        resp["success"] = true;
        resp["rules"] = rulesArr;
        return;
    }

    const std::string id = req["id"].as_string();
    if (id.empty()) {
        resp["success"] = false;
        resp["error"] = "Tunnel 'id' is required.";
        return;
    }
    const std::wstring wid = Utf8ToWide(id);

    if (subAction == "start") {
        m_tunnels.ReloadPreservingRunning(m_dataDir);
        const TunnelRule* found = nullptr;
        for (const auto& r : m_tunnels.Rules()) {
            if (r.id == wid) { found = &r; break; }
        }
        if (!found) {
            resp["success"] = false;
            resp["error"] = "Tunnel not found: " + id;
            return;
        }
        std::wstring err;
        if (!m_tunnels.StartTunnel(wid, &err)) {
            resp["success"] = false;
            resp["error"] = err.empty() ? "Failed to start tunnel." : WideToUtf8(err);
            return;
        }
        int64_t pid = 0;
        std::wstring tname;
        for (const auto& r : m_tunnels.Rules()) {
            if (r.id == wid) { pid = static_cast<int64_t>(r.pid); tname = r.name; break; }
        }
        Toast(TrText(L"Tunnel started: ", L"Tünel başlatıldı: ") + tname);
        m_dirty = true;
        resp["success"] = true;
        resp["id"] = id;
        resp["running"] = true;
        resp["pid"] = pid;
        return;
    }

    if (subAction == "stop") {
        const bool ok = m_tunnels.StopTunnel(wid);
        if (!ok) {
            resp["success"] = false;
            resp["error"] = "Tunnel not found: " + id;
            return;
        }
        Toast(TrText(L"Tunnel stopped", L"Tünel durduruldu"));
        m_dirty = true;
        resp["success"] = true;
        resp["id"] = id;
        resp["running"] = false;
        return;
    }

    resp["success"] = false;
    resp["error"] = "Unknown tunnel sub_action '" + subAction + "'. Valid: status, start, stop.";
}

void MainWindow::HandleMcpK8sPush(const json::Value& req, json::Value& resp) {
    K8sManager::Instance().Rescan(m_dataDir);
    const bool onlyActive = req["only_active_tab"].as_bool(false);
    const bool onlyIdle = req["only_idle_prompt"].as_bool(false);
    const std::wstring explicitPath = Utf8ToWide(req["kubeconfig_path"].as_string());
    const size_t updated = ExportKubeconfigToTerminals(onlyActive, onlyIdle, explicitPath);
    resp["success"] = true;
    resp["updated_terminals"] = static_cast<int64_t>(updated);
    resp["context"] = WideToUtf8(K8sManager::Instance().KubeContextSummary());
}

void MainWindow::HandleMcpWorkspace(const json::Value& req, json::Value& resp) {
    const std::string subAction = req["sub_action"].as_string();
    auto lowerStr = [](std::string s) {
        for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };

    if (subAction == "focus") {
        HandleMcpFocus(req, resp);
        return;
    }

    if (subAction == "navigate") {
        const std::string v = lowerStr(req["view"].as_string());
        View targetView = View::Terminal;
        if (v == "terminal") targetView = View::Terminal;
        else if (v == "hosts" || v == "hub") targetView = View::Hosts;
        else if (v == "sftp") targetView = View::Sftp;
        else if (v == "identities" || v == "keychain") targetView = View::Keychain;
        else if (v == "tunnels" || v == "port_forward") targetView = View::PortForward;
        else if (v == "snippets") targetView = View::Snippets;
        else if (v == "known_hosts") targetView = View::KnownHosts;
        else if (v == "logs") targetView = View::Logs;
        else if (v == "settings") targetView = View::Settings;
        else if (v == "databases" || v == "db") targetView = View::Databases;
        else {
            resp["success"] = false;
            resp["error"] = "Unknown view '" + v + "'. Valid: terminal, hosts, sftp, identities, tunnels, snippets, known_hosts, logs, settings, databases.";
            return;
        }

        SetView(targetView);
        const std::string toastMsg = req["toast"].as_string();
        if (!toastMsg.empty()) Toast(Utf8ToWide(toastMsg));
        m_dirty = true;
        resp["success"] = true;
        resp["view"] = v;
        return;
    }

    if (subAction == "open_tab") {
        if (!m_r.Ready()) {
            resp["success"] = false;
            resp["error"] = "Renderer is not ready.";
            return;
        }
        const std::string kind = lowerStr(req["kind"].as_string("shell"));

        auto findHostBySpec = [&](const std::string& spec) -> const Host* {
            if (spec.empty()) return nullptr;
            const std::wstring wspec = Utf8ToWide(spec);
            if (const Host* h = m_inv.FindHost(wspec)) return h;
            for (const auto& h : m_inv.hosts()) {
                if (_wcsicmp(h.Display().c_str(), wspec.c_str()) == 0 ||
                    _wcsicmp(h.address.c_str(), wspec.c_str()) == 0 ||
                    _wcsicmp(h.Target().c_str(), wspec.c_str()) == 0) {
                    return &h;
                }
            }
            return nullptr;
        };

        if (kind == "ssh") {
            if (!m_hostDirty) m_inv.Load(m_dataDir);
            const std::string hostSpec = req["host"].as_string();
            const Host* host = findHostBySpec(hostSpec);
            if (!host) {
                resp["success"] = false;
                resp["error"] = "SSH host not found in vault: " + hostSpec;
                return;
            }
            if (!ConnectHost(*host)) {
                resp["success"] = false;
                resp["error"] = m_error.empty() ? "Failed to open SSH tab." : WideToUtf8(m_error);
                return;
            }
            resp["success"] = true;
            resp["kind"] = "ssh";
            resp["tab_id"] = static_cast<int64_t>(m_active);
            resp["title"] = Active() ? WideToUtf8(Active()->Title()) : WideToUtf8(host->Display());
            return;
        }

        if (kind == "sftp") {
            if (!m_hostDirty) m_inv.Load(m_dataDir);
            const std::string hostSpec = req["host"].as_string();
            const Host* host = nullptr;
            if (!hostSpec.empty()) {
                host = findHostBySpec(hostSpec);
                if (!host) {
                    resp["success"] = false;
                    resp["error"] = "SFTP host not found in vault: " + hostSpec;
                    return;
                }
            }
            NewSftpTab(host);
            resp["success"] = true;
            resp["kind"] = "sftp";
            resp["tab_id"] = static_cast<int64_t>(m_active);
            resp["title"] = Active() ? WideToUtf8(Active()->Title()) : "SFTP";
            return;
        }

        if (kind == "k8s") {
            K8sManager::Instance().Rescan(m_dataDir);
            if (!NewK8sTab()) {
                resp["success"] = false;
                resp["error"] = m_error.empty() ? "Failed to open Kubernetes tab." : WideToUtf8(m_error);
                return;
            }
            resp["success"] = true;
            resp["kind"] = "k8s";
            resp["tab_id"] = static_cast<int64_t>(m_active);
            resp["title"] = Active() ? WideToUtf8(Active()->Title()) : "Kubernetes";
            return;
        }

        if (kind == "database") {
            m_dbLoaded = true;
            m_dbError.clear();
            db::LoadProfiles(m_dataDir, m_dbProfiles, m_dbError);
            const std::string profSpec = req["profile"].as_string();
            const std::wstring wspec = Utf8ToWide(profSpec);
            const db::Profile* found = nullptr;
            for (const auto& p : m_dbProfiles) {
                if (!wspec.empty() && (_wcsicmp(p.id.c_str(), wspec.c_str()) == 0 ||
                                       _wcsicmp(p.name.c_str(), wspec.c_str()) == 0)) {
                    found = &p;
                    break;
                }
            }
            if (!found) {
                resp["success"] = false;
                resp["error"] = "Database profile not found: " + profSpec;
                return;
            }
            NewDatabaseTab(*found);
            resp["success"] = true;
            resp["kind"] = "database";
            resp["tab_id"] = static_cast<int64_t>(m_active);
            resp["title"] = WideToUtf8(found->name);
            return;
        }

        if (kind == "shell") {
            const std::string sysSpec = req["system"].as_string();
            const std::wstring wsys = Utf8ToWide(sysSpec);
            size_t profIdx = DefaultProfileIndex();
            bool opened = false;
            if (!sysSpec.empty()) {
                const std::string lowSys = lowerStr(sysSpec);
                if (lowSys.rfind("wsl:", 0) == 0 || lowSys.rfind("wsl/", 0) == 0) {
                    ConnectionNode node;
                    node.type = NodeType::Wsl;
                    node.id = "wsl:" + sysSpec.substr(4);
                    node.name = sysSpec.substr(4);
                    opened = LaunchNode(node);
                } else {
                    for (size_t i = 0; i < m_profiles.size(); ++i) {
                        if (_wcsicmp(m_profiles[i].id.c_str(), wsys.c_str()) == 0 ||
                            _wcsicmp(m_profiles[i].name.c_str(), wsys.c_str()) == 0) {
                            profIdx = i;
                            break;
                        }
                    }
                    opened = NewTab(profIdx);
                }
            } else {
                opened = NewTab(profIdx);
            }
            if (!opened) {
                resp["success"] = false;
                resp["error"] = m_error.empty() ? "Failed to open shell tab." : WideToUtf8(m_error);
                return;
            }
            const std::string initCmd = req["command"].as_string();
            if (!initCmd.empty() && Active() && !Active()->IsDatabase()) {
                std::string cmd = initCmd;
                if (cmd.back() != '\n') cmd += "\n";
                Active()->Write(cmd);
            }
            resp["success"] = true;
            resp["kind"] = "shell";
            resp["tab_id"] = static_cast<int64_t>(m_active);
            resp["title"] = Active() ? WideToUtf8(Active()->Title()) : "Shell";
            return;
        }

        resp["success"] = false;
        resp["error"] = "Unknown tab kind '" + kind + "'. Valid: shell, ssh, sftp, k8s, database.";
        return;
    }

    resp["success"] = false;
    resp["error"] = "Unknown workspace sub_action '" + subAction + "'. Valid: open_tab, focus, navigate.";
}

void MainWindow::ToggleSessionRecording() {
    TerminalTab* t = Active();
    if (!t) return;

    if (t->IsRecording()) {
        std::wstring savedPath;
        t->StopRecording(&savedPath);
        std::wstring name = savedPath;
        size_t slash = name.rfind(L'\\');
        if (slash != std::wstring::npos) name = name.substr(slash + 1);
        Toast(std::wstring(Tr(Msg::LogsStopRecording)) + L": " + name);
        m_dirty = true;
    } else {
        std::wstring recDir = m_dataDir + FT_PATH_SEP L"recordings";
        CreateDirectoryW(recDir.c_str(), nullptr);

        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t fname[128];
        swprintf_s(fname, L"session_%04d%02d%02d_%02d%02d%02d.ftrec",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::wstring fullPath = recDir + FT_PATH_SEP + fname;

        if (t->StartRecording(fullPath)) {
            Toast(std::wstring(Tr(Msg::LogsRecordSession)) + L": " + std::wstring(fname));
            m_dirty = true;
        }
    }
}

void MainWindow::HandleMcpRecord(const json::Value& req, json::Value& resp) {
    const std::string subAction = req.has("sub_action") ? req["sub_action"].as_string() : "toggle";
    TerminalTab* t = Active();
    if (!t) {
        resp["success"] = false;
        resp["error"] = "No active terminal tab.";
        return;
    }

    if (subAction == "start") {
        if (t->IsRecording()) {
            resp["success"] = true;
            resp["message"] = "Session is already recording.";
            resp["recording"] = true;
            if (t->Recorder()) resp["file_path"] = WideToUtf8(t->Recorder()->FilePath());
            return;
        }
        std::wstring recDir = m_dataDir + FT_PATH_SEP L"recordings";
        CreateDirectoryW(recDir.c_str(), nullptr);
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t fname[128];
        swprintf_s(fname, L"session_%04d%02d%02d_%02d%02d%02d.ftrec",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::wstring fullPath = recDir + FT_PATH_SEP + fname;
        if (req.has("file_path")) {
            std::string cp = req["file_path"].as_string();
            if (!cp.empty()) fullPath = Utf8ToWide(cp);
        }
        bool ok = t->StartRecording(fullPath);
        resp["success"] = ok;
        resp["recording"] = ok;
        resp["file_path"] = WideToUtf8(fullPath);
        if (ok) {
            Toast(std::wstring(Tr(Msg::LogsRecordSession)) + L": " + std::wstring(fname));
            m_dirty = true;
        }
    } else if (subAction == "stop") {
        if (!t->IsRecording()) {
            resp["success"] = true;
            resp["message"] = "Session was not recording.";
            resp["recording"] = false;
            return;
        }
        std::wstring saved;
        bool ok = t->StopRecording(&saved);
        resp["success"] = ok;
        resp["recording"] = false;
        resp["file_path"] = WideToUtf8(saved);
        Toast(std::wstring(Tr(Msg::LogsStopRecording)) + L": " + Tr(Msg::ToastSaved));
        m_dirty = true;
    } else if (subAction == "status") {
        resp["success"] = true;
        resp["recording"] = t->IsRecording();
        if (t->IsRecording() && t->Recorder()) {
            resp["file_path"] = WideToUtf8(t->Recorder()->FilePath());
            resp["duration_seconds"] = t->Recorder()->DurationSeconds();
            resp["event_count"] = static_cast<int64_t>(t->Recorder()->EventCount());
            resp["total_bytes"] = static_cast<int64_t>(t->Recorder()->TotalBytes());
        }
    } else {
        ToggleSessionRecording();
        resp["success"] = true;
        resp["recording"] = t->IsRecording();
        if (t->IsRecording() && t->Recorder()) {
            resp["file_path"] = WideToUtf8(t->Recorder()->FilePath());
        }
    }
}

} // namespace ft

namespace ft {
#if defined(_WIN32)
void MainWindow::SyncMcpHttp() {
    const std::wstring signature = std::to_wstring(m_cfg.mcpEnabled) + L":" +
        std::to_wstring(m_cfg.mcpHttp) + L":" + std::to_wstring(m_cfg.mcpPort) + L":" + m_cfg.mcpToken;
    if (signature == m_httpSignature) {
        if (m_httpProcess && WaitForSingleObject(m_httpProcess, 0) == WAIT_OBJECT_0) {
            DWORD code = 0; GetExitCodeProcess(m_httpProcess, &code);
            CloseHandle(m_httpProcess); m_httpProcess = nullptr;
            if (m_httpJob) { CloseHandle(m_httpJob); m_httpJob = nullptr; }
            if (code) Toast(TrText(L"MCP HTTP could not start. Check port and token.", L"MCP HTTP başlatılamadı. Port ve token değerini kontrol et."));
        }
        return;
    }
    m_httpSignature = signature;
    if (m_httpJob) { CloseHandle(m_httpJob); m_httpJob = nullptr; }
    if (m_httpProcess) { WaitForSingleObject(m_httpProcess, 2000); CloseHandle(m_httpProcess); m_httpProcess = nullptr; }
    if (!m_cfg.mcpEnabled || !m_cfg.mcpHttp) return;
    if (m_cfg.mcpToken.size() < 32) {
        Toast(TrText(L"MCP HTTP needs a token of at least 32 characters.", L"MCP HTTP için en az 32 karakterli token gerekli."));
        return;
    }
    m_cfg.Save(m_dataDir);
    m_httpJob = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!m_httpJob || !SetInformationJobObject(m_httpJob, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        if (m_httpJob) CloseHandle(m_httpJob); m_httpJob = nullptr; return;
    }
    wchar_t exe[32768]{}; GetModuleFileNameW(nullptr, exe, 32768);
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --mcp-http";
    STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        if (AssignProcessToJobObject(m_httpJob, pi.hProcess)) { m_httpProcess = pi.hProcess; ResumeThread(pi.hThread); }
        else { TerminateProcess(pi.hProcess, 1); CloseHandle(pi.hProcess); }
        CloseHandle(pi.hThread);
    }
    if (!m_httpProcess) { CloseHandle(m_httpJob); m_httpJob = nullptr; }
}
#else
// Linux: Windows'taki "is nesnesi + KILL_ON_JOB_CLOSE" yerine ayri surec + PR_SET_PDEATHSIG.
// GUI kapanirsa/olurse cocuk SIGTERM alir; ayar degisince eski surec durdurulup yenisi baslar.
void MainWindow::StopLinuxMcpHttp(int waitMs) {
    if (m_lnxHttpPid <= 0) return;
    ::kill(m_lnxHttpPid, SIGTERM);
    int status = 0;
    for (int waited = 0; waited < waitMs; waited += 20) {
        if (::waitpid(m_lnxHttpPid, &status, WNOHANG) == m_lnxHttpPid) { m_lnxHttpPid = -1; return; }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ::kill(m_lnxHttpPid, SIGKILL);
    ::waitpid(m_lnxHttpPid, &status, 0);
    m_lnxHttpPid = -1;
}
void MainWindow::SyncMcpHttp() {
    const std::wstring signature = std::to_wstring(m_cfg.mcpEnabled) + L":" +
        std::to_wstring(m_cfg.mcpHttp) + L":" + std::to_wstring(m_cfg.mcpPort) + L":" + m_cfg.mcpToken;
    if (signature == m_httpSignature) {
        if (m_lnxHttpPid > 0) {
            int status = 0;
            if (::waitpid(m_lnxHttpPid, &status, WNOHANG) == m_lnxHttpPid) {
                m_lnxHttpPid = -1;
                const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
                if (code) Toast(TrText(L"MCP HTTP could not start. Check port and token.", L"MCP HTTP başlatılamadı. Port ve token değerini kontrol et."));
            }
        }
        return;
    }
    m_httpSignature = signature;
    StopLinuxMcpHttp(2000);
    if (!m_cfg.mcpEnabled || !m_cfg.mcpHttp) return;
    if (m_cfg.mcpToken.size() < 32) {
        Toast(TrText(L"MCP HTTP needs a token of at least 32 characters.", L"MCP HTTP için en az 32 karakterli token gerekli."));
        return;
    }
    m_cfg.Save(m_dataDir);
    std::string exe;
    if (const char* appimage = getenv("APPIMAGE"); appimage && *appimage) exe = appimage;
    else {
        char buf[4096]{};
        const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (n > 0) exe.assign(buf, (size_t)n);
    }
    if (exe.empty()) return;
    const pid_t parent = ::getpid();
    const pid_t pid = ::fork();
    if (pid < 0) return;
    if (pid == 0) {
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (::getppid() != parent) _exit(1);
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) { ::dup2(devnull, 0); ::dup2(devnull, 1); ::dup2(devnull, 2); if (devnull > 2) ::close(devnull); }
        ::execl(exe.c_str(), exe.c_str(), "--mcp-http", (char*)nullptr);
        _exit(127);
    }
    m_lnxHttpPid = pid;
}
#endif
}
