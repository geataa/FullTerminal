#pragma once
//
// SftpModel: SFTP ve Yerel Dosya Yoneticisi Modeli.
// SOLID prensiplerine uygun, IFileSystem arayuzu uzerinden hem yerel
// hem uzak dosya sistemlerini yoneten cift panelli (dual-pane) mimari.
//
#include "model/Inventory.h"

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <atomic>
#include <mutex>
#include <thread>
#include <functional>
#include <optional>

namespace ft {

struct FileItem {
    std::wstring name;
    std::wstring path;
    uint64_t     size = 0;
    std::wstring modified;      // ornek: "9/24/2026, 12:05 AM"
    int64_t      rawModified = 0;
    bool         isDir = false;
    bool         isLink = false;
    std::wstring kind;          // "folder", "dll", "log", "exe", "txt", vb.
    std::wstring permissions;   // "drwxr-xr-x"
    bool         selected = false;
};

enum class SftpSortField {
    Name = 0,
    Date = 1,
    Size = 2,
    Type = 3
};

void SortFileItems(std::vector<FileItem>& items, SftpSortField field, bool ascending, bool isRemote = false);

// IFileSystem arayuzu (SOLID - Interface Segregation & Dependency Inversion)
class IFileSystem {
public:
    virtual ~IFileSystem() = default;
    virtual std::vector<FileItem> List(const std::wstring& path, std::wstring* err) = 0;
    virtual bool MakeDirectory(const std::wstring& path, std::wstring* err) = 0;
    virtual bool CreateEmptyFile(const std::wstring& path, std::wstring* err) = 0;
    virtual bool DeleteItem(const std::wstring& path, bool isDir, std::wstring* err) = 0;
    virtual bool Rename(const std::wstring& oldPath, const std::wstring& newPath, std::wstring* err) = 0;
};

// Yerel Win32 dosya sistemi
class LocalFileSystem : public IFileSystem {
public:
    std::vector<FileItem> List(const std::wstring& path, std::wstring* err) override;
    bool MakeDirectory(const std::wstring& path, std::wstring* err) override;
    bool CreateEmptyFile(const std::wstring& path, std::wstring* err) override;
    bool DeleteItem(const std::wstring& path, bool isDir, std::wstring* err) override;
    bool Rename(const std::wstring& oldPath, const std::wstring& newPath, std::wstring* err) override;

    static std::wstring DefaultPath();
    static std::wstring FormatFileSize(uint64_t bytes);
    static std::wstring GetFileKind(const std::wstring& name, bool isDir);
    static std::vector<std::wstring> GetDrives();
};

enum class SftpConnectionState {
    Disconnected,
    Connecting,
    Connected,
    Failed
};

enum class TransferKind {
    Upload,
    Download,
    Delete      // bir klasorun icindekilerle birlikte silinmesi
};

enum class TransferStatus {
    InProgress,
    Completed,
    Failed
};

struct TransferInfo {
    TransferKind   kind = TransferKind::Download;
    TransferStatus status = TransferStatus::InProgress;
    std::wstring   fileName;
    std::wstring   localPath;
    std::wstring   remotePath;
    std::wstring   statusText;
    std::wstring   speedText;
    int            progressPercent = 0;
    int            fileIndex = 1;
    int            totalFiles = 1;
    int64_t        startTime = 0;
    int64_t        finishTime = 0;
};

// Uzak SFTP dosya sistemi (OpenSSH sftp.exe / ssh.exe uzerinden kalici oturum)
class RemoteSftpFileSystem : public IFileSystem {
public:
    explicit RemoteSftpFileSystem(const Host& host, const Inventory& inv);
    ~RemoteSftpFileSystem() override;

    std::vector<FileItem> List(const std::wstring& path, std::wstring* err) override;
    bool MakeDirectory(const std::wstring& path, std::wstring* err) override;
    bool CreateEmptyFile(const std::wstring& path, std::wstring* err) override;
    bool DeleteItem(const std::wstring& path, bool isDir, std::wstring* err) override;
    bool Rename(const std::wstring& oldPath, const std::wstring& newPath, std::wstring* err) override;

    bool Download(const std::wstring& remoteFile, const std::wstring& localDest, std::wstring* err) {
        return Download(remoteFile, localDest, false, err, nullptr);
    }
    virtual bool Download(const std::wstring& remoteFile, const std::wstring& localDest, bool isDir, std::wstring* err,
                  std::function<void(int pct)> onProgress = nullptr);

    bool Upload(const std::wstring& localFile, const std::wstring& remoteDest, std::wstring* err) {
        return Upload(localFile, remoteDest, false, err, nullptr);
    }
    virtual bool Upload(const std::wstring& localFile, const std::wstring& remoteDest, bool isDir, std::wstring* err,
                std::function<void(int pct)> onProgress = nullptr);

    void InvalidateCache() {
        std::lock_guard<std::mutex> lock(m_cacheMtx);
        m_cache.clear();
    }

