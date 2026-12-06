#include "StorageScannerWin32.hpp"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

static_assert(StorageScannerWin32::isReparsePointAttributes(FILE_ATTRIBUTE_REPARSE_POINT));
static_assert(StorageScannerWin32::isCloudPlaceholderAttributes(FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS));
static_assert(StorageScannerWin32::isCloudPlaceholderAttributes(FILE_ATTRIBUTE_RECALL_ON_OPEN));
static_assert(StorageScannerWin32::isCloudPlaceholderAttributes(FILE_ATTRIBUTE_OFFLINE));

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    (void)WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    (void)MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::wstring stripExtendedPathPrefix(std::wstring p) {
    if (p.starts_with(L"\\\\?\\UNC\\")) {
        return L"\\\\" + p.substr(8);
    }
    if (p.starts_with(L"\\\\?\\")) {
        return p.substr(4);
    }
    return p;
}

std::wstring toExtendedWin32Path(std::wstring_view p) {
    if (p.empty()) {
        return {};
    }
    if (p.starts_with(L"\\\\?\\")) {
        return std::wstring(p);
    }
    if (p.starts_with(L"\\\\")) {
        return L"\\\\?\\UNC\\" + std::wstring(p.substr(2));
    }
    if (p.size() >= 3 && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) {
        std::wstring out = L"\\\\?\\";
        out.append(p);
        std::replace(out.begin(), out.end(), L'/', L'\\');
        return out;
    }
    std::wstring out(p);
    std::replace(out.begin(), out.end(), L'/', L'\\');
    return out;
}

std::wstring joinWin32Path(const std::wstring& dir, std::wstring_view child) {
    if (dir.empty()) {
        return std::wstring(child);
    }
    if (dir.back() == L'\\') {
        return dir + std::wstring(child);
    }
    return dir + L"\\" + std::wstring(child);
}

std::string extractDisplayNameUtf8(const std::wstring& canonicalPathW) {
    std::wstring trimmed = canonicalPathW;
    while (trimmed.size() > 3 && trimmed.back() == L'\\') {
        trimmed.pop_back();
    }
    if (trimmed.size() == 3 && trimmed[1] == L':' && trimmed[2] == L'\\') {
        return wideToUtf8(trimmed);
    }
    const size_t pos = trimmed.find_last_of(L'\\');
    if (pos == std::wstring::npos || pos + 1 >= trimmed.size()) {
        return wideToUtf8(trimmed);
    }
    return wideToUtf8(std::wstring_view(trimmed).substr(pos + 1));
}

struct CanonicalizedTarget {
    std::wstring canonicalPathW;
    std::string canonicalPathUtf8;
    bool isDirectory{false};
};

Result<CanonicalizedTarget> openAndValidateTarget(
    std::string_view targetPathUtf8,
    bool requireDirectory,
    const char* context) {
    const std::wstring rawW = utf8ToWide(targetPathUtf8);
    if (rawW.empty()) {
        return Result<CanonicalizedTarget>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Target path is not valid UTF-8.",
            .win32Error = 0,
            .context = context,
        });
    }

    const std::wstring extPath = toExtendedWin32Path(rawW);
    HANDLE h = CreateFileW(
        extPath.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        ErrorCode code = ErrorCode::SystemApiFailed;
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_INVALID_DRIVE) {
            code = ErrorCode::NotFound;
        } else if (err == ERROR_ACCESS_DENIED) {
            code = ErrorCode::AccessDenied;
        }
        return Result<CanonicalizedTarget>::err(Error{
            .code = code,
            .message = "Unable to open target path.",
            .win32Error = err,
            .context = context,
        });
    }

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info)) {
        const DWORD err = GetLastError();
        CloseHandle(h);
        return Result<CanonicalizedTarget>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to query target file attributes.",
            .win32Error = err,
            .context = context,
        });
    }

    if (StorageScannerWin32::isReparsePointAttributes(info.dwFileAttributes)) {
        CloseHandle(h);
        return Result<CanonicalizedTarget>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Reparse points, symlinks, and NTFS junctions are skipped for safety.",
            .win32Error = 0,
            .context = context,
        });
    }

    if (StorageScannerWin32::isCloudPlaceholderAttributes(info.dwFileAttributes)) {
        CloseHandle(h);
        return Result<CanonicalizedTarget>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Cloud placeholder files/folders are not hydrated or traversed.",
            .win32Error = 0,
            .context = context,
        });
    }

    const bool isDir = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (requireDirectory && !isDir) {
        CloseHandle(h);
        return Result<CanonicalizedTarget>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Storage scan root must be a directory.",
            .win32Error = 0,
            .context = context,
        });
    }

    const DWORD needed = GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED);
    if (needed == 0) {
        const DWORD err = GetLastError();
        CloseHandle(h);
        return Result<CanonicalizedTarget>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to canonicalize target path.",
            .win32Error = err,
            .context = context,
        });
    }

    std::wstring buf(static_cast<size_t>(needed) + 1u, L'\0');
    const DWORD written = GetFinalPathNameByHandleW(h, buf.data(), needed + 1u, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (written == 0) {
        return Result<CanonicalizedTarget>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to retrieve canonical target path.",
            .win32Error = GetLastError(),
            .context = context,
        });
    }
    buf.resize(written);
    std::wstring canonicalW = stripExtendedPathPrefix(std::move(buf));

    return Result<CanonicalizedTarget>::ok(CanonicalizedTarget{
        .canonicalPathW = canonicalW,
        .canonicalPathUtf8 = wideToUtf8(canonicalW),
        .isDirectory = isDir,
    });
}

