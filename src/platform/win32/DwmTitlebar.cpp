#include "DwmTitlebar.hpp"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <QGuiApplication>
#include <QQuickWindow>
#include <QScreen>

#include <algorithm>
#include <cmath>

namespace lcc::platform::win32 {

namespace {

constexpr COLORREF kBorderDefaultColorRef = RGB(0x27, 0x27, 0x2F); // DESIGN_SYSTEM.md border.default #27272F
constexpr int kAutoHideTaskbarGapPx = 2;

LRESULT toWin32HitTest(TitlebarHitArea area) noexcept {
    switch (area) {
        case TitlebarHitArea::Client:
            return HTCLIENT;
        case TitlebarHitArea::Caption:
            return HTCAPTION;
        case TitlebarHitArea::MaximizeButton:
            return HTMAXBUTTON;
        case TitlebarHitArea::ResizeLeft:
            return HTLEFT;
        case TitlebarHitArea::ResizeRight:
            return HTRIGHT;
        case TitlebarHitArea::ResizeTop:
            return HTTOP;
        case TitlebarHitArea::ResizeBottom:
            return HTBOTTOM;
        case TitlebarHitArea::ResizeTopLeft:
            return HTTOPLEFT;
        case TitlebarHitArea::ResizeTopRight:
            return HTTOPRIGHT;
        case TitlebarHitArea::ResizeBottomLeft:
            return HTBOTTOMLEFT;
        case TitlebarHitArea::ResizeBottomRight:
            return HTBOTTOMRIGHT;
    }
    return HTCLIENT;
}

void adjustRectForAutoHideTaskbar(HWND hwnd, RECT& rect) noexcept {
    APPBARDATA abd{};
    abd.cbSize = sizeof(APPBARDATA);
    const UINT_PTR state = SHAppBarMessage(ABM_GETSTATE, &abd);
    if ((state & ABS_AUTOHIDE) == 0) {
        return;
    }

    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!monitor) {
        return;
    }

    MONITORINFO mi{};
    mi.cbSize = sizeof(MONITORINFO);
    if (!GetMonitorInfoW(monitor, &mi)) {
        return;
    }

    // Check which edge of this monitor hosts an auto-hide taskbar.
    const UINT edges[4] = {ABE_BOTTOM, ABE_TOP, ABE_LEFT, ABE_RIGHT};
    for (UINT edge : edges) {
        APPBARDATA edgeData{};
        edgeData.cbSize = sizeof(APPBARDATA);
        edgeData.uEdge = edge;
        edgeData.rc = mi.rcMonitor;
        HWND taskbarHwnd = reinterpret_cast<HWND>(SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &edgeData));
        if (!taskbarHwnd) {
            continue;
        }
        switch (edge) {
            case ABE_BOTTOM:
                rect.bottom -= kAutoHideTaskbarGapPx;
                break;
            case ABE_TOP:
                rect.top += kAutoHideTaskbarGapPx;
                break;
            case ABE_LEFT:
                rect.left += kAutoHideTaskbarGapPx;
                break;
            case ABE_RIGHT:
                rect.right -= kAutoHideTaskbarGapPx;
                break;
            default:
                break;
        }
        break;
    }
}

void trackNonClientMouseLeave(HWND hwnd) noexcept {
    TRACKMOUSEEVENT tme{};
    tme.cbSize = sizeof(TRACKMOUSEEVENT);
    tme.dwFlags = TME_LEAVE | TME_NONCLIENT;
    tme.hwndTrack = hwnd;
    TrackMouseEvent(&tme);
}

QRectF scaleLogicalRect(const QRectF& logicalRect, double scale) noexcept {
    if (!logicalRect.isValid() || logicalRect.isEmpty()) {
        return {};
    }
    return QRectF(
        logicalRect.x() * scale,
        logicalRect.y() * scale,
        logicalRect.width() * scale,
        logicalRect.height() * scale);
}

} // namespace

DwmTitlebar::DwmTitlebar(QObject* parent)
    : QObject(parent)
    , systemAnimationsEnabled_(querySystemAnimationsEnabled()) {}