    const Host& GetHost() const { return m_host; }
    virtual std::wstring CurrentPath() const { return m_currentRemotePath; }
    void Cancel();
    void CancelOperation();
    // Klasor silinirken her adimda calisir (total 0: henuz listeleniyor); false donerse islem durur.
    // Yalnizca DeleteItem'i cagiran is parcacigindan ayarlanir.
    std::function<bool(size_t done, size_t total)> onDeleteStep;
    bool Cancelled() const { return m_cancelled; }
    int SessionConnectCount() const { return m_connectCount.load(); }
    std::wstring LastProgressDetail() const;

protected:
    virtual std::wstring BuildSftpCommand() const;
    virtual int RunSftpBatch(const std::string& batchCommands, std::string& output, std::wstring* err,
                     std::function<void(int pct)> onProgress = nullptr) const;

private:
    struct PersistentSession;
    void CloseSession() const;
    bool ReadDirectory(const std::wstring& path, std::vector<FileItem>& items, std::wstring& actual, std::wstring* err) const;
    bool DeleteTree(const std::wstring& path, std::wstring* err);
    void ExtractProgress(const std::string& rawChunk, const std::string& screenLine,
                         const std::function<void(int)>& cb) const;

    Host m_host;
    const Inventory m_inv; // immutable credentials for this connection; never read UI vectors on a worker
    std::atomic<bool> m_cancelled{false};
    mutable std::atomic<bool> m_opCancelled{false};
    mutable std::atomic<int> m_connectCount{0};
    std::wstring m_sshExe;
    std::wstring m_sftpExe;
    mutable std::wstring m_currentRemotePath = L"/";
    mutable std::mutex m_opMtx;
    mutable std::mutex m_sessionPtrMtx;
    mutable std::shared_ptr<PersistentSession> m_session;
    mutable std::mutex m_progressMtx;
    mutable std::wstring m_lastProgressDetail;
    mutable std::mutex m_cacheMtx;
    struct CachedDirectory { int64_t time; std::wstring path; std::vector<FileItem> items; };
    mutable std::map<std::wstring, CachedDirectory> m_cache;
};

// Dual-pane SFTP Kontrolcusu
class SftpController {
public:
    using RemoteFactory = std::function<std::shared_ptr<RemoteSftpFileSystem>(const Host&)>;
    explicit SftpController(const Inventory& inv, RemoteFactory factory = {});
    ~SftpController();
    void Poll(); // commit completed work on the UI thread, atomically with its directory path

    // Yerel Panel
    void SetLocalPath(const std::wstring& path);
    const std::wstring& LocalPath() const { return m_localPath; }
    std::vector<FileItem> LocalItems() const;
    void RefreshLocal();
    void LocalNavigateUp();
    void LocalNavigateDown(const std::wstring& folderName);

    // Uzak Panel
    void ConnectRemote(const Host& host, const std::wstring& initialPath = L"");
    void DisconnectRemote();
    SftpConnectionState RemoteState() const { return m_remoteState; }
    const std::wstring& RemoteError() const { return m_remoteError; }
    void SetRemotePath(const std::wstring& path);
    const std::wstring& RemotePath() const { return m_remotePath; }
    std::vector<FileItem> RemoteItems() const;
    const Host* ConnectedHost() const { return m_remoteFs ? &m_remoteFs->GetHost() : nullptr; }
    RemoteSftpFileSystem* RemoteFs() const { return m_remoteFs.get(); }
    void RefreshRemote(const std::wstring& status = L""); // status: yenileme bitince durum cubugunda kalacak ileti
    void RemoteNavigateUp();
    void RemoteNavigateDown(const std::wstring& folderName);
    // Baglantinin hedefi ancak sunucuda belli olur: klasorse girilir, dosyaysa onizlenir.
    bool OpenRemoteLink(const std::wstring& name, const std::wstring& destination, std::wstring* err);

    // Transfer Islemleri
    bool UploadSelected(const std::wstring& localFileName, std::wstring* err);
    bool DownloadSelected(const std::wstring& remoteFileName, std::wstring* err);
    bool DeleteLocalItem(const std::wstring& name, bool isDir, std::wstring* err);
    bool DeleteRemoteItem(const std::wstring& name, bool isDir, std::wstring* err);
    bool CreateLocalFolder(const std::wstring& name, std::wstring* err);
    bool CreateRemoteFolder(const std::wstring& name, std::wstring* err);
    bool CreateLocalFile(const std::wstring& name, std::wstring* err);
    bool CreateRemoteFile(const std::wstring& name, std::wstring* err);
    bool RenameRemoteItem(const std::wstring& oldName, const std::wstring& newName, std::wstring* err);
    bool RenameLocalItem(const std::wstring& oldName, const std::wstring& newName, std::wstring* err);
    bool UploadFiles(const std::vector<std::wstring>& paths, std::wstring* err);
    bool PreviewFile(const std::wstring& name, const std::wstring& destination, std::wstring* err);
    // Uzerine yazma onayi icin: hedefte zaten bulunan adlar.
    std::vector<std::wstring> ExistingRemote(const std::vector<std::wstring>& localPaths) const;
    bool ExistsLocally(const std::wstring& name) const;

