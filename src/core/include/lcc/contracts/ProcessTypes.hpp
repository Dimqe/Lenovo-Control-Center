#pragma once

#include <cstdint>
#include <string>

namespace lcc {

enum class ProcessPriority { Idle, BelowNormal, Normal, AboveNormal, High }; // Realtime intentionally excluded
enum class SignatureStatus { Unknown, ValidTrusted, Unsigned, InvalidOrUntrusted, VerificationError };

/// Process snapshot DTO. All std::string fields (including executablePath and
/// commandLine) are UTF-8 encoded; conversion to/from UTF-16 happens only in
/// Layer 4 Win32 adapters.
struct ProcessInfo {
    uint32_t pid{0};
    uint32_t parentPid{0};
    uint32_t sessionId{0};            // Windows session ID (0 for services/system)
    uint64_t creationTimeFileTime{0}; // Protection against PID Reuse Race
    std::string name;                 // UTF-8 process image name
    std::string executablePath;       // UTF-8 path; empty if unavailable due to PPL/permissions
    std::string commandLine;          // UTF-8 command line
    std::string publisher;            // UTF-8 signer/publisher name
    double cpuPercent{0.0};
    uint64_t privateWorkingSetBytes{0};
    uint64_t diskReadBytesPerSec{0};
    uint64_t diskWriteBytesPerSec{0};
    ProcessPriority priority{ProcessPriority::Normal};
    SignatureStatus signature{SignatureStatus::Unknown};
    bool ownedByCurrentUser{false};   // True when process token SID matches current user SID
    bool elevated{false};
    bool isProtectedCritical{false};
};

} // namespace lcc