enum class SubdirCheckResult : uint8_t {
    SafeDirectory = 0,
    ReparsePoint = 1,
    CloudPlaceholder = 2,
    AccessDenied = 3,
    OtherError = 4,
};

SubdirCheckResult verifySubdirectoryNonReparse(const std::wstring& childPathW) noexcept {
    const std::wstring extPath = toExtendedWin32Path(childPathW);
    HANDLE h = CreateFileW(
        extPath.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return (err == ERROR_ACCESS_DENIED)
            ? SubdirCheckResult::AccessDenied
            : SubdirCheckResult::OtherError;
    }

    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = GetFileInformationByHandle(h, &info);
    CloseHandle(h);
    if (!ok) {
        return SubdirCheckResult::OtherError;
    }
    if (StorageScannerWin32::isReparsePointAttributes(info.dwFileAttributes)) {
        return SubdirCheckResult::ReparsePoint;
    }
    if (StorageScannerWin32::isCloudPlaceholderAttributes(info.dwFileAttributes)) {
        return SubdirCheckResult::CloudPlaceholder;
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return SubdirCheckResult::OtherError;
    }
    return SubdirCheckResult::SafeDirectory;
}

struct WorkNode {
    std::wstring pathW;
    std::string nameUtf8;
    std::string fullPathUtf8;
    optimizer::StorageEntryKind kind{optimizer::StorageEntryKind::Directory};
    uint32_t depth{0};
    uint64_t sizeBytes{0};
    std::vector<std::unique_ptr<WorkNode>> children;
};

optimizer::StorageNode convertAndAggregate(const WorkNode& src) {
    optimizer::StorageNode dst;
    dst.name = src.nameUtf8;
    dst.fullPath = src.fullPathUtf8;
    dst.kind = src.kind;

    if (src.kind == optimizer::StorageEntryKind::File) {
        dst.sizeBytes = src.sizeBytes;
        dst.fileCount = 1;
        dst.directoryCount = 0;
        return dst;
    }

    dst.children.reserve(src.children.size());
    uint64_t totalSize = 0;
    uint64_t totalFiles = 0;
    uint64_t totalDirs = 0;

    for (const auto& childPtr : src.children) {
        if (!childPtr) {
            continue;
        }
        optimizer::StorageNode child = convertAndAggregate(*childPtr);
        totalSize += child.sizeBytes;
        totalFiles += child.fileCount;
        if (child.kind == optimizer::StorageEntryKind::Directory) {
            totalDirs += 1 + child.directoryCount;
        }
        dst.children.push_back(std::move(child));
    }

    dst.sizeBytes = totalSize;
    dst.fileCount = totalFiles;
    dst.directoryCount = totalDirs;
    return dst;
}

} // namespace

