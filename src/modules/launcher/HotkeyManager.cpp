#include "HotkeyManager.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace lcc::launcher {

namespace {

constexpr uint32_t kVkTab = 0x09u;
constexpr uint32_t kVkReturn = 0x0Du;
constexpr uint32_t kVkEscape = 0x1Bu;
constexpr uint32_t kVkSpace = 0x20u;
constexpr uint32_t kVkDelete = 0x2Eu;
constexpr uint32_t kVkF1 = 0x70u;
constexpr uint32_t kVkF4 = 0x73u;
constexpr uint32_t kVkF12 = 0x7Bu;

std::string trimAndLowerAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
        s.remove_suffix(1);
    }
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}

bool isReservedSystemChord(const HotkeyChord& chord) noexcept {
    const bool ctrl = hasModifier(chord.modifiers, HotkeyModifier::Control);
    const bool alt = hasModifier(chord.modifiers, HotkeyModifier::Alt);
    const bool shift = hasModifier(chord.modifiers, HotkeyModifier::Shift);
    const bool win = hasModifier(chord.modifiers, HotkeyModifier::Win);

    // Ctrl+Alt+Delete (SAS)
    if (ctrl && alt && chord.virtualKey == kVkDelete) {
        return true;
    }
    // Win+L (Lock screen)
    if (win && !ctrl && !alt && !shift && chord.virtualKey == static_cast<uint32_t>('L')) {
        return true;
    }
    // Alt+F4 / Alt+Tab / Ctrl+Shift+Esc
    if (alt && !ctrl && !win && (chord.virtualKey == kVkF4 || chord.virtualKey == kVkTab)) {
        return true;
    }
    if (ctrl && shift && !alt && !win && chord.virtualKey == kVkEscape) {
        return true;
    }
    // Ctrl+Space alone conflicts with Windows IME switch unless Shift or Alt is also pressed.
    return false;
}

uint32_t parseKeyToken(std::string_view tokenLower) noexcept {
    if (tokenLower == "space") {
        return kVkSpace;
    }
    if (tokenLower == "tab") {
        return kVkTab;
    }
    if (tokenLower == "enter" || tokenLower == "return") {
        return kVkReturn;
    }
    if (tokenLower == "esc" || tokenLower == "escape") {
        return kVkEscape;
    }
    if (tokenLower == "del" || tokenLower == "delete") {
        return kVkDelete;
    }
    if (tokenLower.size() == 1u) {
        const char c = tokenLower[0];
        if (c >= 'a' && c <= 'z') {
            return static_cast<uint32_t>(c - 'a' + 'A');
        }
        if (c >= '0' && c <= '9') {
            return static_cast<uint32_t>(c);
        }
    }
    if (tokenLower.size() >= 2u && tokenLower.size() <= 3u && tokenLower[0] == 'f') {
        int fn = 0;
        for (size_t i = 1; i < tokenLower.size(); ++i) {
            if (tokenLower[i] < '0' || tokenLower[i] > '9') {
                return 0u;
            }
            fn = fn * 10 + (tokenLower[i] - '0');
        }
        if (fn >= 1 && fn <= 12) {
            return kVkF1 + static_cast<uint32_t>(fn - 1);
        }
    }
    return 0u;
}

std::string formatKeyName(uint32_t vk) {
    if (vk == kVkSpace) {
        return "Space";
    }
    if (vk == kVkTab) {
        return "Tab";
    }
    if (vk == kVkReturn) {
        return "Enter";
    }
    if (vk == kVkEscape) {
        return "Esc";
    }
    if (vk == kVkDelete) {
        return "Delete";
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::string(1u, static_cast<char>(vk));
    }
    if (vk >= kVkF1 && vk <= kVkF12) {
        return "F" + std::to_string((vk - kVkF1) + 1u);
    }
    return {};
}

} // namespace

