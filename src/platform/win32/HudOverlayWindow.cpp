#include "HudOverlayWindow.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace lcc::platform::win32 {

static_assert(
    HudOverlayWindow::kRequiredExStyleMask ==
        static_cast<uint32_t>(
            WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED),
    "HudOverlayWindow::kRequiredExStyleMask must match Win32 extended style flags");

namespace {

constexpr wchar_t kHudWindowClassName[] = L"LccBorderlessHudOverlayClass";
constexpr int kHudWidthPx = 236;
constexpr int kHudPaddingX = 12;
constexpr int kHudPaddingY = 10;
constexpr int kHudLineHeightPx = 19;

int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = ::MultiByteToWideChar(
        CP_UTF8,
        0,
        utf8.data(),
        static_cast<int>(utf8.size()),
        nullptr,
        0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    ::MultiByteToWideChar(
        CP_UTF8,
        0,
        utf8.data(),
        static_cast<int>(utf8.size()),
        out.data(),
        needed);
    return out;
}

std::string formatDurationHms(int64_t totalSeconds) {
    if (totalSeconds < 0) {
        totalSeconds = 0;
    }
    const int64_t hours = totalSeconds / 3600;
    const int64_t mins = (totalSeconds % 3600) / 60;
    const int64_t secs = totalSeconds % 60;
    char buf[32]{};
    std::snprintf(
        buf,
        sizeof(buf),
        "%02lld:%02lld:%02lld",
        static_cast<long long>(hours),
        static_cast<long long>(mins),
        static_cast<long long>(secs));
    return std::string(buf);
}

HudRect queryPrimaryWorkArea() noexcept {
    RECT rc{};
    if (::SystemParametersInfoW(SPI_GETWORKAREA, 0, &rc, 0) != FALSE) {
        return HudRect{
            rc.left,
            rc.top,
            rc.right - rc.left,
            rc.bottom - rc.top
        };
    }
    return HudRect{0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)};
}

} // namespace

struct HudOverlayWindow::Impl {
    HWND hwnd{nullptr};
    HFONT font{nullptr};
    bool visible{false};
    bool hasPaintedOnce{false};
    int64_t lastPaintSteadyMs{0};
    uint64_t repaintCount{0};
    HudConfig config{};
    HudMetricsSnapshot snapshot{};
    std::vector<std::string> lines;

    static bool ensureClassRegistered(HINSTANCE hInstance) noexcept {
        WNDCLASSEXW existing{};
        if (::GetClassInfoExW(hInstance, kHudWindowClassName, &existing) != FALSE) {
            return true;
        }
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(WNDCLASSEXW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &Impl::wndProc;
        wc.hInstance = hInstance;
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kHudWindowClassName;
        return ::RegisterClassExW(&wc) != 0 || ::GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            if (cs && cs->lpCreateParams) {
                ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            }
            return ::DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        auto* self = reinterpret_cast<Impl*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg) {
            case WM_MOUSEACTIVATE:
                // Never steal focus when mouse interacts over overlay region
                return MA_NOACTIVATE;
            case WM_NCHITTEST:
                // Click-through guarantee for anti-cheat-safe borderless HUD
                return HTTRANSPARENT;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                if (self) {
                    self->paint(hwnd);
                    return 0;
                }
                break;
            case WM_NCDESTROY:
                ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                if (self) {
                    self->hwnd = nullptr;
                    self->visible = false;
                }
                break;
            default:
                break;
        }
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void paint(HWND targetHwnd) {
        PAINTSTRUCT ps{};
        HDC hdc = ::BeginPaint(targetHwnd, &ps);
        if (!hdc) {
            return;
        }

        RECT clientRect{};
        ::GetClientRect(targetHwnd, &clientRect);

        // Dark translucent HUD card (#121418) with subtle #2A2F3A border
        HBRUSH bgBrush = ::CreateSolidBrush(RGB(18, 20, 24));
        HPEN borderPen = ::CreatePen(PS_SOLID, 1, RGB(42, 47, 58));

        HGDIOBJ oldBrush = ::SelectObject(hdc, bgBrush);
        HGDIOBJ oldPen = ::SelectObject(hdc, borderPen);
        ::Rectangle(hdc, clientRect.left, clientRect.top, clientRect.right, clientRect.bottom);
        ::SelectObject(hdc, oldPen);
        ::SelectObject(hdc, oldBrush);
        ::DeleteObject(borderPen);
        ::DeleteObject(bgBrush);

        HGDIOBJ oldFont = font ? ::SelectObject(hdc, font) : nullptr;
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(232, 236, 242));

        int y = kHudPaddingY;
        for (const auto& line : lines) {
            const std::wstring wide = utf8ToWide(line);
            RECT textRect{
                kHudPaddingX,
                y,
                clientRect.right - kHudPaddingX,
                y + kHudLineHeightPx
            };
            ::DrawTextW(
                hdc,
                wide.c_str(),
                static_cast<int>(wide.size()),
                &textRect,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            y += kHudLineHeightPx;
        }

        if (oldFont) {
            ::SelectObject(hdc, oldFont);
        }

        ::EndPaint(targetHwnd, &ps);
    }

    Result<void> ensureWindowCreated() {
        if (hwnd != nullptr && ::IsWindow(hwnd)) {
            return Result<void>::ok();
        }

        HINSTANCE hInstance = ::GetModuleHandleW(nullptr);
        if (!ensureClassRegistered(hInstance)) {
            return Result<void>::err(Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "Failed to register Win32 HUD overlay window class.",
                .win32Error = ::GetLastError(),
                .context = "HudOverlayWindow::ensureWindowCreated",
            });
        }

        const DWORD exStyle =
            WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED;
        const DWORD style = WS_POPUP;

        hwnd = ::CreateWindowExW(
            exStyle,
            kHudWindowClassName,
            L"LCC Gaming HUD",
            style,
            0,
            0,
            kHudWidthPx,
            80,
            nullptr,
            nullptr,
            hInstance,
            this);

        if (hwnd == nullptr) {
            return Result<void>::err(Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "CreateWindowExW failed for Win32 HUD overlay window.",
                .win32Error = ::GetLastError(),
                .context = "HudOverlayWindow::ensureWindowCreated",
            });
        }

