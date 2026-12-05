#include "SensorBridgeProvider.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

constexpr const char* kSnapshotRequestJson = R"({"op":"snapshot","version":1})";
constexpr double kUnavailableValue = std::numeric_limits<double>::quiet_NaN();

[[nodiscard]] int64_t nowMonotonicNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

[[nodiscard]] int64_t nowUtcMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

[[nodiscard]] std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    (void)MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

[[nodiscard]] SensorCategory parseCategory(std::string_view cat) noexcept {
    if (cat == "cpu") return SensorCategory::Cpu;
    if (cat == "gpu") return SensorCategory::Gpu;
    if (cat == "memory") return SensorCategory::Memory;
    if (cat == "storage") return SensorCategory::Storage;
    if (cat == "fan") return SensorCategory::Fan;
    if (cat == "motherboard") return SensorCategory::Motherboard;
    if (cat == "power") return SensorCategory::Power;
    return SensorCategory::System;
}

[[nodiscard]] bool isValidSensorId(std::string_view id) noexcept {
    if (id.empty() || id.size() > 128) {
        return false;
    }
    for (char c : id) {
        const bool ok = (c >= 'a' && c <= 'z')
            || (c >= 'A' && c <= 'Z')
            || (c >= '0' && c <= '9')
            || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool writeAllWithTimeout(
    HANDLE pipe,
    const uint8_t* data,
    size_t len,
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) {
    size_t offset = 0;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (offset < len) {
        if (stopToken.stop_requested()) {
            return false;
        }
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (ov.hEvent == nullptr) {
            return false;
        }

        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(len - offset);
        const BOOL ok = WriteFile(pipe, data + offset, chunk, &written, &ov);
        if (!ok) {
            if (GetLastError() != ERROR_IO_PENDING) {
                CloseHandle(ov.hEvent);
                return false;
            }
            const auto now = std::chrono::steady_clock::now();
            const DWORD waitMs = (now < deadline)
                ? static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count())
                : 0u;
            const DWORD waitRes = WaitForSingleObject(ov.hEvent, waitMs);
            if (waitRes != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &ov);
                CloseHandle(ov.hEvent);
                return false;
            }
            if (!GetOverlappedResult(pipe, &ov, &written, FALSE)) {
                CloseHandle(ov.hEvent);
                return false;
            }
        }
        CloseHandle(ov.hEvent);
        if (written == 0) {
            return false;
        }
        offset += written;
    }
    return true;
}

[[nodiscard]] bool readAllWithTimeout(
    HANDLE pipe,
    uint8_t* data,
    size_t len,
    std::chrono::milliseconds timeout,
    std::stop_token stopToken,
    bool& timedOutOut) {
    timedOutOut = false;
    size_t offset = 0;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (offset < len) {
        if (stopToken.stop_requested()) {
            return false;
        }
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (ov.hEvent == nullptr) {
            return false;
        }

        DWORD bytesRead = 0;
        const DWORD chunk = static_cast<DWORD>(len - offset);
        const BOOL ok = ReadFile(pipe, data + offset, chunk, &bytesRead, &ov);
        if (!ok) {
            if (GetLastError() != ERROR_IO_PENDING) {
                CloseHandle(ov.hEvent);
                return false;
            }
            const auto now = std::chrono::steady_clock::now();
            const DWORD waitMs = (now < deadline)
                ? static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count())
                : 0u;
            const DWORD waitRes = WaitForSingleObject(ov.hEvent, waitMs);
            if (waitRes == WAIT_TIMEOUT) {
                timedOutOut = true;
                CancelIoEx(pipe, &ov);
                CloseHandle(ov.hEvent);
                return false;
            }
            if (waitRes != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &ov);
                CloseHandle(ov.hEvent);
                return false;
            }
            if (!GetOverlappedResult(pipe, &ov, &bytesRead, FALSE)) {
                CloseHandle(ov.hEvent);
                return false;
            }
        }
        CloseHandle(ov.hEvent);
        if (bytesRead == 0) {
            return false;
        }
        offset += bytesRead;
    }
    return true;
}

