#include "model/TunnelModel.h"
#include "core/Platform.h"
#include "core/Utf8.h"
#include "core/I18n.h"

#if defined(_WIN32)
#include <shlwapi.h>
#else
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <fcntl.h>
#endif

#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstring>

namespace ft {

namespace {

std::wstring Trim(std::wstring s) {
    while (!s.empty() && iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    return s;
}

std::wstring GenerateId() {
    uint64_t tick = GetTickCount64();
    static uint32_t seq = 0;
    wchar_t buf[64];
    swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"tun_%llx_%x", static_cast<unsigned long long>(tick), ++seq);
    return buf;
}

void ParseTunnelsIni(const std::wstring& dataDir, std::vector<TunnelRule>& out) {
    out.clear();
    std::filesystem::path path = std::filesystem::path(dataDir) / "tunnels.ini";
    std::ifstream ifs(path);
    if (!ifs.is_open()) return;

    std::string line;
    TunnelRule cur;
    bool inRule = false;

    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::wstring wline = Utf8ToWide(line);
        wline = Trim(wline);
        if (wline.empty() || wline[0] == L'#') continue;

        if (wline == L"[tunnel]") {
            if (inRule && !cur.name.empty()) {
                out.push_back(cur);
            }
            cur = TunnelRule();
            inRule = true;
            continue;
        }

        size_t eq = wline.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring k = Trim(wline.substr(0, eq));
        std::wstring v = Trim(wline.substr(eq + 1));

        if (k == L"id") cur.id = v;
        else if (k == L"name") cur.name = v;
        else if (k == L"host_id") cur.hostId = v;
        else if (k == L"host_display") cur.hostDisplay = v;
        else if (k == L"type") cur.type = (TunnelType)_wtoi(v.c_str());
        else if (k == L"local_port") cur.localPort = _wtoi(v.c_str());
        else if (k == L"remote_host") cur.remoteHost = v;
        else if (k == L"remote_port") cur.remotePort = _wtoi(v.c_str());
        else if (k == L"autostart") cur.autoStart = (_wtoi(v.c_str()) != 0);
    }

    if (inRule && !cur.name.empty()) {
        out.push_back(cur);
    }
}

} // namespace

TunnelModel::TunnelModel(Inventory& inv) : m_inv(inv) {}

TunnelModel::~TunnelModel() {
    StopAll();
}

void TunnelModel::Load(const std::wstring& dataDir) {
    m_dataDir = dataDir;
    ParseTunnelsIni(dataDir, m_rules);
}

void TunnelModel::ReloadPreservingRunning(const std::wstring& dataDir) {
    CheckStatus();
    std::vector<TunnelRule> fresh;
    ParseTunnelsIni(dataDir, fresh);

    for (auto& oldR : m_rules) {
        if (!oldR.running) continue;
        bool transferred = false;
        for (auto& newR : fresh) {
            if (newR.id == oldR.id) {
                newR.running = oldR.running;
                newR.hProcess = oldR.hProcess;
                newR.pid = oldR.pid;
                newR.lastError = oldR.lastError;
                transferred = true;
                break;
            }
        }
        if (!transferred) {
#if defined(_WIN32)
            if (oldR.hProcess) {
                TerminateProcess(oldR.hProcess, 0);
                CloseHandle(oldR.hProcess);
                oldR.hProcess = nullptr;
            }
#else
            if (oldR.pid > 0) {
                kill(oldR.pid, SIGTERM);
                waitpid(oldR.pid, nullptr, WNOHANG);
            }
            oldR.hProcess = nullptr;
#endif
        }
        oldR.hProcess = nullptr;
        oldR.running = false;
        oldR.pid = 0;
    }

    m_dataDir = dataDir;
    m_rules = std::move(fresh);
}

void TunnelModel::Save(const std::wstring& dataDir) const {
    std::filesystem::path path = std::filesystem::path(dataDir) / "tunnels.ini";
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs.is_open()) return;

    ofs << "# FullTerminal Port Forwarding Tunnels\n";
    for (const auto& r : m_rules) {
        ofs << "\n[tunnel]\n";
        ofs << "id=" << WideToUtf8(r.id) << "\n";
        ofs << "name=" << WideToUtf8(r.name) << "\n";
        ofs << "host_id=" << WideToUtf8(r.hostId) << "\n";
        ofs << "host_display=" << WideToUtf8(r.hostDisplay) << "\n";
        ofs << "type=" << (int)r.type << "\n";
        ofs << "local_port=" << r.localPort << "\n";
        ofs << "remote_host=" << WideToUtf8(r.remoteHost) << "\n";
        ofs << "remote_port=" << r.remotePort << "\n";
        ofs << "autostart=" << (r.autoStart ? 1 : 0) << "\n";
    }
}

