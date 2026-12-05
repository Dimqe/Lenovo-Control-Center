#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>

namespace lcc::ipc {

enum class SessionLifecycle : uint8_t {
    Unauthenticated = 0,
    Active = 1,
    Invalidated = 2,
};

/// Cryptographic random bytes provider signature (default uses Win32 BCryptGenRandom).
using RandomBytesProvider = std::function<Result<void>(std::span<uint8_t>)>;

/// Thread-safe IPC session authentication and anti-replay state machine
/// (ARCHITECTURE.md §6.1, SECURITY.md §3.4).
///
/// Guarantees:
/// - 128-bit (16-byte) session token generated via BCryptGenRandom (32 lowercase hex chars).
/// - Constant-time session token comparison.
/// - Handshake required before any command request is accepted.
/// - Strictly monotonically increasing uint64_t requestId (> lastRequestId, > 0).
/// - Per-request unique nonce tracking with a conservative hard cap (fail-closed:
///   never silently evicts old nonces; exhausts by invalidating the session).
/// - Any security violation immediately invalidates the session and scrubs token memory.
/// - Never logs session tokens or nonces.
class IpcSessionState final {
public:
    static constexpr size_t kSessionTokenBytes = 16;     // 128 bits
    static constexpr size_t kSessionTokenHexLength = 32; // lowercase hex
    static constexpr size_t kMinNonceLength = 1;
    static constexpr size_t kMaxNonceLength = 128;
    static constexpr size_t kDefaultMaxNoncesPerSession = 4096;
    static constexpr size_t kHardMaxNoncesPerSession = 65536;

    explicit IpcSessionState(
        size_t maxNoncesPerSession = kDefaultMaxNoncesPerSession,
        RandomBytesProvider rngProvider = nullptr);
    ~IpcSessionState();

    IpcSessionState(const IpcSessionState&) = delete;
    IpcSessionState& operator=(const IpcSessionState&) = delete;

    /// Generates cryptographically secure random bytes using Win32 BCryptGenRandom.
    [[nodiscard]] static Result<void> systemRandomBytes(std::span<uint8_t> out);

    /// Constant-time byte-string equality comparison (no early exit on mismatch).
    [[nodiscard]] static bool constantTimeEquals(std::string_view a, std::string_view b) noexcept;

    /// Validates nonce character set and length (1..128 printable non-whitespace ASCII).
    [[nodiscard]] static bool isValidNonce(std::string_view nonce) noexcept;

    /// Completes handshake on an Unauthenticated session, generating a fresh 128-bit token.
    /// Returns the 32-char hex session token for transmission inside handshake.ack.
    [[nodiscard]] Result<std::string> beginHandshake();

    /// Atomically validates sessionToken, monotonic requestId, unique nonce, and replay-cache
    /// capacity. On ANY violation, fails closed by invalidating the session and returning
    /// ErrorCode::IpcSecurityViolation.
    [[nodiscard]] Result<void> validateRequest(
        std::string_view sessionToken,
        uint64_t requestId,
        std::string_view nonce);

    /// Immediately invalidates the session and scrubs token/nonce state from memory.
    void invalidate();

    /// Scrubs all state and returns to Unauthenticated so a new handshake can issue a fresh token.
    void reset();

    [[nodiscard]] SessionLifecycle lifecycle() const;
    [[nodiscard]] uint64_t lastRequestId() const;
    [[nodiscard]] size_t acceptedNonceCount() const;
    [[nodiscard]] size_t maxNoncesPerSession() const noexcept;

private:
    void invalidateLocked() noexcept;

    mutable std::mutex mutex_;
    size_t maxNoncesPerSession_{kDefaultMaxNoncesPerSession};
    RandomBytesProvider rngProvider_;
    SessionLifecycle lifecycle_{SessionLifecycle::Unauthenticated};
    std::string sessionToken_;
    uint64_t lastRequestId_{0};
    std::unordered_set<std::string> seenNonces_;
};

} // namespace lcc::ipc