Result<optimizer::StorageScanReport> StorageScannerWin32::scanDirectory(
    std::string_view rootPath,
    const optimizer::StorageScanOptions& options,
    std::stop_token stopToken,
    const optimizer::StorageProgressCallback& onProgress) {
    const auto startTime = std::chrono::steady_clock::now();

    auto validated = openAndValidateTarget(
        rootPath, true, "StorageScannerWin32::scanDirectory");
    if (!validated) {
        return Result<optimizer::StorageScanReport>::err(validated.error());
    }

    if (stopToken.stop_requested()) {
        return Result<optimizer::StorageScanReport>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Storage scan was cancelled.",
            .win32Error = 0,
            .context = "StorageScannerWin32::scanDirectory",
        });
    }

    auto rootWork = std::make_unique<WorkNode>();
    rootWork->pathW = validated.value().canonicalPathW;
    rootWork->fullPathUtf8 = validated.value().canonicalPathUtf8;
    rootWork->nameUtf8 = extractDisplayNameUtf8(rootWork->pathW);
    rootWork->kind = optimizer::StorageEntryKind::Directory;
    rootWork->depth = 0;

    std::mutex queueMutex;
    std::condition_variable_any queueCv;
    std::deque<WorkNode*> queue;
    queue.push_back(rootWork.get());

    std::atomic<size_t> pendingDirs{1};
    std::atomic<uint64_t> scannedBytes{0};
    std::atomic<uint64_t> scannedFiles{0};
    std::atomic<uint64_t> scannedDirs{0};
    std::atomic<uint64_t> skippedReparse{0};
    std::atomic<uint64_t> skippedPlaceholder{0};
    std::atomic<uint64_t> accessDenied{0};
    std::atomic<uint64_t> errorCount{0};
    std::atomic<int64_t> lastProgressNs{0};

    const uint32_t hwThreads = std::max(1u, std::thread::hardware_concurrency());
    const uint32_t workerCount = (options.workerThreads > 0)
        ? std::clamp(options.workerThreads, 1u, optimizer::StorageAnalyzerService::kMaxWorkerThreads)
        : std::clamp(hwThreads / 2u, 2u, 4u);

    auto workerFn = [&](std::stop_token workerStop) {
        while (!workerStop.stop_requested() && !stopToken.stop_requested()) {
            WorkNode* current = nullptr;
            {
                std::unique_lock<std::mutex> lock(queueMutex);
                queueCv.wait(lock, stopToken, [&]() {
                    return !queue.empty() || pendingDirs.load(std::memory_order_acquire) == 0;
                });
                if (stopToken.stop_requested() || workerStop.stop_requested()) {
                    break;
                }
                if (queue.empty()) {
                    if (pendingDirs.load(std::memory_order_acquire) == 0) {
                        break;
                    }
                    continue;
                }
                current = queue.front();
                queue.pop_front();
            }

            if (current != nullptr) {
                scannedDirs.fetch_add(1, std::memory_order_relaxed);

                const std::wstring pattern = toExtendedWin32Path(joinWin32Path(current->pathW, L"*"));
                WIN32_FIND_DATAW fd{};
                HANDLE hFind = FindFirstFileExW(
                    pattern.c_str(),
                    FindExInfoBasic,
                    &fd,
                    FindExSearchNameMatch,
                    nullptr,
                    FIND_FIRST_EX_LARGE_FETCH);

                if (hFind == INVALID_HANDLE_VALUE) {
                    const DWORD err = GetLastError();
                    if (err == ERROR_ACCESS_DENIED) {
                        accessDenied.fetch_add(1, std::memory_order_relaxed);
                    } else if (err != ERROR_FILE_NOT_FOUND && err != ERROR_NO_MORE_FILES) {
                        errorCount.fetch_add(1, std::memory_order_relaxed);
                    }
                } else {
                    std::vector<WorkNode*> newlyDiscoveredDirs;
                    do {
                        if (stopToken.stop_requested() || workerStop.stop_requested()) {
                            break;
                        }
                        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
                            continue;
                        }

                        // Strict NTFS Reparse Point guard (junctions, symlinks, mount points)
                        if (isReparsePointAttributes(fd.dwFileAttributes)) {
                            skippedReparse.fetch_add(1, std::memory_order_relaxed);
                            continue;
                        }

                        // Strict OneDrive / Cloud Files placeholder guard (never trigger hydration)
                        if (isCloudPlaceholderAttributes(fd.dwFileAttributes)) {
                            skippedPlaceholder.fetch_add(1, std::memory_order_relaxed);
                            continue;
                        }

                        const std::wstring childPathW = joinWin32Path(current->pathW, fd.cFileName);
                        const std::string childNameUtf8 = wideToUtf8(fd.cFileName);
                        const std::string childFullUtf8 = wideToUtf8(childPathW);

                        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                            if (current->depth >= options.maxDepth) {
                                continue;
                            }
                            // TOCTOU re-check: open handle with FILE_FLAG_OPEN_REPARSE_POINT before descending
                            const SubdirCheckResult check = verifySubdirectoryNonReparse(childPathW);
                            if (check == SubdirCheckResult::ReparsePoint) {
                                skippedReparse.fetch_add(1, std::memory_order_relaxed);
                                continue;
                            }
                            if (check == SubdirCheckResult::CloudPlaceholder) {
                                skippedPlaceholder.fetch_add(1, std::memory_order_relaxed);
                                continue;
                            }
                            if (check == SubdirCheckResult::AccessDenied) {
                                accessDenied.fetch_add(1, std::memory_order_relaxed);
                                continue;
                            }
                            if (check != SubdirCheckResult::SafeDirectory) {
                                errorCount.fetch_add(1, std::memory_order_relaxed);
                                continue;
                            }

                            auto childNode = std::make_unique<WorkNode>();
                            childNode->pathW = childPathW;
                            childNode->nameUtf8 = childNameUtf8;
                            childNode->fullPathUtf8 = childFullUtf8;
                            childNode->kind = optimizer::StorageEntryKind::Directory;
                            childNode->depth = current->depth + 1u;

                            WorkNode* rawChild = childNode.get();
                            current->children.push_back(std::move(childNode));
                            newlyDiscoveredDirs.push_back(rawChild);
                        } else {
                            const uint64_t fileSize =
                                (static_cast<uint64_t>(fd.nFileSizeHigh) << 32u) |
                                static_cast<uint64_t>(fd.nFileSizeLow);
                            auto fileNode = std::make_unique<WorkNode>();
                            fileNode->pathW = childPathW;
                            fileNode->nameUtf8 = childNameUtf8;
                            fileNode->fullPathUtf8 = childFullUtf8;
                            fileNode->kind = optimizer::StorageEntryKind::File;
                            fileNode->depth = current->depth + 1u;
                            fileNode->sizeBytes = fileSize;

                            current->children.push_back(std::move(fileNode));
                            scannedFiles.fetch_add(1, std::memory_order_relaxed);
                            scannedBytes.fetch_add(fileSize, std::memory_order_relaxed);
                        }
                    } while (FindNextFileW(hFind, &fd) != 0);

                    FindClose(hFind);

                    if (!newlyDiscoveredDirs.empty() && !stopToken.stop_requested()) {
                        pendingDirs.fetch_add(newlyDiscoveredDirs.size(), std::memory_order_acq_rel);
                        {
                            std::lock_guard<std::mutex> lock(queueMutex);
                            for (WorkNode* dirNode : newlyDiscoveredDirs) {
                                queue.push_back(dirNode);
                            }
                        }
                        queueCv.notify_all();
                    }
                }

                // Throttled progress reporting outside any lock (~50 ms cadence).
                if (onProgress && !stopToken.stop_requested()) {
                    const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                    int64_t prevNs = lastProgressNs.load(std::memory_order_relaxed);
                    if (nowNs - prevNs >= 50'000'000LL &&
                        lastProgressNs.compare_exchange_strong(prevNs, nowNs, std::memory_order_relaxed)) {
                        optimizer::StorageScanProgress progress;
                        progress.scannedBytes = scannedBytes.load(std::memory_order_relaxed);
                        progress.scannedFiles = scannedFiles.load(std::memory_order_relaxed);
                        progress.scannedDirectories = scannedDirs.load(std::memory_order_relaxed);
                        progress.skippedReparseCount = skippedReparse.load(std::memory_order_relaxed);
                        progress.skippedPlaceholderCount = skippedPlaceholder.load(std::memory_order_relaxed);
                        progress.accessDeniedCount = accessDenied.load(std::memory_order_relaxed);
                        progress.currentPath = current->fullPathUtf8;
                        onProgress(progress);
                    }
                }

                if (pendingDirs.fetch_sub(1, std::memory_order_acq_rel) == 1u) {
                    std::lock_guard<std::mutex> lock(queueMutex);
                    queueCv.notify_all();
                }
            }
        }
    };

    {
        std::vector<std::jthread> workers;
        workers.reserve(workerCount);
        for (uint32_t i = 0; i < workerCount; ++i) {
            workers.emplace_back(workerFn);
        }
        // std::jthread destructor requests stop and joins all workers cleanly.
        for (auto& w : workers) {
            if (w.joinable()) {
                w.join();
            }
        }
    }

    const auto elapsedMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startTime).count());

    if (stopToken.stop_requested()) {
        return Result<optimizer::StorageScanReport>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Storage scan was cancelled.",
            .win32Error = 0,
            .context = "StorageScannerWin32::scanDirectory",
        });
    }

    optimizer::StorageScanReport report;
    report.canonicalRoot = validated.value().canonicalPathUtf8;
    report.root = convertAndAggregate(*rootWork);
    report.stats.totalBytes = report.root.sizeBytes;
    report.stats.totalFiles = report.root.fileCount;
    report.stats.totalDirectories = report.root.directoryCount;
    report.stats.skippedReparseCount = skippedReparse.load(std::memory_order_relaxed);
    report.stats.skippedPlaceholderCount = skippedPlaceholder.load(std::memory_order_relaxed);
    report.stats.accessDeniedCount = accessDenied.load(std::memory_order_relaxed);
    report.stats.errorCount = errorCount.load(std::memory_order_relaxed);
    report.stats.elapsedMs = elapsedMs;
    report.stats.cancelled = false;

    return Result<optimizer::StorageScanReport>::ok(std::move(report));
}

