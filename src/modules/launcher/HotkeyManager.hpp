#pragma once

#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace lcc::launcher {

/// Platform-independent key modifier bitmask (Layer 3, zero <windows.h>).
enum class HotkeyModifier : uint32_t {
    None = 0u,
    Alt = 1u << 0u,
    Control = 1u << 1u,
    Shift = 1u << 2u,
    Win = 1u << 3u,
};

[[nodiscard]] constexpr uint32_t operator|(HotkeyModifier a, HotkeyModifier b) noexcept {
    return static_cast<uint32_t>(a) | static_cast<uint32_t>(b);
}

[[nodiscard]] constexpr uint32_t operator|(uint32_t a, HotkeyModifier b) noexcept {
    return a | static_cast<uint32_t>(b);
}

[[nodiscard]] constexpr bool hasModifier(uint32_t mask, HotkeyModifier m) noexcept {
    return (mask & static_cast<uint32_t>(m)) != 0u;
}

/// Parsed, normalized hotkey chord.
/// `virtualKey` uses standard Windows VK_* numeric codes (e.g. 0x20 = Space, 'A'..'Z', '0'..'9', 0x70..0x7B = F1..F12).
struct HotkeyChord {
    uint32_t modifiers{0u};
    uint32_t virtualKey{0u};

    bool operator==(const HotkeyChord&) const = default;
};

/// Parses a human-readable hotkey string such as "Ctrl+Shift+Space", "Alt+Space", "Ctrl+K", "Ctrl+Alt+F9".
/// Rejects bare keys without modifiers (except F1..F12 with a modifier) and OS-reserved combos
/// (e.g. Ctrl+Alt+Del, Win+L, Alt+F4, Alt+Tab).
[[nodiscard]] Result<HotkeyChord> parseHotkeyString(std::string_view spec);

/// Formats a HotkeyChord back into canonical string form (e.g. "Ctrl+Shift+Space").
[[nodiscard]] std::string formatHotkeyChord(const HotkeyChord& chord);

using HotkeyTriggeredCallback = std::function<void()>;

/// Abstract Layer 3 backend interface implemented by HotkeyWin32 in Layer 4.
class IHotkeyBackend {
public:
    virtual ~IHotkeyBackend() = default;

    /// Registers `chord` globally and invokes `onTriggered` outside internal locks when pressed.
    /// Returns `ErrorCode::AlreadyRunning` if the OS reports the hotkey is already claimed by
    /// another application.
    [[nodiscard]] virtual Result<void> registerGlobalHotkey(
        const HotkeyChord& chord,
        HotkeyTriggeredCallback onTriggered) = 0;

    /// Unregisters the active global hotkey (idempotent).
    virtual void unregisterGlobalHotkey() = 0;

    [[nodiscard]] virtual bool isRegistered() const noexcept = 0;
};

/// Layer 3 Hotkey Manager supporting configurable global hotkey (default "Ctrl+Shift+Space")
/// and in-window command palette shortcut ("Ctrl+K"), with atomic rollback on rebind conflict.
class HotkeyManager final {
public:
    static constexpr std::string_view kDefaultGlobalHotkey = "Ctrl+Shift+Space";
    static constexpr std::string_view kInWindowShortcut = "Ctrl+K";

    explicit HotkeyManager(std::shared_ptr<IHotkeyBackend> backend);
    ~HotkeyManager();

    HotkeyManager(const HotkeyManager&) = delete;
    HotkeyManager& operator=(const HotkeyManager&) = delete;

    /// Registers or rebinds the global hotkey. If rebinding fails (e.g. conflict with another app),
    /// restores the previously bound hotkey so the user is never left without a working trigger.
    [[nodiscard]] Result<void> bindGlobalHotkey(
        std::string_view hotkeySpec,
        HotkeyTriggeredCallback onTriggered);

    /// Unregisters any active global hotkey.
    void unbindGlobalHotkey();

    [[nodiscard]] bool isGlobalHotkeyBound() const;
    [[nodiscard]] std::string activeGlobalHotkey() const;
    [[nodiscard]] static constexpr std::string_view inWindowShortcut() noexcept {
        return kInWindowShortcut;
    }

private:
    std::shared_ptr<IHotkeyBackend> backend_;
    mutable std::mutex mutex_;
    bool bound_{false};
    HotkeyChord activeChord_{};
    std::string activeSpec_;
    HotkeyTriggeredCallback activeCallback_;
};

} // namespace lcc::launcher