bool TunnelModel::AddRule(const std::wstring& name, const std::wstring& hostId,
                         TunnelType type, int localPort, const std::wstring& remoteHost, int remotePort,
                         bool autoStart, std::wstring* outId) {
    if (name.empty() || hostId.empty()) return false;
    TunnelRule r;
    r.id = GenerateId();
    r.name = name;
    r.hostId = hostId;
    if (Host* h = m_inv.FindHost(hostId)) {
        r.hostDisplay = h->Display();
    } else {
        r.hostDisplay = hostId;
    }
    r.type = type;
    r.localPort = localPort > 0 ? localPort : 8080;
    r.remoteHost = remoteHost.empty() ? L"localhost" : remoteHost;
    r.remotePort = remotePort > 0 ? remotePort : 80;
    r.autoStart = autoStart;
    if (outId) *outId = r.id;
    m_rules.push_back(r);

    if (!m_dataDir.empty()) Save(m_dataDir);
    return true;
}

bool TunnelModel::DeleteRule(const std::wstring& id) {
    StopTunnel(id);
    auto it = std::find_if(m_rules.begin(), m_rules.end(), [&](const TunnelRule& r) {
        return r.id == id;
    });
    if (it != m_rules.end()) {
        m_rules.erase(it);
        if (!m_dataDir.empty()) Save(m_dataDir);
        return true;
    }
    return false;
}

std::wstring TunnelModel::BuildTunnelCommand(const TunnelRule& rule, const Host& host, std::wstring* err) const {
    const std::wstring ssh = FindSshExe();
    if (ssh.empty()) {
        if (err) *err = L"ssh bulunamadi.";
        return {};
    }

    std::wstring cmd = L"\"" + ssh + L"\" -N"; // -N: Uzak kabuk calistirma, yalniz port ilet

    if (rule.type == TunnelType::Local) {
        // -L [local_ip:]local_port:remote_host:remote_port
        cmd += L" -L " + std::to_wstring(rule.localPort) + L":" + rule.remoteHost + L":" + std::to_wstring(rule.remotePort);
    } else if (rule.type == TunnelType::Remote) {
        // -R [remote_ip:]remote_port:local_host:local_port
        cmd += L" -R " + std::to_wstring(rule.remotePort) + L":" + rule.remoteHost + L":" + std::to_wstring(rule.localPort);
    } else if (rule.type == TunnelType::Dynamic) {
        // -D [local_ip:]local_port (SOCKS5 Proxy)
        cmd += L" -D " + std::to_wstring(rule.localPort);
    }

    if (host.port > 0 && host.port != 22) {
        cmd += L" -p " + std::to_wstring(host.port);
    }

    std::wstring user = Trim(host.username);
    std::wstring key = host.keyPath;
    std::wstring cert = host.certPath;

    if (!host.identityId.empty()) {
        for (const auto& id : m_inv.identities()) {
            if (id.id == host.identityId) {
                if (user.empty()) user = Trim(id.username);
                if (key.empty()) key = id.keyPath;
                if (cert.empty()) cert = id.certPath;
                break;
            }
        }
    }

    if (!key.empty()) {
        key = m_inv.ResolveKeyPath(key, host.id.empty() ? host.Display() : host.id);
        cmd += L" -i \"" + key + L"\"";
    }
    if (!cert.empty()) {
        cert = m_inv.ResolveCertPath(cert, host.id.empty() ? host.Display() : host.id);
        cmd += L" -o \"CertificateFile=" + cert + L"\"";
    }

    cmd += L" -o ServerAliveInterval=15";
    cmd += L" -o ExitOnForwardFailure=yes";
    cmd += L" -o StrictHostKeyChecking=accept-new";

    std::wstring target = host.address;
    if (!user.empty()) target = user + L"@" + target;
    cmd += L" \"" + target + L"\"";

    return cmd;
}