Result<std::vector<optimizer::StorageVolumeInfo>> StorageScannerWin32::listVolumes() const {
    const DWORD needed = GetLogicalDriveStringsW(0, nullptr);
    if (needed == 0) {
        return Result<std::vector<optimizer::StorageVolumeInfo>>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to enumerate logical drives.",
            .win32Error = GetLastError(),
            .context = "StorageScannerWin32::listVolumes",
        });
    }

    std::wstring buf(static_cast<size_t>(needed) + 1u, L'\0');
    const DWORD written = GetLogicalDriveStringsW(needed + 1u, buf.data());
    if (written == 0) {
        return Result<std::vector<optimizer::StorageVolumeInfo>>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to read logical drive strings.",
            .win32Error = GetLastError(),
            .context = "StorageScannerWin32::listVolumes",
        });
    }

    std::vector<optimizer::StorageVolumeInfo> volumes;
    const wchar_t* cursor = buf.c_str();
    while (*cursor != L'\0') {
        const std::wstring rootW(cursor);
        cursor += rootW.size() + 1u;

        const UINT driveType = GetDriveTypeW(rootW.c_str());
        if (driveType != DRIVE_FIXED && driveType != DRIVE_REMOVABLE) {
            continue;
        }

        ULARGE_INTEGER freeBytesAvail{};
        ULARGE_INTEGER totalBytes{};
        ULARGE_INTEGER totalFreeBytes{};
        if (!GetDiskFreeSpaceExW(rootW.c_str(), &freeBytesAvail, &totalBytes, &totalFreeBytes)) {
            continue; // Unready removable media or inaccessible drive
        }

        wchar_t volName[MAX_PATH + 1] = {};
        wchar_t fsName[MAX_PATH + 1] = {};
        (void)GetVolumeInformationW(
            rootW.c_str(), volName, MAX_PATH, nullptr, nullptr, nullptr, fsName, MAX_PATH);

        optimizer::StorageVolumeInfo info;
        info.rootPath = wideToUtf8(rootW);
        info.label = wideToUtf8(volName);
        info.fileSystem = wideToUtf8(fsName);
        info.totalBytes = totalBytes.QuadPart;
        info.freeBytes = totalFreeBytes.QuadPart;
        info.usedBytes = (totalBytes.QuadPart >= totalFreeBytes.QuadPart)
            ? (totalBytes.QuadPart - totalFreeBytes.QuadPart)
            : 0u;
        volumes.push_back(std::move(info));
    }

    return Result<std::vector<optimizer::StorageVolumeInfo>>::ok(std::move(volumes));
}

