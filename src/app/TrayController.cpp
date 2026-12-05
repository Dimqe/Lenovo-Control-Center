#include "TrayController.hpp"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cwchar>

namespace lcc::app {

namespace {

constexpr wchar_t kTrayWindowClassName[] = L"LegionControlCenter_TrayMessageWindow_v1";
constexpr UINT kTrayIconId = 1;
constexpr UINT kTrayCallbackMessage = WM_APP + 0x101;
constexpr UINT kMenuCmdToggle = 1001;
constexpr UINT kMenuCmdExit = 1002;

} // namespace

struct TrayController::Impl {
    TrayController* owner{nullptr};
    HWND hwnd{nullptr};
    HICON icon{nullptr};
    UINT taskbarCreatedMsg{0};
    QString tooltip{QStringLiteral("Legion Control Center")};
    bool iconAdded{false};
    bool classRegistered{false};

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        Impl* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<Impl*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (!self) {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        if (self->taskbarCreatedMsg != 0 && msg == self->taskbarCreatedMsg) {
            if (self->iconAdded) {
                self->addNotifyIcon();
            }
            return 0;
        }

        if (msg == kTrayCallbackMessage) {
            const UINT event = LOWORD(lParam);
            switch (event) {
                case WM_LBUTTONUP:
                case WM_LBUTTONDBLCLK:
                case NIN_SELECT:
                case NIN_KEYSELECT:
                    if (self->owner) {
                        emit self->owner->toggleWindowRequested();
                    }
                    return 0;
                case WM_RBUTTONUP:
                case WM_CONTEXTMENU:
                    self->showContextMenu();
                    return 0;
                default:
                    break;
            }
            return 0;
        }

        if (msg == WM_COMMAND) {
            const UINT cmd = LOWORD(wParam);
            if (cmd == kMenuCmdToggle && self->owner) {
                emit self->owner->toggleWindowRequested();
                return 0;
            }
            if (cmd == kMenuCmdExit && self->owner) {
                emit self->owner->exitRequested();
                return 0;
            }
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    NOTIFYICONDATAW makeNotifyIconData() const {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(NOTIFYICONDATAW);
        nid.hWnd = hwnd;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        nid.uCallbackMessage = kTrayCallbackMessage;
        nid.hIcon = icon;
        nid.uVersion = NOTIFYICON_VERSION_4;

        const std::wstring tip = tooltip.toStdWString();
        const size_t maxChars = (sizeof(nid.szTip) / sizeof(wchar_t)) - 1;
        const size_t copyLen = std::min(tip.size(), maxChars);
        if (copyLen > 0) {
            wmemcpy(nid.szTip, tip.data(), copyLen);
        }
        nid.szTip[copyLen] = L'\0';
        return nid;
    }

    bool addNotifyIcon() {
        if (!hwnd) {
            return false;
        }
        NOTIFYICONDATAW nid = makeNotifyIconData();
        if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
            return false;
        }
        (void)Shell_NotifyIconW(NIM_SETVERSION, &nid);
        return true;
    }

    void updateNotifyIconTooltip() {
        if (!hwnd || !iconAdded) {
            return;
        }
        NOTIFYICONDATAW nid = makeNotifyIconData();
        nid.uFlags = NIF_TIP | NIF_SHOWTIP;
        (void)Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void removeNotifyIcon() {
        if (!hwnd || !iconAdded) {
            return;
        }
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(NOTIFYICONDATAW);
        nid.hWnd = hwnd;
        nid.uID = kTrayIconId;
        (void)Shell_NotifyIconW(NIM_DELETE, &nid);
        iconAdded = false;
    }

    void showContextMenu() {
        if (!hwnd) {
            return;
        }
        HMENU menu = CreatePopupMenu();
        if (!menu) {
            return;
        }

        AppendMenuW(menu, MF_STRING, kMenuCmdToggle, L"Show / Hide Legion Control Center");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuCmdExit, L"Exit");

        POINT pt{};
        GetCursorPos(&pt);

        // Required by Win32 Shell_NotifyIcon so clicking outside dismisses the popup menu cleanly.
        SetForegroundWindow(hwnd);
        const UINT selected = static_cast<UINT>(TrackPopupMenuEx(
            menu,
            TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            pt.x,
            pt.y,
            hwnd,
            nullptr));
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);

        if (selected == kMenuCmdToggle && owner) {
            emit owner->toggleWindowRequested();
        } else if (selected == kMenuCmdExit && owner) {
            emit owner->exitRequested();
        }
    }
};

TrayController::TrayController(QObject* parent)
    : QObject(parent)
    , impl_(std::make_unique<Impl>()) {
    impl_->owner = this;
}

TrayController::~TrayController() {
    hide();
}

bool TrayController::show(const QString& tooltip) {
    impl_->tooltip = tooltip;
    if (impl_->iconAdded) {
        impl_->updateNotifyIconTooltip();
        return true;
    }

    HINSTANCE hInstance = GetModuleHandleW(nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = &Impl::wndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kTrayWindowClassName;

    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        impl_->classRegistered = true;
    } else {
        return false;
    }

    impl_->taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    // Top-level hidden message-only helper window (no taskbar entry, receives TaskbarCreated via broadcast).
    impl_->hwnd = CreateWindowExW(
        0,
        kTrayWindowClassName,
        L"",
        0,
        0,
        0,
        0,
        0,
        nullptr,
        nullptr,
        hInstance,
        impl_.get());
    if (!impl_->hwnd) {
        return false;
    }

    impl_->icon = LoadIconW(nullptr, IDI_APPLICATION);
    if (!impl_->addNotifyIcon()) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
        return false;
    }

    impl_->iconAdded = true;
    return true;
}

void TrayController::hide() {
    if (!impl_) {
        return;
    }
    impl_->removeNotifyIcon();
    if (impl_->hwnd) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
    }
    impl_->icon = nullptr;
}

void TrayController::setTooltip(const QString& tooltip) {
    impl_->tooltip = tooltip;
    impl_->updateNotifyIconTooltip();
}

bool TrayController::isVisible() const noexcept {
    return impl_ && impl_->iconAdded;
}

} // namespace lcc::app
