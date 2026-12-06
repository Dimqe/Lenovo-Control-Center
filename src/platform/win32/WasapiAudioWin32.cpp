#include "WasapiAudioWin32.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audioclient.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

class ComInitGuard final {
public:
    ComInitGuard() noexcept {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == S_OK || hr == S_FALSE) {
            shouldUninit_ = true;
            ok_ = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            // Calling thread already initialized COM in STA; safe to use COM without uninitializing it.
            shouldUninit_ = false;
            ok_ = true;
        } else {
            ok_ = false;
            hr_ = hr;
        }
    }

    ~ComInitGuard() noexcept {
        if (shouldUninit_) {
            CoUninitialize();
        }
    }

    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] HRESULT hr() const noexcept { return hr_; }

private:
    bool ok_{false};
    bool shouldUninit_{false};
    HRESULT hr_{S_OK};
};

template <typename T>
struct ComPtr final {
    T* ptr{nullptr};

    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : ptr(std::exchange(other.ptr, nullptr)) {}
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr = std::exchange(other.ptr, nullptr);
        }
        return *this;
    }

    void reset(T* p = nullptr) noexcept {
        if (ptr) {
            ptr->Release();
        }
        ptr = p;
    }

    T* operator->() const noexcept { return ptr; }
    explicit operator bool() const noexcept { return ptr != nullptr; }
    T** put() noexcept {
        reset();
        return &ptr;
    }
};

std::string wideToUtf8(const wchar_t* wstr) {
    if (!wstr || *wstr == L'\0') {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

EDataFlow toWin32Flow(automation::AudioDataFlow flow) noexcept {
    return (flow == automation::AudioDataFlow::Capture) ? eCapture : eRender;
}

ERole toWin32Role(automation::AudioEndpointRole role) noexcept {
    switch (role) {
        case automation::AudioEndpointRole::Console: return eConsole;
        case automation::AudioEndpointRole::Multimedia: return eMultimedia;
        case automation::AudioEndpointRole::Communications: return eCommunications;
    }
    return eConsole;
}

automation::AudioDataFlow fromWin32Flow(EDataFlow flow) noexcept {
    return (flow == eCapture) ? automation::AudioDataFlow::Capture : automation::AudioDataFlow::Render;
}

automation::AudioEndpointRole fromWin32Role(ERole role) noexcept {
    switch (role) {
        case eMultimedia: return automation::AudioEndpointRole::Multimedia;
        case eCommunications: return automation::AudioEndpointRole::Communications;
        case eConsole:
        default: return automation::AudioEndpointRole::Console;
    }
}

std::string readDeviceId(IMMDevice* dev) {
    LPWSTR raw = nullptr;
    if (FAILED(dev->GetId(&raw)) || !raw) {
        return {};
    }
    std::string id = wideToUtf8(raw);
    CoTaskMemFree(raw);
    return id;
}

std::string readFriendlyName(IMMDevice* dev) {
    ComPtr<IPropertyStore> props;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, props.put())) || !props) {
        return {};
    }
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::string name;
    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
        name = wideToUtf8(pv.pwszVal);
    }
    PropVariantClear(&pv);
    return name;
}

std::string defaultDeviceIdFor(IMMDeviceEnumerator* enumerator, EDataFlow flow, ERole role) {
    ComPtr<IMMDevice> dev;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(flow, role, dev.put())) || !dev) {
        return {};
    }
    return readDeviceId(dev.ptr);
}

Error mapAudioHresult(HRESULT hr, const char* msg, const char* ctx) {
    ErrorCode code = ErrorCode::SystemApiFailed;
    if (hr == E_NOTFOUND || hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) {
        code = ErrorCode::NotFound;
    } else if (hr == E_ACCESSDENIED) {
        code = ErrorCode::AccessDenied;
    } else if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
        code = ErrorCode::StaleTarget;
    }
    return Error{
        .code = code,
        .message = msg,
        .win32Error = static_cast<uint32_t>(hr),
        .context = ctx,
    };
}

