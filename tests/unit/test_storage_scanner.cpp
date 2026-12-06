#include "StorageAnalyzerService.hpp"
#include "StorageScannerWin32.hpp"

#include <gtest/gtest.h>

#include <windows.h>
#include <winioctl.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace lcc;
using namespace lcc::optimizer;

// Minimal REPARSE_DATA_BUFFER definition (avoiding ntifs.h dependency in user-mode tests).
struct MountPointReparseDataBuffer {
    ULONG ReparseTag;
    USHORT ReparseDataLength;
    USHORT Reserved;
    USHORT SubstituteNameOffset;
    USHORT SubstituteNameLength;
    USHORT PrintNameOffset;
    USHORT PrintNameLength;
    WCHAR PathBuffer[1];
};

bool createNtfsJunction(const std::filesystem::path& junctionPath, const std::filesystem::path& targetPath) {
    if (!CreateDirectoryW(junctionPath.c_str(), nullptr)) {
        return false;
    }

    HANDLE hDir = CreateFileW(
        junctionPath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hDir == INVALID_HANDLE_VALUE) {
        RemoveDirectoryW(junctionPath.c_str());
        return false;
    }

    const std::wstring targetW = targetPath.wstring();
    const std::wstring substituteName = L"\\??\\" + targetW;
    const std::wstring printName = targetW;

    const USHORT subBytes = static_cast<USHORT>(substituteName.size() * sizeof(wchar_t));
    const USHORT printBytes = static_cast<USHORT>(printName.size() * sizeof(wchar_t));
    const size_t pathBufBytes = subBytes + sizeof(wchar_t) + printBytes + sizeof(wchar_t);
    const size_t totalBytes = offsetof(MountPointReparseDataBuffer, PathBuffer) + pathBufBytes;

    std::vector<uint8_t> raw(totalBytes, 0u);
    auto* rdb = reinterpret_cast<MountPointReparseDataBuffer*>(raw.data());
    rdb->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    rdb->ReparseDataLength = static_cast<USHORT>(
        totalBytes - offsetof(MountPointReparseDataBuffer, SubstituteNameOffset));
    rdb->Reserved = 0;
    rdb->SubstituteNameOffset = 0;
    rdb->SubstituteNameLength = subBytes;
    rdb->PrintNameOffset = static_cast<USHORT>(subBytes + sizeof(wchar_t));
    rdb->PrintNameLength = printBytes;

    auto* bufBytes = reinterpret_cast<uint8_t*>(rdb->PathBuffer);
    std::memcpy(bufBytes, substituteName.data(), subBytes);
    std::memcpy(bufBytes + rdb->PrintNameOffset, printName.data(), printBytes);

    DWORD bytesReturned = 0;
    const BOOL ok = DeviceIoControl(
        hDir,
        FSCTL_SET_REPARSE_POINT,
        raw.data(),
        static_cast<DWORD>(raw.size()),
        nullptr,
        0,
        &bytesReturned,
        nullptr);
    CloseHandle(hDir);

    if (!ok) {
        RemoveDirectoryW(junctionPath.c_str());
        return false;
    }
    return true;
}

std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

