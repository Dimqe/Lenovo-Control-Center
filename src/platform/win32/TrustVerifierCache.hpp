#pragma once

#include "ProcessSnapshotService.hpp"
#include "lcc/contracts/ProcessTypes.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace lcc::platform::win32 {

/// Asynchronous background Authenticode (`WinVerifyTrust`) verifier with thread-safe
/// caching keyed by `(exePath, lastWriteTimeFileTime)` and clean `std::stop_token` shutdown.
/// Never blocks the UI thread or process snapshot enumeration.
class TrustVerifierCache final {
public:
    using LastWriteTimeFn = std::function<uint64_t(const std::string& exePath)>;
    using VerifierFn = std::function<processes::TrustLookupResult(const std::string& exePath)>;

    TrustVerifierCache();
    TrustVerifierCache(LastWriteTimeFn lastWriteFn, VerifierFn verifierFn);
    ~TrustVerifierCache();

    TrustVerifierCache(const TrustVerifierCache&) = delete;
    TrustVerifierCache& operator=(const TrustVerifierCache&) = delete;

    /// Non-blocking cache lookup. If `(exePath, lastWriteTime)` is not cached, returns
    /// `{SignatureStatus::Unknown, ""}` immediately and schedules background verification.
    [[nodiscard]] processes::TrustLookupResult lookupOrEnqueue(const std::string& exePath);

    /// Stops and joins the background worker thread promptly (`< 50 ms`). Idempotent.
    void stop();

    [[nodiscard]] size_t cachedEntryCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc::platform::win32
