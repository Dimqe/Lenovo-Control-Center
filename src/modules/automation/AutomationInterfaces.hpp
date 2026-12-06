#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::automation {

// ============================================================================
// Power Plan Adapter (Layer 4: PowerPlanWin32 -> PowrProf.dll, asInvoker)
// ============================================================================

struct PowerPlanInfo {
    std::string guid; // Canonical lowercase "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}"
    std::string friendlyName;
    bool isActive{false};
};

class IPowerPlanAdapter {
public:
    virtual ~IPowerPlanAdapter() = default;

    [[nodiscard]] virtual Result<std::vector<PowerPlanInfo>> listPowerPlans() const = 0;
    [[nodiscard]] virtual Result<std::string> activePowerPlanGuid() const = 0;
    [[nodiscard]] virtual Result<void> setActivePowerPlan(std::string_view guid) = 0;
};

// ============================================================================
// Public Core Audio / WASAPI Adapter (RS-09 VERIFIED DECIDED)
// Strictly IMMDeviceEnumerator + IAudioEndpointVolume + IMMNotificationClient.
// Undocumented IPolicyConfig default device switching is explicitly excluded.
// ============================================================================

enum class AudioDataFlow { Render, Capture };
enum class AudioEndpointRole { Console, Multimedia, Communications };

struct AudioEndpointInfo {
    std::string deviceId;     // Stable WASAPI endpoint ID (UTF-8)
    std::string friendlyName; // PKEY_Device_FriendlyName (UTF-8)
    AudioDataFlow flow{AudioDataFlow::Render};
    bool isActive{true};
    bool isDefaultConsole{false};
    bool isDefaultMultimedia{false};
    bool isDefaultCommunications{false};
};

struct AudioEndpointState {
    std::string deviceId;
    std::string friendlyName;
    float volumeScalar{0.0f}; // [0.0f, 1.0f]
    bool muted{false};
    bool isActive{true};
};

enum class AudioDeviceEventKind {
    DefaultChanged,
    StateChanged,
    Added,
    Removed
};

struct AudioDeviceNotification {
    AudioDeviceEventKind kind{AudioDeviceEventKind::StateChanged};
    std::string deviceId;
    AudioDataFlow flow{AudioDataFlow::Render};
    AudioEndpointRole role{AudioEndpointRole::Console};
    bool active{true};
};

using AudioDeviceNotificationCallback = std::function<void(const AudioDeviceNotification&)>;

class IAudioAdapter {
public:
    virtual ~IAudioAdapter() = default;

    [[nodiscard]] virtual Result<std::vector<AudioEndpointInfo>> listActiveEndpoints(
        AudioDataFlow flow) const = 0;

    /// Reads current volume/mute state. If `deviceId` is empty, resolves the default endpoint
    /// for `(flow, role)` via IMMDeviceEnumerator::GetDefaultAudioEndpoint.
    [[nodiscard]] virtual Result<AudioEndpointState> readEndpointState(
        std::string_view deviceId,
        AudioDataFlow flow = AudioDataFlow::Render,
        AudioEndpointRole role = AudioEndpointRole::Console) const = 0;

    /// Applies master scalar volume ([0.0f..1.0f]) and/or mute state via IAudioEndpointVolume
    /// and returns the actual post-apply state read back from the endpoint (for VerifyFirst).
    [[nodiscard]] virtual Result<AudioEndpointState> applyEndpointState(
        std::string_view deviceId,
        AudioDataFlow flow,
        AudioEndpointRole role,
        std::optional<float> targetVolumeScalar,
        std::optional<bool> targetMuted) = 0;

    [[nodiscard]] virtual Result<uint64_t> subscribeDeviceNotifications(
        AudioDeviceNotificationCallback callback) = 0;

    virtual void unsubscribeDeviceNotifications(uint64_t subscriptionId) = 0;
};

// ============================================================================
// Opt-In Keyboard Macro Sender (Layer 4: MacroSenderWin32 -> SendInput)
// ============================================================================

enum class MacroStepKind { KeyDown, KeyUp, KeyTap, DelayMs };

struct MacroStep {
    MacroStepKind kind{MacroStepKind::KeyTap};
    uint16_t virtualKey{0}; // Win32 VK_* code (allowlisted non-system keys)
    uint32_t delayMs{0};    // Bounded per-step delay for DelayMs
};

class IMacroSender {
public:
    virtual ~IMacroSender() = default;

    [[nodiscard]] virtual Result<void> sendMacro(
        const std::vector<MacroStep>& steps,
        std::stop_token stopToken) = 0;
};

// ============================================================================
// PowerShell Job Runner (Layer 4: PowerShellJobRunner -> Win32 Job Object)
// ============================================================================

enum class ScriptOutputStream { Stdout, Stderr };

using ScriptOutputCallback = std::function<void(ScriptOutputStream stream, std::string_view utf8Chunk)>;

struct ScriptRunRequest {
    std::string scriptContent;    // UTF-8 PowerShell script body
    std::string workingDirectory; // Optional canonical directory
    uint32_t timeoutMs{30000};
    bool preferPwsh{true};
    ScriptOutputCallback onOutput;
};

struct ScriptRunResult {
    int32_t exitCode{0};
    bool timedOut{false};
    bool cancelled{false};
    bool outputTruncated{false};
    std::string stdoutText;
    std::string stderrText;
};

class IScriptJobRunner {
public:
    virtual ~IScriptJobRunner() = default;

    [[nodiscard]] virtual Result<ScriptRunResult> runScript(
        const ScriptRunRequest& request,
        std::stop_token stopToken) = 0;
};

// ============================================================================
// Safe Application Launcher & Power Source Monitor Interfaces
// ============================================================================

class IAutomationAppLauncher {
public:
    virtual ~IAutomationAppLauncher() = default;

    [[nodiscard]] virtual Result<void> launchExecutable(
        std::string_view executablePath,
        std::string_view arguments) = 0;
};

enum class PowerLineState { Unknown, Battery, AcPluggedIn };

class IPowerSourceMonitor {
public:
    virtual ~IPowerSourceMonitor() = default;

    [[nodiscard]] virtual Result<PowerLineState> readPowerLineState() const = 0;
};

} // namespace lcc::automation
