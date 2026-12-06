#pragma once

#include "HotkeyManager.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

namespace lcc::platform::win32 {

/// Layer 4 Win32 global hotkey backend using a dedicated message-only window (`HWND_MESSAGE`)
/// on an owned `std::jthread` pump (`RegisterHotKey` / `UnregisterHotKey`).
///
/// Guarantees:
/// - Never blocks the UI thread; callbacks are invoked outside internal locks.
/// - Detects occupied hotkeys (`ERROR_HOTKEY_ALREADY_REGISTERED` -> `ErrorCode::AlreadyRunning`).
/// - Cleanly unregisters and joins the message thread in `shutdown()` / destructor.
class HotkeyWin32 final : public launcher::IHotkeyBackend {
public:
    HotkeyWin32() = default;
    ~HotkeyWin32() override;

    HotkeyWin32(const HotkeyWin32&) = delete;
    HotkeyWin32& operator=(const HotkeyWin32&) = delete;

    [[nodiscard]] Result<void> registerGlobalHotkey(
        const launcher::HotkeyChord& chord,
        launcher::HotkeyTriggeredCallback onTriggered) override;

    void unregisterGlobalHotkey() override;

    [[nodiscard]] bool isRegistered() const noexcept override {
        return registered_.load(std::memory_order_acquire);
    }

    /// Stops the message pump thread and unregisters any active hotkey. Idempotent.
    void shutdown();

private:
    Result<void> ensureThreadStarted();
    void messageLoop();

    mutable std::mutex stateMutex_;
    launcher::HotkeyTriggeredCallback callback_;
    void* hwnd_{nullptr}; // HWND stored opaquely to keep <windows.h> out of header
    uint32_t threadId_{0};
    std::atomic<bool> registered_{false};
    std::jthread pumpThread_;
};

} // namespace lcc::platform::win32
