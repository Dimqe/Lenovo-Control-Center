#include "SingleInstanceGuard.hpp"

#include <windows.h>

#include <utility>

namespace lcc::platform::win32 {

namespace {

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8,
        MB_ERR_INVALID_CHARS,
        utf8.data(),
        static_cast<int>(utf8.size()),
        nullptr,
        0);
    if (needed <= 0) {
        return {};
    }
    std::wstring result(static_cast<size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(
        CP_UTF8,
        MB_ERR_INVALID_CHARS,
        utf8.data(),
        static_cast<int>(utf8.size()),
        result.data(),
        needed);
    if (written != needed) {
        return {};
    }
    return result;
}

struct FindTaggedWindowContext {
    std::wstring propertyName;
    HWND foundHwnd{nullptr};
    DWORD currentPid{0};
};

BOOL CALLBACK enumWindowsFindTaggedProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<FindTaggedWindowContext*>(lParam);
    if (!ctx) {
        return FALSE;
    }
    if (GetPropW(hwnd, ctx->propertyName.c_str()) != nullptr) {
        ctx->foundHwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

} // namespace

SingleInstanceGuard::SingleInstanceGuard(
    std::string mutexName,
    std::string activationMessageName,
    std::string windowPropertyName)
    : mutexName_(std::move(mutexName))
    , activationMessageName_(std::move(activationMessageName))
    , windowPropertyName_(std::move(windowPropertyName)) {
    const std::wstring wideMsg = utf8ToWide(activationMessageName_);
    if (!wideMsg.empty()) {
        activationMessageId_ = static_cast<uint32_t>(RegisterWindowMessageW(wideMsg.c_str()));
    }
}

SingleInstanceGuard::~SingleInstanceGuard() {
    release();
}

SingleInstanceGuard::SingleInstanceGuard(SingleInstanceGuard&& other) noexcept
    : mutexName_(std::move(other.mutexName_))
    , activationMessageName_(std::move(other.activationMessageName_))
    , windowPropertyName_(std::move(other.windowPropertyName_))
    , mutexHandle_(std::exchange(other.mutexHandle_, nullptr))
    , registeredWindowHandle_(std::exchange(other.registeredWindowHandle_, 0))
    , activationMessageId_(std::exchange(other.activationMessageId_, 0))
    , isPrimary_(std::exchange(other.isPrimary_, false)) {}

SingleInstanceGuard& SingleInstanceGuard::operator=(SingleInstanceGuard&& other) noexcept {
    if (this != &other) {
        release();
        mutexName_ = std::move(other.mutexName_);
        activationMessageName_ = std::move(other.activationMessageName_);
        windowPropertyName_ = std::move(other.windowPropertyName_);
        mutexHandle_ = std::exchange(other.mutexHandle_, nullptr);
        registeredWindowHandle_ = std::exchange(other.registeredWindowHandle_, 0);
        activationMessageId_ = std::exchange(other.activationMessageId_, 0);
        isPrimary_ = std::exchange(other.isPrimary_, false);
    }
    return *this;
}

Result<bool> SingleInstanceGuard::acquire() {
    if (isPrimary_ && mutexHandle_ != nullptr) {
        return Result<bool>::ok(true);
    }
    if (mutexName_.empty()) {
        return Result<bool>::err(Error{
            ErrorCode::InvalidArgument,
            "Single-instance mutex name cannot be empty",
            0,
            "SingleInstanceGuard::acquire"
        });
    }

    const std::wstring wideMutex = utf8ToWide(mutexName_);
    if (wideMutex.empty()) {
        return Result<bool>::err(Error{
            ErrorCode::InvalidArgument,
            "Single-instance mutex name is not valid UTF-8",
            0,
            "SingleInstanceGuard::acquire"
        });
    }

    SetLastError(ERROR_SUCCESS);
    HANDLE hMutex = CreateMutexW(nullptr, FALSE, wideMutex.c_str());
    const DWORD lastErr = GetLastError();

    if (hMutex == nullptr) {
        if (lastErr == ERROR_ACCESS_DENIED) {
            // Mutex already exists with a restrictive DACL in this session.
            return Result<bool>::ok(false);
        }
        return Result<bool>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to create single-instance mutex",
            static_cast<uint32_t>(lastErr),
            "CreateMutexW failed"
        });
    }

    if (lastErr == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return Result<bool>::ok(false);
    }

    mutexHandle_ = hMutex;
    isPrimary_ = true;
    return Result<bool>::ok(true);
}