Result<ComPtr<IMMDevice>> resolveEndpoint(
    IMMDeviceEnumerator* enumerator,
    std::string_view deviceId,
    automation::AudioDataFlow flow,
    automation::AudioEndpointRole role,
    const char* ctx) {
    ComPtr<IMMDevice> dev;
    HRESULT hr = S_OK;
    if (deviceId.empty()) {
        hr = enumerator->GetDefaultAudioEndpoint(toWin32Flow(flow), toWin32Role(role), dev.put());
    } else {
        const std::wstring wId = utf8ToWide(deviceId);
        hr = enumerator->GetDevice(wId.c_str(), dev.put());
    }
    if (FAILED(hr) || !dev) {
        return Result<ComPtr<IMMDevice>>::err(mapAudioHresult(hr, "Failed to resolve audio endpoint.", ctx));
    }
    return Result<ComPtr<IMMDevice>>::ok(std::move(dev));
}

} // namespace

// ============================================================================
// IMMNotificationClient implementation (monitors default/state/add/remove)
// ============================================================================

struct WasapiAudioWin32::NotificationState final {
    mutable std::mutex mutex;
    uint64_t nextId{1};
    std::unordered_map<uint64_t, automation::AudioDeviceNotificationCallback> callbacks;
    IMMDeviceEnumerator* enumerator{nullptr};
    IMMNotificationClient* client{nullptr};
    bool comRegistered{false};

    void dispatch(const automation::AudioDeviceNotification& note) {
        std::vector<automation::AudioDeviceNotificationCallback> copy;
        {
            std::lock_guard<std::mutex> lock(mutex);
            copy.reserve(callbacks.size());
            for (const auto& [id, cb] : callbacks) {
                if (cb) {
                    copy.push_back(cb);
                }
            }
        }
        for (const auto& cb : copy) {
            cb(note);
        }
    }
};