DwmTitlebar::~DwmTitlebar() {
    detach();
}

bool DwmTitlebar::querySystemAnimationsEnabled() noexcept {
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        return enabled != FALSE;
    }
    return true;
}

QSize DwmTitlebar::computeInitialLogicalSize(const QSize& availableWorkAreaLogical) noexcept {
    if (availableWorkAreaLogical.width() <= 0 || availableWorkAreaLogical.height() <= 0) {
        return QSize(kDefaultWidthLogical, kDefaultHeightLogical);
    }

    const int maxW = static_cast<int>(std::floor(availableWorkAreaLogical.width() * 0.90));
    const int maxH = static_cast<int>(std::floor(availableWorkAreaLogical.height() * 0.90));

    const int minW = std::min(kMinWidthLogical, availableWorkAreaLogical.width());
    const int minH = std::min(kMinHeightLogical, availableWorkAreaLogical.height());

    const int width = std::clamp(kDefaultWidthLogical, minW, std::max(minW, maxW));
    const int height = std::clamp(kDefaultHeightLogical, minH, std::max(minH, maxH));
    return QSize(width, height);
}

TitlebarHitArea DwmTitlebar::evaluateHitTest(const HitTestGeometry& geom) noexcept {
    const int x = geom.cursorX;
    const int y = geom.cursorY;

    if (!geom.maximized) {
        const bool left = x >= geom.winLeft && x < geom.winLeft + geom.resizeBorderX;
        const bool right = x <= geom.winRight && x > geom.winRight - geom.resizeBorderX;
        const bool top = y >= geom.winTop && y < geom.winTop + geom.resizeBorderY;
        const bool bottom = y <= geom.winBottom && y > geom.winBottom - geom.resizeBorderY;

        if (top && left) { return TitlebarHitArea::ResizeTopLeft; }
        if (top && right) { return TitlebarHitArea::ResizeTopRight; }
        if (bottom && left) { return TitlebarHitArea::ResizeBottomLeft; }
        if (bottom && right) { return TitlebarHitArea::ResizeBottomRight; }
        if (left) { return TitlebarHitArea::ResizeLeft; }
        if (right) { return TitlebarHitArea::ResizeRight; }
        if (top) { return TitlebarHitArea::ResizeTop; }
        if (bottom) { return TitlebarHitArea::ResizeBottom; }
    }

    const double localX = static_cast<double>(x - geom.winLeft);
    const double localY = static_cast<double>(y - geom.winTop);

    if (localY >= 0.0 && localY < static_cast<double>(geom.titlebarHeightPx)) {
        if (geom.maximizeButtonRectPx.isValid() && !geom.maximizeButtonRectPx.isEmpty() &&
            geom.maximizeButtonRectPx.contains(localX, localY)) {
            return TitlebarHitArea::MaximizeButton;
        }
        for (const QRectF& rect : geom.interactiveRectsPx) {
            if (rect.isValid() && !rect.isEmpty() && rect.contains(localX, localY)) {
                return TitlebarHitArea::Client;
            }
        }
        return TitlebarHitArea::Caption;
    }

    return TitlebarHitArea::Client;
}