        if (!font) {
            font = ::CreateFontW(
                -13,
                0,
                0,
                0,
                FW_MEDIUM,
                FALSE,
                FALSE,
                FALSE,
                DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY,
                FIXED_PITCH | FF_MODERN,
                L"Consolas");
        }

        return Result<void>::ok();
    }

    void repositionAndApplyStyle() {
        if (!hwnd || !::IsWindow(hwnd)) {
            return;
        }

        lines = HudOverlayWindow::formatHudLines(config, snapshot);
        const int lineCount = std::max(1, static_cast<int>(lines.size()));
        const int heightPx = (kHudPaddingY * 2) + (lineCount * kHudLineHeightPx);

        const HudRect workArea = queryPrimaryWorkArea();
        const HudRect placement = HudOverlayWindow::computePlacement(
            workArea, kHudWidthPx, heightPx, config.position, kDefaultMarginPx);

        const double clampedOpacity = std::clamp(config.opacity, 0.2, 1.0);
        const BYTE alpha = static_cast<BYTE>(std::lround(clampedOpacity * 255.0));
        ::SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);

        ::SetWindowPos(
            hwnd,
            HWND_TOPMOST,
            placement.left,
            placement.top,
            placement.width,
            placement.height,
            SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void destroyWindow() noexcept {
        if (hwnd != nullptr && ::IsWindow(hwnd)) {
            ::DestroyWindow(hwnd);
        }
        hwnd = nullptr;
        visible = false;
        if (font != nullptr) {
            ::DeleteObject(font);
            font = nullptr;
        }
    }
};

HudOverlayWindow::HudOverlayWindow()
    : impl_(std::make_unique<Impl>()) {}

HudOverlayWindow::~HudOverlayWindow() {
    if (impl_) {
        impl_->destroyWindow();
    }
}

Result<void> HudOverlayWindow::show(const HudConfig& config) {
    impl_->config = config;

    if (!config.enabled) {
        hide();
        return Result<void>::ok();
    }

    if (auto res = impl_->ensureWindowCreated(); !res) {
        return res;
    }

    impl_->repositionAndApplyStyle();
    ::ShowWindow(impl_->hwnd, SW_SHOWNOACTIVATE);
    ::InvalidateRect(impl_->hwnd, nullptr, FALSE);
    ::UpdateWindow(impl_->hwnd);

    impl_->visible = true;
    impl_->hasPaintedOnce = true;
    impl_->lastPaintSteadyMs = steadyNowMs();
    ++impl_->repaintCount;

    return Result<void>::ok();
}

void HudOverlayWindow::updateMetrics(const HudMetricsSnapshot& snapshot) {
    impl_->snapshot = snapshot;
    if (!impl_->visible || !impl_->hwnd || !::IsWindow(impl_->hwnd)) {
        return;
    }

    const int64_t nowMs = steadyNowMs();
    if (impl_->hasPaintedOnce &&
        !shouldRepaintForInterval(nowMs, impl_->lastPaintSteadyMs, kMinRefreshIntervalMs)) {
        return;
    }

    impl_->repositionAndApplyStyle();
    ::InvalidateRect(impl_->hwnd, nullptr, FALSE);
    ::UpdateWindow(impl_->hwnd);

    impl_->hasPaintedOnce = true;
    impl_->lastPaintSteadyMs = nowMs;
    ++impl_->repaintCount;
}

void HudOverlayWindow::hide() {
    if (impl_->hwnd != nullptr && ::IsWindow(impl_->hwnd)) {
        ::ShowWindow(impl_->hwnd, SW_HIDE);
    }
    impl_->visible = false;
}

