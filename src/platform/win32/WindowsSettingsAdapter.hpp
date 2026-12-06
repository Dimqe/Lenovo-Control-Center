#pragma once

#include "SettingsEngine.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace lcc::platform::win32 {

/// Layer 4 Win32 Registry adapter for curated Windows 11 settings (LCC-020).
/// Enforces strict rejection of forbidden Windows Security registry paths and
/// optionally prefixes HKCU keys for isolated live Win32 integration tests.
class WindowsSettingsAdapter final : public optimizer::IWindowsSettingsAdapter {
public:
    explicit WindowsSettingsAdapter(std::string hkcuTestPrefix = {});
    ~WindowsSettingsAdapter() override = default;

    WindowsSettingsAdapter(const WindowsSettingsAdapter&) = delete;
    WindowsSettingsAdapter& operator=(const WindowsSettingsAdapter&) = delete;

    [[nodiscard]] Result<optimizer::RegistryDwordState> readDword(
        optimizer::SettingScope scope,
        std::string_view subKey,
        std::string_view valueName) const override;

    [[nodiscard]] Result<void> writeDword(
        optimizer::SettingScope scope,
        std::string_view subKey,
        std::string_view valueName,
        uint32_t value) override;

    [[nodiscard]] Result<void> deleteValue(
        optimizer::SettingScope scope,
        std::string_view subKey,
        std::string_view valueName) override;

private:
    Result<std::wstring> resolveAndValidateSubKey(
        optimizer::SettingScope scope,
        std::string_view subKey,
        const char* context) const;

    std::string hkcuTestPrefix_;
};

} // namespace lcc::platform::win32