bool DwmTitlebar::attach(QQuickWindow* window, uint32_t activationMessageId) {
    if (!window) {
        return false;
    }
    detach();

    window_ = window;
    activationMessageId_ = activationMessageId;
    hwnd_ = static_cast<uintptr_t>(window->winId());
    if (hwnd_ == 0) {
        window_ = nullptr;
        return false;
    }

    auto* nativeHwnd = reinterpret_cast<HWND>(hwnd_);

    // Keep standard Win32 frame styles so Windows 11 DWM natively provides rounded corners,
    // shadows, Aero Snap, and Snap Layouts while WM_NCCALCSIZE removes the legacy titlebar.
    LONG_PTR style = GetWindowLongPtrW(nativeHwnd, GWL_STYLE);
    style |= (WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU);
    SetWindowLongPtrW(nativeHwnd, GWL_STYLE, style);

    const MARGINS margins{0, 0, 0, 1};
    (void)DwmExtendFrameIntoClientArea(nativeHwnd, &margins);

    // Best-effort Windows 11 22H2+ DWM attributes (gracefully ignored on older builds).
    const DWM_WINDOW_CORNER_PREFERENCE cornerPref = DWMWCP_ROUND;
    (void)DwmSetWindowAttribute(
        nativeHwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    const BOOL darkMode = TRUE;
    (void)DwmSetWindowAttribute(
        nativeHwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

    const COLORREF borderColor = kBorderDefaultColorRef;
    (void)DwmSetWindowAttribute(
        nativeHwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));

    if (auto* app = QGuiApplication::instance()) {
        app->installNativeEventFilter(this);
        filterInstalled_ = true;
    }

    SetWindowPos(
        nativeHwnd,
        nullptr,
        0,
        0,
        0,
        0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    const UINT currentDpi = GetDpiForWindow(nativeHwnd);
    setEffectiveDpi(currentDpi > 0 ? static_cast<int>(currentDpi) : 96);
    setMaximizedState(IsZoomed(nativeHwnd) != FALSE);
    refreshSystemAnimations();

    // Ensure minimum logical size is also known to Qt layout/geometry.
    window_->setMinimumSize(QSize(kMinWidthLogical, kMinHeightLogical));
    return true;
}

void DwmTitlebar::detach() {
    if (filterInstalled_) {
        if (auto* app = QGuiApplication::instance()) {
            app->removeNativeEventFilter(this);
        }
        filterInstalled_ = false;
    }
    hwnd_ = 0;
    window_ = nullptr;
    setMaximizeButtonHovered(false);
    setMaximizeButtonPressed(false);
}

int DwmTitlebar::titlebarHeight() const noexcept {
    return titlebarHeightLogical_;
}

void DwmTitlebar::setTitlebarHeight(int logicalPx) {
    const int clamped = std::max(0, logicalPx);
    if (titlebarHeightLogical_ != clamped) {
        titlebarHeightLogical_ = clamped;
        emit titlebarHeightChanged();
    }
}

bool DwmTitlebar::isMaximized() const noexcept {
    return maximized_;
}

bool DwmTitlebar::isMaximizeButtonHovered() const noexcept {
    return maximizeButtonHovered_;
}

bool DwmTitlebar::isMaximizeButtonPressed() const noexcept {
    return maximizeButtonPressed_;
}

bool DwmTitlebar::systemAnimationsEnabled() const noexcept {
    return systemAnimationsEnabled_;
}

int DwmTitlebar::effectiveDpi() const noexcept {
    return effectiveDpi_;
}

void DwmTitlebar::setMaximizeButtonRect(qreal x, qreal y, qreal width, qreal height) {
    maximizeButtonRectLogical_ = QRectF(x, y, width, height);
}

void DwmTitlebar::setInteractiveRect(const QString& key, qreal x, qreal y, qreal width, qreal height) {
    if (key.isEmpty()) {
        return;
    }
    interactiveRectsLogical_.insert(key, QRectF(x, y, width, height));
}

void DwmTitlebar::clearInteractiveRect(const QString& key) {
    interactiveRectsLogical_.remove(key);
}

void DwmTitlebar::minimizeWindow() {
    if (hwnd_ != 0) {
        ShowWindow(reinterpret_cast<HWND>(hwnd_), SW_MINIMIZE);
    }
}

void DwmTitlebar::toggleMaximizeRestore() {
    if (hwnd_ == 0) {
        return;
    }
    auto* nativeHwnd = reinterpret_cast<HWND>(hwnd_);
    ShowWindow(nativeHwnd, IsZoomed(nativeHwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

void DwmTitlebar::closeWindow() {
    if (window_) {
        window_->close();
    }
}

void DwmTitlebar::showSystemMenu(qreal logicalX, qreal logicalY) {
    if (hwnd_ == 0 || !window_) {
        return;
    }
    auto* nativeHwnd = reinterpret_cast<HWND>(hwnd_);
    HMENU sysMenu = GetSystemMenu(nativeHwnd, FALSE);
    if (!sysMenu) {
        return;
    }

    const bool zoomed = IsZoomed(nativeHwnd) != FALSE;
    EnableMenuItem(sysMenu, SC_RESTORE, MF_BYCOMMAND | (zoomed ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(sysMenu, SC_MOVE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(sysMenu, SC_SIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(sysMenu, SC_MAXIMIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(sysMenu, SC_MINIMIZE, MF_BYCOMMAND | MF_ENABLED);
    EnableMenuItem(sysMenu, SC_CLOSE, MF_BYCOMMAND | MF_ENABLED);

    RECT wr{};
    GetWindowRect(nativeHwnd, &wr);
    const double scale = (effectiveDpi_ > 0 ? effectiveDpi_ : 96) / 96.0;
    const int screenX = wr.left + static_cast<int>(std::lround(logicalX * scale));
    const int screenY = wr.top + static_cast<int>(std::lround(logicalY * scale));

    const UINT cmd = static_cast<UINT>(TrackPopupMenu(
        sysMenu,
        TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_RIGHTBUTTON,
        screenX,
        screenY,
        0,
        nativeHwnd,
        nullptr));
    if (cmd != 0) {
        PostMessageW(nativeHwnd, WM_SYSCOMMAND, static_cast<WPARAM>(cmd), 0);
    }
}

bool DwmTitlebar::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) {
    if (eventType != "windows_generic_MSG" || !message || hwnd_ == 0) {
        return false;
    }

    auto* msg = static_cast<MSG*>(message);
    auto* nativeHwnd = reinterpret_cast<HWND>(hwnd_);

    // System-wide animation setting change (broadcast WM_SETTINGCHANGE).
    if (msg->message == WM_SETTINGCHANGE) {
        if (msg->wParam == SPI_SETCLIENTAREAANIMATION || msg->wParam == 0) {
            refreshSystemAnimations();
        }
        return false;
    }

    if (msg->hwnd != nativeHwnd) {
        return false;
    }

    // SingleInstanceGuard window activation message.
    if (activationMessageId_ != 0 && msg->message == activationMessageId_) {
        emit activationRequested();
        if (result) {
            *result = 0;
        }
        return true;
    }

    switch (msg->message) {
        case WM_NCCALCSIZE: {
            if (msg->wParam == TRUE) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam);
                if (IsZoomed(nativeHwnd)) {
                    const UINT dpi = GetDpiForWindow(nativeHwnd);
                    const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                    const int frameX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + pad;
                    const int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + pad;
                    params->rgrc[0].left += frameX;
                    params->rgrc[0].right -= frameX;
                    params->rgrc[0].top += frameY;
                    params->rgrc[0].bottom -= frameY;
                    adjustRectForAutoHideTaskbar(nativeHwnd, params->rgrc[0]);
                }
                if (result) {
                    *result = 0;
                }
                return true;
            }
            break;
        }

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(msg->lParam);
            const UINT dpi = GetDpiForWindow(nativeHwnd);
            const double scale = (dpi > 0 ? dpi : 96U) / 96.0;
            mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(kMinWidthLogical * scale));
            mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(kMinHeightLogical * scale));
            if (result) {
                *result = 0;
            }
            return true;
        }

        case WM_DPICHANGED: {
            const UINT newDpi = HIWORD(msg->wParam);
            if (newDpi > 0) {
                setEffectiveDpi(static_cast<int>(newDpi));
            }
            // Return false so Qt 6.12 PerMonitorV2 PassThrough QPA applies the suggested rect & DPR.
            return false;
        }

        case WM_SIZE: {
            setMaximizedState(IsZoomed(nativeHwnd) != FALSE);
            return false;
        }

        case WM_NCHITTEST: {
            RECT wr{};
            if (!GetWindowRect(nativeHwnd, &wr)) {
                return false;
            }
            const UINT dpi = GetDpiForWindow(nativeHwnd);
            const double scale = (dpi > 0 ? dpi : 96U) / 96.0;
            const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);

            HitTestGeometry geom;
            geom.winLeft = wr.left;
            geom.winTop = wr.top;
            geom.winRight = wr.right;
            geom.winBottom = wr.bottom;
            geom.cursorX = GET_X_LPARAM(msg->lParam);
            geom.cursorY = GET_Y_LPARAM(msg->lParam);
            geom.resizeBorderX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + pad;
            geom.resizeBorderY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + pad;
            geom.titlebarHeightPx = static_cast<int>(std::lround(titlebarHeightLogical_ * scale));
            geom.maximized = (IsZoomed(nativeHwnd) != FALSE);
            geom.maximizeButtonRectPx = scaleLogicalRect(maximizeButtonRectLogical_, scale);
            geom.interactiveRectsPx.reserve(interactiveRectsLogical_.size());
            for (const auto& rect : interactiveRectsLogical_) {
                geom.interactiveRectsPx.push_back(scaleLogicalRect(rect, scale));
            }

            if (result) {
                *result = toWin32HitTest(evaluateHitTest(geom));
            }
            return true;
        }

        case WM_NCMOUSEMOVE: {
            const bool onMaxBtn = (msg->wParam == HTMAXBUTTON);
            setMaximizeButtonHovered(onMaxBtn);
            if (onMaxBtn) {
                trackNonClientMouseLeave(nativeHwnd);
                if (result) {
                    *result = 0;
                }
                return true;
            }
            break;
        }

        case WM_NCMOUSELEAVE:
        case WM_MOUSELEAVE: {
            setMaximizeButtonHovered(false);
            setMaximizeButtonPressed(false);
            break;
        }

        case WM_NCLBUTTONDOWN: {
            if (msg->wParam == HTMAXBUTTON) {
                setMaximizeButtonPressed(true);
                if (result) {
                    *result = 0;
                }
                return true;
            }
            break;
        }

        case WM_NCLBUTTONUP: {
            const bool wasPressed = maximizeButtonPressed_;
            setMaximizeButtonPressed(false);
            if (msg->wParam == HTMAXBUTTON && wasPressed) {
                toggleMaximizeRestore();
                if (result) {
                    *result = 0;
                }
                return true;
            }
            break;
        }

        case WM_NCRBUTTONUP: {
            if (msg->wParam == HTCAPTION) {
                RECT wr{};
                if (GetWindowRect(nativeHwnd, &wr)) {
                    const double scale = (effectiveDpi_ > 0 ? effectiveDpi_ : 96) / 96.0;
                    const qreal localX = (GET_X_LPARAM(msg->lParam) - wr.left) / scale;
                    const qreal localY = (GET_Y_LPARAM(msg->lParam) - wr.top) / scale;
                    showSystemMenu(localX, localY);
                    if (result) {
                        *result = 0;
                    }
                    return true;
                }
            }
            break;
        }

        default:
            break;
    }

    return false;
}

void DwmTitlebar::setMaximizedState(bool value) {
    if (maximized_ != value) {
        maximized_ = value;
        emit maximizedChanged();
    }
}

void DwmTitlebar::setMaximizeButtonHovered(bool value) {
    if (maximizeButtonHovered_ != value) {
        maximizeButtonHovered_ = value;
        emit maximizeButtonHoveredChanged();
    }
}

void DwmTitlebar::setMaximizeButtonPressed(bool value) {
    if (maximizeButtonPressed_ != value) {
        maximizeButtonPressed_ = value;
        emit maximizeButtonPressedChanged();
    }
}

void DwmTitlebar::setEffectiveDpi(int dpi) {
    if (effectiveDpi_ != dpi) {
        effectiveDpi_ = dpi;
        emit effectiveDpiChanged(dpi);
    }
}

void DwmTitlebar::refreshSystemAnimations() {
    const bool enabled = querySystemAnimationsEnabled();
    if (systemAnimationsEnabled_ != enabled) {
        systemAnimationsEnabled_ = enabled;
        emit systemAnimationsEnabledChanged(enabled);
    }
}

} // namespace lcc::platform::win32
