#pragma once

#include "lcc/contracts/ILauncherProvider.hpp"

#include <cstddef>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::platform::win32 {

/// Layer 4 ILauncherProvider indexing safe user-scoped directories (Desktop, Documents, Downloads)
/// using `FindFirstFileExW(FindExInfoBasic, FIND_FIRST_EX_LARGE_FETCH)`.
///
/// Security guarantees:
/// - Explicitly excludes Windows system directories, hidden/system dirs, `FILE_ATTRIBUTE_REPARSE_POINT`,
///   and OneDrive placeholders (`FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | RECALL_ON_OPEN | OFFLINE`).
/// - Rejects opening executable scripts/interpreters (`.bat`, `.cmd`, `.ps1`, `.vbs`, `.js`, `.hta`, `.scr`)
///   and verifies canonical containment + non-reparse-point before `ShellExecuteExW(L"open", ...)`.
class WindowsSearchProvider final : public ILauncherProvider {
public:
    static constexpr std::string_view kProviderId = "win32.user_files";
    static constexpr int kDefaultMaxDepth = 4;
    static constexpr size_t kDefaultMaxItems = 3000u;

    explicit WindowsSearchProvider(
        std::vector<std::filesystem::path> overrideRoots = {},
        int maxDepth = kDefaultMaxDepth,
        size_t maxItems = kDefaultMaxItems);

    ~WindowsSearchProvider() override = default;

    WindowsSearchProvider(const WindowsSearchProvider&) = delete;
    WindowsSearchProvider& operator=(const WindowsSearchProvider&) = delete;

    [[nodiscard]] std::string providerId() const override;
    [[nodiscard]] Result<std::vector<LauncherItem>> collectItems(std::stop_token stopToken) override;
    [[nodiscard]] Result<void> executeItem(const LauncherItem& item, bool runElevated) override;

    /// Pure security helper exposed for unit tests: blocks system directories and dangerous script extensions.
    [[nodiscard]] static bool isExcludedSystemOrProtectedPath(std::string_view pathUtf8) noexcept;
    [[nodiscard]] static bool isSafeUserFileExtension(std::string_view fileNameUtf8) noexcept;

private:
    std::vector<std::filesystem::path> resolveActiveRoots() const;

    std::vector<std::filesystem::path> overrideRoots_;
    int maxDepth_{kDefaultMaxDepth};
    size_t maxItems_{kDefaultMaxItems};
};

} // namespace lcc::platform::win32