class WasapiAudioWin32::AudioNotificationClient final : public IMMNotificationClient {
public:
    explicit AudioNotificationClient(std::weak_ptr<WasapiAudioWin32::NotificationState> state)
        : state_(std::move(state)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(refCount_.fetch_add(1u, std::memory_order_relaxed) + 1u);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const uint32_t next = refCount_.fetch_sub(1u, std::memory_order_acq_rel) - 1u;
        if (next == 0u) {
            delete this;
            return 0u;
        }
        return static_cast<ULONG>(next);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IMMNotificationClient)) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR pwstrDeviceId, DWORD dwNewState) override {
        if (auto st = state_.lock()) {
            st->dispatch(automation::AudioDeviceNotification{
                .kind = automation::AudioDeviceEventKind::StateChanged,
                .deviceId = wideToUtf8(pwstrDeviceId),
                .flow = automation::AudioDataFlow::Render,
                .role = automation::AudioEndpointRole::Console,
                .active = (dwNewState == DEVICE_STATE_ACTIVE),
            });
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR pwstrDeviceId) override {
        if (auto st = state_.lock()) {
            st->dispatch(automation::AudioDeviceNotification{
                .kind = automation::AudioDeviceEventKind::Added,
                .deviceId = wideToUtf8(pwstrDeviceId),
                .flow = automation::AudioDataFlow::Render,
                .role = automation::AudioEndpointRole::Console,
                .active = true,
            });
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR pwstrDeviceId) override {
        if (auto st = state_.lock()) {
            st->dispatch(automation::AudioDeviceNotification{
                .kind = automation::AudioDeviceEventKind::Removed,
                .deviceId = wideToUtf8(pwstrDeviceId),
                .flow = automation::AudioDataFlow::Render,
                .role = automation::AudioEndpointRole::Console,
                .active = false,
            });
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(
        EDataFlow flow,
        ERole role,
        LPCWSTR pwstrDefaultDeviceId) override {
        if (auto st = state_.lock()) {
            st->dispatch(automation::AudioDeviceNotification{
                .kind = automation::AudioDeviceEventKind::DefaultChanged,
                .deviceId = wideToUtf8(pwstrDefaultDeviceId),
                .flow = fromWin32Flow(flow),
                .role = fromWin32Role(role),
                .active = (pwstrDefaultDeviceId != nullptr),
            });
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }

private:
    std::atomic<uint32_t> refCount_{1};
    std::weak_ptr<WasapiAudioWin32::NotificationState> state_;
};

WasapiAudioWin32::WasapiAudioWin32()
    : notifState_(std::make_shared<NotificationState>()) {}

WasapiAudioWin32::~WasapiAudioWin32() {
    shutdown();
}

void WasapiAudioWin32::shutdown() {
    if (!notifState_) {
        return;
    }
    IMMDeviceEnumerator* enumToRelease = nullptr;
    IMMNotificationClient* clientToRelease = nullptr;
    bool wasRegistered = false;
    {
        std::lock_guard<std::mutex> lock(notifState_->mutex);
        notifState_->callbacks.clear();
        enumToRelease = std::exchange(notifState_->enumerator, nullptr);
        clientToRelease = std::exchange(notifState_->client, nullptr);
        wasRegistered = std::exchange(notifState_->comRegistered, false);
    }
    if (enumToRelease && clientToRelease && wasRegistered) {
        ComInitGuard com;
        (void)enumToRelease->UnregisterEndpointNotificationCallback(clientToRelease);
    }
    if (clientToRelease) {
        clientToRelease->Release();
    }
    if (enumToRelease) {
        enumToRelease->Release();
    }
}

Result<std::vector<automation::AudioEndpointInfo>> WasapiAudioWin32::listActiveEndpoints(
    automation::AudioDataFlow flow) const {
    ComInitGuard com;
    if (!com.ok()) {
        return Result<std::vector<automation::AudioEndpointInfo>>::err(
            mapAudioHresult(com.hr(), "CoInitializeEx failed for WASAPI.", "WasapiAudioWin32::listActiveEndpoints"));
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator),
        reinterpret_cast<void**>(enumerator.put()));
    if (FAILED(hr) || !enumerator) {
        return Result<std::vector<automation::AudioEndpointInfo>>::err(
            mapAudioHresult(hr, "Failed to create MMDeviceEnumerator.", "WasapiAudioWin32::listActiveEndpoints"));
    }

    const EDataFlow winFlow = toWin32Flow(flow);
    const std::string defConsole = defaultDeviceIdFor(enumerator.ptr, winFlow, eConsole);
    const std::string defMedia = defaultDeviceIdFor(enumerator.ptr, winFlow, eMultimedia);
    const std::string defComm = defaultDeviceIdFor(enumerator.ptr, winFlow, eCommunications);

    ComPtr<IMMDeviceCollection> coll;
    hr = enumerator->EnumAudioEndpoints(winFlow, DEVICE_STATE_ACTIVE, coll.put());
    if (FAILED(hr) || !coll) {
        return Result<std::vector<automation::AudioEndpointInfo>>::err(
            mapAudioHresult(hr, "EnumAudioEndpoints failed.", "WasapiAudioWin32::listActiveEndpoints"));
    }

    UINT count = 0;
    hr = coll->GetCount(&count);
    if (FAILED(hr)) {
        return Result<std::vector<automation::AudioEndpointInfo>>::err(
            mapAudioHresult(hr, "IMMDeviceCollection::GetCount failed.", "WasapiAudioWin32::listActiveEndpoints"));
    }

    std::vector<automation::AudioEndpointInfo> out;
    out.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(coll->Item(i, dev.put())) || !dev) {
            continue;
        }
        automation::AudioEndpointInfo info;
        info.deviceId = readDeviceId(dev.ptr);
        info.friendlyName = readFriendlyName(dev.ptr);
        if (info.friendlyName.empty()) {
            info.friendlyName = info.deviceId;
        }
        info.flow = flow;
        info.isActive = true;
        info.isDefaultConsole = (!defConsole.empty() && info.deviceId == defConsole);
        info.isDefaultMultimedia = (!defMedia.empty() && info.deviceId == defMedia);
        info.isDefaultCommunications = (!defComm.empty() && info.deviceId == defComm);
        out.push_back(std::move(info));
    }

    return Result<std::vector<automation::AudioEndpointInfo>>::ok(std::move(out));
}

Result<automation::AudioEndpointState> WasapiAudioWin32::readEndpointState(
    std::string_view deviceId,
    automation::AudioDataFlow flow,
    automation::AudioEndpointRole role) const {
    ComInitGuard com;
    if (!com.ok()) {
        return Result<automation::AudioEndpointState>::err(
            mapAudioHresult(com.hr(), "CoInitializeEx failed for WASAPI.", "WasapiAudioWin32::readEndpointState"));
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator),
        reinterpret_cast<void**>(enumerator.put()));
    if (FAILED(hr) || !enumerator) {
        return Result<automation::AudioEndpointState>::err(
            mapAudioHresult(hr, "Failed to create MMDeviceEnumerator.", "WasapiAudioWin32::readEndpointState"));
    }

    auto devRes = resolveEndpoint(enumerator.ptr, deviceId, flow, role, "WasapiAudioWin32::readEndpointState");
    if (!devRes) {
        return Result<automation::AudioEndpointState>::err(devRes.error());
    }
    ComPtr<IMMDevice> dev = std::move(devRes.value());

    DWORD stateFlags = 0;
    (void)dev->GetState(&stateFlags);

    automation::AudioEndpointState out;
    out.deviceId = readDeviceId(dev.ptr);
    out.friendlyName = readFriendlyName(dev.ptr);
    out.isActive = (stateFlags == DEVICE_STATE_ACTIVE);
    if (!out.isActive) {
        return Result<automation::AudioEndpointState>::ok(std::move(out));
    }

    ComPtr<IAudioEndpointVolume> epVol;
    hr = dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(epVol.put()));
    if (FAILED(hr) || !epVol) {
        return Result<automation::AudioEndpointState>::err(
            mapAudioHresult(hr, "Failed to activate IAudioEndpointVolume.", "WasapiAudioWin32::readEndpointState"));
    }

    float scalar = 0.0f;
    BOOL muted = FALSE;
    hr = epVol->GetMasterVolumeLevelScalar(&scalar);
    if (FAILED(hr)) {
        return Result<automation::AudioEndpointState>::err(
            mapAudioHresult(hr, "GetMasterVolumeLevelScalar failed.", "WasapiAudioWin32::readEndpointState"));
    }
    hr = epVol->GetMute(&muted);
    if (FAILED(hr)) {
        return Result<automation::AudioEndpointState>::err(
            mapAudioHresult(hr, "GetMute failed.", "WasapiAudioWin32::readEndpointState"));
    }

    out.volumeScalar = std::clamp(scalar, 0.0f, 1.0f);
    out.muted = (muted != FALSE);
    return Result<automation::AudioEndpointState>::ok(std::move(out));
}

