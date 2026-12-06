#include "StorageAnalyzerService.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <utility>

namespace lcc::optimizer {

namespace {

char asciiToLower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

bool containsTraversalSegment(std::string_view path) noexcept {
    size_t pos = 0;
    while (pos < path.size()) {
        while (pos < path.size() && (path[pos] == '\\' || path[pos] == '/')) {
            ++pos;
        }
        size_t end = pos;
        while (end < path.size() && path[end] != '\\' && path[end] != '/') {
            ++end;
        }
        if (end > pos) {
            const std::string_view seg = path.substr(pos, end - pos);
            if (seg == "..") {
                return true;
            }
        }
        pos = end;
    }
    return false;
}

bool isDriveRootNormalized(std::string_view p) noexcept {
    return p.size() == 3 && std::isalpha(static_cast<unsigned char>(p[0])) != 0 &&
           p[1] == ':' && p[2] == '\\';
}

const StorageNode* findNodeRecursive(
    const StorageNode& node,
    const std::string& normalizedTarget) noexcept {
    if (normalizeStoragePathForCompare(node.fullPath) == normalizedTarget) {
        return &node;
    }
    for (const auto& child : node.children) {
        if (const StorageNode* found = findNodeRecursive(child, normalizedTarget); found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

bool buildBreadcrumbsRecursive(
    const StorageNode& node,
    const std::string& normalizedTarget,
    std::vector<StorageBreadcrumb>& out) {
    out.push_back(StorageBreadcrumb{
        .name = node.name.empty() ? node.fullPath : node.name,
        .fullPath = node.fullPath,
    });
    if (normalizeStoragePathForCompare(node.fullPath) == normalizedTarget) {
        return true;
    }
    for (const auto& child : node.children) {
        if (child.kind != StorageEntryKind::Directory) {
            continue;
        }
        if (buildBreadcrumbsRecursive(child, normalizedTarget, out)) {
            return true;
        }
    }
    out.pop_back();
    return false;
}

} // namespace

Result<void> validateStoragePathInput(std::string_view rawPath) {
    if (rawPath.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Storage scan path must not be empty.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::validateStoragePathInput",
        });
    }
    if (rawPath.size() > 32767u) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Storage scan path exceeds maximum supported length.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::validateStoragePathInput",
        });
    }
    for (const char ch : rawPath) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (uch < 0x20u) {
            return Result<void>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Storage scan path contains invalid control characters.",
                .win32Error = 0,
                .context = "StorageAnalyzerService::validateStoragePathInput",
            });
        }
    }
    if (containsTraversalSegment(rawPath)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Relative parent-directory traversal ('..') is not allowed.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::validateStoragePathInput",
        });
    }
    return Result<void>::ok();
}

std::string normalizeStoragePathForCompare(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    bool prevSep = false;
    for (size_t i = 0; i < path.size(); ++i) {
        const char ch = (path[i] == '/') ? '\\' : asciiToLower(path[i]);
        if (ch == '\\') {
            // Preserve leading UNC double backslash if present
            if (i == 1 && out.size() == 1 && out[0] == '\\') {
                out.push_back('\\');
                prevSep = true;
                continue;
            }
            if (!prevSep) {
                out.push_back('\\');
            }
            prevSep = true;
        } else {
            out.push_back(ch);
            prevSep = false;
        }
    }

    // Trim trailing backslashes unless it is a drive root like "c:\"
    while (out.size() > 1 && out.back() == '\\' && !isDriveRootNormalized(out)) {
        out.pop_back();
    }
    return out;
}

bool isStoragePathWithinRoot(
    std::string_view canonicalRoot,
    std::string_view canonicalTarget) noexcept {
    if (canonicalRoot.empty() || canonicalTarget.empty()) {
        return false;
    }
    if (containsTraversalSegment(canonicalRoot) || containsTraversalSegment(canonicalTarget)) {
        return false;
    }

    const std::string root = normalizeStoragePathForCompare(canonicalRoot);
    const std::string target = normalizeStoragePathForCompare(canonicalTarget);
    if (root.empty() || target.empty()) {
        return false;
    }
    if (target == root) {
        return true;
    }
    if (target.size() <= root.size()) {
        return false;
    }
    if (target.compare(0, root.size(), root) != 0) {
        return false;
    }
    if (root.back() == '\\') {
        return true;
    }
    return target[root.size()] == '\\';
}

void sortAndComputePercentages(StorageNode& node) {
    std::sort(node.children.begin(), node.children.end(),
        [](const StorageNode& a, const StorageNode& b) {
            if (a.sizeBytes != b.sizeBytes) {
                return a.sizeBytes > b.sizeBytes;
            }
            if (a.kind != b.kind) {
                return a.kind == StorageEntryKind::Directory;
            }
            return a.name < b.name;
        });

    for (auto& child : node.children) {
        if (node.sizeBytes > 0) {
            const double pct = (static_cast<double>(child.sizeBytes) * 100.0) /
                               static_cast<double>(node.sizeBytes);
            child.percentOfParent = std::clamp(pct, 0.0, 100.0);
        } else {
            child.percentOfParent = 0.0;
        }
        if (child.kind == StorageEntryKind::Directory && !child.children.empty()) {
            sortAndComputePercentages(child);
        }
    }
}