[[nodiscard]] Result<std::string> queryNamedPipe(
    const std::string& pipeName,
    std::string_view requestJson,
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<std::string>::err(Error{
            ErrorCode::Cancelled, "Sensor bridge query cancelled.", 0, "stop_token"});
    }

    const std::wstring wPipe = utf8ToWide(pipeName);
    if (!WaitNamedPipeW(wPipe.c_str(), static_cast<DWORD>(timeout.count()))) {
        const DWORD err = GetLastError();
        return Result<std::string>::err(Error{
            (err == ERROR_FILE_NOT_FOUND) ? ErrorCode::UnsupportedHardware : ErrorCode::IpcConnectionFailed,
            "LegionSensorBridge service is not running.",
            static_cast<uint32_t>(err),
            "WaitNamedPipeW failed"});
    }

    HANDLE pipe = CreateFileW(
        wPipe.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
        nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return Result<std::string>::err(Error{
            ErrorCode::IpcConnectionFailed,
            "Failed to connect to LegionSensorBridge pipe.",
            static_cast<uint32_t>(err),
            "CreateFileW failed"});
    }

    struct HandleGuard {
        HANDLE h{INVALID_HANDLE_VALUE};
        ~HandleGuard() {
            if (h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
            }
        }
    } guard{pipe};

    const uint32_t reqLen = static_cast<uint32_t>(requestJson.size());
    std::vector<uint8_t> outBuf(4 + reqLen);
    std::memcpy(outBuf.data(), &reqLen, 4);
    std::memcpy(outBuf.data() + 4, requestJson.data(), reqLen);

    if (!writeAllWithTimeout(pipe, outBuf.data(), outBuf.size(), timeout, stopToken)) {
        return Result<std::string>::err(Error{
            stopToken.stop_requested() ? ErrorCode::Cancelled : ErrorCode::IpcConnectionFailed,
            "Failed to send snapshot request to LegionSensorBridge.",
            static_cast<uint32_t>(GetLastError()),
            "writeAllWithTimeout failed"});
    }

    uint32_t respLen = 0;
    bool timedOut = false;
    if (!readAllWithTimeout(
            pipe, reinterpret_cast<uint8_t*>(&respLen), 4, timeout, stopToken, timedOut)) {
        return Result<std::string>::err(Error{
            timedOut ? ErrorCode::ProviderTimeout
                     : (stopToken.stop_requested() ? ErrorCode::Cancelled : ErrorCode::IpcConnectionFailed),
            timedOut ? "LegionSensorBridge timed out." : "LegionSensorBridge disconnected unexpectedly.",
            static_cast<uint32_t>(GetLastError()),
            "read frame length failed"});
    }

    if (respLen == 0 || respLen > SensorBridgeConfig::kMaxFrameBytes) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "LegionSensorBridge returned invalid frame size.",
            respLen,
            "Frame size exceeds 256 KiB ceiling or is zero"});
    }

    std::string payload(respLen, '\0');
    if (!readAllWithTimeout(
            pipe, reinterpret_cast<uint8_t*>(payload.data()), respLen, timeout, stopToken, timedOut)) {
        return Result<std::string>::err(Error{
            timedOut ? ErrorCode::ProviderTimeout
                     : (stopToken.stop_requested() ? ErrorCode::Cancelled : ErrorCode::IpcConnectionFailed),
            timedOut ? "LegionSensorBridge timed out reading payload." : "LegionSensorBridge disconnected mid-frame.",
            static_cast<uint32_t>(GetLastError()),
            "read frame body failed"});
    }

    return Result<std::string>::ok(std::move(payload));
}

} // namespace

struct SensorBridgeProvider::Impl {
    explicit Impl(SensorBridgeConfig cfg)
        : config(std::move(cfg)) {}

    SensorBridgeConfig config;
    mutable std::mutex mutex;
};

