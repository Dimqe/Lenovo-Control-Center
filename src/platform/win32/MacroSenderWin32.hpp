#pragma once

#include "AutomationInterfaces.hpp"

namespace lcc::platform::win32 {

/// Layer 4 opt-in Win32 keyboard macro sender (`SendInput`).
///
/// Safety guarantees:
/// - Blocks dangerous OS system keys (Win keys, Sleep, Ctrl+Alt+Del chord).
/// - Guarantees synthetic KeyUp release for any held keys if cancelled or failing mid-sequence.
/// - Interruptible delays via `std::stop_token` (never blocks UI thread).
/// - Pure header without `<windows.h>`.
class MacroSenderWin32 final : public automation::IMacroSender {
public:
    MacroSenderWin32() = default;
    ~MacroSenderWin32() override = default;

    [[nodiscard]] Result<void> sendMacro(
        const std::vector<automation::MacroStep>& steps,
        std::stop_token stopToken) override;

    [[nodiscard]] static bool isSafeMacroVirtualKey(uint16_t vk) noexcept;
};

} // namespace lcc::platform::win32
