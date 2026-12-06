#include "PresentMonProvider.hpp"

#include <cmath>
#include <utility>

namespace lcc::gaming {

std::string presentMonAvailabilityToString(PresentMonAvailability status) {
    switch (status) {
        case PresentMonAvailability::Available:         return "available";
        case PresentMonAvailability::DllMissing:        return "dll_missing";
        case PresentMonAvailability::ServiceNotRunning: return "service_not_running";
        case PresentMonAvailability::AccessDenied:      return "access_denied";
        case PresentMonAvailability::SessionError:      return "session_error";
    }
    return "unavailable";
}

PresentMonProvider::PresentMonProvider(std::shared_ptr<IPresentMonAdapter> adapter)
    : adapter_(std::move(adapter)) {
    if (!adapter_) {
        lastStatus_.availability = PresentMonAvailability::DllMissing;
        lastStatus_.detail = "PresentMon adapter not configured.";
    }
}

PresentMonProvider::~PresentMonProvider() {
    shutdown();
}

PresentMonStatus PresentMonProvider::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!adapter_) {
        lastStatus_.availability = PresentMonAvailability::DllMissing;
        lastStatus_.dllLoaded = false;
        lastStatus_.serviceRunning = false;
        lastStatus_.hasPerfLogUsersPrivilege = false;
        lastStatus_.detail = "PresentMon adapter not configured.";
        return lastStatus_;
    }
    lastStatus_ = adapter_->probeAvailability();
    return lastStatus_;
}

bool PresentMonProvider::isAvailable() const {
    return status().availability == PresentMonAvailability::Available;
}

bool PresentMonProvider::beginTrackingPid(uint32_t pid) {
    if (pid == 0u) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!adapter_) {
        lastStatus_.availability = PresentMonAvailability::DllMissing;
        return false;
    }

    lastStatus_ = adapter_->probeAvailability();
    if (lastStatus_.availability != PresentMonAvailability::Available) {
        return false;
    }

    if (trackedPids_.contains(pid)) {
        return true;
    }

    auto startRes = adapter_->startTrackingProcess(pid);
    if (!startRes) {
        if (startRes.error().code == ErrorCode::AccessDenied) {
            lastStatus_.availability = PresentMonAvailability::AccessDenied;
            lastStatus_.detail = startRes.error().message;
        } else if (startRes.error().code == ErrorCode::NotFound) {
            lastStatus_.availability = PresentMonAvailability::ServiceNotRunning;
            lastStatus_.detail = startRes.error().message;
        } else {
            lastStatus_.availability = PresentMonAvailability::SessionError;
            lastStatus_.detail = startRes.error().message;
        }
        return false;
    }

    trackedPids_.insert(pid);
    return true;
}

std::vector<PresentMonFrameMetrics> PresentMonProvider::pollFrames(uint32_t pid) {
    if (pid == 0u) {
        return {};
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!adapter_ || !trackedPids_.contains(pid)) {
        return {};
    }

    auto pollRes = adapter_->pollFrameMetrics(pid);
    if (!pollRes) {
        if (pollRes.error().code == ErrorCode::AccessDenied) {
            lastStatus_.availability = PresentMonAvailability::AccessDenied;
            lastStatus_.detail = pollRes.error().message;
            trackedPids_.erase(pid);
        } else if (pollRes.error().code == ErrorCode::NotFound) {
            lastStatus_.availability = PresentMonAvailability::ServiceNotRunning;
            lastStatus_.detail = pollRes.error().message;
            trackedPids_.erase(pid);
        }
        return {};
    }

    std::vector<PresentMonFrameMetrics> validFrames;
    validFrames.reserve(pollRes.value().size());
    for (auto frame : pollRes.value()) {
        const bool hasFrametime = std::isfinite(frame.frametimeMs) && frame.frametimeMs > 0.0;
        const bool hasFps = std::isfinite(frame.fps) && frame.fps > 0.0;
        if (!hasFrametime && !hasFps) {
            continue;
        }
        if (hasFrametime && !hasFps) {
            frame.fps = 1000.0 / frame.frametimeMs;
        } else if (hasFps && !hasFrametime) {
            frame.frametimeMs = 1000.0 / frame.fps;
        }
        frame.targetPid = pid;
        frame.valid = true;
        validFrames.push_back(std::move(frame));
    }

    return validFrames;
}

void PresentMonProvider::endTrackingPid(uint32_t pid) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (trackedPids_.erase(pid) > 0u && adapter_) {
        adapter_->stopTrackingProcess(pid);
    }
}

void PresentMonProvider::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (adapter_) {
        for (uint32_t pid : trackedPids_) {
            adapter_->stopTrackingProcess(pid);
        }
        adapter_->shutdown();
    }
    trackedPids_.clear();
}

} // namespace lcc::gaming
