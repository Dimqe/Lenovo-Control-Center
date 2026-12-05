# LCC-006 Implementation Plan — Named Pipe IPC (Zero-Argv-Secret), DACL & Allowlist

> **Status:** Implemented & Verified (Milestones 1–4 Complete — Ready for Commit)
>
> **Task ID:** `LCC-006` (Phase 2 — Security, Privileged IPC & Rollback Engine)
>
> **Verified Git Baseline:** Branch `main`, `HEAD` = `7515ca2a971182f65b33835d8353ee15ce2bd8c7` (`LCC-005` committed)
>
> **Frozen Contract Baseline:** `src/core/include/lcc/contracts/` frozen at `b0778e1` / `c713d83` (**DO NOT MODIFY**)
>
> **Target Layer:** Layer 4 (`src/ipc/` — static library `lcc_ipc` / `lcc::ipc`, Win32 Named Pipes + Security APIs, zero Qt dependencies)

---

## 1. Exact Original Scope (Recovered from Project Documentation)

Authoritative sources: `TASKS.md` (§Phase 2 `LCC-006`), `ARCHITECTURE.md` (§4.2, §4.3, §6.1), `SECURITY.md` (§1, §3), `TESTING.md` (§2, §3), `ROADMAP.md` (§3 Phase 2), `DEPENDENCIES.md` (§7.5).

### 1.1. Objective
Implement the reusable Layer 4 library `lcc_ipc` for mutually authenticated, zero-argv-secret Named Pipe communication between `legion-ui.exe` (`asInvoker`) and `legion-helper.exe` (`requireAdministrator`, built in `LCC-007`).

### 1.2. Required Subtasks (`TASKS.md` lines 142–146)
1. **Length-Prefixed Framing (`256 KB` Hard Cap):**
   - 4-byte unsigned little-endian (`uint32_t`) length prefix + UTF-8 JSON payload.
   - Maximum frame size strictly **`262 144` bytes (`IIpcChannel::kMaxFrameBytes`)**.
   - Frames exceeding `262 144` bytes (or `0` bytes) MUST be rejected **before** payload buffer allocation and immediately close the channel.
2. **`NamedPipeServer` & `NamedPipeClient` (`IIpcChannel`):**
   - Pipe name format: `\\.\pipe\LegionControlCenter_v1_<sessionId>_<pipeId>` (with strict `pipeId` validation).
   - Server creation flags: `PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED`, `maxInstances = 1`, `PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_REJECT_REMOTE_CLIENTS`.
   - Explicit `SECURITY_ATTRIBUTES` (DACL): `GENERIC_READ | GENERIC_WRITE` granted **only** to the current User SID, `BUILTIN\Administrators`, and `NT AUTHORITY\SYSTEM` (`Everyone` / `Users` excluded).
   - Deterministic overlapped I/O timeouts (`connect`, `read`, `write`) using `WaitForSingleObject` + `CancelIoEx`.
3. **`MutualSecurityVerifier`:**
   - **Server verifying client (Helper → UI):** `GetNamedPipeClientProcessId` → Session ID match (`ProcessIdToSessionId`) → User SID match → canonical path (`GetFinalPathNameByHandleW` == `<InstallDir>\legion-ui.exe`) → Authenticode (`WinVerifyTrust`) + pinned SHA-256 certificate thumbprint.
   - **Client verifying server (UI → Helper):** `GetNamedPipeServerProcessId` → canonical path (`<InstallDir>\legion-helper.exe`) → `TokenElevation` (`TokenIsElevated != 0`) → Authenticode (`WinVerifyTrust`) + pinned SHA-256 certificate thumbprint.
   - **Debug vs Release Policy:**
     - **Release / CI:** `WinVerifyTrust` + pinned thumbprint is **hard-mandatory** and cannot be disabled by any runtime config or environment variable.
     - **Debug:** `LCC_ALLOW_UNSIGNED_IPC_DEV=ON` is permitted **only in Debug** (attempting to enable it in Release MUST fail CMake configure with `FATAL_ERROR`), and even in Debug still enforces User SID, Session ID, and canonical binary path in the build directory.
   - **LGPLv3 Compatibility (`DEPENDENCIES.md` §7.5, `SECURITY.md` §3.3):** `WinVerifyTrust` verifies only the PE image of `legion-ui.exe` / `legion-helper.exe`, never Qt `.dll`s.