SensorBridgeProvider::SensorBridgeProvider(SensorBridgeConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

SensorBridgeProvider::~SensorBridgeProvider() = default;

std::string SensorBridgeProvider::id() const {
    return "sensor.bridge";
}

PrivilegeTier SensorBridgeProvider::tier() const {
    return PrivilegeTier::OptionalSensorBridge;
}

bool SensorBridgeProvider::isAvailable() const {
    std::scoped_lock lock(impl_->mutex);
    if (impl_->config.customAvailabilityProbe) {
        return impl_->config.customAvailabilityProbe();
    }
    const std::wstring wPipe = utf8ToWide(impl_->config.pipeName);
    return WaitNamedPipeW(wPipe.c_str(), 1) != FALSE;
}

SensorBridgeOptInInfo SensorBridgeProvider::optInInfo() {
    return SensorBridgeOptInInfo{};
}

Result<std::pair<std::vector<SensorDescriptor>, std::vector<SensorSample>>>
SensorBridgeProvider::parseSnapshotPayload(std::string_view payloadJson) {
    if (payloadJson.empty() || payloadJson.size() > SensorBridgeConfig::kMaxFrameBytes) {
        return Result<std::pair<std::vector<SensorDescriptor>, std::vector<SensorSample>>>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "Sensor bridge payload size is out of bounds.",
            static_cast<uint32_t>(payloadJson.size()),
            "payloadJson empty or > 256 KiB"});
    }

    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(payloadJson);
    } catch (const std::exception&) {
        return Result<std::pair<std::vector<SensorDescriptor>, std::vector<SensorSample>>>::err(Error{
            ErrorCode::InvalidArgument,
            "Sensor bridge returned malformed JSON.",
            0,
            "nlohmann::json::parse failed"});
    }

    if (!doc.is_object() || doc.value("version", 0) != 1 || !doc.contains("sensors") || !doc["sensors"].is_array()) {
        return Result<std::pair<std::vector<SensorDescriptor>, std::vector<SensorSample>>>::err(Error{
            ErrorCode::InvalidArgument,
            "Sensor bridge snapshot schema mismatch.",
            0,
            "Expected version=1 and sensors array"});
    }

    const int64_t monoNs = nowMonotonicNs();
    const int64_t utcMs = nowUtcMs();
    std::vector<SensorDescriptor> descriptors;
    std::vector<SensorSample> samples;
    const auto& arr = doc["sensors"];
    descriptors.reserve(arr.size());
    samples.reserve(arr.size());

    for (const auto& item : arr) {
        if (!item.is_object()) {
            continue;
        }
        const std::string rawId = item.value("id", std::string{});
        if (!isValidSensorId(rawId)) {
            continue;
        }

        const std::string fullId = (rawId.rfind("bridge.", 0) == 0) ? rawId : ("bridge." + rawId);

        SensorDescriptor d;
        d.id = fullId;
        d.name = item.value("name", fullId);
        d.category = parseCategory(item.value("category", std::string{"system"}));
        d.unit = item.value("unit", std::string{});
        d.sourceTier = PrivilegeTier::OptionalSensorBridge;
        d.supportsHistory = true;
        descriptors.push_back(std::move(d));

        SensorSample s;
        s.sensorId = fullId;
        s.monotonicTimestampNs = monoNs;
        s.utcTimestampMs = utcMs;

        const std::string statusStr = item.value("status", std::string{"available"});
        if (statusStr == "error") {
            s.value = kUnavailableValue;
            s.status = SensorAvailability::ReadError;
            s.errorCode = ErrorCode::SystemApiFailed;
        } else if (statusStr == "unavailable" || !item.contains("value") || item["value"].is_null()) {
            s.value = kUnavailableValue;
            s.status = SensorAvailability::Unavailable;
            s.errorCode = ErrorCode::UnsupportedHardware;
        } else if (item["value"].is_number()) {
            const double val = item["value"].get<double>();
            if (std::isfinite(val)) {
                s.value = val;
                s.status = SensorAvailability::Available;
                s.errorCode = ErrorCode::None;
            } else {
                s.value = kUnavailableValue;
                s.status = SensorAvailability::Unavailable;
                s.errorCode = ErrorCode::UnsupportedHardware;
            }
        } else {
            s.value = kUnavailableValue;
            s.status = SensorAvailability::ReadError;
            s.errorCode = ErrorCode::InvalidArgument;
        }
        samples.push_back(std::move(s));
    }

    return Result<std::pair<std::vector<SensorDescriptor>, std::vector<SensorSample>>>::ok(
        std::make_pair(std::move(descriptors), std::move(samples)));
}

Result<std::vector<SensorDescriptor>> SensorBridgeProvider::enumerateSensors() {
    std::stop_source stop;
    std::string pipeName;
    std::chrono::milliseconds timeout{};
    decltype(SensorBridgeConfig::customTransport) transport;
    {
        std::scoped_lock lock(impl_->mutex);
        pipeName = impl_->config.pipeName;
        timeout = impl_->config.timeout;
        transport = impl_->config.customTransport;
    }

    auto rawRes = transport
        ? transport(kSnapshotRequestJson, timeout, stop.get_token())
        : queryNamedPipe(pipeName, kSnapshotRequestJson, timeout, stop.get_token());
    if (!rawRes.hasValue()) {
        return Result<std::vector<SensorDescriptor>>::err(rawRes.error());
    }

    auto parsed = parseSnapshotPayload(rawRes.value());
    if (!parsed.hasValue()) {
        return Result<std::vector<SensorDescriptor>>::err(parsed.error());
    }
    return Result<std::vector<SensorDescriptor>>::ok(std::move(parsed.value().first));
}

Result<std::vector<SensorSample>> SensorBridgeProvider::sample(std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<std::vector<SensorSample>>::err(Error{
            ErrorCode::Cancelled, "Sensor bridge sampling cancelled.", 0, "stop_token"});
    }

    std::string pipeName;
    std::chrono::milliseconds timeout{};
    decltype(SensorBridgeConfig::customTransport) transport;
    {
        std::scoped_lock lock(impl_->mutex);
        pipeName = impl_->config.pipeName;
        timeout = impl_->config.timeout;
        transport = impl_->config.customTransport;
    }

    auto rawRes = transport
        ? transport(kSnapshotRequestJson, timeout, stopToken)
        : queryNamedPipe(pipeName, kSnapshotRequestJson, timeout, stopToken);
    if (!rawRes.hasValue()) {
        return Result<std::vector<SensorSample>>::err(rawRes.error());
    }

    auto parsed = parseSnapshotPayload(rawRes.value());
    if (!parsed.hasValue()) {
        return Result<std::vector<SensorSample>>::err(parsed.error());
    }
    return Result<std::vector<SensorSample>>::ok(std::move(parsed.value().second));
}

} // namespace lcc::platform::win32