void writeFixedSizeFile(const std::filesystem::path& filePath, size_t sizeBytes) {
    std::ofstream ofs(filePath, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(ofs.is_open());
    std::string payload(sizeBytes, 'X');
    ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    ofs.flush();
    ASSERT_TRUE(ofs.good());
}

class BlockingMockScannerAdapter final : public IStorageScannerAdapter {
public:
    std::mutex mu;
    std::condition_variable_any cv;
    std::atomic<bool> enteredScan{false};
    std::atomic<int> openExplorerCalls{0};
    std::string lastExplorerTarget;
    bool blockUntilStopped{true};

    Result<StorageScanReport> scanDirectory(
        std::string_view rootPath,
        const StorageScanOptions& /*options*/,
        std::stop_token stopToken,
        const StorageProgressCallback& onProgress) override {
        enteredScan.store(true, std::memory_order_release);
        cv.notify_all();

        if (onProgress) {
            StorageScanProgress p;
            p.scannedFiles = 1;
            p.scannedDirectories = 1;
            p.scannedBytes = 4096;
            p.currentPath = std::string(rootPath);
            onProgress(p);
        }

        if (blockUntilStopped) {
            std::unique_lock<std::mutex> lock(mu);
            cv.wait(lock, stopToken, [&]() { return !blockUntilStopped; });
            if (stopToken.stop_requested()) {
                return Result<StorageScanReport>::err(Error{
                    .code = ErrorCode::Cancelled,
                    .message = "Cancelled by stop_token.",
                    .win32Error = 0,
                    .context = "BlockingMockScannerAdapter",
                });
            }
        }

        StorageScanReport report;
        report.canonicalRoot = std::string(rootPath);
        report.root.name = "root";
        report.root.fullPath = std::string(rootPath);
        report.root.kind = StorageEntryKind::Directory;
        report.root.sizeBytes = 4096;
        report.root.fileCount = 1;
        report.stats.totalBytes = 4096;
        report.stats.totalFiles = 1;
        return Result<StorageScanReport>::ok(std::move(report));
    }

    Result<std::vector<StorageVolumeInfo>> listVolumes() const override {
        return Result<std::vector<StorageVolumeInfo>>::ok({
            StorageVolumeInfo{
                .rootPath = "C:\\",
                .label = "System",
                .fileSystem = "NTFS",
                .totalBytes = 500ULL * 1024 * 1024 * 1024,
                .freeBytes = 200ULL * 1024 * 1024 * 1024,
                .usedBytes = 300ULL * 1024 * 1024 * 1024,
            },
        });
    }

    Result<void> openInExplorer(std::string_view targetPath) const override {
        const_cast<BlockingMockScannerAdapter*>(this)->openExplorerCalls.fetch_add(1);
        const_cast<BlockingMockScannerAdapter*>(this)->lastExplorerTarget = std::string(targetPath);
        return Result<void>::ok();
    }
};

struct TempSandboxGuard {
    std::filesystem::path root;
    std::vector<std::filesystem::path> junctionsToRemoveFirst;

    ~TempSandboxGuard() {
        for (const auto& j : junctionsToRemoveFirst) {
            RemoveDirectoryW(j.c_str());
        }
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

} // namespace

TEST(StorageScannerPolicyTest, PathValidationAndContainment) {
    EXPECT_FALSE(validateStoragePathInput("").hasValue());
    EXPECT_EQ(validateStoragePathInput("").error().code, ErrorCode::InvalidArgument);

    EXPECT_FALSE(validateStoragePathInput("C:\\Users\\..\\Windows").hasValue());
    EXPECT_EQ(validateStoragePathInput("C:\\Users\\..\\Windows").error().code, ErrorCode::InvalidArgument);

    std::string withCtrl = "C:\\Temp";
    withCtrl.push_back('\x01');
    EXPECT_FALSE(validateStoragePathInput(withCtrl).hasValue());

    EXPECT_TRUE(validateStoragePathInput("C:\\").hasValue());
    EXPECT_TRUE(validateStoragePathInput("C:\\Users\\Demo\\Folder").hasValue());

    EXPECT_TRUE(isStoragePathWithinRoot("C:\\Temp", "C:\\Temp"));
    EXPECT_TRUE(isStoragePathWithinRoot("C:\\Temp", "c:\\temp\\sub\\file.bin"));
    EXPECT_TRUE(isStoragePathWithinRoot("C:\\", "C:\\Windows\\System32"));
    EXPECT_FALSE(isStoragePathWithinRoot("C:\\Temp", "C:\\Temp2\\file.bin"));
    EXPECT_FALSE(isStoragePathWithinRoot("C:\\Temp", "C:\\Temp\\..\\Other"));

    EXPECT_EQ(formatByteSize(512), "512 B");
    EXPECT_EQ(formatByteSize(2048), "2.00 KB");
    EXPECT_EQ(formatByteSize(5ULL * 1024 * 1024), "5.00 MB");
}

TEST(StorageScannerPolicyTest, TreeSortingPercentagesAndDrillDown) {
    StorageNode root;
    root.name = "Root";
    root.fullPath = "C:\\Root";
    root.kind = StorageEntryKind::Directory;
    root.sizeBytes = 1000;

    StorageNode smallFile;
    smallFile.name = "small.txt";
    smallFile.fullPath = "C:\\Root\\small.txt";
    smallFile.kind = StorageEntryKind::File;
    smallFile.sizeBytes = 250;

    StorageNode bigDir;
    bigDir.name = "BigDir";
    bigDir.fullPath = "C:\\Root\\BigDir";
    bigDir.kind = StorageEntryKind::Directory;
    bigDir.sizeBytes = 750;

    StorageNode nestedDir;
    nestedDir.name = "Nested";
    nestedDir.fullPath = "C:\\Root\\BigDir\\Nested";
    nestedDir.kind = StorageEntryKind::Directory;
    nestedDir.sizeBytes = 750;

    bigDir.children.push_back(nestedDir);
    root.children.push_back(smallFile);
    root.children.push_back(bigDir);

    sortAndComputePercentages(root);

    ASSERT_EQ(root.children.size(), 2u);
    EXPECT_EQ(root.children[0].name, "BigDir");
    EXPECT_DOUBLE_EQ(root.children[0].percentOfParent, 75.0);
    EXPECT_EQ(root.children[1].name, "small.txt");
    EXPECT_DOUBLE_EQ(root.children[1].percentOfParent, 25.0);

    const StorageNode* found = findStorageNodeByPath(root, "c:\\root\\bigdir\\nested");
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->name, "Nested");
    EXPECT_EQ(findStorageNodeByPath(root, "C:\\Outside"), nullptr);

    const auto crumbs = buildStorageBreadcrumbs(root, "C:\\Root\\BigDir\\Nested");
    ASSERT_EQ(crumbs.size(), 3u);
    EXPECT_EQ(crumbs[0].name, "Root");
    EXPECT_EQ(crumbs[1].name, "BigDir");
    EXPECT_EQ(crumbs[2].name, "Nested");
}

TEST(StorageAnalyzerServiceTest, AlreadyRunningLockAndFastCancellation) {
    auto adapter = std::make_shared<BlockingMockScannerAdapter>();
    StorageAnalyzerService service(adapter);

    Result<StorageScanReport> firstResult = Result<StorageScanReport>::err(Error{});
    std::jthread firstThread([&]() {
        firstResult = service.scan("C:\\Sandbox");
    });

    {
        std::unique_lock<std::mutex> lock(adapter->mu);
        ASSERT_TRUE(adapter->cv.wait_for(lock, std::chrono::seconds(2), [&]() {
            return adapter->enteredScan.load(std::memory_order_acquire);
        }));
    }

    EXPECT_TRUE(service.isScanning());

    // Overlapping scan must fail immediately with AlreadyRunning.
    auto overlap = service.scan("C:\\Sandbox");
    ASSERT_FALSE(overlap.hasValue());
    EXPECT_EQ(overlap.error().code, ErrorCode::AlreadyRunning);

    // Cooperative cancelScan() must finish in < 100 ms.
    const auto cancelStart = std::chrono::steady_clock::now();
    service.cancelScan();
    firstThread.join();
    const auto cancelElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - cancelStart).count();

    EXPECT_LT(cancelElapsedMs, 100);
    ASSERT_FALSE(firstResult.hasValue());
    EXPECT_EQ(firstResult.error().code, ErrorCode::Cancelled);
    EXPECT_FALSE(service.isScanning());

    // Subsequent scan succeeds after lock release.
    adapter->blockUntilStopped = false;
    auto secondResult = service.scan("C:\\Sandbox");
    ASSERT_TRUE(secondResult.hasValue());
    EXPECT_EQ(secondResult.value().stats.totalBytes, 4096u);

    // openInExplorer validates path before delegating.
    EXPECT_FALSE(service.openInExplorer("C:\\Bad\\..\\Path").hasValue());
    EXPECT_EQ(adapter->openExplorerCalls.load(), 0);
    EXPECT_TRUE(service.openInExplorer("C:\\Sandbox").hasValue());
    EXPECT_EQ(adapter->openExplorerCalls.load(), 1);
}