4. **Handshake & Anti-Replay Session Protocol:**
   - Zero secrets in CLI arguments (only non-secret `pipeId`).
   - After mutual OS/process verification, server generates a 128-bit cryptographically random `sessionToken` via `BCryptGenRandom` and sends it inside `handshake.ack` over the authenticated pipe.
   - Every subsequent request MUST carry `sessionToken` (constant-time comparison), strictly monotonically increasing `requestId`, and a unique per-request `nonce`. Replay, backward `requestId`, reused `nonce`, wrong token, or pre-handshake command immediately returns `ErrorCode::IpcSecurityViolation` and terminates the channel.
   - `sessionToken` and `nonce` MUST NEVER be written to `spdlog`.
5. **`CommandAllowlistValidator`:**
   - Enforces the exact 7 frozen commands from `src/core/include/lcc/contracts/IPrivilegedActionClient.hpp`:
     1. `startup.set_hklm_enabled`
     2. `cleaner.purge_windows_temp`
     3. `process.terminate_elevated`
     4. `process.set_priority_elevated`
     5. `settings.apply_machine_setting`
     6. `settings.rollback_machine_setting`
     7. `sensor_bridge.manage_service`
   - Any command outside the allowlist returns `ErrorCode::IpcUnauthorizedCommand`.
   - Validates JSON schema / required fields per command (`ErrorCode::InvalidArgument` on malformed parameters).

### 1.3. Acceptance Criteria (`TASKS.md` line 147, `TESTING.md` §3)
- Replay, backward `requestId`, reused `nonce`, unauthenticated pre-handshake request, foreign User SID, Session ID mismatch, canonical path mismatch, non-elevated server, unknown command, and frames `> 256 KB` are rejected immediately with the exact frozen `ErrorCode` (`IpcSecurityViolation`, `IpcUnauthorizedCommand`, `InvalidArgument`).
- `LCC_ALLOW_UNSIGNED_IPC_DEV=ON` causes a fatal CMake error in Release/CI configurations.
- `tests/integration/test_ipc_security.cpp` passes 100% across `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci` (`/WX`) with `0` warnings and `0` regressions in `LCC-001`–`LCC-005`.

### 1.4. Relationship to Later Phases (Out of Scope for `LCC-006`)
- **`LCC-007`:** Implements `legion-helper.exe`, `helper.manifest` (`requireAdministrator`), `HelperServer`, `ShellExecuteExW("runas")`, `PrivilegedActionClient : IPrivilegedActionClient`, `ActionCoordinator`, and `RollbackEngine` on top of `lcc_ipc`.
- **`LCC-008`:** Implements `AuditPage.qml` and `ConfirmDialogBridge`.
- **`LCC-014`–`LCC-020`:** Implement the 7 individual helper command handlers inside `src/helper/handlers/`.
- **`LCC-028`:** Injects production Authenticode signing and pinned certificate thumbprint (`LCC_RELEASE_CERT_SHA256`).

---

## 2. Current Codebase Inspection & Prerequisites

### 2.1. Prerequisites Already Implemented & Reusable
- **Frozen Contracts (`src/core/include/lcc/contracts/`, commit `b0778e1` / `c713d83`):**
  - `IIpcChannel.hpp` (`kMaxFrameBytes = 262144`, `connect`, `sendRequest`, `close`)
  - `IPrivilegedActionClient.hpp` (`PrivilegedCommand` enum + `privilegedCommandWireName()` constexpr mapper for all 7 allowlisted commands)
  - `Error.hpp` (`ErrorCode::IpcConnectionFailed`, `IpcSecurityViolation`, `IpcUnauthorizedCommand`, `InvalidArgument`, `AccessDenied`, `Timeout`, `SystemApiFailed`)
  - `Result.hpp` (`lcc::Result<T, Error>` and `lcc::Result<void, Error>`)
