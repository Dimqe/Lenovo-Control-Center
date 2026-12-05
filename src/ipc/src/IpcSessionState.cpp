#include "lcc/ipc/IpcSessionState.hpp"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>

namespace lcc::ipc {

namespace {

Error makeSecurityViolation(std::string message, std::string context) {
    return Error{ErrorCode::IpcSecurityViolation, std::move(message), 0, std::move(context)};
}

std::string encodeLowerHex(std::span<const uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        out.push_back(kHex[(b >> 4u) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

void scrubString(std::string& s) noexcept {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size());
        s.clear();
    }
}

} // namespace

IpcSessionState::IpcSessionState(size_t maxNoncesPerSession, RandomBytesProvider rngProvider)
    : maxNoncesPerSession_(std::clamp<size_t>(maxNoncesPerSession, 1u, kHardMaxNoncesPerSession)),
      rngProvider_(rngProvider ? std::move(rngProvider) : RandomBytesProvider(&IpcSessionState::systemRandomBytes)) {
    seenNonces_.reserve(std::min<size_t>(maxNoncesPerSession_, 256u));
}

IpcSessionState::~IpcSessionState() {
    invalidate();
}

Result<void> IpcSessionState::systemRandomBytes(std::span<uint8_t> out) {
    if (out.empty()) {
        return Result<void>::ok();
    }
    const NTSTATUS status = BCryptGenRandom(
        nullptr,
        out.data(),
        static_cast<ULONG>(out.size()),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status != 0) {
        return Result<void>::err(Error{
            ErrorCode::SystemApiFailed,
            "BCryptGenRandom failed to generate cryptographic session token",
            static_cast<uint32_t>(status),
            "ipc.session.bcrypt_gen_random",
        });
    }
    return Result<void>::ok();
}

bool IpcSessionState::constantTimeEquals(std::string_view a, std::string_view b) noexcept {
    const size_t maxLen = std::max(a.size(), b.size());
    volatile uint8_t diff = (a.size() == b.size()) ? 0u : 1u;
    for (size_t i = 0; i < maxLen; ++i) {
        const uint8_t ca = (i < a.size()) ? static_cast<uint8_t>(a[i]) : 0u;
        const uint8_t cb = (i < b.size()) ? static_cast<uint8_t>(b[i]) : 0u;
        diff = static_cast<uint8_t>(diff | static_cast<uint8_t>(ca ^ cb));
    }
    return diff == 0u;
}

bool IpcSessionState::isValidNonce(std::string_view nonce) noexcept {
    if (nonce.size() < kMinNonceLength || nonce.size() > kMaxNonceLength) {
        return false;
    }
    for (unsigned char c : nonce) {
        // Printable non-whitespace ASCII only (0x21..0x7E)
        if (c < 0x21u || c > 0x7Eu) {
            return false;
        }
    }
    return true;
}

Result<std::string> IpcSessionState::beginHandshake() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (lifecycle_ != SessionLifecycle::Unauthenticated) {
        invalidateLocked();
        return Result<std::string>::err(makeSecurityViolation(
            "Handshake is only permitted once on an unauthenticated session",
            "ipc.session.duplicate_handshake"));
    }

    std::array<uint8_t, kSessionTokenBytes> rawToken{};
    auto rngRes = rngProvider_(rawToken);
    if (!rngRes.hasValue()) {
        SecureZeroMemory(rawToken.data(), rawToken.size());
        invalidateLocked();
        return Result<std::string>::err(rngRes.error());
    }

    std::string hexToken = encodeLowerHex(rawToken);
    SecureZeroMemory(rawToken.data(), rawToken.size());

    sessionToken_ = hexToken;
    lastRequestId_ = 0;
    seenNonces_.clear();
    lifecycle_ = SessionLifecycle::Active;

    return Result<std::string>::ok(std::move(hexToken));
}

Result<void> IpcSessionState::validateRequest(
    std::string_view sessionToken,
    uint64_t requestId,
    std::string_view nonce) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (lifecycle_ != SessionLifecycle::Active) {
        invalidateLocked();
        return Result<void>::err(makeSecurityViolation(
            "IPC request rejected because session handshake is not active",
            "ipc.session.not_active"));
    }

    if (sessionToken.size() != kSessionTokenHexLength
        || !constantTimeEquals(sessionToken_, sessionToken)) {
        invalidateLocked();
        return Result<void>::err(makeSecurityViolation(
            "IPC session token mismatch",
            "ipc.session.invalid_token"));
    }

    if (requestId == 0 || requestId <= lastRequestId_) {
        invalidateLocked();
        return Result<void>::err(makeSecurityViolation(
            "IPC requestId is zero, duplicate, or out of monotonic order",
            "ipc.session.non_monotonic_request_id"));
    }

    if (!isValidNonce(nonce)) {
        invalidateLocked();
        return Result<void>::err(makeSecurityViolation(
            "IPC request nonce format is invalid",
            "ipc.session.invalid_nonce"));
    }

    std::string nonceKey(nonce);
    if (seenNonces_.contains(nonceKey)) {
        invalidateLocked();
        return Result<void>::err(makeSecurityViolation(
            "IPC request nonce replay detected",
            "ipc.session.nonce_replay"));
    }

    // Fail-closed replay-cache cap: never silently evict old nonces while session is valid.
    if (seenNonces_.size() >= maxNoncesPerSession_) {
        invalidateLocked();
        return Result<void>::err(makeSecurityViolation(
            "IPC session replay-cache limit reached; session terminated",
            "ipc.session.replay_cache_exhausted"));
    }

    lastRequestId_ = requestId;
    seenNonces_.insert(std::move(nonceKey));
    return Result<void>::ok();
}

void IpcSessionState::invalidate() {
    std::lock_guard<std::mutex> lock(mutex_);
    invalidateLocked();
}

void IpcSessionState::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    scrubString(sessionToken_);
    seenNonces_.clear();
    lastRequestId_ = 0;
    lifecycle_ = SessionLifecycle::Unauthenticated;
}

SessionLifecycle IpcSessionState::lifecycle() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lifecycle_;
}

uint64_t IpcSessionState::lastRequestId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastRequestId_;
}

size_t IpcSessionState::acceptedNonceCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return seenNonces_.size();
}

size_t IpcSessionState::maxNoncesPerSession() const noexcept {
    return maxNoncesPerSession_;
}

void IpcSessionState::invalidateLocked() noexcept {
    scrubString(sessionToken_);
    seenNonces_.clear();
    lastRequestId_ = 0;
    lifecycle_ = SessionLifecycle::Invalidated;
}

} // namespace lcc::ipc
