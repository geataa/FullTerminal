#include "model/SftpModel.h"
#include "core/ShellProfiles.h"
#include "core/Utf8.h"
#if defined(_WIN32)
#include <windows.h>
#endif
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
using namespace ft;

struct FakeRemote : RemoteSftpFileSystem {
    std::atomic<bool> hold{false}, entered{false}, holdUpload{false}, uploadEntered{false};
    std::wstring current = L"/home", lastDelete, lastCreatedFile;
    std::vector<std::wstring> uploadedFiles;
    bool deletedDirectory = false;
    FakeRemote(const Host& h, const Inventory& i) : RemoteSftpFileSystem(h, i) {}
    std::vector<FileItem> List(const std::wstring& path, std::wstring* err) override {
        entered = true;
        while (hold && !Cancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (Cancelled()) { *err = L"Cancelled"; return {}; }
        if (path == L"/home/denied") { *err = L"Permission denied"; return {}; }
        current = path == L"." ? L"/home" : path;
        FileItem folder; folder.name = L"folder"; folder.isDir = true;
        FileItem marker; marker.name = current + L"-marker";
        return {folder, marker};
    }
    std::wstring CurrentPath() const override { return current; }
    bool CreateEmptyFile(const std::wstring& path, std::wstring*) override { lastCreatedFile = path; return true; }
    bool DeleteItem(const std::wstring& path, bool dir, std::wstring* err) override {
        lastDelete = path; deletedDirectory = dir;
        while (holdDelete) {
            deleteEntered = true;
            if (onDeleteStep && !onDeleteStep(1, 4)) { *err = L"stopped"; return false; }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
    std::atomic<bool> holdDelete{false}, deleteEntered{false}, failUpload{false};
    bool Upload(const std::wstring& localFile, const std::wstring&, bool, std::wstring* err, std::function<void(int pct)> onProgress) override {
        uploadEntered = true;
        while (holdUpload && !Cancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (onProgress) onProgress(50);
        if (failUpload) { *err = L"disk full"; return false; }
        uploadedFiles.push_back(localFile);
        if (onProgress) onProgress(100);
        return true;
    }
};
struct TranscriptRemote : RemoteSftpFileSystem {
    mutable std::string lastBatch;
    bool fail = false;
    TranscriptRemote(const Host& h, const Inventory& i) : RemoteSftpFileSystem(h,i) {}
    int RunSftpBatch(const std::string& batch, std::string& output, std::wstring* err, std::function<void(int)>) const override {
        lastBatch = batch;
        if (fail) { if (err) *err = L"Transfer failed"; return 1; }
        auto directory = batch.find("/other") == std::string::npos ? "/home" : "/other";
        output = std::string("Remote working directory: ") + directory + "\n"
            "drwxr-xr-x 2 1000 1000 4096 Oct 8 12:00 folder with spaces\n"
            "-rw-r--r-- 1 1000 1000 14 Oct 8 12:00 report -> final.txt\n";
        return 0;
    }
};
// Sunucudaki bir agaci taklit eder: silme sirasini ve hangi yollara girildigini kaydeder.
struct TreeRemote : RemoteSftpFileSystem {
    mutable std::vector<std::string> removed, entered;
    using RemoteSftpFileSystem::RemoteSftpFileSystem;
    int RunSftpBatch(const std::string& batch, std::string& output, std::wstring*, std::function<void(int)>) const override {
        std::istringstream lines(batch);
        for (std::string line, directory; std::getline(lines, line);) {
            if (line.starts_with("cd ")) { directory = line.substr(4, line.size() - 5); entered.push_back(directory); }
            else if (line == "pwd") output += "Remote working directory: " + directory + "\n";
            else if (line == "ls -la") {
                output += "drwxr-xr-x 2 0 0 4096 Oct 8 12:00 .\ndrwxr-xr-x 2 0 0 4096 Oct 8 12:00 ..\n";
                if (directory == "/srv/app") output += "drwxr-xr-x 2 0 0 4096 Oct 8 12:00 sub dir\n"
                    "lrwxrwxrwx 1 0 0 4 Oct 8 12:00 etc -> /etc\n-rw-r--r-- 1 0 0 4 Oct 8 12:00 a [1].txt\n";
                if (directory == "/srv/app/sub dir") output += "-rw-r--r-- 1 0 0 4 Oct 8 12:00 .hidden\n";
            } else removed.push_back(line);
        }
        return 0;
    }
};
static void Idle(SftpController& ctrl) {
    for (int i=0; i<3000; ++i) { ctrl.Poll(); if (!ctrl.Busy()) return; std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    assert(false && "SFTP worker did not settle");
}
struct LocalProtocolRemote : RemoteSftpFileSystem {
    using RemoteSftpFileSystem::RemoteSftpFileSystem;
    int RunSftpBatch(const std::string& batch, std::string& output, std::wstring* err, std::function<void(int)> progress) const override {
        int code = RemoteSftpFileSystem::RunSftpBatch(batch, output, err, progress);
        if (code) std::cerr << "SFTP diagnostic: " << output << "\n";
        return code;
    }
    std::wstring BuildSftpCommand() const override {
#if defined(_WIN32)
        wchar_t shortServer[32768]{};
        assert(GetShortPathNameW(L"C:\\Program Files\\Git\\usr\\lib\\ssh\\sftp-server.exe", shortServer, 32768));
        return L"\"" + FindSftpExe() + L"\" -D \"" + shortServer + L"\"";
#else
        return L"\"" + FindSftpExe() + L"\" -D \"" + Utf8ToWide(LinuxServer()) + L"\"";
#endif
    }
#if !defined(_WIN32)
    static std::string LinuxServer() {
        const char* chosen = getenv("FT_TEST_SFTP_SERVER");
        return chosen && *chosen ? chosen : "/usr/lib/openssh/sftp-server";
    }
#endif
};
static void RealSftpProtocol(const Host& host, const Inventory& inventory) {
#if defined(_WIN32)
    if (GetFileAttributesW(L"C:\\Program Files\\Git\\usr\\lib\\ssh\\sftp-server.exe") == INVALID_FILE_ATTRIBUTES) {
        std::cout << "SKIP: local OpenSSH SFTP server is not installed\n"; return;
    }
    // Git's server lives outside usr/bin, where its MSYS runtime DLL lives.
    wchar_t oldPath[32768]{};
    GetEnvironmentVariableW(L"PATH", oldPath, 32768);
    SetEnvironmentVariableW(L"PATH", (std::wstring(L"C:\\Program Files\\Git\\usr\\bin;") + oldPath).c_str());
#else
    if (!std::filesystem::exists(LocalProtocolRemote::LinuxServer())) {
        std::cout << "SKIP: local OpenSSH SFTP server is not installed\n"; return;
    }
#endif
    std::filesystem::create_directories("sandbox/remote files/child");
    for (int i = 0; i < 140; ++i) std::ofstream("sandbox/remote files/file-" + std::to_string(i) + ".txt") << "fixture";
    std::ofstream("sandbox/remote files/Permission denied failure not found.txt") << "valid filename";
    LocalProtocolRemote fs(host, inventory); std::wstring error;
    fs.List(L".", &error);
    if (!error.empty()) std::cerr << WideToUtf8(error) << "\n";
    assert(error.empty());
    auto base = fs.CurrentPath() + L"/sandbox/remote files";
    auto files = fs.List(base, &error);
    if (!error.empty()) std::cerr << WideToUtf8(error) << "\n";
    assert(error.empty());
    int count = 0;
    for (auto& item : files) if (item.name.starts_with(L"file-")) ++count;
    if (count != 140) std::cerr << "Real SFTP listed only " << count << " files\n";
    assert(count == 140);
    fs.List(base + L"/child", &error); assert(error.empty());
    assert(fs.CurrentPath() == base + L"/child");
    const auto cacheT0 = std::chrono::steady_clock::now();
    fs.List(base, &error);
    const auto cacheMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - cacheT0).count();
    assert(error.empty() && fs.CurrentPath() == base);
    assert(cacheMs < 25); // cached parent revisit must not hit SFTP wire
    auto source = std::filesystem::absolute("sandbox/upload.txt"); std::ofstream(source) << "transfer-marker";
    if (!fs.Upload(source.wstring(), base, &error)) { std::cerr << WideToUtf8(error) << "\n"; assert(false); }
    auto destination = std::filesystem::absolute("sandbox/download.txt");
    if (!fs.Download(base + L"/upload.txt", destination.wstring(), &error)) { std::cerr << WideToUtf8(error) << "\n"; assert(false); }
    std::ifstream contents(destination); std::string line; std::getline(contents, line); assert(line == "transfer-marker");
    assert(fs.Rename(base + L"/upload.txt", base + L"/renamed.txt", &error));
    assert(fs.DeleteItem(base + L"/renamed.txt", false, &error));
    std::ofstream("sandbox/must-not-upload.txt") << "isolated regression fixture";
    assert(!fs.Upload(std::filesystem::absolute("sandbox/must-not-upload.txt").wstring(), base + L"/missing", &error));
    assert(!std::filesystem::exists("must-not-upload.txt")); // failed cd must abort put
    assert(fs.CurrentPath() == base);
    auto special = std::filesystem::absolute("sandbox/data[1].txt"); std::ofstream(special) << "literal brackets";
    assert(fs.Upload(special.wstring(), base, &error));
    auto specialDest = std::filesystem::absolute("sandbox/brackets-downloaded.txt");
    assert(fs.Download(base + L"/data[1].txt", specialDest.wstring(), &error));
    assert(fs.DeleteItem(base + L"/data[1].txt", false, &error));
    assert(fs.CreateEmptyFile(base + L"/created-empty.txt", &error));
    assert(std::filesystem::exists("sandbox/remote files/created-empty.txt") &&
           std::filesystem::file_size("sandbox/remote files/created-empty.txt") == 0);
    assert(fs.DeleteItem(base + L"/created-empty.txt", false, &error));

    // A failed download must leave the existing file and no partial copy behind.
    std::filesystem::create_directories("sandbox/keep");
    std::ofstream("sandbox/keep/mine.txt") << "mine";
    assert(!fs.Download(base + L"/not-there.txt", std::filesystem::absolute("sandbox/keep/mine.txt").wstring(), &error));
    { std::ifstream in("sandbox/keep/mine.txt"); std::string got; std::getline(in, got); assert(got == "mine"); }
    assert(std::distance(std::filesystem::directory_iterator("sandbox/keep"), {}) == 1);
    assert(fs.Download(base + L"/file-1.txt", std::filesystem::absolute("sandbox/keep/mine.txt").wstring(), &error));
    { std::ifstream in("sandbox/keep/mine.txt"); std::string got; std::getline(in, got); assert(got == "fixture"); }
    assert(std::distance(std::filesystem::directory_iterator("sandbox/keep"), {}) == 1);

    // Folder deletion is recursive, handles awkward names and never follows links.
    std::filesystem::create_directories("sandbox/remote files/tree/a b/deep/empty");
    std::filesystem::create_directories("sandbox/remote files/outside");
    std::ofstream("sandbox/remote files/outside/keep.txt") << "keep";
    for (int i = 0; i < 60; ++i) std::ofstream("sandbox/remote files/tree/a b/f" + std::to_string(i) + ".txt") << "x";
    std::ofstream("sandbox/remote files/tree/data[1].txt") << "x";
    std::ofstream(std::filesystem::path(u8"sandbox/remote files/tree/ğüş ı.txt")) << "x";
    std::ofstream("sandbox/remote files/tree/.hidden") << "x";
    bool links = false;
#if !defined(_WIN32)
    std::ofstream("sandbox/remote files/tree/star*.txt") << "x";
    std::ofstream("sandbox/remote files/tree/star1.txt") << "x";
    std::error_code linkError;
    std::filesystem::create_directory_symlink(std::filesystem::absolute("sandbox/remote files/outside"), "sandbox/remote files/tree/link", linkError);
    links = !linkError;
    assert(fs.DeleteItem(base + L"/tree/star*.txt", false, &error)); // literal name, not a pattern
    assert(std::filesystem::exists("sandbox/remote files/tree/star1.txt") && !std::filesystem::exists("sandbox/remote files/tree/star*.txt"));
#endif
    size_t steps = 0, lastDone = 0, lastTotal = 0;
    fs.onDeleteStep = [&](size_t done, size_t total) { ++steps; lastDone = done; lastTotal = total; return true; };
    if (!fs.DeleteItem(base + L"/tree", true, &error)) { std::cerr << WideToUtf8(error) << "\n"; assert(false); }
    fs.onDeleteStep = nullptr;
    assert(!std::filesystem::exists("sandbox/remote files/tree"));
    assert(std::filesystem::exists("sandbox/remote files/outside/keep.txt"));
    assert(steps >= 6 && lastTotal >= 67 && lastDone < lastTotal);
    assert(fs.SessionConnectCount() == 1); // all SFTP ops reused one persistent session!
    std::cout << "PASS: recursive remote delete" << (links ? " (symlink kept its target)" : "") << ", staged download\n";

    {
        auto realIdle = [](SftpController& c) {
            for (int i = 0; i < 15000; ++i) {
                c.Poll();
                if (!c.Busy()) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            assert(false && "Real SFTP controller did not settle");
        };
        std::error_code ec;
        std::filesystem::remove_all("sandbox/local-src", ec);
        std::filesystem::remove_all("sandbox/local-dst", ec);
        std::filesystem::remove("sandbox/remote files/small.txt", ec);
        std::filesystem::remove("sandbox/remote files/chunked.bin", ec);
        std::filesystem::remove_all("sandbox/remote files/folder-up", ec);
        std::filesystem::create_directories("sandbox/local-src/folder-up/sub");
        std::filesystem::create_directories("sandbox/local-dst");

        std::ofstream("sandbox/local-src/small.txt", std::ios::binary) << "hello-upload-check";
        std::string payload(512 * 1024, '\0');
        for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>('A' + (i % 26));
        std::ofstream("sandbox/local-src/chunked.bin", std::ios::binary).write(payload.data(), payload.size());
        std::ofstream("sandbox/local-src/folder-up/nested.txt", std::ios::binary) << "nested-dir-upload";
        std::ofstream("sandbox/local-src/folder-up/sub/deep.txt", std::ios::binary) << "deep-dir-upload";

        std::shared_ptr<LocalProtocolRemote> localRemote;
        auto localFactory = [&](const Host& h) {
            localRemote = std::make_shared<LocalProtocolRemote>(h, inventory);
            return localRemote;
        };
        SftpController ctrl(inventory, localFactory);
        ctrl.ConnectRemote(host);
        realIdle(ctrl);
        assert(ctrl.RemoteState() == SftpConnectionState::Connected);

        ctrl.SetRemotePath(base);
        realIdle(ctrl);
        assert(ctrl.RemotePath() == base);

        ctrl.SetLocalPath(std::filesystem::absolute("sandbox/local-src").wstring());
        assert(ctrl.UploadSelected(L"small.txt", &error));
        realIdle(ctrl);
        assert(ctrl.CurrentTransfer().status == TransferStatus::Completed &&
               ctrl.CurrentTransfer().progressPercent == 100);
        {
            std::ifstream in("sandbox/remote files/small.txt", std::ios::binary);
            std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            assert(got == "hello-upload-check");
        }

        const auto chunkedPath = std::filesystem::absolute("sandbox/local-src/chunked.bin").wstring();
        const auto folderWithTrailingSep = std::filesystem::absolute("sandbox/local-src/folder-up").wstring() +
#if defined(_WIN32)
            L"\\";
#else
            L"/";
#endif
        assert(ctrl.UploadFiles({chunkedPath, folderWithTrailingSep}, &error));
        realIdle(ctrl);
        assert(ctrl.CurrentTransfer().status == TransferStatus::Completed &&
               ctrl.CurrentTransfer().progressPercent == 100);
        assert(std::filesystem::exists("sandbox/remote files/chunked.bin"));
        assert(std::filesystem::file_size("sandbox/remote files/chunked.bin") == payload.size());
        {
            std::ifstream in("sandbox/remote files/chunked.bin", std::ios::binary);
            std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            assert(got == payload);
        }
        {
            std::ifstream in("sandbox/remote files/folder-up/nested.txt", std::ios::binary);
            std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            assert(got == "nested-dir-upload");
        }
        {
            std::ifstream in("sandbox/remote files/folder-up/sub/deep.txt", std::ios::binary);
            std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            assert(got == "deep-dir-upload");
        }

        // Re-uploading into an already-existing remote directory must succeed despite -mkdir failing.
        assert(ctrl.UploadFiles({folderWithTrailingSep}, &error));
        realIdle(ctrl);
        assert(ctrl.CurrentTransfer().status == TransferStatus::Completed &&
               ctrl.CurrentTransfer().progressPercent == 100);

        ctrl.SetLocalPath(std::filesystem::absolute("sandbox/local-dst").wstring());
        assert(ctrl.DownloadSelected(L"small.txt", &error));
        realIdle(ctrl);
        assert(ctrl.CurrentTransfer().status == TransferStatus::Completed &&
               ctrl.CurrentTransfer().progressPercent == 100);
        {
            std::ifstream in("sandbox/local-dst/small.txt", std::ios::binary);
            std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            assert(got == "hello-upload-check");
        }

        assert(localRemote && localRemote->SessionConnectCount() == 1);
    }
#if defined(_WIN32)
    SetEnvironmentVariableW(L"PATH", oldPath);
#endif
    std::cout << "PASS: real OpenSSH SFTP protocol (1 persistent session), 140-file list, 0ms cache, paths with spaces, cd, upload/download/rename/delete\n";
}
// Elle: test_sftp_navigation --bench  (cok dosyali klasorun gercek sftp ile listelenmesi)
static int ListingBench(const Host& host, const Inventory& inventory) {
    constexpr int kFiles = 5000;
#if defined(_WIN32)
    wchar_t oldPath[32768]{};
    GetEnvironmentVariableW(L"PATH", oldPath, 32768);
    SetEnvironmentVariableW(L"PATH", (std::wstring(L"C:\\Program Files\\Git\\usr\\bin;") + oldPath).c_str());
#endif
    std::filesystem::create_directories("sandbox/many");
    for (int i = 0; i < kFiles; ++i) std::ofstream("sandbox/many/some-longer-file-name-" + std::to_string(i) + ".log") << i;
    auto ms = [](auto t0) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
    LocalProtocolRemote fs(host, inventory); std::wstring error;
    auto t0 = std::chrono::steady_clock::now();
    fs.List(L".", &error);
    std::cout << "connect + first list: " << ms(t0) << " ms\n";
    const auto many = fs.CurrentPath() + L"/sandbox/many";
    t0 = std::chrono::steady_clock::now();
    const auto items = fs.List(many, &error);
    std::cout << "remote list of " << items.size() << " entries: " << ms(t0) << " ms " << WideToUtf8(error) << "\n";
    LocalFileSystem local;
    t0 = std::chrono::steady_clock::now();
    const auto here = local.List(std::filesystem::absolute("sandbox/many").wstring(), &error);
    std::cout << "local list of " << here.size() << " entries: " << ms(t0) << " ms\n";
    std::filesystem::remove_all("sandbox/many");
    return items.size() >= kFiles && error.empty() ? 0 : 1;
}
int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--bench") {
        Inventory benchInventory; Host benchHost; benchHost.address = L"fixture.invalid";
        return ListingBench(benchHost, benchInventory);
    }
    std::filesystem::create_directories("sandbox/empty");
    std::filesystem::create_directories("sandbox/parent/child");
    Inventory inventory; Host host; host.address = L"fixture.invalid";
    std::shared_ptr<FakeRemote> remote;
    auto factory = [&](const Host& h) { remote = std::make_shared<FakeRemote>(h, inventory); return remote; };
    SftpController ctrl(inventory, factory);
    ctrl.SetLocalPath(std::filesystem::absolute("sandbox/empty").wstring());
    const auto empty = ctrl.LocalPath();
    ctrl.LocalNavigateDown(L"missing"); assert(ctrl.LocalPath() == empty);
    ctrl.SetLocalPath(std::filesystem::absolute("sandbox/parent").wstring());
    ctrl.LocalNavigateDown(L"child"); assert(std::filesystem::path(ctrl.LocalPath()).filename() == L"child");
    ctrl.LocalNavigateUp(); assert(std::filesystem::path(ctrl.LocalPath()).filename() == L"parent");
    ctrl.ConnectRemote(host); Idle(ctrl); assert(ctrl.RemotePath() == L"/home");
    remote->hold = true; remote->entered = false;
    ctrl.SetRemotePath(L"/home/slow");
    while (!remote->entered) std::this_thread::yield();
    assert(ctrl.RemotePath() == L"/home");
    ctrl.SetRemotePath(L"/other");
    remote->hold = false; Idle(ctrl); assert(ctrl.RemotePath() == L"/other");
    assert(ctrl.RemoteItems().back().name == L"/other-marker");
    ctrl.SetRemotePath(L"/home/denied"); Idle(ctrl);
    assert(ctrl.RemotePath() == L"/other" && ctrl.StatusMessage() == L"Permission denied");
    std::wstring error;
    assert(ctrl.DeleteRemoteItem(L"folder", false, &error)); Idle(ctrl);
    assert(remote->deletedDirectory && remote->lastDelete == L"/other/folder");
    assert(!ctrl.HasTransferBanner() || ctrl.CurrentTransfer().status == TransferStatus::Completed);
    assert(ctrl.StatusMessage() == ctrl.CurrentTransfer().statusText); // the refresh keeps the result visible
    assert(!ctrl.DeleteRemoteItem(L"..", true, &error));
    remote->holdDelete = true; remote->deleteEntered = false;
    assert(ctrl.DeleteRemoteItem(L"folder", true, &error));
    while (!remote->deleteEntered) std::this_thread::yield();
    assert(ctrl.CurrentTransfer().kind == TransferKind::Delete && ctrl.CurrentTransfer().status == TransferStatus::InProgress);
    ctrl.CancelActiveTransfer(); Idle(ctrl);
    remote->holdDelete = false;
    assert(ctrl.CurrentTransfer().status == TransferStatus::Failed && ctrl.StatusMessage() == ctrl.CurrentTransfer().statusText);
    assert(ctrl.CreateRemoteFile(L"new-config.yaml", &error)); Idle(ctrl);
    assert(remote->lastCreatedFile == L"/other/new-config.yaml");

    // Local file creation & duplicate guard
    std::filesystem::remove("sandbox/parent/created_local.txt");
    assert(ctrl.CreateLocalFile(L"created_local.txt", &error));
    assert(std::filesystem::is_regular_file("sandbox/parent/created_local.txt") &&
           std::filesystem::file_size("sandbox/parent/created_local.txt") == 0);
    assert(!ctrl.CreateLocalFile(L"created_local.txt", &error));
    std::filesystem::remove("sandbox/parent/created_local.txt");

    // The per-frame lists are rebuilt only when the folder, filter or order changes.
    {
        std::ofstream("sandbox/parent/one.txt") << "1"; std::ofstream("sandbox/parent/two.log") << "22";
        ctrl.RefreshLocal();
        const auto* first = ctrl.GetFilteredLocal(L"").data();
        assert(first == ctrl.GetFilteredLocal(L"").data());
        const auto& filtered = ctrl.GetFilteredLocal(L"TWO");
        assert(filtered.size() == 2 && filtered[0].name == L".." && filtered[1].name == L"two.log");
        ctrl.SetLocalSort(SftpSortField::Size, false);
        assert(ctrl.GetFilteredLocal(L"").back().name == L"one.txt");
        ctrl.SetLocalSort(SftpSortField::Name, true);
        assert(ctrl.GetFilteredLocal(L"").back().name == L"two.log");
        std::filesystem::remove("sandbox/parent/two.log"); ctrl.RefreshLocal();
        assert(ctrl.GetFilteredLocal(L"").back().name == L"one.txt");
        assert(ctrl.ExistsLocally(L"one.txt") && !ctrl.ExistsLocally(L"two.log") && !ctrl.ExistsLocally(L"../parent"));
        assert(ctrl.DeleteLocalItem(L"one.txt", false, &error) && !ctrl.ExistsLocally(L"one.txt"));
        assert(ctrl.GetFilteredRemote(L"").size() == 3 && ctrl.GetFilteredRemote(L"marker").size() == 2);
        const auto existing = ctrl.ExistingRemote({ L"C:/x/folder/", L"/tmp/other.txt" });
        assert(existing.size() == 1 && existing[0] == L"folder");
    }

    // Column sorting (Name, Date via rawModified, Size numeric, Type/Permissions, '..' pinned, dirs grouped)
    {
        auto mkItem = [](const wchar_t* name, bool isDir, uint64_t size, const wchar_t* mod,
                         const wchar_t* kind, const wchar_t* perm, int64_t rawMod) {
            FileItem f;
            f.name = name;
            f.isDir = isDir;
            f.size = size;
            f.modified = mod;
            f.kind = kind;
            f.permissions = perm;
            f.rawModified = rawMod;
            return f;
        };
        std::vector<FileItem> sortItems = {
            mkItem(L"zeta.log",  false, 1200, L"01.01.2025 10:00", L"LOG",    L"-rw-r--r--", 300),
            mkItem(L"..",        true,  0,    L"",                 L"Folder", L"",           0),
            mkItem(L"alpha.bin", false, 15,   L"31.12.2024 10:00", L"BIN",    L"-rwxr-xr-x", 100),
            mkItem(L"docs",      true,  0,    L"05.05.2025 10:00", L"Folder", L"drwxr-xr-x", 500),
            mkItem(L"apps",      true,  0,    L"02.02.2024 10:00", L"Folder", L"drwxr-x---", 50),
            mkItem(L"beta.txt",  false, 2,    L"15.06.2025 10:00", L"TXT",    L"-rw-------", 200),
        };
        SortFileItems(sortItems, SftpSortField::Name, true, false);
        assert(sortItems[0].name == L".." && sortItems[1].name == L"apps" && sortItems[2].name == L"docs");
        assert(sortItems[3].name == L"alpha.bin" && sortItems[4].name == L"beta.txt" && sortItems[5].name == L"zeta.log");

        SortFileItems(sortItems, SftpSortField::Name, false, false);
        assert(sortItems[0].name == L".." && sortItems[1].name == L"docs" && sortItems[2].name == L"apps");
        assert(sortItems[3].name == L"zeta.log" && sortItems[4].name == L"beta.txt" && sortItems[5].name == L"alpha.bin");

        SortFileItems(sortItems, SftpSortField::Size, true, false);
        assert(sortItems[0].name == L".." && sortItems[3].name == L"beta.txt" &&
               sortItems[4].name == L"alpha.bin" && sortItems[5].name == L"zeta.log");

        SortFileItems(sortItems, SftpSortField::Size, false, false);
        assert(sortItems[0].name == L".." && sortItems[3].name == L"zeta.log" &&
               sortItems[4].name == L"alpha.bin" && sortItems[5].name == L"beta.txt");

        SortFileItems(sortItems, SftpSortField::Date, true, false);
        assert(sortItems[0].name == L".." && sortItems[1].name == L"apps" && sortItems[2].name == L"docs");
        assert(sortItems[3].name == L"alpha.bin" && sortItems[4].name == L"beta.txt" && sortItems[5].name == L"zeta.log");

        SortFileItems(sortItems, SftpSortField::Date, false, false);
        assert(sortItems[0].name == L".." && sortItems[1].name == L"docs" && sortItems[2].name == L"apps");
        assert(sortItems[3].name == L"zeta.log" && sortItems[4].name == L"beta.txt" && sortItems[5].name == L"alpha.bin");

        SortFileItems(sortItems, SftpSortField::Type, true, true);
        assert(sortItems[0].name == L".." && sortItems[3].name == L"beta.txt"); // -rw------- < -rw-r--r-- < -rwxr-xr-x
    }
    auto extA = std::filesystem::absolute("sandbox/ext-a.bin"); std::ofstream(extA) << "alpha";
    auto extB = std::filesystem::absolute("sandbox/ext-b.bin"); std::ofstream(extB) << "beta";
    assert(ctrl.UploadFiles({extA.wstring(), extB.wstring()}, &error));
    assert(ctrl.HasTransferBanner());
    assert(ctrl.CurrentTransfer().kind == TransferKind::Upload && ctrl.CurrentTransfer().totalFiles == 2);
    Idle(ctrl);
    assert(remote->uploadedFiles.size() == 2);
    assert(ctrl.HasTransferBanner());
    assert(ctrl.CurrentTransfer().status == TransferStatus::Completed && ctrl.CurrentTransfer().progressPercent == 100);
    ctrl.DismissTransferBanner();
    assert(!ctrl.HasTransferBanner());

    remote->uploadedFiles.clear();
    remote->holdUpload = true;
    remote->uploadEntered = false;
    assert(ctrl.UploadFiles({extA.wstring(), extB.wstring()}, &error));
    while (!remote->uploadEntered) std::this_thread::yield();
    ctrl.CancelActiveTransfer();
    remote->holdUpload = false;
    Idle(ctrl);
    assert(remote->uploadedFiles.size() == 1);
    assert(ctrl.CurrentTransfer().status == TransferStatus::Failed);
    remote->failUpload = true; remote->entered = false;
    assert(ctrl.UploadFiles({extA.wstring()}, &error)); Idle(ctrl);
    remote->failUpload = false;
    assert(remote->entered && ctrl.StatusMessage() == L"disk full"); // list refreshed, reason still shown

    remote->hold = true; remote->entered = false; ctrl.SetRemotePath(L"/stale");
    while (!remote->entered) std::this_thread::yield();
    ctrl.DisconnectRemote(); Idle(ctrl);
    assert(ctrl.RemoteState() == SftpConnectionState::Disconnected && ctrl.RemoteItems().empty());
    {
        SftpController shortLived(inventory, factory);
        shortLived.ConnectRemote(host); Idle(shortLived);
        remote->hold = true; remote->entered = false; shortLived.RefreshRemote();
        while (!remote->entered) std::this_thread::yield();
    }
    assert(remote->Cancelled());
    TranscriptRemote transcript(host, inventory);
    error.clear(); auto items = transcript.List(L"/home", &error);
    assert(items.size() == 2 && items[1].name == L"report -> final.txt");
    transcript.List(L"/other", &error); assert(transcript.CurrentPath() == L"/other");
    transcript.List(L"/home", &error); assert(transcript.CurrentPath() == L"/home");
    transcript.Rename(L"/home/a\"b", L"/home/c", &error);
    assert(transcript.lastBatch.find("a\\\"b") != std::string::npos);
    std::ofstream("sandbox/existing.txt") << "old contents";
    transcript.fail = true;
    assert(!transcript.Download(L"/missing", std::filesystem::absolute("sandbox/existing.txt").wstring(), &error));
    transcript.fail = false;
    assert(transcript.Upload(L"C:\\root-file.txt", L"/home", false, &error));
    assert(transcript.lastBatch.find("lcd \"C:\\\\\"") != std::string::npos);
    assert(transcript.lastBatch.find("put \"root-file.txt\"") != std::string::npos);
    assert(transcript.Upload(L"C:\\folder\\", L"/home", true, &error));
    assert(transcript.lastBatch.find("lcd \"C:\\\\\"") != std::string::npos);
    assert(transcript.lastBatch.find("-mkdir \"folder\"") != std::string::npos);
    assert(transcript.lastBatch.find("put -r \"folder\"") != std::string::npos);
    transcript.Download(L"/home/file.txt", L"C:\\root-dl.txt", false, &error);
    assert(transcript.lastBatch.find("lcd \"C:\\\\\"") != std::string::npos);
    TreeRemote tree(host, inventory);
    assert(tree.DeleteItem(L"/srv/app/", true, &error));
    assert((tree.entered == std::vector<std::string>{ "/srv/app", "/srv/app/sub dir" })); // not /srv/app/etc
    assert((tree.removed == std::vector<std::string>{ "rm \"/srv/app/etc\"", "rm \"/srv/app/a [1].txt\"",
        "rm \"/srv/app/sub dir/.hidden\"", "rmdir \"/srv/app/sub dir\"", "rmdir \"/srv/app\"" }));
    tree.removed.clear();
    for (const wchar_t* unsafe : { L"/", L"", L"//", L"." }) assert(!tree.DeleteItem(unsafe, true, &error));
    tree.onDeleteStep = [](size_t, size_t total) { return total == 0; };
    assert(!tree.DeleteItem(L"/srv/app", true, &error) && tree.removed.empty());
    RealSftpProtocol(host, inventory);
    std::cout << "PASS: SFTP queued navigation, atomic path/list, rollback, cancellation, cache, quoting, transfer errors\n";
}
