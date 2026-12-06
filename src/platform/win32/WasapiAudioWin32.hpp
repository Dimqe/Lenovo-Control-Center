#pragma once

#include "AutomationInterfaces.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace lcc::platform::win32 {

/// Layer 4 Public Windows Core Audio / WASAPI adapter (RS-09 VERIFIED DECIDED).
///
/// Uses STRICTLY documented public Windows 11 SDK APIs under Standard User (`asInvoker`):
/// - `IMMDeviceEnumerator` (`mmdeviceapi.h`)
/// - `IAudioEndpointVolume` (`endpointvolume.h`)
/// - `IMMNotificationClient` (`mmdeviceapi.h`)
///
/// Undocumented `IPolicyConfig` default audio device switching is explicitly excluded in v1.0.
/// All calls perform COM I/O and MUST NOT be invoked on the UI thread.
class WasapiAudioWin32 final : public automation::IAudioAdapter {
public:
    WasapiAudioWin32();
    ~WasapiAudioWin32() override;

    WasapiAudioWin32(const WasapiAudioWin32&) = delete;
    WasapiAudioWin32& operator=(const WasapiAudioWin32&) = delete;

    [[nodiscard]] Result<std::vector<automation::AudioEndpointInfo>> listActiveEndpoints(
        automation::AudioDataFlow flow) const override;

    [[nodiscard]] Result<automation::AudioEndpointState> readEndpointState(
        std::string_view deviceId,
        automation::AudioDataFlow flow = automation::AudioDataFlow::Render,
        automation::AudioEndpointRole role = automation::AudioEndpointRole::Console) const override;

    [[nodiscard]] Result<automation::AudioEndpointState> applyEndpointState(
        std::string_view deviceId,
        automation::AudioDataFlow flow,
        automation::AudioEndpointRole role,
        std::optional<float> targetVolumeScalar,
        std::optional<bool> targetMuted) override;

    [[nodiscard]] Result<uint64_t> subscribeDeviceNotifications(
        automation::AudioDeviceNotificationCallback callback) override;

    void unsubscribeDeviceNotifications(uint64_t subscriptionId) override;

    /// Releases any active COM notification client registration. Idempotent.
    void shutdown();

private:
    struct NotificationState;
    class AudioNotificationClient;
    std::shared_ptr<NotificationState> notifState_;
};

} // namespace lcc::platform::win32