void SingleInstanceGuard::release() noexcept {
    unregisterMainWindow();
    if (mutexHandle_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(mutexHandle_));
        mutexHandle_ = nullptr;
    }
    isPrimary_ = false;
}

bool SingleInstanceGuard::isPrimary() const noexcept {
    return isPrimary_ && mutexHandle_ != nullptr;
}

uint32_t SingleInstanceGuard::activationMessageId() const noexcept {
    return activationMessageId_;
}

Result<void> SingleInstanceGuard::registerMainWindow(uintptr_t nativeWindowHandle) {
    if (nativeWindowHandle == 0) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Native window handle cannot be null",
            0,
            "SingleInstanceGuard::registerMainWindow"
        });
    }
    const std::wstring wideProp = utf8ToWide(windowPropertyName_);
    if (wideProp.empty()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Window property name cannot be empty",
            0,
            "SingleInstanceGuard::registerMainWindow"
        });
    }

    unregisterMainWindow();

    auto* hwnd = reinterpret_cast<HWND>(nativeWindowHandle);
    if (!IsWindow(hwnd)) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Native window handle is not a valid Win32 window",
            0,
            "SingleInstanceGuard::registerMainWindow"
        });
    }

    if (!SetPropW(hwnd, wideProp.c_str(), reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)))) {
        const DWORD err = GetLastError();
        return Result<void>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to tag primary window for single-instance activation",
            static_cast<uint32_t>(err),
            "SetPropW failed"
        });
    }

    registeredWindowHandle_ = nativeWindowHandle;
    return Result<void>::ok();
}

void SingleInstanceGuard::unregisterMainWindow() noexcept {
    if (registeredWindowHandle_ == 0) {
        return;
    }
    const std::wstring wideProp = utf8ToWide(windowPropertyName_);
    auto* hwnd = reinterpret_cast<HWND>(registeredWindowHandle_);
    if (!wideProp.empty() && IsWindow(hwnd)) {
        RemovePropW(hwnd, wideProp.c_str());
    }
    registeredWindowHandle_ = 0;
}

Result<bool> SingleInstanceGuard::notifyExistingInstance() const {
    if (activationMessageId_ == 0) {
        return Result<bool>::err(Error{
            ErrorCode::SystemApiFailed,
            "Activation message ID was not registered",
            0,
            "SingleInstanceGuard::notifyExistingInstance"
        });
    }

    const std::wstring wideProp = utf8ToWide(windowPropertyName_);
    if (wideProp.empty()) {
        return Result<bool>::err(Error{
            ErrorCode::InvalidArgument,
            "Window property name cannot be empty",
            0,
            "SingleInstanceGuard::notifyExistingInstance"
        });
    }

    FindTaggedWindowContext ctx;
    ctx.propertyName = wideProp;
    ctx.currentPid = GetCurrentProcessId();
    EnumWindows(enumWindowsFindTaggedProc, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.foundHwnd == nullptr) {
        return Result<bool>::ok(false);
    }

    DWORD targetPid = 0;
    GetWindowThreadProcessId(ctx.foundHwnd, &targetPid);
    if (targetPid != 0) {
        AllowSetForegroundWindow(targetPid);
    }

    if (!PostMessageW(ctx.foundHwnd, static_cast<UINT>(activationMessageId_), 0, 0)) {
        const DWORD err = GetLastError();
        return Result<bool>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to post activation message to existing instance",
            static_cast<uint32_t>(err),
            "PostMessageW failed"
        });
    }

    return Result<bool>::ok(true);
}

} // namespace lcc::platform::win32