Result<automation::AudioEndpointState> WasapiAudioWin32::applyEndpointState(
    std::string_view deviceId,
    automation::AudioDataFlow flow,
    automation::AudioEndpointRole role,
    std::optional<float> targetVolumeScalar,
    std::optional<bool> targetMuted) {
    ComInitGuard com;
    if (!com.ok()) {
        return Result<automation::AudioEndpointState>::err(
            mapAudioHresult(com.hr(), "CoInitializeEx failed for WASAPI.", "WasapiAudioWin32::applyEndpointState"));
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator),
        reinterpret_cast<void**>(enumerator.put()));
    if (FAILED(hr) || !enumerator) {
        return Result<automation::AudioEndpointState>::err(
            mapAudioHresult(hr, "Failed to create MMDeviceEnumerator.", "WasapiAudioWin32::applyEndpointState"));
    }

    auto devRes = resolveEndpoint(enumerator.ptr, deviceId, flow, role, "WasapiAudioWin32::applyEndpointState");
    if (!devRes) {
        return Result<automation::AudioEndpointState>::err(devRes.error());
    }
    ComPtr<IMMDevice> dev = std::move(devRes.value());

    DWORD stateFlags = 0;
    if (FAILED(dev->GetState(&stateFlags)) || stateFlags != DEVICE_STATE_ACTIVE) {
        return Result<automation::AudioEndpointState>::err(Error{
            .code = ErrorCode::StaleTarget,
            .message = "Audio endpoint is inactive or unplugged.",
            .win32Error = 0,
            .context = "WasapiAudioWin32::applyEndpointState",
        });
    }

    ComPtr<IAudioEndpointVolume> epVol;
    hr = dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(epVol.put()));
    if (FAILED(hr) || !epVol) {
        return Result<automation::AudioEndpointState>::err(
            mapAudioHresult(hr, "Failed to activate IAudioEndpointVolume.", "WasapiAudioWin32::applyEndpointState"));
    }

    if (targetVolumeScalar.has_value()) {
        const float clamped = std::clamp(*targetVolumeScalar, 0.0f, 1.0f);
        hr = epVol->SetMasterVolumeLevelScalar(clamped, nullptr);
        if (FAILED(hr)) {
            return Result<automation::AudioEndpointState>::err(
                mapAudioHresult(hr, "SetMasterVolumeLevelScalar failed.", "WasapiAudioWin32::applyEndpointState"));
        }
    }

    if (targetMuted.has_value()) {
        hr = epVol->SetMute(*targetMuted ? TRUE : FALSE, nullptr);
        if (FAILED(hr)) {
            return Result<automation::AudioEndpointState>::err(
                mapAudioHresult(hr, "SetMute failed.", "WasapiAudioWin32::applyEndpointState"));
        }
    }

    float readBackScalar = 0.0f;
    BOOL readBackMuted = FALSE;
    (void)epVol->GetMasterVolumeLevelScalar(&readBackScalar);
    (void)epVol->GetMute(&readBackMuted);

    automation::AudioEndpointState out;
    out.deviceId = readDeviceId(dev.ptr);
    out.friendlyName = readFriendlyName(dev.ptr);
    out.volumeScalar = std::clamp(readBackScalar, 0.0f, 1.0f);
    out.muted = (readBackMuted != FALSE);
    out.isActive = true;
    return Result<automation::AudioEndpointState>::ok(std::move(out));
}

