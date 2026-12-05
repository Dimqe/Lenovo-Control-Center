#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace lcc::platform::win32 {

/// Ensures only a single Legion Control Center UI instance runs per Windows user session
/// via a session-local Win32 Named Mutex, and notifies the existing instance to activate
/// its main window when a second launch occurs.
///
/// Header is free of <windows.h>; all Win32 calls are encapsulated in SingleInstanceGuard.cpp.
class SingleInstanceGuard {
public:
    static constexpr std::string_view kDefaultMutexName = "Local\\LegionControlCenter_SingleInstance_v1";
    static constexpr std::string_view kDefaultActivationMessageName = "LegionControlCenter_ActivateMainWindow_v1";
    static constexpr std::string_view kDefaultWindowPropertyName = "LegionControlCenter_MainWindowTag_v1";

    explicit SingleInstanceGuard(
        std::string mutexName = std::string(kDefaultMutexName),
        std::string activationMessageName = std::string(kDefaultActivationMessageName),
        std::string windowPropertyName = std::string(kDefaultWindowPropertyName));

    ~SingleInstanceGuard();

    SingleInstanceGuard(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard(SingleInstanceGuard&& other) noexcept;
    SingleInstanceGuard& operator=(SingleInstanceGuard&& other) noexcept;

    /// Attempts to acquire the session-local Named Mutex.
    /// Returns Result::ok(true) if this process is the primary instance,
    /// Result::ok(false) if another instance already holds the mutex,
    /// or Result::err(...) on OS failure / invalid name.
    Result<bool> acquire();

    /// Releases the mutex handle and unregisters any window tag. Idempotent.
    void release() noexcept;

    /// Returns true if this guard currently holds the primary instance mutex.
    [[nodiscard]] bool isPrimary() const noexcept;

    /// Returns the Win32 message ID registered via RegisterWindowMessageW for activation.
    [[nodiscard]] uint32_t activationMessageId() const noexcept;

    /// Tags the primary instance's top-level native window handle (HWND cast to uintptr_t)
    /// so secondary launches can locate and notify it reliably even when hidden in the tray.
    Result<void> registerMainWindow(uintptr_t nativeWindowHandle);

    /// Removes the window tag if previously registered. Idempotent.
    void unregisterMainWindow() noexcept;

    /// Locates the primary instance's tagged window and posts the activation message
    /// (also calling AllowSetForegroundWindow on its PID).
    /// Returns Result::ok(true) if a tagged window was found and notified,
    /// Result::ok(false) if no tagged window currently exists.
    Result<bool> notifyExistingInstance() const;

private:
    std::string mutexName_;
    std::string activationMessageName_;
    std::string windowPropertyName_;
    void* mutexHandle_{nullptr};
    uintptr_t registeredWindowHandle_{0};
    uint32_t activationMessageId_{0};
    bool isPrimary_{false};
};

} // namespace lcc::platform::win32