Result<HotkeyChord> parseHotkeyString(std::string_view spec) {
    if (spec.empty() || spec.size() > 64u) {
        return Result<HotkeyChord>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Hotkey specification is empty or exceeds length limit.",
            .win32Error = 0,
            .context = "HotkeyManager::parseHotkeyString",
        });
    }

    HotkeyChord chord{};
    size_t pos = 0;
    while (pos <= spec.size()) {
        const size_t plus = spec.find('+', pos);
        const std::string_view rawTok = (plus == std::string_view::npos)
            ? spec.substr(pos)
            : spec.substr(pos, plus - pos);
        const std::string tok = trimAndLowerAscii(rawTok);
        if (tok.empty()) {
            return Result<HotkeyChord>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Hotkey specification contains an empty key token.",
                .win32Error = 0,
                .context = "HotkeyManager::parseHotkeyString",
            });
        }

        if (tok == "ctrl" || tok == "control") {
            chord.modifiers = chord.modifiers | HotkeyModifier::Control;
        } else if (tok == "shift") {
            chord.modifiers = chord.modifiers | HotkeyModifier::Shift;
        } else if (tok == "alt") {
            chord.modifiers = chord.modifiers | HotkeyModifier::Alt;
        } else if (tok == "win" || tok == "meta" || tok == "super") {
            chord.modifiers = chord.modifiers | HotkeyModifier::Win;
        } else {
            const uint32_t vk = parseKeyToken(tok);
            if (vk == 0u || chord.virtualKey != 0u) {
                return Result<HotkeyChord>::err(Error{
                    .code = ErrorCode::InvalidArgument,
                    .message = "Hotkey specification contains an unsupported or duplicate key token.",
                    .win32Error = 0,
                    .context = "HotkeyManager::parseHotkeyString",
                });
            }
            chord.virtualKey = vk;
        }

        if (plus == std::string_view::npos) {
            break;
        }
        pos = plus + 1u;
    }

    if (chord.modifiers == 0u || chord.virtualKey == 0u) {
        return Result<HotkeyChord>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Global hotkey must include at least one modifier and one primary key.",
            .win32Error = 0,
            .context = "HotkeyManager::parseHotkeyString",
        });
    }

    if (isReservedSystemChord(chord)) {
        return Result<HotkeyChord>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Requested hotkey conflicts with a reserved Windows system shortcut.",
            .win32Error = 0,
            .context = "HotkeyManager::parseHotkeyString",
        });
    }

    return Result<HotkeyChord>::ok(chord);
}

std::string formatHotkeyChord(const HotkeyChord& chord) {
    std::string out;
    auto appendPart = [&](std::string_view p) {
        if (!out.empty()) {
            out.push_back('+');
        }
        out.append(p);
    };
    if (hasModifier(chord.modifiers, HotkeyModifier::Control)) {
        appendPart("Ctrl");
    }
    if (hasModifier(chord.modifiers, HotkeyModifier::Shift)) {
        appendPart("Shift");
    }
    if (hasModifier(chord.modifiers, HotkeyModifier::Alt)) {
        appendPart("Alt");
    }
    if (hasModifier(chord.modifiers, HotkeyModifier::Win)) {
        appendPart("Win");
    }
    const std::string key = formatKeyName(chord.virtualKey);
    if (!key.empty()) {
        appendPart(key);
    }
    return out;
}

HotkeyManager::HotkeyManager(std::shared_ptr<IHotkeyBackend> backend)
    : backend_(std::move(backend)) {}

HotkeyManager::~HotkeyManager() {
    unbindGlobalHotkey();
}

Result<void> HotkeyManager::bindGlobalHotkey(
    std::string_view hotkeySpec,
    HotkeyTriggeredCallback onTriggered) {
    if (!backend_) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Hotkey backend is not configured.",
            .win32Error = 0,
            .context = "HotkeyManager::bindGlobalHotkey",
        });
    }
    if (!onTriggered) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Hotkey trigger callback must not be null.",
            .win32Error = 0,
            .context = "HotkeyManager::bindGlobalHotkey",
        });
    }

    auto parsed = parseHotkeyString(hotkeySpec);
    if (!parsed) {
        return Result<void>::err(parsed.error());
    }

    const HotkeyChord nextChord = parsed.value();
    const std::string canonicalSpec = formatHotkeyChord(nextChord);

    std::lock_guard<std::mutex> lock(mutex_);
    const bool hadPrevious = bound_;
    const HotkeyChord prevChord = activeChord_;
    const HotkeyTriggeredCallback prevCallback = activeCallback_;

    if (hadPrevious) {
        backend_->unregisterGlobalHotkey();
    }

    auto regRes = backend_->registerGlobalHotkey(nextChord, onTriggered);
    if (!regRes) {
        // Restore previous working hotkey on conflict/failure.
        if (hadPrevious && prevCallback) {
            if (auto restoreRes = backend_->registerGlobalHotkey(prevChord, prevCallback); !restoreRes) {
                bound_ = false;
                activeSpec_.clear();
                activeCallback_ = nullptr;
            }
        } else {
            bound_ = false;
            activeSpec_.clear();
            activeCallback_ = nullptr;
        }
        return regRes;
    }

    bound_ = true;
    activeChord_ = nextChord;
    activeSpec_ = canonicalSpec;
    activeCallback_ = std::move(onTriggered);
    return Result<void>::ok();
}

void HotkeyManager::unbindGlobalHotkey() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (backend_) {
        backend_->unregisterGlobalHotkey();
    }
    bound_ = false;
    activeSpec_.clear();
    activeCallback_ = nullptr;
}

bool HotkeyManager::isGlobalHotkeyBound() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bound_ && backend_ && backend_->isRegistered();
}

std::string HotkeyManager::activeGlobalHotkey() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeSpec_;
}

} // namespace lcc::launcher