Result<void> StorageScannerWin32::openInExplorer(std::string_view targetPath) const {
    auto validated = openAndValidateTarget(
        targetPath, false, "StorageScannerWin32::openInExplorer");
    if (!validated) {
        return Result<void>::err(validated.error());
    }

    const std::wstring& canonicalW = validated.value().canonicalPathW;
    if (validated.value().isDirectory) {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"explore";
        sei.lpFile = canonicalW.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei)) {
            return Result<void>::err(Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "Failed to open directory in Windows Explorer.",
                .win32Error = GetLastError(),
                .context = "StorageScannerWin32::openInExplorer",
            });
        }
        return Result<void>::ok();
    }

    // For files: highlight in Explorer via SHOpenFolderAndSelectItems (never executes the file).
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool comInitialized = SUCCEEDED(hrInit);

    PIDLIST_ABSOLUTE pidl = nullptr;
    const HRESULT hrParse = SHParseDisplayName(canonicalW.c_str(), nullptr, &pidl, 0, nullptr);
    if (FAILED(hrParse) || pidl == nullptr) {
        if (comInitialized) {
            CoUninitialize();
        }
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to resolve Explorer item path.",
            .win32Error = static_cast<uint32_t>(hrParse),
            .context = "StorageScannerWin32::openInExplorer",
        });
    }

    const HRESULT hrOpen = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    CoTaskMemFree(pidl);
    if (comInitialized) {
        CoUninitialize();
    }

    if (FAILED(hrOpen)) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to reveal file in Windows Explorer.",
            .win32Error = static_cast<uint32_t>(hrOpen),
            .context = "StorageScannerWin32::openInExplorer",
        });
    }
    return Result<void>::ok();
}

} // namespace lcc::platform::win32