bool HudOverlayWindow::isVisible() const {
    return impl_ && impl_->visible && impl_->hwnd != nullptr && ::IsWindow(impl_->hwnd) != FALSE;
}

uintptr_t HudOverlayWindow::nativeHandle() const noexcept {
    if (!impl_ || !impl_->hwnd) {
        return 0;
    }
    return reinterpret_cast<uintptr_t>(impl_->hwnd);
}

uint32_t HudOverlayWindow::currentExtendedStyle() const noexcept {
    if (!impl_ || !impl_->hwnd || !::IsWindow(impl_->hwnd)) {
        return 0u;
    }
    return static_cast<uint32_t>(::GetWindowLongPtrW(impl_->hwnd, GWL_EXSTYLE));
}

uint64_t HudOverlayWindow::repaintCount() const noexcept {
    return impl_ ? impl_->repaintCount : 0u;
}

HudRect HudOverlayWindow::computePlacement(
    const HudRect& workArea,
    int widthPx,
    int heightPx,
    HudPosition position,
    int marginPx) noexcept {
    int x = workArea.left + marginPx;
    int y = workArea.top + marginPx;

    switch (position) {
        case HudPosition::TopLeft:
            x = workArea.left + marginPx;
            y = workArea.top + marginPx;
            break;
        case HudPosition::TopRight:
            x = (workArea.left + workArea.width) - widthPx - marginPx;
            y = workArea.top + marginPx;
            break;
        case HudPosition::BottomLeft:
            x = workArea.left + marginPx;
            y = (workArea.top + workArea.height) - heightPx - marginPx;
            break;
        case HudPosition::BottomRight:
            x = (workArea.left + workArea.width) - widthPx - marginPx;
            y = (workArea.top + workArea.height) - heightPx - marginPx;
            break;
    }

    return HudRect{x, y, widthPx, heightPx};
}

std::vector<std::string> HudOverlayWindow::formatHudLines(
    const HudConfig& config,
    const HudMetricsSnapshot& snapshot) {
    std::vector<std::string> out;
    char buf[96]{};

    if (config.showCpu) {
        if (snapshot.cpuTempValid) {
            std::snprintf(
                buf,
                sizeof(buf),
                "CPU  %5.1f%%  %4.0f C",
                snapshot.cpuPercent,
                snapshot.cpuTempC);
        } else {
            std::snprintf(buf, sizeof(buf), "CPU  %5.1f%%  -- C", snapshot.cpuPercent);
        }
        out.emplace_back(buf);
    }

    if (config.showGpu) {
        if (snapshot.gpuTempValid) {
            std::snprintf(
                buf,
                sizeof(buf),
                "GPU  %5.1f%%  %4.0f C  %u MHz",
                snapshot.gpuPercent,
                snapshot.gpuTempC,
                snapshot.gpuClockMhz);
        } else {
            std::snprintf(
                buf,
                sizeof(buf),
                "GPU  %5.1f%%  -- C  %u MHz",
                snapshot.gpuPercent,
                snapshot.gpuClockMhz);
        }
        out.emplace_back(buf);
    }

    if (config.showRam) {
        std::snprintf(buf, sizeof(buf), "RAM  %5.1f GB", snapshot.ramUsedGb);
        out.emplace_back(buf);
    }

    if (config.showFps) {
        if (snapshot.fpsValid) {
            std::snprintf(buf, sizeof(buf), "FPS  %5.0f", snapshot.fps);
        } else {
            std::snprintf(buf, sizeof(buf), "FPS   --");
        }
        out.emplace_back(buf);
    }

    if (config.showSessionTimer) {
        out.push_back("TIME " + formatDurationHms(snapshot.sessionElapsedSeconds));
    }

    if (out.empty()) {
        out.emplace_back("LCC GAMING HUD");
    }

    return out;
}

bool HudOverlayWindow::shouldRepaintForInterval(
    int64_t nowSteadyMs,
    int64_t lastPaintSteadyMs,
    int64_t minIntervalMs) noexcept {
    if (minIntervalMs <= 0) {
        return true;
    }
    return (nowSteadyMs - lastPaintSteadyMs) >= minIntervalMs;
}

std::optional<uint32_t> HudOverlayWindow::queryForegroundWindowPid() noexcept {
    HWND fg = ::GetForegroundWindow();
    if (!fg) {
        return std::nullopt;
    }
    DWORD pid = 0;
    ::GetWindowThreadProcessId(fg, &pid);
    if (pid == 0) {
        return std::nullopt;
    }
    return static_cast<uint32_t>(pid);
}

int64_t HudOverlayWindow::queryWindowsBootTimeUtcMs() noexcept {
    const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto uptimeMs = static_cast<int64_t>(::GetTickCount64());
    return nowMs - uptimeMs;
}

} // namespace lcc::platform::win32