- **Existing Dependencies (`vcpkg.json` + Windows 11 SDK `10.0.26100.0`):**
  - `nlohmann_json::nlohmann_json` (`3.12.0#2`), `spdlog::spdlog` (`1.17.0#1`), `fmt::fmt` (`12.2.0#1`), `GTest::gtest`/`GTest::gmock` (`1.18.0`) — **zero new third-party dependencies required**.
  - Standard Windows SDK system libraries: `advapi32` (DACL/SID/Token), `bcrypt` (`BCryptGenRandom`), `wintrust` (`WinVerifyTrust`), `crypt32` (`CryptQueryObject` / certificate SHA-256 thumbprint).
- **Existing Compiler Rules (`cmake/CompilerOptions.cmake`):** `/std:c++20 /W4 /utf-8 /permissive- /EHsc`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`, `UNICODE`, `_UNICODE`, plus `/WX` in `windows-msvc-ci`.
- **Existing Mocks (`tests/mocks/MockIpcChannel.hpp`, `MockPrivilegedActionClient.hpp`):** Already verified in `test_core_foundation`.

### 2.2. Documentation Conflicts, Scope Clarifications & Open Questions
1. **CMake wiring outside `TASKS.md` line 139:**
   - `TASKS.md` lists `src/ipc/CMakeLists.txt`, `src/ipc/include/lcc/ipc/*.hpp`, `src/ipc/src/*.cpp`, and `tests/integration/test_ipc_security.cpp`.
   - Root `CMakeLists.txt` requires ~10 lines (`add_subdirectory(src/ipc)` + `option(LCC_ALLOW_UNSIGNED_IPC_DEV ...)` with `FATAL_ERROR` when `CMAKE_BUILD_TYPE` is not `Debug`), and `tests/CMakeLists.txt` requires registering `test_ipc_security`.
   - *Recommendation:* Approve minimal wiring in root `CMakeLists.txt` and `tests/CMakeLists.txt` (consistent with `LCC-003`–`LCC-005`).
2. **Release/CI Integration Testing vs Unsigned Dev Binaries (Potential Conflict between `ARCHITECTURE.md` §6.1 and `TESTING.md` §6):**
   - `ARCHITECTURE.md` §6.1 & `SECURITY.md` §3 forbid disabling `WinVerifyTrust` + thumbprint verification in Release (`LCC_ALLOW_UNSIGNED_IPC_DEV=ON` is a fatal CMake error in Release).
   - `TESTING.md` §6 requires 100% passing `ctest` in **both Debug and Release/CI (`/WX`)**, yet `test_ipc_security.exe` is unsigned and runs non-elevated (`asInvoker`) in Phase 2 (production signing arrives in `LCC-028`).
   - *Recommended Authoritative Resolution (preserves 100% strict Release security):*
     - Production `MutualSecurityVerifier::productionPolicy()` ALWAYS enforces `WinVerifyTrust` + pinned SHA-256 thumbprint + `TokenElevation` (fail-closed if pinned thumbprint is empty in Release!).
     - Factor OS identity inspection behind an internal `IProcessIdentityInspector` interface (default implementation calls real Win32 `GetNamedPipeClientProcessId`/`ServerProcessId`, `ProcessIdToSessionId`, `GetTokenInformation`, `GetFinalPathNameByHandleW`, `WinVerifyTrust`, `CryptQueryObject`).
     - In `test_ipc_security.cpp`, real Win32 Named Pipe round-trip/security tests inject a test `IProcessIdentityInspector` for deterministic foreign-SID, session-mismatch, path-mismatch, elevation-mismatch, and valid-peer scenarios across Debug/Release/CI, **while dedicated Win32 tests invoke the real `Win32ProcessIdentityInspector`** to verify that: (a) real `WinVerifyTrust` rejects unsigned `test_ipc_security.exe`, (b) real `WinVerifyTrust` accepts a genuine Windows-signed system binary (e.g. `%SystemRoot%\System32\kernel32.dll`) yet fails when the pinned thumbprint does not match, and (c) real Win32 DACL + `GetNamedPipeClientProcessId` + `GetFinalPathNameByHandleW` work live on loopback pipes.
3. **Pinned Release Certificate Thumbprint (`LCC_RELEASE_CERT_SHA256`):**
   - No production Authenticode certificate exists in Phase 2.
   - *Recommendation:* Expose CMake cache variable `LCC_RELEASE_CERT_SHA256` (default `""`). Production `MutualSecurityVerifier` MUST fail closed (`ErrorCode::IpcSecurityViolation`) if the configured thumbprint is empty when signature verification is required — never silently skip thumbprint matching.
4. **Git State Prerequisite Before Starting `LCC-006`:**
   - Currently `LCC-005` changes are uncommitted in the working tree (`READY FOR HUMAN QA`). Before starting `LCC-006` Milestone 1, `LCC-005` should be committed cleanly so `LCC-006` starts from a clean `HEAD` with atomic per-task commits (`AGENTS.md` §5.3).

---

## 3. Proposed Milestone Breakdown

| Milestone | Scope & Objective | Files Created / Modified | Verification & Acceptance Criteria | Model |
|---|---|---|---|---|
| **Milestone 1: `lcc_ipc` CMake Skeleton, Dev-Flag Guard, Framing & Wire Protocol** | Create `lcc_ipc` static library; enforce CMake `FATAL_ERROR` if `LCC_ALLOW_UNSIGNED_IPC_DEV=ON` in non-Debug; implement 4-byte LE framing (`<= 262 144` bytes rejected before allocation), pipe-name builder + `pipeId` UUID validator, and UTF-8 JSON-RPC DTOs (`handshake.hello`, `handshake.ack`, `command.request`, `command.response`). | **Create:** `src/ipc/CMakeLists.txt`, `src/ipc/include/lcc/ipc/IpcProtocol.hpp`, `src/ipc/include/lcc/ipc/IpcFraming.hpp`, `src/ipc/src/IpcProtocol.cpp`, `src/ipc/src/IpcFraming.cpp`, `tests/integration/test_ipc_security.cpp` (initial framing/protocol tests)<br>**Modify:** `CMakeLists.txt` (minimal `add_subdirectory(src/ipc)` + `LCC_ALLOW_UNSIGNED_IPC_DEV` guard), `tests/CMakeLists.txt` (register `test_ipc_security`) | Debug build + `ctest -R IpcSecurity` 100% green; `> 262 144` byte and `0`-byte headers rejected before buffer allocation; invalid `pipeId` rejected; CMake negative check confirms `-DLCC_ALLOW_UNSIGNED_IPC_DEV=ON` fails configure in Release. | **Neon Medium** |
| **Milestone 2: `CommandAllowlistValidator` & Handshake/Anti-Replay Session State** | Implement strict 7-command allowlist validator (matching frozen `privilegedCommandWireName`) with per-command JSON parameter schema checks, plus `IpcSessionState` (`BCryptGenRandom` 128-bit `sessionToken`, constant-time compare, monotonic `requestId`, per-request `nonce` replay set, handshake-required state machine, zero secret logging). | **Create:** `src/ipc/include/lcc/ipc/CommandAllowlistValidator.hpp`, `src/ipc/src/CommandAllowlistValidator.cpp`, `src/ipc/include/lcc/ipc/IpcSessionState.hpp`, `src/ipc/src/IpcSessionState.cpp`<br>**Modify:** `src/ipc/CMakeLists.txt`, `tests/integration/test_ipc_security.cpp` | Debug build + `ctest -R IpcSecurity` 100% green; unknown commands return `IpcUnauthorizedCommand`; malformed params return `InvalidArgument`; missing handshake, wrong token, backward/equal `requestId`, and reused `nonce` return `IpcSecurityViolation`. | **Neon Medium** |
| **Milestone 3: `PipeDacl` & `MutualSecurityVerifier` (Win32 Kernel & Authenticode)** | Implement Win32 `SECURITY_ATTRIBUTES` DACL builder (User SID + `BUILTIN\Administrators` + `NT AUTHORITY\SYSTEM` only) and `MutualSecurityVerifier` with `IProcessIdentityInspector` + real Win32 implementation (`GetNamedPipeClientProcessId`/`ServerProcessId`, `ProcessIdToSessionId`, `TokenUser`, `TokenElevation`, `GetFinalPathNameByHandleW`, `WinVerifyTrust` + `CryptQueryObject` SHA-256 thumbprint, fail-closed Release policy). | **Create:** `src/ipc/include/lcc/ipc/PipeDacl.hpp`, `src/ipc/src/PipeDacl.cpp`, `src/ipc/include/lcc/ipc/MutualSecurityVerifier.hpp`, `src/ipc/src/MutualSecurityVerifier.cpp`<br>**Modify:** `src/ipc/CMakeLists.txt`, `tests/integration/test_ipc_security.cpp` | Debug build + `ctest -R IpcSecurity` 100% green; DACL audit confirms zero `Everyone`/`Users` ACEs; foreign SID, session mismatch, path mismatch, non-elevated server, unsigned PE (`WinVerifyTrust`), and thumbprint mismatch all return `IpcSecurityViolation` / `AccessDenied`. | **Neon High** *(Win32 security descriptors, token/SID/Authenticode/Crypt32 ABI, fail-closed policy)* |
| **Milestone 4: `NamedPipeServer`, `NamedPipeClient` (`IIpcChannel`) & Full Multi-Preset Verification** | Implement overlapped Win32 `NamedPipeServer` (`FILE_FLAG_FIRST_PIPE_INSTANCE`, `maxInstances = 1`, `PIPE_REJECT_REMOTE_CLIENTS`) and `NamedPipeClient : lcc::IIpcChannel` integrating `PipeDacl`, `MutualSecurityVerifier`, `IpcFraming`, `IpcSessionState`, and `CommandAllowlistValidator`; complete full end-to-end positive & negative integration tests and run Debug, Release, and CI (`/WX`). | **Create:** `src/ipc/include/lcc/ipc/NamedPipeServer.hpp`, `src/ipc/src/NamedPipeServer.cpp`, `src/ipc/include/lcc/ipc/NamedPipeClient.hpp`, `src/ipc/src/NamedPipeClient.cpp`<br>**Modify:** `src/ipc/CMakeLists.txt`, `tests/integration/test_ipc_security.cpp`, `TASKS.md` | `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci` (`/WX`) all build with `0` warnings and 100% passing `ctest`; live loopback Named Pipe tests verify handshake, valid command dispatch, `> 256 KB` instant disconnect, replay rejection, unauthorized command rejection, second-instance pipe rejection, broken-pipe cleanup, and connect/request timeouts. | **Neon High** *(overlapped Win32 Named Pipe lifecycle, cancellation/timeouts, concurrent client/server security integration)* |

---

## 4. Security & Architectural Risks

| Risk | Mitigation |
|---|---|
| **TOCTOU / Pipe Squatting** | Server ALWAYS uses `FILE_FLAG_FIRST_PIPE_INSTANCE` with `maxInstances = 1` and `PIPE_REJECT_REMOTE_CLIENTS`; client verifies server PID, canonical path, `TokenElevation`, and signature *after* connecting and *before* trusting `handshake.ack`. |
| **Pre-allocation DoS via oversized frame length** | `IpcFraming` reads only the 4-byte `uint32_t` header first, checks `len == 0 || len > IIpcChannel::kMaxFrameBytes` immediately, and closes the handle before allocating any payload buffer. |
| **Secret leakage in logs or dumps** | `sessionToken` and `nonce` are never passed to `spdlog`; error strings report only reason codes (`invalid_token`, `nonce_replay`, `non_monotonic_request_id`). |
| **Overlapped I/O deadlock or handle leak** | RAII wrappers around `HANDLE` (pipe, event, process, token) and `LOCALFREE` (`PSECURITY_DESCRIPTOR`), with explicit `CancelIoEx` on timeout or `close()`. |
| **Header leakage (`<windows.h>` into Layer 3)** | Public headers in `src/ipc/include/lcc/ipc/` expose zero `<windows.h>` types (all Win32 handles/structs stay in `.cpp` via PIMPL or opaque `uintptr_t`). |

---

## 5. Definition of Done (`LCC-006`)

- [x] `lcc_ipc` builds cleanly as a static Layer 4 library with zero Qt dependencies and zero `<windows.h>` in public headers.
- [x] All 5 `TASKS.md` subtasks (framing `<= 256 KB`, exclusive DACL Named Pipe, `MutualSecurityVerifier` with Release-enforced `WinVerifyTrust`, pipe-negotiated 128-bit `sessionToken` + anti-replay handshake, 7-command allowlist) implemented and verified.
- [x] `LCC_ALLOW_UNSIGNED_IPC_DEV=ON` triggers a fatal CMake error in Release/CI (plus compile-time `#error` in `IpcProtocol.cpp` if `NDEBUG` and `LCC_ALLOW_UNSIGNED_IPC_DEV` are combined).
- [x] Zero modifications to frozen `LCC-001` contracts (`src/core/include/lcc/contracts/`), `LCC-002`–`LCC-005` code, or `vcpkg.json`.
- [x] `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci` (`/WX`) build with exit code `0`, `0` warnings, and 100% passing `ctest` (all `LCC-001`–`LCC-005` tests + full `test_ipc_security` suite).

---

## 6. Milestone 4 Implementation Record & Verification Results

### 6.1. Transport Architecture & State Machines

- **`NamedPipeServer` (`src/ipc/include/lcc/ipc/NamedPipeServer.hpp`, `src/ipc/src/NamedPipeServer.cpp`):**
  - PIMPL encapsulation hides all `<windows.h>` handles and overlapped state from public headers.
  - States: `Idle` → `Listening` → `ConnectedUnverified` → `Authenticated` → `Closed` (single-use per-session pipe; any error, security violation, disconnect, or `stop()` transitions to `Closed` and invalidates `IpcSessionState`).
  - `listen()` builds the validated pipe name `\\.\pipe\LegionControlCenter_v1_<sessionId>_<pipeId>`, constructs a protected DACL via `PipeDacl`, and invokes `CreateNamedPipeW` with `PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED`, `PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS`, `nMaxInstances = 1`, and `262 144`-byte I/O buffers.
  - `acceptAndAuthenticate()` runs overlapped `ConnectNamedPipe`, queries `GetNamedPipeClientProcessId(pipeHandle, &pid)` directly on the connected handle, verifies the client via `MutualSecurityVerifier::verifyPeer(pid, clientPolicy)` **before** reading or answering any frame, reads and validates `HandshakeHello`, generates a 128-bit `sessionToken` via `IpcSessionState::beginHandshake()` (`BCryptGenRandom`), writes `HandshakeAck`, and scrubs temporary stack copies of the token/JSON with `SecureZeroMemory`.
  - `serveOneRequest()` / `runSessionLoop()` splits execution into three phases:
    - **Phase A (under `ioMutex`):** Read framed request (`<= 262 144` bytes checked pre-allocation), deserialize `CommandRequest`, validate `(sessionToken, monotonic requestId, unique nonce)` via `IpcSessionState::validateRequest()` (fail-closed + pipe teardown on violation), and validate the 7-command allowlist + per-command schema via `CommandAllowlistValidator::validate()`.
    - **Phase B (outside `ioMutex`):** Invoke the caller's `ServerCommandHandler` so concurrent `stop()` can never deadlock with a long-running handler.
    - **Phase C (under `ioMutex`):** Re-check `Authenticated` state, serialize and write `CommandResponse`.
  - `closePipeLocked()` invalidates `IpcSessionState`, calls `DisconnectNamedPipe` + `CloseHandle` (deliberately omitting `FlushFileBuffers` so a stalled/adversarial peer can never block teardown or `stop()`), and transitions to `Closed`.

- **`NamedPipeClient` (`src/ipc/include/lcc/ipc/NamedPipeClient.hpp`, `src/ipc/src/NamedPipeClient.cpp`):**
  - Implements frozen `lcc::IIpcChannel` (`connect`, `sendRequest`, `close`) plus `executeCommand(PrivilegedCommand, ...)`.
  - States: `Disconnected` → `Connecting` → `Authenticated` → `Closed` (reconnectable after a clean `close()`).
  - `connect()` opens the pipe using least-privilege access (`FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE`, `0x00100183`) with `FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` (prevents server impersonation of the client token), retries `ERROR_PIPE_BUSY`/`ERROR_FILE_NOT_FOUND` in bounded 25 ms slices abortable via `cancelEvent`, queries `GetNamedPipeServerProcessId(pipeHandle, &pid)`, verifies the server via `MutualSecurityVerifier::verifyPeer(pid, serverPolicy)` **before** sending `HandshakeHello`, performs handshake, verifies the 32-char lowercase-hex `sessionToken`, and scrubs the raw ACK frame buffer.
  - `sendRequest()` serializes concurrent callers via `ioMutex`, checks `262 144`-byte bounds, generates a fresh 128-bit `BCryptGenRandom` nonce, increments monotonic `requestId` (with `UINT64_MAX` overflow guard), writes the frame once (**never auto-retries mutating commands**), reads `CommandResponse`, validates `response.requestId == sentRequestId`, scrubs temporary `sessionToken` / request JSON buffers, and tears down the pipe on any transport/protocol/security failure.

### 6.2. DACL Access-Mask Rationale & Live Non-Elevated Windows 11 Gate

- `PipeDacl` builds a protected DACL (`SE_DACL_PROTECTED`, stripping inherited ACEs) containing only 3 ACEs:
  - Target/current interactive User SID: `kUserPipeAccessMask = 0x0012019B` (`FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | FILE_READ_EA | FILE_WRITE_EA | READ_CONTROL | SYNCHRONIZE`) — explicitly **excludes** `FILE_CREATE_PIPE_INSTANCE`, `WRITE_DAC`, `WRITE_OWNER`, `DELETE`, `GENERIC_ALL`.
  - `BUILTIN\Administrators` and `NT AUTHORITY\SYSTEM`: `kAdminPipeAccessMask = 0x001F01FF` (full pipe control including `FILE_CREATE_PIPE_INSTANCE`).
- **Live Non-Elevated Gate Verification (`Admin: False` on Windows 11):**
  - `PipeDaclIntegrationTest.NonElevatedProcessCreatesFirstInstanceAndBlocksSecondInstanceAndPrivilegedRights` proved that:
    1. A non-elevated process succeeds in creating the first pipe instance with `PipeDacl` (Windows grants creator-level creation for the first instance).
    2. A second `CreateNamedPipeW` on the same pipe name fails with `ERROR_ACCESS_DENIED` both with and without `FILE_FLAG_FIRST_PIPE_INSTANCE`.
    3. Opening the pipe with `WRITE_OWNER` or `DELETE` fails with `ERROR_ACCESS_DENIED`.
    4. Windows implicitly grants `WRITE_DAC` to an object's **Owner** (which is the test process when running non-elevated, whereas in production `legion-helper.exe` runs elevated with `Owner = BUILTIN\Administrators`). Real kernel `AccessCheck()` against a copy of the production `PipeDacl` with `Owner = BUILTIN\Administrators` proved that the non-elevated user token is **DENIED** `WRITE_DAC`, `WRITE_OWNER`, `DELETE`, and `FILE_CREATE_PIPE_INSTANCE`, while **GRANTED** least-privilege client rights (`0x00100183`). Zero weakening of `PipeDacl` was needed.

### 6.3. Overlapped I/O Lifetime, Cancellation & Thread Safety

- Every `ConnectNamedPipe`, `ReadFile`, and `WriteFile` allocates a dedicated manual-reset `OVERLAPPED` event on the stack and checks `cancelEvent` before issuing I/O.
- `waitAndDrainOverlapped()` waits via `WaitForMultipleObjects({ioEvent, cancelEvent}, FALSE, remainingMs)`. On timeout, cancellation, or wait error, it unconditionally calls `CancelIoEx(pipeHandle, &ov)` followed by synchronous `GetOverlappedResult(pipeHandle, &ov, &drainedBytes, TRUE)` before returning, guaranteeing the Windows kernel never touches stack `OVERLAPPED`, event handles, or caller buffers after unwind.
- `NamedPipeServer::stop()` and `NamedPipeClient::close()` are thread-safe and idempotent: they set atomic stop/close flags, signal `cancelEvent` (waking any blocked wait immediately without waiting for `ioMutex`), acquire `ioMutex` after the in-flight I/O drains, close the pipe handle, and scrub secrets.

### 6.4. Exact Verified Build & Test Results

- **Toolchain:** MSVC `19.44.35230` (`v143` via `vcvars64.bat -vcvars_ver=14.44`), CMake `3.31.12`, Ninja `1.13.2`, Windows 11 non-elevated session (`Admin: False`).
- **Negative Release Dev-Flag Guard (`-DCMAKE_BUILD_TYPE=Release -DLCC_ALLOW_UNSIGNED_IPC_DEV=ON`):** Exit code `1` — `FATAL_ERROR: LCC_ALLOW_UNSIGNED_IPC_DEV=ON is strictly forbidden in non-Debug builds`.
- **`windows-msvc-debug`:** Build exit `0`, `0` compiler/linker warnings; `test_ipc_security.exe` **31/31 PASSED (0 skipped)**; full `ctest` **120/120 PASSED** (`15.29 s`).
- **`windows-msvc-release`:** Build exit `0`, `0` compiler/linker warnings; `test_ipc_security.exe` **31/31 PASSED (0 skipped)**; full `ctest` **121/121 PASSED** (`11.61 s`).
- **`windows-msvc-ci` (`/WX`):** Build exit `0`, `0` compiler/linker warnings; `test_ipc_security.exe` **31/31 PASSED (0 skipped)**; full `ctest` **121/121 PASSED** (`11.51 s`).

### 6.5. Known Limitations & Deferred Work

- **Elevated `legion-helper.exe` & UAC spawning:** Deferred to `LCC-007` (`legion-helper.exe`, `helper.manifest`, `HelperServer`, `ShellExecuteExW("runas")`, `PrivilegedActionClient`, `ActionCoordinator`, `RollbackEngine`).
- **Production Authenticode signing & pinned certificate thumbprint (`LCC_RELEASE_CERT_SHA256`):** Deferred to `LCC-028`. Until a production code-signing thumbprint is supplied at Release build time, `MutualSecurityVerifier::productionPolicy()` intentionally fails closed (`ErrorCode::IpcSecurityViolation`).
- **Live elevated-to-non-elevated cross-integrity E2E test:** Currently verified via (a) live non-elevated Win32 Named Pipe + kernel `AccessCheck` with `Owner = BUILTIN\Administrators`, (b) real `Win32ProcessIdentityInspector` verifying the live process and rejecting unsigned binaries via `WinVerifyTrust`, and (c) injected `IProcessIdentityInspector` snapshots for cross-elevation/cross-SID/signed-pin tests. Full cross-elevation live integration between `legion-ui.exe` (`asInvoker`) and elevated `legion-helper.exe` (`requireAdministrator`) will be executed during `LCC-007` and final signed verification in `LCC-028`.
