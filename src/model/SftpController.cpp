#include "model/SftpModel.h"
#include "core/I18n.h"
#include "core/Platform.h"
#if defined(_WIN32)
#include <windows.h>
#include <shlwapi.h>
#include <shellapi.h>
#endif
#include <filesystem>
#include <algorithm>
#include <utility>

namespace ft {
namespace {
constexpr wchar_t kLocalSep = FT_PATH_SEP[0]; // yerel dosya sistemi ayiricisi
bool ValidName(const std::wstring& name) {
    return !name.empty() && name != L"." && name != L".." &&
           name.find_first_of(L"/\\\r\n") == std::wstring::npos;
}
std::wstring Join(const std::wstring& path, const std::wstring& name, wchar_t separator) {
    return path + (path.empty() || path.back() == separator ? L"" : std::wstring(1, separator)) + name;
}
std::wstring Parent(const std::wstring& path) {
    auto p = path;
    while (p.size() > 1 && p.back() == L'/') p.pop_back();
    auto slash = p.rfind(L'/');
    return slash == std::wstring::npos || slash == 0 ? L"/" : p.substr(0, slash);
}
void AddParent(std::vector<FileItem>& items, const std::wstring& path) {
    items.erase(std::remove_if(items.begin(), items.end(), [](const auto& i) { return i.name == L".."; }), items.end());
    if (path != L"/") {
        FileItem item; item.name = L".."; item.path = Parent(path); item.isDir = true; item.kind = L"folder";
        items.insert(items.begin(), item);
    }
}
struct ProgressThrottle {
    ULONGLONG lastNotify = 0;
    int lastPct = -1;
};
std::wstring BaseName(std::wstring path) {
    while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
#if defined(_WIN32)
    const size_t slash = path.find_last_of(L"\\/");
#else
    const size_t slash = path.rfind(L'/'); // '\\' Linux'ta gecerli bir ad karakteridir
#endif
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}
}

SftpController::SftpController(const Inventory& inv, RemoteFactory factory)
    : m_inv(inv), m_remoteFactory(std::move(factory)) {
    SetLocalPath(LocalFileSystem::DefaultPath());
}
SftpController::~SftpController() {
    SetOnStateChanged({});
    if (m_remoteFs) m_remoteFs->Cancel();
    if (m_worker.joinable()) m_worker.join();
}

void SftpController::StartWork(std::function<std::function<void()>()> work) {
    if (m_busy) return;
    if (m_worker.joinable()) m_worker.join();
    m_busy = true;
    const auto generation = m_generation;
    try { m_worker = std::thread([this, generation, work = std::move(work)] {
        std::function<void()> complete;
        try { complete = work(); }
        catch (...) { complete = [this, generation] {
            if (generation != m_generation) return;
            if (m_remoteState == SftpConnectionState::Connecting) m_remoteState = SftpConnectionState::Failed;
            SetStatusMessage(L"SFTP operation failed.");
        }; }
        {
            std::lock_guard lock(m_completionMtx);
            m_completion = std::move(complete);
        }
        NotifyStateChanged(); // notification only; never mutate UI state from this thread
    }); } catch (...) { m_busy = false; SetStatusMessage(L"Could not start the SFTP worker."); }
}
void SftpController::Poll() {
    std::function<void()> complete;
    { std::lock_guard lock(m_completionMtx); complete.swap(m_completion); }
    if (!complete) return;
    if (m_worker.joinable()) m_worker.join();
    m_busy = false;
    complete();
    if (m_pendingHost) {
        auto host = std::move(*m_pendingHost);
        auto initPath = std::move(m_pendingInitialPath);
        m_pendingHost.reset();
        m_pendingInitialPath.clear();
        ConnectRemote(host, initPath);
    } else if (m_pendingPath && m_remoteFs && !m_busy) {
        auto path = std::move(*m_pendingPath); m_pendingPath.reset(); LoadRemote(path);
    }
    NotifyStateChanged();
}

std::vector<FileItem> SftpController::LocalItems() const {
    auto items = m_localItems;
    SortFileItems(items, m_localSortField, m_localSortAsc, false);
    return items;
}
std::vector<FileItem> SftpController::RemoteItems() const {
    auto items = m_remoteItems;
    SortFileItems(items, m_remoteSortField, m_remoteSortAsc, true);
    return items;
}

void SftpController::SetLocalPath(const std::wstring& path) {
    wchar_t absolute[32768]{};
    DWORD count = GetFullPathNameW((path.empty() ? LocalFileSystem::DefaultPath() : path).c_str(), 32768, absolute, nullptr);
    if (!count || count >= 32768) { SetStatusMessage(L"Invalid local directory."); return; }
    std::wstring error; auto items = m_localFs.List(absolute, &error);
    if (!error.empty()) { SetStatusMessage(error); return; }
    m_localPath = absolute; m_localItems = std::move(items); ++m_localRevision;
    SetStatusMessage(TrText(L"Local directory refreshed.", L"Yerel dizin yenilendi."));
}
void SftpController::RefreshLocal() { SetLocalPath(m_localPath); }
void SftpController::LocalNavigateUp() {
    auto path = std::filesystem::path(m_localPath).lexically_normal();
    if (path == path.root_path()) return;
    if (path.filename().empty()) path = path.parent_path();
    SetLocalPath(path.parent_path().wstring());
}
void SftpController::LocalNavigateDown(const std::wstring& name) {
    if (name == L"..") LocalNavigateUp();
    else if (ValidName(name)) SetLocalPath(Join(m_localPath, name, kLocalSep));
}

void SftpController::ConnectRemote(const Host& host, const std::wstring& initialPath) {
    DisconnectRemote();
    if (m_busy) { m_pendingHost = host; m_pendingInitialPath = initialPath; return; }
    m_remoteFs = m_remoteFactory ? m_remoteFactory(host) : std::make_shared<RemoteSftpFileSystem>(host, m_inv);
    m_remoteState = SftpConnectionState::Connecting;
    m_remoteError.clear();
    LoadRemote(initialPath.empty() ? L"." : initialPath, true);
}
void SftpController::DisconnectRemote() {
    ++m_generation;
    m_transferCancelled.store(true);
    if (m_remoteFs) m_remoteFs->Cancel();
    m_remoteFs.reset(); m_pendingPath.reset(); m_pendingHost.reset(); m_pendingInitialPath.clear();
    m_remoteState = SftpConnectionState::Disconnected;
    { std::lock_guard lock(m_transferMtx); m_showTransferBanner = false; }
    m_remotePath = L"/"; m_remoteItems.clear(); ++m_remoteRevision; m_remoteError.clear(); m_statusAfterLoad.clear();
    SetStatusMessage(TrText(L"SFTP disconnected.", L"SFTP bağlantısı kesildi."));
}
void SftpController::LoadRemote(const std::wstring& path, bool connecting) {
    if (!m_remoteFs) return;
    if (m_busy) { m_pendingPath = path; return; }
    const auto fs = m_remoteFs;
    const auto generation = m_generation;
    SetStatusMessage(TrText(L"Loading directory...", L"Klasör yükleniyor..."));
    StartWork([this, fs, generation, path, connecting] {
        std::wstring error;
        if (connecting) fs->InvalidateCache();
        auto items = fs->List(path, &error);
        if (connecting && !error.empty() && path != L"." && !fs->Cancelled()) {
            error.clear();
            items = fs->List(L".", &error);
        }
        auto actual = fs->CurrentPath();
        return [this, generation, connecting, error, actual, items = std::move(items)]() mutable {
            if (generation != m_generation) return;
            if (!error.empty()) {
                if (connecting) { m_remoteState = SftpConnectionState::Failed; m_remoteError = error; }
                m_statusAfterLoad.clear();
                SetStatusMessage(error); // leave the previously displayed path/list intact
                return;
            }
            ShowRemote(actual, std::move(items));
        };
    });
}
void SftpController::ShowRemote(const std::wstring& path, std::vector<FileItem> items) {
    m_remotePath = path.empty() ? L"/" : path;
    AddParent(items, m_remotePath);
    m_remoteItems = std::move(items);
    ++m_remoteRevision;
    m_remoteState = SftpConnectionState::Connected;
    m_remoteError.clear();
    const auto status = std::exchange(m_statusAfterLoad, {});
    SetStatusMessage(status.empty() ? TrText(L"Remote directory refreshed.", L"Uzak dizin yenilendi.") : status);
}
void SftpController::RefreshRemote(const std::wstring& status) {
    if (m_remoteFs) m_remoteFs->InvalidateCache();
    m_statusAfterLoad = status;
    LoadRemote(m_remotePath);
}
bool SftpController::OpenRemoteLink(const std::wstring& name, const std::wstring& destination, std::wstring* err) {
    if (!CanModify(err) || !ValidName(name)) return false;
    const auto path = Join(m_remotePath, name, L'/');
    const auto fs = m_remoteFs;
    const auto generation = m_generation;
    SetStatusMessage(TrText(L"Loading directory...", L"Klasör yükleniyor..."));
    StartWork([this, fs, generation, path, name, destination] {
        std::wstring error;
        auto items = fs->List(path, &error);
        auto actual = fs->CurrentPath();
        return [this, generation, name, destination, error, actual, items = std::move(items)]() mutable {
            if (generation != m_generation) return;
            if (error.empty()) { ShowRemote(actual, std::move(items)); return; }
            if (StrStrIW(error.c_str(), L"not a directory")) {
                error.clear();
                if (PreviewFile(name, destination, &error)) return;
            }
            SetStatusMessage(error);
        };
    });
    return true;
}
void SftpController::SetRemotePath(const std::wstring& path) { LoadRemote(path.empty() ? L"/" : path); }
void SftpController::RemoteNavigateUp() { if (m_remotePath != L"/") LoadRemote(Parent(m_remotePath)); }
void SftpController::RemoteNavigateDown(const std::wstring& name) {
    if (name == L"..") RemoteNavigateUp();
    else if (ValidName(name)) LoadRemote(Join(m_remotePath, name, L'/'));
}

bool SftpController::CanModify(std::wstring* err) const {
    if (!m_remoteFs || m_remoteState != SftpConnectionState::Connected || m_busy) {
        if (err) *err = m_busy ? TrText(L"Wait for the current SFTP operation.", L"Devam eden SFTP işlemini bekleyin.")
                              : TrText(L"Not connected.", L"Bağlı değil.");
        return false;
    }
    return true;
}
bool SftpController::MutateRemote(const std::function<bool(RemoteSftpFileSystem&, std::wstring*)>& op, std::wstring* err) {
    if (!CanModify(err)) return false;
    auto fs = m_remoteFs; auto generation = m_generation;
    StartWork([this, fs, generation, op] {
        std::wstring error; bool ok = op(*fs, &error);
        return [this, generation, ok, error] {
            if (generation != m_generation) return;
            if (ok) RefreshRemote(); else SetStatusMessage(error);
        };
    });
    return true;
}
bool SftpController::DeleteRemoteItem(const std::wstring& name, bool, std::wstring* err) {
    auto item = std::find_if(m_remoteItems.begin(), m_remoteItems.end(), [&](const auto& f) { return f.name == name; });
    if (!ValidName(name) || item == m_remoteItems.end()) { if (err) *err = L"Invalid selection."; return false; }
    const auto path = Join(m_remotePath, name, L'/');
    if (!item->isDir || item->isLink) // bagin kendisi silinir, gosterdigi yer degil
        return MutateRemote([path](auto& fs, auto* error) { return fs.DeleteItem(path, false, error); }, err);

    if (!CanModify(err)) return false;
    const std::wstring initMsg = TrText(L"Deleting...", L"Siliniyor...");
    {
        std::lock_guard lock(m_transferMtx);
        m_currentTransfer = {};
        m_currentTransfer.kind = TransferKind::Delete;
        m_currentTransfer.fileName = name;
        m_currentTransfer.remotePath = path;
        m_currentTransfer.startTime = GetTickCount64();
        m_currentTransfer.statusText = initMsg;
        m_showTransferBanner = true;
    }
    SetStatusMessage(initMsg + L" " + name);
    m_transferCancelled.store(false);
    auto fs = m_remoteFs; auto generation = m_generation;
    StartWork([this, fs, generation, path] {
        std::wstring error;
        fs->onDeleteStep = [this](size_t done, size_t total) {
            if (m_transferCancelled.load()) return false;
            {
                std::lock_guard lock(m_transferMtx);
                m_currentTransfer.progressPercent = total ? (int)(done * 100 / total) : 0;
                if (total) m_currentTransfer.speedText = std::to_wstring(done) + L" / " + std::to_wstring(total);
            }
            NotifyStateChanged();
            return true;
        };
        const bool ok = fs->DeleteItem(path, true, &error);
        fs->onDeleteStep = nullptr;
        if (!ok && m_transferCancelled.load())
            error = TrText(L"Deletion stopped. Items removed so far cannot be restored.", L"Silme durduruldu. O ana kadar silinenler geri gelmez.");
        return [this, generation, ok, error] {
            if (generation != m_generation) return;
            const std::wstring message = ok ? std::wstring(TrText(L"Folder deleted.", L"Klasör silindi.")) : error;
            {
                std::lock_guard lock(m_transferMtx);
                m_currentTransfer.status = ok ? TransferStatus::Completed : TransferStatus::Failed;
                m_currentTransfer.finishTime = GetTickCount64();
                if (ok) m_currentTransfer.progressPercent = 100;
                m_currentTransfer.speedText.clear();
                m_currentTransfer.statusText = message;
            }
            RefreshRemote(message); // yarida kalsa da listenin bir kismi degismis olabilir
        };
    });
    return true;
}
bool SftpController::CreateRemoteFolder(const std::wstring& name, std::wstring* err) {
    if (!ValidName(name)) { if (err) *err = L"Invalid folder name."; return false; }
    auto path = Join(m_remotePath, name, L'/');
    return MutateRemote([path](auto& fs, auto* error) { return fs.MakeDirectory(path, error); }, err);
}
bool SftpController::CreateRemoteFile(const std::wstring& name, std::wstring* err) {
    if (!ValidName(name)) { if (err) *err = TrText(L"Invalid file name.", L"Geçersiz dosya adı."); return false; }
    for (const auto& f : m_remoteItems) {
        if (f.name == name) {
            if (err) *err = TrText(L"An item with that name already exists.", L"Bu isimde bir öğe zaten mevcut.");
            return false;
        }
    }
    auto path = Join(m_remotePath, name, L'/');
    return MutateRemote([path](auto& fs, auto* error) { return fs.CreateEmptyFile(path, error); }, err);
}
bool SftpController::RenameRemoteItem(const std::wstring& oldName, const std::wstring& newName, std::wstring* err) {
    if (!ValidName(oldName) || !ValidName(newName)) { if (err) *err = L"Invalid file name."; return false; }
    auto from = Join(m_remotePath, oldName, L'/'), to = Join(m_remotePath, newName, L'/');
    return MutateRemote([from, to](auto& fs, auto* error) { return fs.Rename(from, to, error); }, err);
}
bool SftpController::DeleteLocalItem(const std::wstring& name, bool, std::wstring* err) {
    auto item = std::find_if(m_localItems.begin(), m_localItems.end(), [&](const auto& f) { return f.name == name; });
    if (!ValidName(name) || item == m_localItems.end()) { if (err) *err = L"Invalid selection."; return false; }
    std::wstring error;
    const bool ok = m_localFs.DeleteItem(Join(m_localPath, name, kLocalSep), item->isDir, &error);
    RefreshLocal(); // klasorun bir kismi silinmis olabilir
    if (!ok) { SetStatusMessage(error); if (err) *err = error; }
    return ok;
}
bool SftpController::CreateLocalFolder(const std::wstring& name, std::wstring* err) {
    if (!ValidName(name)) { if (err) *err = L"Invalid folder name."; return false; }
    bool ok = m_localFs.MakeDirectory(Join(m_localPath, name, kLocalSep), err);
    if (ok) RefreshLocal(); return ok;
}
bool SftpController::CreateLocalFile(const std::wstring& name, std::wstring* err) {
    if (!ValidName(name)) { if (err) *err = TrText(L"Invalid file name.", L"Geçersiz dosya adı."); return false; }
    bool ok = m_localFs.CreateEmptyFile(Join(m_localPath, name, kLocalSep), err);
    if (ok) RefreshLocal(); return ok;
}
bool SftpController::RenameLocalItem(const std::wstring& oldName, const std::wstring& newName, std::wstring* err) {
    if (!ValidName(oldName) || !ValidName(newName)) { if (err) *err = L"Invalid file name."; return false; }
    bool ok = m_localFs.Rename(Join(m_localPath, oldName, kLocalSep), Join(m_localPath, newName, kLocalSep), err);
    if (ok) RefreshLocal(); return ok;
}

bool SftpController::Transfer(const std::wstring& name, bool upload, std::wstring* err) {
    if (!CanModify(err)) return false;
    const auto& items = upload ? m_localItems : m_remoteItems;
    auto item = std::find_if(items.begin(), items.end(), [&](const auto& f) { return f.name == name; });
    if (!ValidName(name) || item == items.end()) { if (err) *err = L"Invalid selection."; return false; }
    const auto local = Join(m_localPath, name, kLocalSep);
    const auto remote = upload ? m_remotePath : Join(m_remotePath, name, L'/');
    auto fs = m_remoteFs; auto generation = m_generation; bool isDir = item->isDir;
    const std::wstring initMsg = upload
        ? TrText(L"Uploading to server...", L"Sunucuya yükleniyor...")
        : TrText(L"Downloading from server...", L"Sunucudan indiriliyor...");
    {
        std::lock_guard lock(m_transferMtx);
        m_currentTransfer = {};
        m_currentTransfer.kind = upload ? TransferKind::Upload : TransferKind::Download;
        m_currentTransfer.status = TransferStatus::InProgress;
        m_currentTransfer.fileName = name;
        m_currentTransfer.localPath = local;
        m_currentTransfer.remotePath = remote;
        m_currentTransfer.fileIndex = 1;
        m_currentTransfer.totalFiles = 1;
        m_currentTransfer.startTime = GetTickCount64();
        m_currentTransfer.statusText = initMsg;
        m_showTransferBanner = true;
    }
    SetStatusMessage(initMsg + L" " + name);
    m_transferCancelled.store(false);
    StartWork([this, fs, generation, upload, local, remote, isDir] {
        std::wstring error;
        auto throttle = std::make_shared<ProgressThrottle>();
        auto progress = [this, fs, throttle](int pct) {
            if (m_transferCancelled.load() || fs->Cancelled()) return;
            const int clamped = std::clamp(pct, 0, 100);
            const ULONGLONG now = GetTickCount64();
            bool shouldNotify = false;
            {
                std::lock_guard lock(m_transferMtx);
                m_currentTransfer.progressPercent = clamped;
                m_currentTransfer.speedText = fs->LastProgressDetail();
                if (clamped != throttle->lastPct && (clamped == 100 || now - throttle->lastNotify >= 35)) {
                    throttle->lastPct = clamped;
                    throttle->lastNotify = now;
                    shouldNotify = true;
                }
            }
            if (shouldNotify) NotifyStateChanged();
        };
        bool ok = upload ? fs->Upload(local, remote, isDir, &error, progress) : fs->Download(remote, local, isDir, &error, progress);
        if (!ok && m_transferCancelled.load()) {
            error = TrText(L"Transfer cancelled.", L"Aktarım iptal edildi.");
        }
        return [this, generation, upload, ok, error] {
            if (generation != m_generation) return;
            const std::wstring doneMsg = TrText(L"Transfer complete.", L"Aktarım tamamlandı.");
            {
                std::lock_guard lock(m_transferMtx);
                m_currentTransfer.status = ok ? TransferStatus::Completed : TransferStatus::Failed;
                m_currentTransfer.finishTime = GetTickCount64();
                m_currentTransfer.progressPercent = ok ? 100 : m_currentTransfer.progressPercent;
                m_currentTransfer.statusText = ok ? doneMsg : error;
                if (ok) m_currentTransfer.speedText.clear();
            }
            const auto& message = ok ? doneMsg : error;
            if (upload) RefreshRemote(message); // basarisiz yukleme de sunucuda yarim dosya birakabilir
            else { RefreshLocal(); SetStatusMessage(message); }
        };
    });
    return true;
}
bool SftpController::UploadSelected(const std::wstring& name, std::wstring* err) { return Transfer(name, true, err); }
bool SftpController::DownloadSelected(const std::wstring& name, std::wstring* err) { return Transfer(name, false, err); }
bool SftpController::UploadFiles(const std::vector<std::wstring>& paths, std::wstring* err) {
    if (paths.empty()) {
        if (err) *err = TrText(L"No files selected.", L"Yüklenecek dosya seçilmedi.");
        return false;
    }
    if (!CanModify(err)) return false;
    auto fs = m_remoteFs; auto generation = m_generation; auto destination = m_remotePath;

    const std::wstring firstName = BaseName(paths.front());
    const int totalCount = (int)paths.size();
    const std::wstring initMsg = TrText(L"Uploading to server...", L"Sunucuya yükleniyor...");
    {
        std::lock_guard lock(m_transferMtx);
        m_currentTransfer = {};
        m_currentTransfer.kind = TransferKind::Upload;
        m_currentTransfer.status = TransferStatus::InProgress;
        m_currentTransfer.fileName = firstName;
        m_currentTransfer.localPath = paths.front();
        m_currentTransfer.remotePath = destination;
        m_currentTransfer.fileIndex = 1;
        m_currentTransfer.totalFiles = totalCount;
        m_currentTransfer.progressPercent = 0;
        m_currentTransfer.startTime = GetTickCount64();
        m_currentTransfer.statusText = initMsg;
        m_showTransferBanner = true;
    }
    SetStatusMessage(initMsg + L" " + firstName);
    m_transferCancelled.store(false);

    StartWork([this, fs, generation, destination, paths, totalCount] {
        std::wstring error;
        for (size_t idx = 0; idx < paths.size(); ++idx) {
            if (m_transferCancelled.load() || fs->Cancelled()) {
                error = TrText(L"Transfer cancelled.", L"Aktarım iptal edildi.");
                break;
            }
            const auto& path = paths[idx];
            const std::wstring fname = BaseName(path);
            {
                std::lock_guard lock(m_transferMtx);
                m_currentTransfer.fileName = fname;
                m_currentTransfer.localPath = path;
                m_currentTransfer.fileIndex = (int)idx + 1;
                m_currentTransfer.totalFiles = totalCount;
                m_currentTransfer.progressPercent = (int)((idx * 100) / paths.size());
                m_currentTransfer.speedText.clear();
                m_currentTransfer.statusText = TrText(L"Uploading to server...", L"Sunucuya yükleniyor...");
            }
            NotifyStateChanged();

            const DWORD attr = GetFileAttributesW(path.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES) {
                error = TrText(L"Local file is no longer available: ", L"Yerel dosyaya ulaşılamıyor: ") + fname;
                break;
            }
            auto throttle = std::make_shared<ProgressThrottle>();
            auto progress = [this, fs, idx, totalCount, throttle](int filePct) {
                if (m_transferCancelled.load() || fs->Cancelled()) return;
                const int clampedFile = std::clamp(filePct, 0, 100);
                const int overallPct = std::clamp((int)((idx * 100 + clampedFile) / std::max(1, totalCount)), 0, 100);
                const ULONGLONG now = GetTickCount64();
                bool shouldNotify = false;
                {
                    std::lock_guard lock(m_transferMtx);
                    m_currentTransfer.progressPercent = overallPct;
                    m_currentTransfer.speedText = fs->LastProgressDetail();
                    if (overallPct != throttle->lastPct && (clampedFile == 100 || now - throttle->lastNotify >= 35)) {
                        throttle->lastPct = overallPct;
                        throttle->lastNotify = now;
                        shouldNotify = true;
                    }
                }
                if (shouldNotify) NotifyStateChanged();
            };

            if (!fs->Upload(path, destination, bool(attr & FILE_ATTRIBUTE_DIRECTORY), &error, progress)) {
                if (m_transferCancelled.load()) {
                    error = TrText(L"Transfer cancelled.", L"Aktarım iptal edildi.");
                } else if (error.empty()) {
                    error = TrText(L"Upload failed.", L"Yükleme başarısız oldu.");
                }
                break;
            }
        }
        return [this, generation, error, totalCount] {
            if (generation != m_generation) return;
            const bool ok = error.empty();
            const std::wstring doneMsg = (totalCount > 1)
                ? (std::to_wstring(totalCount) + L" " + TrText(L"files uploaded.", L"dosya sunucuya yüklendi."))
                : TrText(L"Upload complete.", L"Yükleme tamamlandı.");
            {
                std::lock_guard lock(m_transferMtx);
                m_currentTransfer.status = ok ? TransferStatus::Completed : TransferStatus::Failed;
                m_currentTransfer.finishTime = GetTickCount64();
                if (ok) {
                    m_currentTransfer.progressPercent = 100;
                    m_currentTransfer.speedText.clear();
                }
                m_currentTransfer.statusText = ok ? doneMsg : error;
            }
            RefreshRemote(ok ? doneMsg : error); // iptal/hata oncesi yuklenenler de gorunsun
        };
    });
    return true;
}
std::vector<std::wstring> SftpController::ExistingRemote(const std::vector<std::wstring>& localPaths) const {
    std::vector<std::wstring> existing;
    for (const auto& path : localPaths) {
        const auto name = BaseName(path);
        if (std::any_of(m_remoteItems.begin(), m_remoteItems.end(), [&](const auto& f) { return f.name == name; }))
            existing.push_back(name);
    }
    return existing;
}
bool SftpController::ExistsLocally(const std::wstring& name) const {
    return ValidName(name) && GetFileAttributesW(Join(m_localPath, name, kLocalSep).c_str()) != INVALID_FILE_ATTRIBUTES;
}
bool SftpController::PreviewFile(const std::wstring& name, const std::wstring& destination, std::wstring* err) {
    if (!CanModify(err) || !ValidName(name)) return false;
    auto fs = m_remoteFs; auto generation = m_generation; auto source = Join(m_remotePath, name, L'/');
    const std::wstring initMsg = TrText(L"Downloading preview...", L"Önizleme için indiriliyor...");
    {
        std::lock_guard lock(m_transferMtx);
        m_currentTransfer = {};
        m_currentTransfer.kind = TransferKind::Download;
        m_currentTransfer.status = TransferStatus::InProgress;
        m_currentTransfer.fileName = name;
        m_currentTransfer.localPath = destination;
        m_currentTransfer.remotePath = source;
        m_currentTransfer.fileIndex = 1;
        m_currentTransfer.totalFiles = 1;
        m_currentTransfer.startTime = GetTickCount64();
        m_currentTransfer.statusText = initMsg;
        m_showTransferBanner = true;
    }
    SetStatusMessage(initMsg + L" " + name);
    m_transferCancelled.store(false);
    StartWork([this, fs, generation, source, destination] {
        std::wstring error;
        auto throttle = std::make_shared<ProgressThrottle>();
        auto progress = [this, fs, throttle](int pct) {
            if (m_transferCancelled.load() || fs->Cancelled()) return;
            const int clamped = std::clamp(pct, 0, 100);
            const ULONGLONG now = GetTickCount64();
            bool shouldNotify = false;
            {
                std::lock_guard lock(m_transferMtx);
                m_currentTransfer.progressPercent = clamped;
                m_currentTransfer.speedText = fs->LastProgressDetail();
                if (clamped != throttle->lastPct && (clamped == 100 || now - throttle->lastNotify >= 35)) {
                    throttle->lastPct = clamped;
                    throttle->lastNotify = now;
                    shouldNotify = true;
                }
            }
            if (shouldNotify) NotifyStateChanged();
        };
        bool ok = fs->Download(source, destination, false, &error, progress);
        if (!ok && m_transferCancelled.load()) {
            error = TrText(L"Transfer cancelled.", L"Aktarım iptal edildi.");
        }
        return [this, generation, destination, ok, error] {
            if (generation != m_generation) return;
            const std::wstring doneMsg = TrText(L"Preview ready.", L"Dosya açıldı.");
            {
                std::lock_guard lock(m_transferMtx);
                m_currentTransfer.status = ok ? TransferStatus::Completed : TransferStatus::Failed;
                m_currentTransfer.finishTime = GetTickCount64();
                if (ok) {
                    m_currentTransfer.progressPercent = 100;
                    m_currentTransfer.speedText.clear();
                }
                m_currentTransfer.statusText = ok ? doneMsg : error;
            }
            SetStatusMessage(ok ? doneMsg : error);
            if (ok) ShellExecuteW(nullptr, L"open", destination.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        };
    });
    return true;
}
bool SftpController::HasTransferBanner() const {
    std::lock_guard lock(m_transferMtx);
    return m_showTransferBanner && (m_currentTransfer.status == TransferStatus::InProgress ||
        GetTickCount64() - m_currentTransfer.finishTime < 18000);
}
TransferInfo SftpController::CurrentTransfer() const { std::lock_guard lock(m_transferMtx); return m_currentTransfer; }
void SftpController::DismissTransferBanner() { { std::lock_guard lock(m_transferMtx); m_showTransferBanner = false; } NotifyStateChanged(); }
void SftpController::CancelActiveTransfer() {
    m_transferCancelled.store(true);
    if (m_remoteFs) m_remoteFs->CancelOperation();
    {
        std::lock_guard lock(m_transferMtx);
        if (m_currentTransfer.status == TransferStatus::InProgress) {
            m_currentTransfer.status = TransferStatus::Failed;
            m_currentTransfer.finishTime = GetTickCount64();
            m_currentTransfer.statusText = TrText(L"Transfer cancelled.", L"Aktarım iptal edildi.");
            m_currentTransfer.speedText.clear();
        }
    }
    NotifyStateChanged();
}
const std::vector<FileItem>& SftpController::Filtered(ListView& view, const std::vector<FileItem>& source, uint64_t revision,
                                                      const std::wstring& filter, SftpSortField field, bool ascending, bool remote) {
    if (view.revision == revision && view.filter == filter && view.field == field && view.ascending == ascending) return view.items;
    view.items.clear();
    for (const auto& item : source)
        if (item.name == L".." || filter.empty() || StrStrIW(item.name.c_str(), filter.c_str())) view.items.push_back(item);
    SortFileItems(view.items, field, ascending, remote);
    view.revision = revision; view.filter = filter; view.field = field; view.ascending = ascending;
    return view.items;
}
const std::vector<FileItem>& SftpController::GetFilteredLocal(const std::wstring& filter) const {
    return Filtered(m_localView, m_localItems, m_localRevision, filter, m_localSortField, m_localSortAsc, false);
}
const std::vector<FileItem>& SftpController::GetFilteredRemote(const std::wstring& filter) const {
    return Filtered(m_remoteView, m_remoteItems, m_remoteRevision, filter, m_remoteSortField, m_remoteSortAsc, true);
}
} // namespace ft
