#include "HotkeyWin32.hpp"

#include <windows.h>

#include <condition_variable>
#include <future>
#include <utility>

namespace lcc::platform::win32 {

namespace {

constexpr int kHotkeyId = 0x4C43; // 'LC'
constexpr UINT kMsgRegisterHotkey = WM_APP + 101;
constexpr UINT kMsgUnregisterHotkey = WM_APP + 102;
constexpr const wchar_t* kHotkeyWindowClass = L"LegionControlCenter_HotkeyMessageWindow";

struct RegisterRequest {
    UINT modifiers{0};
    UINT vk{0};
    std::promise<DWORD> resultPromise;
};

struct UnregisterRequest {
    std::promise<void> donePromise;
};

UINT toWin32Modifiers(uint32_t mask) noexcept {
    UINT out = MOD_NOREPEAT;
    if (launcher::hasModifier(mask, launcher::HotkeyModifier::Alt)) {
        out |= MOD_ALT;
    }
    if (launcher::hasModifier(mask, launcher::HotkeyModifier::Control)) {
        out |= MOD_CONTROL;
    }
    if (launcher::hasModifier(mask, launcher::HotkeyModifier::Shift)) {
        out |= MOD_SHIFT;
    }
    if (launcher::hasModifier(mask, launcher::HotkeyModifier::Win)) {
        out |= MOD_WIN;
    }
    return out;
}

} // namespace

HotkeyWin32::~HotkeyWin32() {
    shutdown();
}

Result<void> HotkeyWin32::ensureThreadStarted() {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (hwnd_ != nullptr && pumpThread_.joinable()) {
            return Result<void>::ok();
        }
    }

    std::promise<Result<void>> readyPromise;
    auto readyFuture = readyPromise.get_future();

    pumpThread_ = std::jthread([this, p = std::move(readyPromise)]() mutable {
        const HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = hInst;
        wc.lpszClassName = kHotkeyWindowClass;
        wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
            auto* self = reinterpret_cast<HotkeyWin32*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (msg == WM_CREATE) {
                const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
                return 0;
            }
            if (self == nullptr) {
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            }
            if (msg == kMsgRegisterHotkey) {
                auto* req = reinterpret_cast<RegisterRequest*>(lParam);
                DWORD err = ERROR_SUCCESS;
                if (!RegisterHotKey(hwnd, kHotkeyId, req->modifiers, req->vk)) {
                    err = GetLastError();
                }
                req->resultPromise.set_value(err);
                return 0;
            }
            if (msg == kMsgUnregisterHotkey) {
                auto* req = reinterpret_cast<UnregisterRequest*>(lParam);
                (void)UnregisterHotKey(hwnd, kHotkeyId);
                req->donePromise.set_value();
                return 0;
            }
            if (msg == WM_HOTKEY && static_cast<int>(wParam) == kHotkeyId) {
                launcher::HotkeyTriggeredCallback cb;
                {
                    std::lock_guard<std::mutex> lock(self->stateMutex_);
                    cb = self->callback_;
                }
                if (cb) {
                    cb();
                }
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        };
        (void)RegisterClassExW(&wc); // Ignore ERROR_CLASS_ALREADY_EXISTS

        HWND hwnd = CreateWindowExW(
            0,
            kHotkeyWindowClass,
            L"LCC Hotkey Sink",
            0,
            0, 0, 0, 0,
            HWND_MESSAGE,
            nullptr,
            hInst,
            this);
        if (hwnd == nullptr) {
            p.set_value(Result<void>::err(Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "Failed to create HWND_MESSAGE hotkey sink window.",
                .win32Error = GetLastError(),
                .context = "HotkeyWin32::ensureThreadStarted",
            }));
            return;
        }

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            hwnd_ = hwnd;
            threadId_ = GetCurrentThreadId();
        }
        p.set_value(Result<void>::ok());

        messageLoop();

        (void)UnregisterHotKey(hwnd, kHotkeyId);
        DestroyWindow(hwnd);
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            hwnd_ = nullptr;
            threadId_ = 0;
        }
        registered_.store(false, std::memory_order_release);
    });

    return readyFuture.get();
}

void HotkeyWin32::messageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

Result<void> HotkeyWin32::registerGlobalHotkey(
    const launcher::HotkeyChord& chord,
    launcher::HotkeyTriggeredCallback onTriggered) {
    if (auto startRes = ensureThreadStarted(); !startRes) {
        return startRes;
    }

    HWND hwnd = nullptr;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        hwnd = static_cast<HWND>(hwnd_);
        callback_ = std::move(onTriggered);
    }
    if (hwnd == nullptr) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Hotkey message window is unavailable.",
            .win32Error = 0,
            .context = "HotkeyWin32::registerGlobalHotkey",
        });
    }

    RegisterRequest req;
    req.modifiers = toWin32Modifiers(chord.modifiers);
    req.vk = chord.virtualKey;
    auto fut = req.resultPromise.get_future();

    if (!PostMessageW(hwnd, kMsgRegisterHotkey, 0, reinterpret_cast<LPARAM>(&req))) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to dispatch RegisterHotKey to message pump.",
            .win32Error = GetLastError(),
            .context = "HotkeyWin32::registerGlobalHotkey",
        });
    }

    const DWORD err = fut.get();
    if (err != ERROR_SUCCESS) {
        registered_.store(false, std::memory_order_release);
        if (err == ERROR_HOTKEY_ALREADY_REGISTERED) {
            return Result<void>::err(Error{
                .code = ErrorCode::AlreadyRunning,
                .message = "Global hotkey is already registered by another application.",
                .win32Error = err,
                .context = "HotkeyWin32::registerGlobalHotkey",
            });
        }
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Windows RegisterHotKey failed.",
            .win32Error = err,
            .context = "HotkeyWin32::registerGlobalHotkey",
        });
    }

    registered_.store(true, std::memory_order_release);
    return Result<void>::ok();
}

void HotkeyWin32::unregisterGlobalHotkey() {
    HWND hwnd = nullptr;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        hwnd = static_cast<HWND>(hwnd_);
        callback_ = nullptr;
    }
    if (hwnd == nullptr) {
        registered_.store(false, std::memory_order_release);
        return;
    }

    UnregisterRequest req;
    auto fut = req.donePromise.get_future();
    if (PostMessageW(hwnd, kMsgUnregisterHotkey, 0, reinterpret_cast<LPARAM>(&req))) {
        fut.wait();
    }
    registered_.store(false, std::memory_order_release);
}

void HotkeyWin32::shutdown() {
    DWORD tid = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        callback_ = nullptr;
        tid = threadId_;
    }
    if (tid != 0) {
        (void)PostThreadMessageW(tid, WM_QUIT, 0, 0);
    }
    if (pumpThread_.joinable()) {
        pumpThread_.join();
    }
    registered_.store(false, std::memory_order_release);
}

} // namespace lcc::platform::win32