bool TunnelModel::StartTunnel(const std::wstring& id, std::wstring* err) {
    auto it = std::find_if(m_rules.begin(), m_rules.end(), [&](const TunnelRule& r) {
        return r.id == id;
    });
    if (it == m_rules.end()) {
        if (err) *err = L"Kural bulunamadi.";
        return false;
    }

#if defined(_WIN32)
    if (it->running && it->hProcess) {
        DWORD exitCode = 0;
        if (GetExitCodeProcess(it->hProcess, &exitCode) && exitCode == STILL_ACTIVE) {
            return true;
        }
    }
#else
    if (it->running && it->pid > 0) {
        if (kill(it->pid, 0) == 0) {
            return true;
        }
    }
#endif

    Host* host = m_inv.FindHost(it->hostId);
    if (!host) {
        if (err) *err = L"Tunel icin bagli host envanterde bulunamadi: " + it->hostDisplay;
        return false;
    }

    std::wstring cmd = BuildTunnelCommand(*it, *host, err);
    if (cmd.empty()) return false;

#if defined(_WIN32)
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    BOOL ok = CreateProcessW(
        nullptr, cmdBuf.data(),
        nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr,
        &si, &pi);

    if (!ok) {
        DWORD gle = GetLastError();
        if (err) *err = L"Tunel sureci baslatilamadi (kod " + std::to_wstring(gle) + L")";
        return false;
    }

    CloseHandle(pi.hThread);
    it->hProcess = pi.hProcess;
    it->pid = pi.dwProcessId;
    it->running = true;
    it->lastError.clear();

    return true;
#else
    pid_t pid = fork();
    if (pid < 0) {
        if (err) *err = L"Tunel fork basarisiz: " + Utf8ToWide(strerror(errno));
        return false;
    }
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        std::string cmdU8 = WideToUtf8(cmd);
        execl("/bin/sh", "sh", "-c", cmdU8.c_str(), nullptr);
        _exit(127);
    }
    it->pid = pid;
    it->hProcess = (HANDLE)(intptr_t)pid;
    it->running = true;
    it->lastError.clear();
    return true;
#endif
}

bool TunnelModel::StopTunnel(const std::wstring& id) {
    auto it = std::find_if(m_rules.begin(), m_rules.end(), [&](const TunnelRule& r) {
        return r.id == id;
    });
    if (it == m_rules.end()) return false;

#if defined(_WIN32)
    if (it->hProcess) {
        TerminateProcess(it->hProcess, 0);
        CloseHandle(it->hProcess);
        it->hProcess = nullptr;
    }
#else
    if (it->pid > 0) {
        kill(it->pid, SIGTERM);
        waitpid(it->pid, nullptr, WNOHANG);
    }
    it->hProcess = nullptr;
#endif
    it->running = false;
    it->pid = 0;
    return true;
}

void TunnelModel::StopAll() {
    for (auto& r : m_rules) {
#if defined(_WIN32)
        if (r.hProcess) {
            TerminateProcess(r.hProcess, 0);
            CloseHandle(r.hProcess);
            r.hProcess = nullptr;
        }
#else
        if (r.pid > 0) {
            kill(r.pid, SIGTERM);
            waitpid(r.pid, nullptr, WNOHANG);
        }
        r.hProcess = nullptr;
#endif
        r.running = false;
        r.pid = 0;
    }
}

void TunnelModel::CheckStatus() {
    for (auto& r : m_rules) {
#if defined(_WIN32)
        if (r.running && r.hProcess) {
            DWORD exitCode = 0;
            if (GetExitCodeProcess(r.hProcess, &exitCode) && exitCode != STILL_ACTIVE) {
                CloseHandle(r.hProcess);
                r.hProcess = nullptr;
                r.running = false;
                r.pid = 0;
                r.lastError = std::wstring(TrText(L"Tunnel closed (code ", L"Tünel kapandı (kod ")) + std::to_wstring(exitCode) + L")";
            }
        }
#else
        if (r.running && r.pid > 0) {
            int status = 0;
            pid_t wp = waitpid(r.pid, &status, WNOHANG);
            if (wp == r.pid || (wp == -1 && errno == ECHILD)) {
                r.hProcess = nullptr;
                r.running = false;
                r.pid = 0;
                r.lastError = L"Tünel kapandı";
            }
        }
#endif
    }
}

} // namespace ft
