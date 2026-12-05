#pragma once

#include "lcc/contracts/Result.hpp"

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>

namespace lcc {

/// Low-level IPC transport contract between legion-ui.exe and legion-helper.exe.
///
/// Security & protocol guarantees (implemented internally by the channel):
/// - Maximum frame size is 256 KB (262,144 bytes) of UTF-8 JSON; oversized
///   frames MUST be rejected before buffer allocation.
/// - Zero secrets in CLI arguments: mutual OS identity verification (PID,
///   Session ID, User SID, canonical executable path, Authenticode/WinVerifyTrust),
///   handshake, 128-bit pipe-negotiated sessionToken, monotonic requestId, and
///   per-request nonce are handled strictly inside the channel implementation.
/// - Mutating commands MUST NEVER be retried automatically.
///
/// Threading & concurrency:
/// - connect() and sendRequest() are blocking IPC operations and MUST NOT be
///   called on the UI thread.
/// - Concurrent sendRequest() calls on the same channel instance are NOT
///   permitted; callers must serialize requests to preserve monotonic requestId
///   ordering.
class IIpcChannel {
public:
    static constexpr size_t kMaxFrameBytes = 262144; // 256 KB hard limit

    virtual ~IIpcChannel() = default;
    virtual Result<void> connect(std::chrono::milliseconds timeout) = 0;
    virtual Result<std::string> sendRequest(std::string_view jsonPayload, std::chrono::milliseconds timeout) = 0;
    virtual void close() = 0;
};

} // namespace lcc