TEST(StorageScannerWin32Test, AttributeGuardsCoverReparseAndOneDrivePlaceholders) {
    using lcc::platform::win32::StorageScannerWin32;

    EXPECT_TRUE(StorageScannerWin32::isReparsePointAttributes(FILE_ATTRIBUTE_REPARSE_POINT));
    EXPECT_TRUE(StorageScannerWin32::isReparsePointAttributes(FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    EXPECT_FALSE(StorageScannerWin32::isReparsePointAttributes(FILE_ATTRIBUTE_DIRECTORY));
    EXPECT_FALSE(StorageScannerWin32::isReparsePointAttributes(FILE_ATTRIBUTE_NORMAL));

    EXPECT_TRUE(StorageScannerWin32::isCloudPlaceholderAttributes(FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS));
    EXPECT_TRUE(StorageScannerWin32::isCloudPlaceholderAttributes(FILE_ATTRIBUTE_RECALL_ON_OPEN));
    EXPECT_TRUE(StorageScannerWin32::isCloudPlaceholderAttributes(FILE_ATTRIBUTE_OFFLINE));
    EXPECT_FALSE(StorageScannerWin32::isCloudPlaceholderAttributes(FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NORMAL));
}

TEST(StorageScannerWin32LiveTest, LiveNtfsScanAndJunctionCycleProtection) {
    const auto uniqueSuffix = std::to_string(GetCurrentProcessId()) + "_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    TempSandboxGuard sandbox;
    sandbox.root = std::filesystem::temp_directory_path() / ("lcc_storage_test_" + uniqueSuffix);

    std::error_code ec;
    ASSERT_TRUE(std::filesystem::create_directories(sandbox.root / "alpha" / "deep", ec));
    ASSERT_TRUE(std::filesystem::create_directories(sandbox.root / "beta", ec));

    // Create deterministic files:
    // alpha/deep/big.bin = 12000 B
    // beta/mid.bin       = 4000 B
    // root.bin           = 1000 B
    // Total              = 17000 B across 3 files, 3 subdirectories (alpha, deep, beta)
    writeFixedSizeFile(sandbox.root / "alpha" / "deep" / "big.bin", 12000);
    writeFixedSizeFile(sandbox.root / "beta" / "mid.bin", 4000);
    writeFixedSizeFile(sandbox.root / "root.bin", 1000);

    // Create a REAL NTFS junction cycle: sandbox/alpha/loop_to_root -> sandbox
    const std::filesystem::path junctionCycle = sandbox.root / "alpha" / "loop_to_root";
    ASSERT_TRUE(createNtfsJunction(junctionCycle, sandbox.root))
        << "Failed to create NTFS junction for cycle test (GetLastError=" << GetLastError() << ")";
    sandbox.junctionsToRemoveFirst.push_back(junctionCycle);

    auto adapter = std::make_shared<lcc::platform::win32::StorageScannerWin32>();
    StorageAnalyzerService service(adapter);

    const std::string sandboxUtf8 = pathToUtf8(sandbox.root);
    auto result = service.scan(sandboxUtf8);
    ASSERT_TRUE(result.hasValue()) << result.error().message;

    const StorageScanReport& report = result.value();
    EXPECT_EQ(report.stats.totalBytes, 17000u);
    EXPECT_EQ(report.stats.totalFiles, 3u);
    EXPECT_EQ(report.stats.totalDirectories, 3u);
    EXPECT_GE(report.stats.skippedReparseCount, 1u);
    EXPECT_FALSE(report.stats.cancelled);

    // Root children must be sorted descending: alpha (12000), beta (4000), root.bin (1000).
    ASSERT_EQ(report.root.children.size(), 3u);
    EXPECT_EQ(report.root.children[0].name, "alpha");
    EXPECT_EQ(report.root.children[0].sizeBytes, 12000u);
    EXPECT_EQ(report.root.children[1].name, "beta");
    EXPECT_EQ(report.root.children[1].sizeBytes, 4000u);
    EXPECT_EQ(report.root.children[2].name, "root.bin");
    EXPECT_EQ(report.root.children[2].sizeBytes, 1000u);

    // Attempting to scan the junction directly as root must be rejected.
    auto directJunctionScan = service.scan(pathToUtf8(junctionCycle));
    ASSERT_FALSE(directJunctionScan.hasValue());
    EXPECT_EQ(directJunctionScan.error().code, ErrorCode::InvalidArgument);

    // Attempting openInExplorer on a junction must also be rejected safely.
    auto openJunction = service.openInExplorer(pathToUtf8(junctionCycle));
    ASSERT_FALSE(openJunction.hasValue());
    EXPECT_EQ(openJunction.error().code, ErrorCode::InvalidArgument);
}

TEST(StorageScannerWin32LiveTest, LiveVolumeEnumerationAndPreCancelledStopToken) {
    auto adapter = std::make_shared<lcc::platform::win32::StorageScannerWin32>();
    StorageAnalyzerService service(adapter);

    auto volumes = service.listVolumes();
    ASSERT_TRUE(volumes.hasValue()) << volumes.error().message;
    EXPECT_FALSE(volumes.value().empty());
    EXPECT_GT(volumes.value()[0].totalBytes, 0u);

    std::stop_source ss;
    ss.request_stop();
    const auto t0 = std::chrono::steady_clock::now();
    auto cancelled = service.scan(volumes.value()[0].rootPath, StorageScanOptions{}, ss.get_token());
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();

    ASSERT_FALSE(cancelled.hasValue());
    EXPECT_EQ(cancelled.error().code, ErrorCode::Cancelled);
    EXPECT_LT(elapsedMs, 100);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
