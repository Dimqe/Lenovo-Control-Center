#pragma once

#include <cstdint>
#include <string>

namespace lcc {

/// Canonical error codes shared across core, UI, and IPC boundaries.
/// Wire-format compatibility: explicit int32_t values are strictly append-only.
/// Existing numeric assignments MUST NEVER be reordered, renumbered, or reused.
enum class ErrorCode : int32_t {
    None = 0,
    InvalidArgument = 1,
    NotFound = 2,
    AccessDenied = 3,
    ElevationRequired = 4,
    ElevationCancelled = 5,
    IpcConnectionFailed = 6,
    IpcSecurityViolation = 7,
    IpcUnauthorizedCommand = 8,
    SystemApiFailed = 9,
    ProtectedTarget = 10,
    StaleTarget = 11,        // Mismatch in (PID + CreationTime) or path changed
    PartialFailure = 12,     // Part of batch operation succeeded, another failed
    RollbackConflict = 13,   // Object state was modified outside LCC after operation
    ProviderTimeout = 14,    // Timeout polling a specific telemetry provider
    AlreadyRunning = 15,     // Concurrent invocation of an already running operation
    Timeout = 16,
    Cancelled = 17,
    StorageError = 18,
    UnsupportedHardware = 19,
    InternalError = 20
};

/// All std::string fields across lcc::contracts (including messages, contexts,
/// and filesystem paths) are UTF-8 encoded.
struct Error {
    ErrorCode code{ErrorCode::InternalError};
    std::string message;        // UTF-8 human-readable message for UI
    uint32_t win32Error{0};     // GetLastError() or Win32/HRESULT code
    std::string context;        // UTF-8 technical context for spdlog
};

} // namespace lcc