const StorageNode* findStorageNodeByPath(
    const StorageNode& root,
    std::string_view targetPath) noexcept {
    if (targetPath.empty()) {
        return nullptr;
    }
    const std::string normalizedTarget = normalizeStoragePathForCompare(targetPath);
    if (normalizedTarget.empty()) {
        return nullptr;
    }
    return findNodeRecursive(root, normalizedTarget);
}

std::vector<StorageBreadcrumb> buildStorageBreadcrumbs(
    const StorageNode& root,
    std::string_view currentPath) {
    std::vector<StorageBreadcrumb> crumbs;
    const std::string normalizedTarget = normalizeStoragePathForCompare(currentPath);
    if (!normalizedTarget.empty() && buildBreadcrumbsRecursive(root, normalizedTarget, crumbs)) {
        return crumbs;
    }
    crumbs.clear();
    crumbs.push_back(StorageBreadcrumb{
        .name = root.name.empty() ? root.fullPath : root.name,
        .fullPath = root.fullPath,
    });
    return crumbs;
}

std::string formatByteSize(uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    size_t unitIdx = 0;
    while (value >= 1024.0 && unitIdx < 4u) {
        value /= 1024.0;
        ++unitIdx;
    }
    char buf[64] = {};
    if (unitIdx == 0) {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    } else if (value >= 100.0) {
        std::snprintf(buf, sizeof(buf), "%.0f %s", value, kUnits[unitIdx]);
    } else if (value >= 10.0) {
        std::snprintf(buf, sizeof(buf), "%.1f %s", value, kUnits[unitIdx]);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f %s", value, kUnits[unitIdx]);
    }
    return std::string(buf);
}

StorageAnalyzerService::StorageAnalyzerService(std::shared_ptr<IStorageScannerAdapter> adapter)
    : adapter_(std::move(adapter)) {}

Result<StorageScanReport> StorageAnalyzerService::scan(
    std::string_view rootPath,
    const StorageScanOptions& options,
    std::stop_token callerStopToken,
    StorageProgressCallback onProgress) {
    if (!adapter_) {
        return Result<StorageScanReport>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Storage scanner adapter is not configured.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::scan",
        });
    }

    if (auto valid = validateStoragePathInput(rootPath); !valid) {
        return Result<StorageScanReport>::err(valid.error());
    }

    if (callerStopToken.stop_requested()) {
        return Result<StorageScanReport>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Storage scan was cancelled before starting.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::scan",
        });
    }

    bool expected = false;
    if (!scanning_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return Result<StorageScanReport>::err(Error{
            .code = ErrorCode::AlreadyRunning,
            .message = "A storage scan is already in progress.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::scan",
        });
    }

    auto scanStopSource = std::make_shared<std::stop_source>();
    {
        std::lock_guard<std::mutex> lock(stopMutex_);
        activeStopSource_ = scanStopSource;
    }

    struct ScanScopeGuard {
        StorageAnalyzerService& self;
        ~ScanScopeGuard() {
            {
                std::lock_guard<std::mutex> lock(self.stopMutex_);
                self.activeStopSource_.reset();
            }
            self.scanning_.store(false, std::memory_order_release);
        }
    } guard{*this};

    // Forward caller cancellation immediately into the scan's internal stop_source.
    std::stop_callback callerCancelBridge(callerStopToken, [scanStopSource]() noexcept {
        (void)scanStopSource->request_stop();
    });

    StorageScanOptions sanitized = options;
    sanitized.maxDepth = std::clamp(sanitized.maxDepth, kMinMaxDepth, kMaxMaxDepth);
    if (sanitized.workerThreads > kMaxWorkerThreads) {
        sanitized.workerThreads = kMaxWorkerThreads;
    }

    auto result = adapter_->scanDirectory(
        rootPath, sanitized, scanStopSource->get_token(), onProgress);
    if (!result) {
        return result;
    }

    if (scanStopSource->stop_requested() || result.value().stats.cancelled) {
        return Result<StorageScanReport>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Storage scan was cancelled.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::scan",
        });
    }

    StorageScanReport report = std::move(result).value();
    report.root.percentOfParent = 100.0;
    sortAndComputePercentages(report.root);
    return Result<StorageScanReport>::ok(std::move(report));
}

void StorageAnalyzerService::cancelScan() noexcept {
    std::shared_ptr<std::stop_source> source;
    {
        std::lock_guard<std::mutex> lock(stopMutex_);
        source = activeStopSource_;
    }
    if (source) {
        (void)source->request_stop();
    }
}

Result<std::vector<StorageVolumeInfo>> StorageAnalyzerService::listVolumes() const {
    if (!adapter_) {
        return Result<std::vector<StorageVolumeInfo>>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Storage scanner adapter is not configured.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::listVolumes",
        });
    }
    return adapter_->listVolumes();
}

Result<void> StorageAnalyzerService::openInExplorer(std::string_view targetPath) const {
    if (!adapter_) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Storage scanner adapter is not configured.",
            .win32Error = 0,
            .context = "StorageAnalyzerService::openInExplorer",
        });
    }
    if (auto valid = validateStoragePathInput(targetPath); !valid) {
        return valid;
    }
    return adapter_->openInExplorer(targetPath);
}

} // namespace lcc::optimizer