    // Siralama
    SftpSortField LocalSortField() const { return m_localSortField; }
    bool LocalSortAsc() const { return m_localSortAsc; }
    void SetLocalSort(SftpSortField field, bool asc) { m_localSortField = field; m_localSortAsc = asc; }
    void ToggleLocalSort(SftpSortField field) {
        if (m_localSortField == field) m_localSortAsc = !m_localSortAsc;
        else { m_localSortField = field; m_localSortAsc = true; }
    }
    SftpSortField RemoteSortField() const { return m_remoteSortField; }
    bool RemoteSortAsc() const { return m_remoteSortAsc; }
    void SetRemoteSort(SftpSortField field, bool asc) { m_remoteSortField = field; m_remoteSortAsc = asc; }
    void ToggleRemoteSort(SftpSortField field) {
        if (m_remoteSortField == field) m_remoteSortAsc = !m_remoteSortAsc;
        else { m_remoteSortField = field; m_remoteSortAsc = true; }
    }

    // Transfer Banner & Notification API
    bool HasTransferBanner() const;
    TransferInfo CurrentTransfer() const;
    void DismissTransferBanner();
    void CancelActiveTransfer();
    void SetOnStateChanged(std::function<void()> cb) {
        std::lock_guard<std::mutex> lock(m_cbMtx);
        m_onStateChanged = std::move(cb);
    }
    void NotifyStateChanged() {
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lock(m_cbMtx);
            cb = m_onStateChanged;
        }
        if (cb) cb();
    }

    // Filtreleme
    // Her karede cagrilir; liste, filtre ya da siralama degismedikce ayni dizi doner.
    // Referans, ayni panel icin bir sonraki cagriya kadar gecerlidir.
    const std::vector<FileItem>& GetFilteredLocal(const std::wstring& filter) const;
    const std::vector<FileItem>& GetFilteredRemote(const std::wstring& filter) const;

    // Asenkron durum
    bool Busy() const { return m_busy; }
    std::wstring StatusMessage() const {
        std::lock_guard<std::mutex> lock(m_mtx);
        return m_statusMsg;
    }
    void SetStatusMessage(const std::wstring& msg) {
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            m_statusMsg = msg;
        }
        NotifyStateChanged();
    }

private:
    const Inventory& m_inv;
    LocalFileSystem m_localFs;
    std::shared_ptr<RemoteSftpFileSystem> m_remoteFs;
    RemoteFactory m_remoteFactory;
    std::thread m_worker;
    std::mutex m_completionMtx;
    std::function<void()> m_completion;
    uint64_t m_generation = 0;
    std::optional<std::wstring> m_pendingPath;
    std::optional<Host> m_pendingHost;
    std::wstring m_pendingInitialPath;
    SftpSortField m_localSortField = SftpSortField::Name;
    bool m_localSortAsc = true;
    SftpSortField m_remoteSortField = SftpSortField::Name;
    bool m_remoteSortAsc = true;
    void StartWork(std::function<std::function<void()>()> work);
    void LoadRemote(const std::wstring& path, bool connecting = false);
    void ShowRemote(const std::wstring& path, std::vector<FileItem> items);
    bool CanModify(std::wstring* err) const;
    bool Transfer(const std::wstring& name, bool upload, std::wstring* err);
    bool MutateRemote(const std::function<bool(RemoteSftpFileSystem&, std::wstring*)>& op, std::wstring* err);

    struct ListView {
        uint64_t revision = 0;
        std::wstring filter;
        SftpSortField field = SftpSortField::Name;
        bool ascending = true;
        std::vector<FileItem> items;
    };
    static const std::vector<FileItem>& Filtered(ListView& view, const std::vector<FileItem>& source, uint64_t revision,
                                                 const std::wstring& filter, SftpSortField field, bool ascending, bool remote);
    mutable ListView m_localView, m_remoteView;
    uint64_t m_localRevision = 1, m_remoteRevision = 1; // m_localItems / m_remoteItems her degistiginde artar

    std::wstring m_localPath;
    std::vector<FileItem> m_localItems;

    std::wstring m_remotePath = L"/";
    std::vector<FileItem> m_remoteItems;
    SftpConnectionState m_remoteState = SftpConnectionState::Disconnected;
    std::wstring m_remoteError;
    std::wstring m_statusAfterLoad;

    std::atomic<bool> m_busy{ false };
    std::atomic<bool> m_transferCancelled{ false };
    mutable std::mutex m_mtx;
    std::wstring m_statusMsg;

    // Transfer HUD Banner
    mutable std::mutex m_transferMtx;
    TransferInfo m_currentTransfer;
    bool m_showTransferBanner = false;

    mutable std::mutex m_cbMtx;
    std::function<void()> m_onStateChanged;
};

} // namespace ft
