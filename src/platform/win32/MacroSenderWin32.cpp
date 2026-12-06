#include "MacroSenderWin32.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <thread>
#include <vector>

namespace lcc::platform::win32 {

namespace {

bool sendSingleKeyEvent(uint16_t vk, bool keyUp) noexcept {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = keyUp ? KEYEVENTF_KEYUP : 0u;
    return SendInput(1u, &input, sizeof(INPUT)) == 1u;
}

class HeldKeysGuard final {
public:
    ~HeldKeysGuard() noexcept {
        for (auto it = held_.rbegin(); it != held_.rend(); ++it) {
            (void)sendSingleKeyEvent(*it, true);
        }
    }

    void trackDown(uint16_t vk) {
        held_.push_back(vk);
    }

    void trackUp(uint16_t vk) {
        for (auto it = held_.begin(); it != held_.end(); ++it) {
            if (*it == vk) {
                held_.erase(it);
                break;
            }
        }
    }

    [[nodiscard]] bool isHeld(uint16_t vk) const noexcept {
        for (uint16_t k : held_) {
            if (k == vk) return true;
        }
        return false;
    }

private:
    std::vector<uint16_t> held_;
};

} // namespace

bool MacroSenderWin32::isSafeMacroVirtualKey(uint16_t vk) noexcept {
    if (vk == 0u || vk > 0xFEu) {
        return false;
    }
    // Block OS-reserved shell/power/session keys
    if (vk == VK_LWIN || vk == VK_RWIN || vk == VK_SLEEP || vk == VK_SNAPSHOT) {
        return false;
    }
    return true;
}

Result<void> MacroSenderWin32::sendMacro(
    const std::vector<automation::MacroStep>& steps,
    std::stop_token stopToken) {
    if (steps.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Macro step list is empty.",
            .win32Error = 0,
            .context = "MacroSenderWin32::sendMacro",
        });
    }

    // Pre-validate every virtual key before synthesizing any input
    for (const auto& step : steps) {
        if (step.kind != automation::MacroStepKind::DelayMs && !isSafeMacroVirtualKey(step.virtualKey)) {
            return Result<void>::err(Error{
                .code = ErrorCode::ProtectedTarget,
                .message = "Macro contains a blocked OS-reserved virtual key.",
                .win32Error = 0,
                .context = "MacroSenderWin32::sendMacro",
            });
        }
    }

    HeldKeysGuard heldGuard;
    for (const auto& step : steps) {
        if (stopToken.stop_requested()) {
            return Result<void>::err(Error{
                .code = ErrorCode::Cancelled,
                .message = "Macro execution cancelled.",
                .win32Error = 0,
                .context = "MacroSenderWin32::sendMacro",
            });
        }

        switch (step.kind) {
            case automation::MacroStepKind::KeyDown: {
                // Reject Ctrl+Alt+Delete sequence
                const bool ctrlHeld = heldGuard.isHeld(VK_CONTROL) || heldGuard.isHeld(VK_LCONTROL) || heldGuard.isHeld(VK_RCONTROL);
                const bool altHeld = heldGuard.isHeld(VK_MENU) || heldGuard.isHeld(VK_LMENU) || heldGuard.isHeld(VK_RMENU);
                if (step.virtualKey == VK_DELETE && ctrlHeld && altHeld) {
                    return Result<void>::err(Error{
                        .code = ErrorCode::ProtectedTarget,
                        .message = "Ctrl+Alt+Delete macro sequence is forbidden.",
                        .win32Error = 0,
                        .context = "MacroSenderWin32::sendMacro",
                    });
                }
                if (!sendSingleKeyEvent(step.virtualKey, false)) {
                    return Result<void>::err(Error{
                        .code = ErrorCode::SystemApiFailed,
                        .message = "SendInput failed on KeyDown.",
                        .win32Error = GetLastError(),
                        .context = "MacroSenderWin32::sendMacro",
                    });
                }
                heldGuard.trackDown(step.virtualKey);
                break;
            }
            case automation::MacroStepKind::KeyUp: {
                if (!sendSingleKeyEvent(step.virtualKey, true)) {
                    return Result<void>::err(Error{
                        .code = ErrorCode::SystemApiFailed,
                        .message = "SendInput failed on KeyUp.",
                        .win32Error = GetLastError(),
                        .context = "MacroSenderWin32::sendMacro",
                    });
                }
                heldGuard.trackUp(step.virtualKey);
                break;
            }
            case automation::MacroStepKind::KeyTap: {
                if (!sendSingleKeyEvent(step.virtualKey, false)) {
                    return Result<void>::err(Error{
                        .code = ErrorCode::SystemApiFailed,
                        .message = "SendInput failed on KeyTap down.",
                        .win32Error = GetLastError(),
                        .context = "MacroSenderWin32::sendMacro",
                    });
                }
                heldGuard.trackDown(step.virtualKey);
                if (!sendSingleKeyEvent(step.virtualKey, true)) {
                    return Result<void>::err(Error{
                        .code = ErrorCode::SystemApiFailed,
                        .message = "SendInput failed on KeyTap up.",
                        .win32Error = GetLastError(),
                        .context = "MacroSenderWin32::sendMacro",
                    });
                }
                heldGuard.trackUp(step.virtualKey);
                break;
            }
            case automation::MacroStepKind::DelayMs: {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(step.delayMs);
                while (std::chrono::steady_clock::now() < deadline) {
                    if (stopToken.stop_requested()) {
                        return Result<void>::err(Error{
                            .code = ErrorCode::Cancelled,
                            .message = "Macro execution cancelled during delay.",
                            .win32Error = 0,
                            .context = "MacroSenderWin32::sendMacro",
                        });
                    }
                    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                        deadline - std::chrono::steady_clock::now());
                    if (remaining.count() <= 0) {
                        break;
                    }
                    std::this_thread::sleep_for(std::min(remaining, std::chrono::milliseconds(10)));
                }
                break;
            }
        }
    }

    return Result<void>::ok();
}

} // namespace lcc::platform::win32
