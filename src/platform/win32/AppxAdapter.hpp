#pragma once

#include "BloatwareDetector.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace lcc::platform::win32 {

/// Layer 4 Win32 Uninstall + AppX Package adapter (LCC-020).
/// - Enumerates HKCU/HKLM Uninstall registry entries and current-user AppX packages under `asInvoker`.
/// - Removes AppX packages directly via WinRT `Windows.Management.Deployment.PackageManager` ABI
///   (zero hidden `cmd.exe` or `powershell -WindowStyle Hidden`).
/// - Parses & canonicalizes Win32 uninstaller executable paths (rejecting shell interpreters,
///   path traversal, and reparse points) before launching visibly via `ShellExecuteExW`.
class AppxAdapter final : public optimizer::IInstalledSoftwareAdapter {
public:
    AppxAdapter() = default;
    ~AppxAdapter() override = default;

    AppxAdapter(const AppxAdapter&) = delete;
    AppxAdapter& operator=(const AppxAdapter&) = delete;

    [[nodiscard]] Result<std::vector<optimizer::InstalledSoftwareItem>> enumerateInstalled() const override;
    [[nodiscard]] Result<void> removeSoftware(const optimizer::InstalledSoftwareItem& item) override;

    /// Pure parser/security helper exposed for unit tests: splits a Win32 UninstallString into
    /// (executablePath, arguments) and rejects shell interpreters (`cmd.exe`, `powershell.exe`, etc.).
    [[nodiscard]] static Result<std::pair<std::string, std::string>> parseSafeWin32UninstallCommand(
        std::string_view rawCommand);
};

} // namespace lcc::platform::win32