Result<uint64_t> WasapiAudioWin32::subscribeDeviceNotifications(
    automation::AudioDeviceNotificationCallback callback) {
    if (!callback) {
        return Result<uint64_t>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Notification callback must not be empty.",
            .win32Error = 0,
            .context = "WasapiAudioWin32::subscribeDeviceNotifications",
        });
    }

    std::lock_guard<std::mutex> lock(notifState_->mutex);
    if (!notifState_->comRegistered) {
        ComInitGuard com;
        if (!com.ok()) {
            return Result<uint64_t>::err(
                mapAudioHresult(com.hr(), "CoInitializeEx failed for IMMNotificationClient.", "WasapiAudioWin32::subscribeDeviceNotifications"));
        }

        IMMDeviceEnumerator* enumerator = nullptr;
        HRESULT hr = CoCreateInstance(
            __uuidof(MMDeviceEnumerator),
            nullptr,
            CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator),
            reinterpret_cast<void**>(&enumerator));
        if (FAILED(hr) || !enumerator) {
            return Result<uint64_t>::err(
                mapAudioHresult(hr, "Failed to create MMDeviceEnumerator for notifications.", "WasapiAudioWin32::subscribeDeviceNotifications"));
        }

        auto* client = new AudioNotificationClient(notifState_);
        hr = enumerator->RegisterEndpointNotificationCallback(client);
        if (FAILED(hr)) {
            client->Release();
            enumerator->Release();
            return Result<uint64_t>::err(
                mapAudioHresult(hr, "RegisterEndpointNotificationCallback failed.", "WasapiAudioWin32::subscribeDeviceNotifications"));
        }

        notifState_->enumerator = enumerator;
        notifState_->client = client;
        notifState_->comRegistered = true;
    }

    const uint64_t id = notifState_->nextId++;
    notifState_->callbacks.emplace(id, std::move(callback));
    return Result<uint64_t>::ok(id);
}

void WasapiAudioWin32::unsubscribeDeviceNotifications(uint64_t subscriptionId) {
    if (!notifState_) {
        return;
    }
    std::lock_guard<std::mutex> lock(notifState_->mutex);
    notifState_->callbacks.erase(subscriptionId);
}

} // namespace lcc::platform::win32
