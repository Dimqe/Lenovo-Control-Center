#pragma once

#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/IGameOverlayHost.hpp"
#include "lcc/contracts/Result.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lcc::platform::win32 {

struct HudRect {
    int left{0};
    int top{0};
    int width{0};
    int height{0};

    bool operator==(const HudRect&) const noexcept = default;
};

/// Layer 4 Anti-Cheat-Safe Borderless Click-Through Win32 HUD Overlay (`IGameOverlayHost`).
///
/// Guarantees:
/// - Zero DLL injection, zero DirectX/Vulkan/Present hooking (pure external Win32 HWND).
/// - Created with `WS_POPUP` and extended styles:
///   `WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED`.
/// - Shown exclusively with `SW_SHOWNOACTIVATE` and handles `WM_MOUSEACTIVATE -> MA_NOACTIVATE`
///   and `WM_NCHITTEST -> HTTRANSPARENT` so it NEVER steals focus or intercepts mouse clicks.
/// - Throttles visual repaints to `2 Hz` (`500 ms` cadence) per `TASKS.md` LCC-025.
/// - Public header contains zero `<windows.h>`.
///
/// Thread affinity:
/// - `show()`, `updateMetrics()`, `hide()`, and `isVisible()` MUST be called on the
///   overlay window's owning GUI thread (per frozen `IGameOverlayHost` contract).
class HudOverlayWindow final : public IGameOverlayHost {
public:
    static constexpr int64_t kMinRefreshIntervalMs = 500; // 2 Hz max repaint rate
    static constexpr int kDefaultMarginPx = 16;

    /// Required Win32 extended style mask:
    /// WS_EX_TRANSPARENT (0x20) | WS_EX_TOOLWINDOW (0x80) |
    /// WS_EX_NOACTIVATE (0x08000000) | WS_EX_TOPMOST (0x08) | WS_EX_LAYERED (0x00080000).
    static constexpr uint32_t kRequiredExStyleMask = 0x080800A8u;

    HudOverlayWindow();
    ~HudOverlayWindow() override;

    HudOverlayWindow(const HudOverlayWindow&) = delete;
    HudOverlayWindow& operator=(const HudOverlayWindow&) = delete;

    // IGameOverlayHost (Frozen)
    [[nodiscard]] Result<void> show(const HudConfig& config) override;
    void updateMetrics(const HudMetricsSnapshot& snapshot) override;
    void hide() override;
    [[nodiscard]] bool isVisible() const override;

    /// Returns the native Win32 HWND cast to `uintptr_t` (0 if not created).
    [[nodiscard]] uintptr_t nativeHandle() const noexcept;

    /// Queries the live Win32 `GWL_EXSTYLE` bits of the overlay HWND (0 if not created).
    [[nodiscard]] uint32_t currentExtendedStyle() const noexcept;

    /// Returns the total number of repaints triggered (useful for verifying 2 Hz throttling).
    [[nodiscard]] uint64_t repaintCount() const noexcept;

    /// Pure geometry helper: places a `widthPx x heightPx` HUD rectangle inside `workArea`
    /// at the requested `HudPosition` with `marginPx` inset.
    [[nodiscard]] static HudRect computePlacement(
        const HudRect& workArea,
        int widthPx,
        int heightPx,
        HudPosition position,
        int marginPx = kDefaultMarginPx) noexcept;

    /// Pure text formatter for the HUD card lines based on enabled `HudConfig` flags.
    [[nodiscard]] static std::vector<std::string> formatHudLines(
        const HudConfig& config,
        const HudMetricsSnapshot& snapshot);

    /// Pure 2 Hz throttle predicate.
    [[nodiscard]] static bool shouldRepaintForInterval(
        int64_t nowSteadyMs,
        int64_t lastPaintSteadyMs,
        int64_t minIntervalMs = kMinRefreshIntervalMs) noexcept;

    /// Layer 4 helper: returns PID of the current Win32 foreground window (for `GameDetector`).
    [[nodiscard]] static std::optional<uint32_t> queryForegroundWindowPid() noexcept;

    /// Layer 4 helper: returns Windows boot epoch in UTC milliseconds via `GetTickCount64()`.
    [[nodiscard]] static int64_t queryWindowsBootTimeUtcMs() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc::platform::win32
