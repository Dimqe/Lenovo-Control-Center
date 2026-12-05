# LCC-002 Implementation Plan — SQLite Persistence Layer, `AuditLogRepository` & `EventBus`

> **Status:** Pre-Implementation Planning & Analysis (Awaiting Human Approval)  
> **Task ID:** `LCC-002` (Phase 0)  
> **Frozen Contract Baseline:** Commit `b0778e1` (`src/core/include/lcc/contracts/` — **DO NOT MODIFY**)  
> **Decision Provenance Labels:** Every key design decision below is explicitly tagged with its source:
> - **`[Doc]`** — Required directly by existing project documentation (`ARCHITECTURE.md`, `TASKS.md`, `SECURITY.md`, `TESTING.md`, `DEPENDENCIES.md`, `MODULES.md`, `PROJECT.md`, `ROADMAP.md`, `AGENTS.md`).
> - **`[Code]`** — Observed directly in the existing `LCC-001` repository implementation.
> - **`[Engineering Recommendation]`** — Proposed engineering design where documentation leaves implementation details open.

---

## 1. Current-State Inspection Findings

### 1.1. CMake Target Structure & Dependency Visibility `[Code]`
- **Root [CMakeLists.txt](../CMakeLists.txt):** CMake `3.28+`, C++20 (`CMAKE_CXX_STANDARD 20`, `CMAKE_CXX_EXTENSIONS OFF`), includes `CTest` and `cmake/CompilerOptions.cmake` (`/std:c++20 /W4 /utf-8 /permissive- /EHsc`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`, `UNICODE`, `_UNICODE`; `/WX` when `LCC_WARNINGS_AS_ERRORS=ON`), verifies `Qt6 6.12.1` components at configure time, and adds `src/core` and `tests`.
- **Core [src/core/CMakeLists.txt](../src/core/CMakeLists.txt):** Builds static library `lcc_core` (alias `lcc::core`) with explicit source/header listing (no `file(GLOB)`). Currently finds and links `spdlog::spdlog`, `fmt::fmt`, and `nlohmann_json::nlohmann_json` as `PUBLIC`. **`sqlite3` is not yet found or linked in `src/core/CMakeLists.txt`.**
- **Tests [tests/CMakeLists.txt](../tests/CMakeLists.txt):** Finds `GTest CONFIG REQUIRED`, registers `test_core_foundation` linking `lcc::core`, `GTest::gtest`, and `GTest::gmock` (with an explicit `main()` calling both `testing::InitGoogleTest` and `testing::InitGoogleMock` due to `x64-windows` shared DLL behavior), and discovers tests via `gtest_discover_tests`.
- **Presets [CMakePresets.json](../CMakePresets.json):** `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci` (`/WX`), using `Ninja`, `MSVC v143` via `cmake/triplets/x64-windows.cmake` (`VCPKG_PLATFORM_TOOLSET=v143`), with out-of-OneDrive `binaryDir` at `$env{LOCALAPPDATA}/LegionControlCenter/build/${presetName}`.

### 1.2. Installed `vcpkg` SQLite Dependency `[Code]` `[Doc]`
- In [vcpkg.json](../vcpkg.json) (baseline `9eec002df1cd109f8f104cd966a763daf9751489`, release `2026.10.16`):
  - Package: **`sqlite3`** pinned via override to **`3.53.4#2`** (`version: "3.53.4"`, `port-version: 2`).
  - Features: `default-features: false`, `features: ["json1"]` (avoids pulling `icu`/`zlib`).
  - Linkage (`x64-windows`): Dynamic (`sqlite3.dll`, copied automatically by `vcpkg z-applocal` during post-build).
  - CMake integration reported by `vcpkg`:
    - `find_package(unofficial-sqlite3 CONFIG REQUIRED)`
    - `target_link_libraries(<target> PRIVATE unofficial::sqlite3::sqlite3)`
  - License: SQLite Blessing (Public Domain).

### 1.3. Frozen Contracts Inspected (Commit `b0778e1`) `[Code]`
All 20 contract headers in `src/core/include/lcc/contracts/` are STL-only (zero Qt, zero `<windows.h>`):
- **`Error.hpp`:** `enum class ErrorCode : int32_t` (`None = 0` .. `InternalError = 20`, including `InvalidArgument`, `NotFound`, `AlreadyRunning`, `StorageError`, `Timeout`); `struct Error { ErrorCode code; std::string message; uint32_t win32Error; std::string context; }`. All `std::string` fields are UTF-8.
- **`Result.hpp`:** `Result<T, E = Error>` and `Result<void, E = Error>` backed by `std::variant`, returning by value from `value() &&` / `error() &&`, asserting in Debug and throwing `std::bad_variant_access` in Release on precondition violation.
- **`AuditTypes.hpp`:**
  - `enum class AuditResult : int32_t { Pending = 0, Success = 1, PartialSuccess = 2, Failed = 3, Cancelled = 4, SystemReboot = 5 }`.
  - Documented transitions: `Pending -> {Success | PartialSuccess | Failed | Cancelled | SystemReboot}`; terminal states must not transition back to `Pending`.
  - `struct AuditEntry`: `id`, `timestampUtcMs`, `module`, `action`, `target`, `previousStateJson`, `newStateJson`, `elevated`, `reversible`, `rolledBack`, `resultStatus` (default `AuditResult::Pending`), `errorMessage`.
- **`IAuditRepository.hpp`:**
  - `Result<int64_t> append(const AuditEntry& entry)`
  - `Result<void> updateResult(int64_t auditId, AuditResult status, std::string_view errorMessage)`
  - `Result<std::vector<AuditEntry>> queryRecent(size_t limit, std::optional<std::string_view> moduleFilter)`
  - `Result<std::optional<AuditEntry>> findById(int64_t auditId)`
  - `Result<void> markRolledBack(int64_t auditId)`
  - Documented threading: blocking disk I/O, must never be called on the UI thread; all strings UTF-8.

### 1.4. Existing `LCC-001` Service Patterns & Mocks `[Code]`
- **`Logger` (`Logger.hpp` / `Logger.cpp`):** Static rotating file logger (`5 MB × 5`), thread-safe via `std::mutex`, returns `Result<void>`, safe when `Logger::get()` is `nullptr` (callers must null-check before logging).
- **`ConfigManager` (`ConfigManager.hpp` / `ConfigManager.cpp`):** Accepts injectable `std::filesystem::path` with a `defaultConfigPath()` static helper (enabling temp-dir isolation in tests), uses `std::mutex`, `std::error_code` for non-throwing filesystem calls, `.corrupt.bak` backup recovery with `recoveredFromCorrupt()` flag, and zero `<windows.h>`.
  - *Observation:* `Logger.cpp` and `ConfigManager.cpp` used `_dupenv_s` (ANSI code page). For `Database::defaultDatabasePath()`, using `_wdupenv_s(L"LOCALAPPDATA")` (`<cstdlib>`, no `<windows.h>`) + UTF-8 `u8string()` conversion ensures Cyrillic/Unicode Windows user profile paths work reliably (`TESTING.md` §5).
- **Mocks:** `tests/mocks/MockAuditRepository.hpp` already exists and matches the frozen `IAuditRepository` interface (including `updateResult`).

---

## 2. Requirements Extracted from Project Documentation vs. Assumptions

### 2.1. Explicitly Documented Requirements `[Doc]`
| Requirement | Source |
|---|---|
| Database file path: `%LOCALAPPDATA%\LegionControlCenter\data\lcc.db` | `ARCHITECTURE.md` §10 |
| SQLite PRAGMAs: `PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON;` | `TASKS.md` `LCC-002` #1, `ARCHITECTURE.md` §9.1 |
| RAII wrapper over `sqlite3` / `sqlite3_stmt` | `TASKS.md` `LCC-002` #1 |
| Versioned migrations tracked via `schema_version` table | `TASKS.md` `LCC-002` #1 |
| Required tables: `audit_log`, `game_sessions`, `launcher_frecency`, `pre_game_snapshot` | `TASKS.md` `LCC-002` #2, `PROJECT.md` §5 |
| `pre_game_snapshot` stores `applied_values_json`, `system_boot_time`, `session_state='active'`, plus captured values & multi-game state | `ARCHITECTURE.md` §9.1–§9.5 |
| `game_sessions` stores session duration, CPU/GPU °C/MHz, optional FPS, and `interrupted` flag for crash closure | `ARCHITECTURE.md` §9.6, `MODULES.md` §5, `TASKS.md` `LCC-026` |
| `launcher_frecency` stores launcher frecency ranking data | `MODULES.md` §6, `TASKS.md` `LCC-021` |
| `SqliteAuditRepository` implements `IAuditRepository`: `append` (write-ahead `Pending`), `updateResult`, `queryRecent`, `findById`, `markRolledBack` | `TASKS.md` `LCC-002` #3, `IAuditRepository.hpp` |
| Transaction rollback on error; full `AuditEntry` persistence | `TASKS.md` `LCC-002` acceptance criteria |
| Shutdown sequence includes `Database::close()` after services stop and before `QGuiApplication` exits | `ARCHITECTURE.md` §4.3 |
| `EventBus` with RAII subscriptions (`SubscriptionHandle`), type-safe, zero callbacks invoked under mutex, no deadlock on unsubscribe from inside callback | `TASKS.md` `LCC-002` #4 & acceptance criteria |
| Pure C++20 Layer 3 (`src/core/`): no `<windows.h>`, no `QtGui`/`QtQuick`, explicit CMake file lists (no `file(GLOB)`) | `ARCHITECTURE.md` §2, `AGENTS.md` §4.2 & §5.2 |
| Secrets, IPC tokens, and environment contents must never be written to logs | `ARCHITECTURE.md` §10, `SECURITY.md` §6 |
| Non-English Windows 11 (Ukrainian / Cyrillic paths) must work cleanly | `TESTING.md` §5 |

### 2.2. Not Specified in Documentation (Explicitly Identified)
- **Audit / Session Retention Policy:** **Not specified** in any project document. No automatic row pruning or TTL deletion will be invented in `LCC-002`.
- **SQLite Busy Timeout Duration:** Not specified; recommended `5000 ms` (`[Engineering Recommendation]`).
- **Corrupt Database Recovery Policy:** Not specified for `lcc.db` (only specified for `config.json`); recommended backup-and-recreate policy mirroring `ConfigManager` is proposed below (`[Engineering Recommendation]`).
- **Exact Column Lists for `game_sessions`, `launcher_frecency`, `pre_game_snapshot`:** Only conceptual fields are documented; concrete normalized column proposals are provided in Section 4 (`[Engineering Recommendation]`).
- **Pagination Cursor/Offset on `IAuditRepository`:** Frozen `queryRecent(size_t limit, std::optional<std::string_view> moduleFilter)` has no `offset`/`cursor` parameter (`[Code]`).

---

## 3. Proposed File and Class Structure

### 3.1. File Layout & `TASKS.md` Scope Alignment
`TASKS.md` lists allowed files for `LCC-002`:
- `src/core/include/lcc/services/Database.hpp`
- `src/core/include/lcc/services/EventBus.hpp`
- `src/core/src/Database.cpp`
- `src/core/src/SqliteAuditRepository.cpp`
- `src/core/src/EventBus.cpp`
- `src/core/CMakeLists.txt`
- `tests/unit/test_sqlite_audit.cpp`
- `tests/unit/test_event_bus.cpp`

> **Scope Clarification Needed (see Section 13):**
> 1. `TASKS.md` lists `src/core/src/SqliteAuditRepository.cpp` without listing `src/core/include/lcc/services/SqliteAuditRepository.hpp`. We can either declare `SqliteAuditRepository` inside `Database.hpp` (zero extra header files, strictly matching the `TASKS.md` list) **or** add `src/core/include/lcc/services/SqliteAuditRepository.hpp` with human approval (cleaner separation).
> 2. `tests/CMakeLists.txt` is not explicitly named in `TASKS.md` line 70, yet `AGENTS.md` §5.2 requires registering new `.cpp` test files explicitly in the local `tests/CMakeLists.txt` (since `file(GLOB)` is forbidden). Similarly, `src/core/CMakeLists.txt` must add `find_package(unofficial-sqlite3 CONFIG REQUIRED)` and `PRIVATE` linkage alongside adding the new `.cpp`/`.hpp` files.

### 3.2. Class Structure `[Engineering Recommendation]`
1. **`lcc::Database`** (`Database.hpp` / `Database.cpp`):
   - Owns the SQLite connection via PIMPL (`struct Impl;` defined in `Database.cpp` — keeps `<sqlite3.h>` completely out of public headers!).
   - Public lifecycle & inspection API (no raw SQL surface exposed to higher layers):
     - `explicit Database(std::filesystem::path dbPath = defaultDatabasePath());`
     - `~Database();` (non-copyable, non-movable or move-safe; calls `close()` idempotently)
     - `Result<void> open();` (creates parent directory, opens UTF-8 path, applies PRAGMAs, checks integrity, runs versioned migrations)
     - `void close();` (best-effort `WAL` checkpoint + `sqlite3_close_v2`)
     - `[[nodiscard]] bool isOpen() const noexcept;`
     - `[[nodiscard]] std::filesystem::path databasePath() const;`
     - `[[nodiscard]] int32_t schemaVersion() const;`
     - `[[nodiscard]] bool recoveredFromCorrupt() const noexcept;`
     - `[[nodiscard]] static std::filesystem::path defaultDatabasePath();` (`%LOCALAPPDATA%\LegionControlCenter\data\lcc.db`)
   - Internal repository access (`DatabaseInternal.hpp` private to `src/core/src/`, or `friend class SqliteAuditRepository` + private `Impl&`):
     - RAII `Statement` wrapper over `sqlite3_stmt*` (`sqlite3_finalize` in destructor, typed `bindInt64`, `bindInt32`, `bindDouble`, `bindText` using `SQLITE_TRANSIENT`, `bindNull`, `step()`, `columnInt64`, `columnText`, etc.).
     - RAII `Transaction` guard (`BEGIN IMMEDIATE`, `commit()`, automatic `ROLLBACK` on scope exit if uncommitted).
     - `Database::withLock(...)` serializing access via `std::recursive_mutex` (or `std::mutex` with explicit locked helpers) so multi-statement transactions are atomic across concurrent threads.
     - Test-only migration hook (e.g., an internal/friend or explicit `openWithMigrations(...)` package-private entry point or constructor option only for schema-upgrade tests — never exposing arbitrary SQL strings to higher layers).

2. **`lcc::SqliteAuditRepository : public lcc::IAuditRepository`** (`SqliteAuditRepository.cpp`, declared in `SqliteAuditRepository.hpp` or `Database.hpp`):
   - Holds `std::shared_ptr<Database>` (clear shared ownership aligned with `ARCHITECTURE.md` §4.3).
   - Implements all 5 frozen `IAuditRepository` methods using parameterized prepared statements only.
   - Internal canonical enum conversion: `auditResultToDbString(AuditResult)` and `auditResultFromDbString(std::string_view)`.

3. **`lcc::EventBus` & `lcc::SubscriptionHandle`** (`EventBus.hpp` / `EventBus.cpp`):
   - `SubscriptionHandle`: movable, non-copyable RAII token holding `std::weak_ptr<detail::EventBusState>` + `uint64_t id` + `std::type_index`; destructor and `reset()` invoke `unsubscribe` safely; `valid()` returns status.
   - `EventBus`:
     - `template <typename EventT> [[nodiscard]] SubscriptionHandle subscribe(std::function<void(const EventT&)> handler);`
     - `template <typename EventT> void publish(const EventT& event) const;`
     - `void shutdown();` (explicit graceful teardown before app exit; also invoked by `~EventBus()`).
     - `[[nodiscard]] size_t subscriberCount() const;` (diagnostic/testing helper).
   - Non-template registry, locking, quiescence, and exception-isolated dispatch live in `EventBus.cpp`.

---

## 4. Database Schema Proposal (Schema Version 1)

All tables are created in Migration `v1` inside a single `BEGIN IMMEDIATE ... COMMIT` transaction. Text columns store UTF-8; booleans are `INTEGER` constrained to `0`/`1`; timestamps are UTC epoch milliseconds (`int64_t`) matching `AuditEntry::timestampUtcMs` and `GameSessionEvent::utcTimestampMs` `[Doc]` `[Code]`.

```sql
CREATE TABLE IF NOT EXISTS schema_version (
    version           INTEGER PRIMARY KEY,
    applied_at_utc_ms INTEGER NOT NULL,
    description       TEXT    NOT NULL
);

CREATE TABLE IF NOT EXISTS audit_log (
    id                  INTEGER PRIMARY KEY AUTOINCREMENT,
    timestamp_utc_ms    INTEGER NOT NULL,
    module              TEXT    NOT NULL,
    action              TEXT    NOT NULL,
    target              TEXT    NOT NULL,
    previous_state_json TEXT    NOT NULL DEFAULT '',
    new_state_json      TEXT    NOT NULL DEFAULT '',
    elevated            INTEGER NOT NULL DEFAULT 0 CHECK (elevated IN (0, 1)),
    reversible          INTEGER NOT NULL DEFAULT 0 CHECK (reversible IN (0, 1)),
    rolled_back         INTEGER NOT NULL DEFAULT 0 CHECK (rolled_back IN (0, 1)),
    result_status       TEXT    NOT NULL CHECK (
        result_status IN (
            'pending',
            'success',
            'partial_success',
            'failed',
            'cancelled',
            'system_reboot'
        )
    ),
    error_message       TEXT    NOT NULL DEFAULT ''
);

CREATE INDEX IF NOT EXISTS idx_audit_log_recent
    ON audit_log (timestamp_utc_ms DESC, id DESC);

CREATE INDEX IF NOT EXISTS idx_audit_log_module_recent
    ON audit_log (module, timestamp_utc_ms DESC, id DESC);

CREATE TABLE IF NOT EXISTS game_sessions (
    id                   INTEGER PRIMARY KEY AUTOINCREMENT,
    game_id              TEXT    NOT NULL,
    game_title           TEXT    NOT NULL,
    started_utc_ms       INTEGER NOT NULL,
    ended_utc_ms         INTEGER,
    duration_seconds     INTEGER NOT NULL DEFAULT 0,
    interrupted          INTEGER NOT NULL DEFAULT 0 CHECK (interrupted IN (0, 1)),
    metrics_summary_json TEXT    NOT NULL DEFAULT '{}'
);

CREATE INDEX IF NOT EXISTS idx_game_sessions_started
    ON game_sessions (started_utc_ms DESC, id DESC);

CREATE TABLE IF NOT EXISTS launcher_frecency (
    item_id              TEXT    PRIMARY KEY,
    launch_count         INTEGER NOT NULL DEFAULT 0,
    last_launched_utc_ms INTEGER NOT NULL DEFAULT 0,
    frecency_score       REAL    NOT NULL DEFAULT 0.0
);

CREATE INDEX IF NOT EXISTS idx_launcher_frecency_score
    ON launcher_frecency (frecency_score DESC);

CREATE TABLE IF NOT EXISTS pre_game_snapshot (
    id                   INTEGER PRIMARY KEY AUTOINCREMENT,
    session_state        TEXT    NOT NULL CHECK (
        session_state IN ('active', 'restored', 'system_reboot', 'failed')
    ),
    system_boot_time     INTEGER NOT NULL,
    created_utc_ms       INTEGER NOT NULL,
    updated_utc_ms       INTEGER NOT NULL,
    captured_values_json TEXT    NOT NULL,
    applied_values_json  TEXT    NOT NULL,
    active_game_ids_json TEXT    NOT NULL DEFAULT '[]'
);

CREATE INDEX IF NOT EXISTS idx_pre_game_snapshot_state
    ON pre_game_snapshot (session_state);
```

### Schema Design Rationale
- **`audit_log.result_status` as canonical lowercase `TEXT` with `CHECK` constraint** `[Engineering Recommendation]`: Aligns with `SECURITY.md` §4 (`success`, `partial_success`, `failed`, `cancelled`) and the `LCC-001` freeze review (`I5`: convert `AuditResult` enum to text at the SQLite boundary). Human-readable in `lcc.db`, immune to enum renumbering, and enforced by both C++ `switch` mapping and SQLite `CHECK`.
- **`AUTOINCREMENT` on `audit_log.id`** `[Engineering Recommendation]`: Guarantees audit IDs are strictly monotonically increasing and never reused even after deletions, preventing stale rollback references to recycled IDs.
- **`game_sessions.metrics_summary_json` & `pre_game_snapshot.*_json`** `[Doc]` `[Engineering Recommendation]`: Matches `ARCHITECTURE.md` §9.1 (`applied_values_json`) and utilizes the already-enabled `sqlite3[json1]` feature (`vcpkg.json`) without premature column churn before `LCC-025`/`LCC-026`.

---

## 5. Migration Strategy `[Doc]` `[Engineering Recommendation]`

1. **Bootstrap:** On `Database::open()`, execute:
   - `PRAGMA foreign_keys=ON;`
   - `PRAGMA busy_timeout=5000;`
   - `PRAGMA journal_mode=WAL;`
   - `PRAGMA synchronous=NORMAL;`
   - `PRAGMA quick_check(1);` (verifies database page integrity before mutating schema).
2. **Version Discovery:** Ensure `schema_version` table exists (`CREATE TABLE IF NOT EXISTS schema_version ...`), then query `SELECT COALESCE(MAX(version), 0) FROM schema_version;`.
3. **Future-Version Guard:** If `currentVersion > latestMigrationVersion`, fail cleanly with `ErrorCode::StorageError` ("Database schema version is newer than supported by this build") without altering the database.
4. **Atomic Forward Application:** For each registered migration with `migration.version > currentVersion` (sorted strictly ascending `1, 2, ...`):
   - Start `BEGIN IMMEDIATE`.
   - Execute all migration statements in order.
   - Insert `(migration.version, nowUtcMs, migration.description)` into `schema_version`.
   - `COMMIT`.
   - If any statement fails, execute `ROLLBACK` immediately (ensuring zero partial schema state) and return `ErrorCode::StorageError`.
5. **Testability of Older-Version Upgrades:** To test migrating from an older version (e.g., `v0 -> v1` and `v1 -> v2`), the migration runner accepts a `std::span<const Migration>` internally (production `open()` passes the built-in migration table; unit tests can exercise upgrading a v1 database to a synthetic v2 migration and verify rollback on a deliberately failing v2 migration).

---

## 6. Repository API-to-SQL Mapping (`SqliteAuditRepository`)

All statements use `?1, ?2, ...` positional bindings via `sqlite3_bind_*` (`SQLITE_TRANSIENT` for strings). **Zero string concatenation of user or system data into SQL.**

### 6.1. `AuditResult` ↔ SQLite `result_status` Mapping
| `lcc::AuditResult` | SQLite `TEXT` |
|---|---|
| `Pending` (`0`) | `'pending'` |
| `Success` (`1`) | `'success'` |
| `PartialSuccess` (`2`) | `'partial_success'` |
| `Failed` (`3`) | `'failed'` |
| `Cancelled` (`4`) | `'cancelled'` |
| `SystemReboot` (`5`) | `'system_reboot'` |

Any unrecognized enum value on write returns `ErrorCode::InvalidArgument`; any unexpected DB value on read returns `ErrorCode::StorageError`.

### 6.2. Frozen `IAuditRepository` Method Mapping
1. **`Result<int64_t> append(const AuditEntry& entry)`**
   - **Validation:**
     - Database must be open (`StorageError` if closed).
     - `entry.id < 0` → `ErrorCode::InvalidArgument`.
     - `entry.module.empty()` or `entry.action.empty()` → `ErrorCode::InvalidArgument`.
     - Valid `AuditResult` enum value → else `ErrorCode::InvalidArgument`.
   - **SQL (normal path, `entry.id == 0`):**
     ```sql
     INSERT INTO audit_log (
         timestamp_utc_ms, module, action, target,
         previous_state_json, new_state_json,
         elevated, reversible, rolled_back, result_status, error_message
     ) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11);
     ```
     Returns `sqlite3_last_insert_rowid()`.
   - **SQL (explicit ID path, `entry.id > 0`):** Same `INSERT` including explicit `id = ?12`. If `id` already exists, SQLite returns `SQLITE_CONSTRAINT_PRIMARYKEY` / `SQLITE_CONSTRAINT_UNIQUE`, mapped cleanly to `ErrorCode::AlreadyRunning` or `ErrorCode::InvalidArgument` / `ErrorCode::StorageError` (Recommendation: **`ErrorCode::InvalidArgument`** with context `"Duplicate audit entry id"`, since `AlreadyRunning` is semantically reserved for concurrency locks in `Error.hpp`).
   - **Write-ahead support `[Doc]`:** Callers pass `entry.resultStatus = AuditResult::Pending` before privileged execution and receive the persisted `auditId`.

2. **`Result<void> updateResult(int64_t auditId, AuditResult status, std::string_view errorMessage)`**
   - **Validation:**
     - `auditId <= 0` → `ErrorCode::InvalidArgument`.
     - `status == AuditResult::Pending` → `ErrorCode::InvalidArgument` (frozen contract forbids transitioning back to `Pending`).
     - Invalid enum value → `ErrorCode::InvalidArgument`.
   - **Atomic Transition (`BEGIN IMMEDIATE ... COMMIT`):**
     1. Query `SELECT result_status FROM audit_log WHERE id = ?1;`.
     2. If no row → `ErrorCode::NotFound`.
     3. If current `result_status != 'pending'` → `ErrorCode::InvalidArgument` (terminal state cannot be overwritten; preserves write-ahead immutability).
     4. Execute:
        ```sql
        UPDATE audit_log
           SET result_status = ?1,
               error_message = ?2
         WHERE id = ?3 AND result_status = 'pending';
        ```
     5. Verify `sqlite3_changes() == 1` and `COMMIT`.

3. **`Result<std::vector<AuditEntry>> queryRecent(size_t limit, std::optional<std::string_view> moduleFilter)`**
   - **Validation:**
     - If `limit == 0`, return empty `std::vector<AuditEntry>` immediately (`Result::ok({})`).
     - Clamp `limit` safely to `std::numeric_limits<int64_t>::max()` when binding `sqlite3_bind_int64`.
   - **Deterministic Ordering `[Engineering Recommendation]`:** `ORDER BY timestamp_utc_ms DESC, id DESC` (breaks timestamp ties deterministically by monotonic `id`).
   - **SQL (unfiltered):**
     ```sql
     SELECT id, timestamp_utc_ms, module, action, target,
            previous_state_json, new_state_json,
            elevated, reversible, rolled_back, result_status, error_message
       FROM audit_log
      ORDER BY timestamp_utc_ms DESC, id DESC
      LIMIT ?1;
     ```
   - **SQL (filtered when `moduleFilter.has_value()`):** Adds `WHERE module = ?1` and `LIMIT ?2` (uses `idx_audit_log_module_recent`).
   - **Pagination note:** Offset/cursor pagination is not part of the frozen `IAuditRepository` signature; `queryRecent` provides deterministic bounded top-N retrieval.

4. **`Result<std::optional<AuditEntry>> findById(int64_t auditId)`**
   - **Validation:** `auditId <= 0` → `ErrorCode::InvalidArgument`.
   - **SQL:** `SELECT ... FROM audit_log WHERE id = ?1;`
   - Returns `Result::ok(std::nullopt)` if no row matches, or `Result::ok(entry)` if found.

5. **`Result<void> markRolledBack(int64_t auditId)`**
   - **Validation:** `auditId <= 0` → `ErrorCode::InvalidArgument`.
   - **Atomic One-Time Transition (`BEGIN IMMEDIATE ... COMMIT`):**
     1. Query `SELECT reversible, rolled_back, result_status FROM audit_log WHERE id = ?1;`.
     2. If no row → `ErrorCode::NotFound`.
     3. If `reversible == 0` → `ErrorCode::InvalidArgument` (non-reversible entry cannot be marked rolled back).
     4. If `rolled_back != 0` → `ErrorCode::InvalidArgument` (duplicate rollback strictly rejected per `SECURITY.md` §4 & `IAuditRepository.hpp`).
     5. If `result_status == 'pending'` → `ErrorCode::InvalidArgument` (cannot roll back an unfinished pending entry).
     6. Execute `UPDATE audit_log SET rolled_back = 1 WHERE id = ?1 AND rolled_back = 0;` and `COMMIT`.

---

## 7. `EventBus` Concurrency & Lifetime Model `[Doc]` `[Engineering Recommendation]`

### 7.1. Event Ownership & Type Safety
- Events are arbitrary C++ value types (`struct SomeEvent { ... };`) passed as `const EventT&` to `publish<EventT>(const EventT&)`.
- Subscribers receive `const EventT&` — zero heap copies per subscriber; callers remain owners of the event value for the duration of synchronous `publish()`.
- Registry keys channels by `std::type_index(typeid(EventT))`.

### 7.2. Locking, Ordering & Non-Deadlocking Unsubscribe
```text
EventBus ──(shared_ptr)──► EventBusState { mutex_, shuttingDown_, nextId_, map<type_index, vector<shared_ptr<Slot>>> }
SubscriptionHandle ──(weak_ptr)──► EventBusState + (type_index, id)

Slot {
    uint64_t id;
    std::function<void(const void*)> invoke;
    std::mutex slotMutex;
    std::condition_variable slotCv;
    bool active{true};
    size_t inFlight{0};
    std::vector<std::thread::id> activeThreads; // tracks threads currently inside this slot's callback
}
```
1. **Subscribe (`subscribe<EventT>`):** Acquires `state->mutex_`; if `shuttingDown_`, returns an empty/inactive `SubscriptionHandle`; otherwise assigns monotonic `id = ++nextId_`, appends `Slot` to channel vector (preserving FIFO registration order), releases `state->mutex_`, and returns `SubscriptionHandle`.
2. **Publish (`publish<EventT>`):**
   - Acquires `state->mutex_`, snapshots the `std::vector<std::shared_ptr<Slot>>` for `type_index` (empty if `shuttingDown_`), and **immediately releases `state->mutex_`**.
   - Iterates snapshot in registration order (FIFO):
     - Locks `slot->slotMutex`: if `!slot->active`, skips; otherwise increments `slot->inFlight` and pushes `std::this_thread::get_id()` to `slot->activeThreads`, then **unlocks `slot->slotMutex`**.
     - Invokes `slot->invoke(&event)` inside `try / catch (const std::exception&) / catch (...)` (with an RAII scope guard that decrements `slot->inFlight`, removes one instance of `this_thread::get_id()` from `activeThreads`, and notifies `slot->slotCv` when `inFlight == 0`!).
3. **Unsubscribe (`SubscriptionHandle::reset()` / `~SubscriptionHandle()`):**
   - Upgrades `weak_ptr<EventBusState>`; if expired (bus already destroyed), returns immediately with no error.
   - Locks `state->mutex_`, removes `Slot` from channel vector, unlocks `state->mutex_`.
   - Locks `slot->slotMutex`, sets `slot->active = false`.
   - **Self-thread re-entrancy check:** Counts how many entries in `slot->activeThreads` equal `std::this_thread::get_id()`.
     - If `slot->inFlight > selfCount` (another thread is currently executing this callback), waits on `slot->slotCv` until `slot->inFlight == selfCount`.
     - If `slot->inFlight == selfCount` (unsubscribe called from inside its own callback on the same thread, or no callback running), returns **immediately without waiting on itself** (zero deadlock!).
   - **Lifetime Guarantee:** When `unsubscribe()` returns on any non-callback thread, no callback for that handle is executing or will ever execute again — the subscriber object can be destroyed immediately after its `SubscriptionHandle` is destroyed.
4. **Re-entrant Publish:** Because neither `state->mutex_` nor `slot->slotMutex` is held during callback execution, publishing the same or another event type from inside a callback executes cleanly without deadlock (synchronous depth-first delivery).
5. **Error Isolation:** Exceptions thrown by one subscriber are caught, logged via `Logger::get()` (if initialized; only exception type/message, no sensitive payload dump), and **never** abort delivery to remaining subscribers or unwind out of `publish()`.
6. **Shutdown (`shutdown()` / `~EventBus()`):**
   - Locks `state->mutex_`, sets `shuttingDown_ = true`, swaps out all channel vectors into a local list, and unlocks `state->mutex_`.
   - For every removed `Slot`, marks `active = false` and waits for `inFlight == selfCount` (draining active callbacks on other threads cleanly).
   - Existing `SubscriptionHandle` instances still alive in other objects safely become no-ops on later destruction via `weak_ptr`.

---

## 8. Error-Handling Strategy `[Doc]` `[Code]` `[Engineering Recommendation]`

| Failure Condition | `lcc::ErrorCode` | Details |
|---|---|---|
| Empty `module`/`action`, `auditId <= 0`, `entry.id < 0`, invalid enum, `updateResult(..., Pending)`, transition from terminal state, duplicate rollback, rollback of non-reversible/pending entry, duplicate explicit `entry.id` | `ErrorCode::InvalidArgument` | Deterministic validation before/during transaction; zero partial state |
| `findById` missing row | `Result::ok(std::nullopt)` | Per frozen `IAuditRepository` return type |
| `updateResult` / `markRolledBack` missing `auditId` | `ErrorCode::NotFound` | Explicit distinction from invalid state |
| `SQLITE_BUSY` / `SQLITE_LOCKED` after `busy_timeout` expires | `ErrorCode::Timeout` | Distinguishes transient lock contention from disk corruption |
| `SQLITE_PERM` / `SQLITE_READONLY` / `SQLITE_CANTOPEN` (directory/file permission) | `ErrorCode::AccessDenied` or `ErrorCode::StorageError` | Use `AccessDenied` for `SQLITE_PERM`/`SQLITE_READONLY`, `StorageError` for general open/I/O failures; never rename/destroy DB on permission errors |
| `SQLITE_CORRUPT` / `SQLITE_NOTADB` / `quick_check` failure | Handled on `open()` via `.corrupt.bak` recovery (`Result::ok()` + `recoveredFromCorrupt() == true`); if backup/recreate itself fails → `ErrorCode::StorageError` | Mirrors `ConfigManager` recovery semantics |
| Migration failure, SQLite I/O error (`SQLITE_IOERR`, `SQLITE_FULL`), newer unsupported schema version | `ErrorCode::StorageError` | Transaction rolled back; `Error::win32Error` holds `0` (or SQLite extended code in `Error::context` so `win32Error` is not polluted with non-Win32 codes) |

---

## 9. Security & Reliability Review `[Doc]` `[Engineering Recommendation]`

1. **SQL Injection Prevention:** 100% of queries use static SQL literals and `sqlite3_bind_*` prepared statement parameters. Zero string interpolation of `module`, `action`, `target`, JSON blobs, or error messages.
2. **No Arbitrary SQL Interface Exposed:** `Database.hpp` exposes only lifecycle/metadata methods (`open`, `close`, `isOpen`, `databasePath`, `schemaVersion`, `recoveredFromCorrupt`, `defaultDatabasePath`). `<sqlite3.h>` is linked `PRIVATE` to `lcc_core` and never included in any public header.
3. **Database Corruption & Interrupted Writes:**
   - `WAL` + `synchronous=NORMAL` ensures committed transactions survive application crashes without DB corruption; uncommitted writes roll back automatically on next open.
   - `PRAGMA quick_check(1)` detects header/page corruption on `open()`, quarantines corrupt `lcc.db` (+ `-wal`/`-shm`) to `.corrupt.bak`, and recreates a clean schema.
   - Write-ahead `Pending` audit records remain durable on disk if `legion-ui.exe` or `legion-helper.exe` crashes mid-operation and can be reconciled to `Failed` via `updateResult()`.
4. **SQLite Busy/Locked Handling:** `PRAGMA busy_timeout=5000` + `BEGIN IMMEDIATE` + connection-level mutex prevent intra-process races and handle short external locks (e.g., AV scanners/backup tools) gracefully; sustained lock timeouts return `ErrorCode::Timeout`.
5. **Sensitive Data Minimization in Logs & Audit Records:**
   - `Database` and `SqliteAuditRepository` log only structural diagnostics (operation name, `auditId`, SQLite error code/string, schema version) — **never** logging `previousStateJson`, `newStateJson`, `errorMessage` user payloads, IPC tokens, or environment values (`ARCHITECTURE.md` §10, `SECURITY.md` §6).
   - `EventBus` exception handler logs only the exception `what()` string / type, never dumping event payloads.
6. **Callback Exceptions & Lifetime Safety:** `EventBus` catches all exceptions per subscriber, never holds internal mutexes during callbacks, waits for cross-thread in-flight callbacks during `unsubscribe()`/`shutdown()`, and handles same-thread re-entrant unsubscribe without deadlock.
7. **Frozen Contracts Untouched:** Zero edits to `src/core/include/lcc/contracts/*.hpp`.

---

## 10. Detailed Test Matrix

Using existing GoogleTest + GMock infrastructure (`tests/CMakeLists.txt`), zero new dependencies:

### 10.1. `tests/unit/test_sqlite_audit.cpp`
| # | Test Case | Verifies |
|---|---|---|
| 1 | `DatabaseOpenCreatesDirectoryAndSchemaV1` | Fresh DB creates missing parent dirs, enables `WAL`/`NORMAL`/`foreign_keys=ON`, creates `schema_version`, `audit_log`, `game_sessions`, `launcher_frecency`, `pre_game_snapshot`, records version `1` |
| 2 | `DatabaseOpenIsIdempotentAndPersistsAcrossReopen` | Reopening existing `lcc.db` preserves data and schema version without re-running v1 |
| 3 | `DatabaseSupportsUnicodeCyrillicPaths` | Opening/writing `lcc.db` inside a temp directory containing Cyrillic characters succeeds (`TESTING.md` §5) |
| 4 | `MigrationUpgradesOlderVersionAtomically` | DB initialized at v1 upgrades cleanly to synthetic v2 migration and updates `schema_version` |
| 5 | `MigrationRollsBackOnFailure` | Failing v2 migration leaves schema and `schema_version` cleanly rolled back at v1 |
| 6 | `DatabaseRejectsNewerUnsupportedSchemaVersion` | DB with `schema_version = 999` fails `open()` with `ErrorCode::StorageError` without modifying DB |
| 7 | `CorruptDatabaseCreatesBackupAndRecovers` | Writing garbage bytes to `lcc.db` triggers `.corrupt.bak` backup, recreates clean v1 DB, sets `recoveredFromCorrupt() == true` |
| 8 | `AuditAppendFindAndRoundTripAllFields` | Full `AuditEntry` round-trip (UTF-8 Cyrillic, JSON blobs, `elevated`, `reversible`, `rolledBack`, `AuditResult`, `errorMessage`) |
| 9 | `AuditWriteAheadPendingToTerminalTransitions` | `Pending` persisted via `append`, finalized via `updateResult` to `Success`, `PartialSuccess`, `Failed` (simulated crash), `Cancelled`, `SystemReboot` |
| 10 | `AuditRejectsInvalidTransitionsAndMissingIds` | `updateResult` rejects reverting terminal → `Pending`, rejects updating already-terminal entry, rejects `auditId <= 0`, returns `NotFound` for unknown ID |
| 11 | `AuditRejectsDuplicateExplicitIdAndInvalidArgs` | Explicit duplicate `entry.id` returns `InvalidArgument`; empty `module`/`action` or negative `id` rejected |
| 12 | `AuditQueryRecentDeterministicOrderAndModuleFilter` | Verifies `ORDER BY timestamp_utc_ms DESC, id DESC` (including equal timestamps), `limit` clamping, `limit == 0`, and `moduleFilter` |
| 13 | `AuditMarkRolledBackOneTimeGuard` | Marks reversible completed entry rolled back; second call fails; non-reversible, pending, and missing IDs rejected |
| 14 | `AuditSqlInjectionPayloadsStoredLiterally` | Payloads like `'; DROP TABLE audit_log; --` in `module`/`target`/`errorMessage` are stored literally and do not affect schema |
| 15 | `ConcurrentAuditRepositoryAccess` | Multiple threads concurrently calling `append`, `updateResult`, `queryRecent`, and `findById` on shared `Database` without corruption or `SQLITE_BUSY` failures |
| 16 | `BusyTimeoutReturnsTimeoutWhenExternallyLocked` | Second raw SQLite connection holding an `EXCLUSIVE` lock triggers `ErrorCode::Timeout` (tested with short busy timeout config or separate test helper) |

### 10.2. `tests/unit/test_event_bus.cpp`
| # | Test Case | Verifies |
|---|---|---|
| 1 | `PublishDeliversToTypedSubscribersInFifoOrder` | Multiple subscribers for `EventA` receive payload in exact registration order; `EventB` subscribers are unaffected |
| 2 | `RaiiSubscriptionHandleUnsubscribesOnScopeExitAndMove` | Destroying or `.reset()`ing handle stops delivery; move-constructor and move-assignment transfer ownership cleanly without double-unsubscribe |
| 3 | `UnsubscribeFromInsideCallbackDoesNotDeadlock` | Subscriber calls `handle.reset()` inside its own callback; completes immediately and receives no subsequent events |
| 4 | `ReentrantPublishFromInsideCallbackWorks` | Publishing another event (and same event type with bounded depth) from inside a callback succeeds without deadlock |
| 5 | `SubscriberExceptionDoesNotBreakOtherSubscribers` | First subscriber throws `std::runtime_error` (and unknown non-std exception); remaining subscribers still receive event cleanly |
| 6 | `ShutdownWithActiveSubscribersAndLateHandleDestruction` | Calling `EventBus::shutdown()` (and destroying `EventBus`) while `SubscriptionHandle`s remain alive drains in-flight callbacks and does not crash when handles are destroyed later |
| 7 | `UnsubscribeWaitsForInFlightCallbackOnOtherThread` | Thread A blocks inside callback; Thread B calls `handle.reset()` and does not return until Thread A exits callback (proving destruction safety) |
| 8 | `ConcurrentPublishSubscribeUnsubscribeStress` | Multiple threads concurrently publishing, subscribing, and unsubscribing across multiple event types without data races or crashes |

---

## 11. CMake Changes Required (When Implementation Is Approved)

1. **[src/core/CMakeLists.txt](../src/core/CMakeLists.txt):**
   - Add `find_package(unofficial-sqlite3 CONFIG REQUIRED)`.
   - Add explicit files to `lcc_core`:
     - `include/lcc/services/Database.hpp`
     - `include/lcc/services/SqliteAuditRepository.hpp` *(if approved; otherwise declared in `Database.hpp`)*
     - `include/lcc/services/EventBus.hpp`
     - `src/Database.cpp`
     - `src/SqliteAuditRepository.cpp`
     - `src/EventBus.cpp`
   - Link `PRIVATE unofficial::sqlite3::sqlite3` on `lcc_core` (keeps `<sqlite3.h>` private to `src/core/src/`).
2. **[tests/CMakeLists.txt](../tests/CMakeLists.txt):**
   - Add two test executables (`test_sqlite_audit` and `test_event_bus`) linking `lcc::core`, `GTest::gtest`, `GTest::gmock` (plus `PRIVATE unofficial::sqlite3::sqlite3` on `test_sqlite_audit` ONLY if the external-lock test opens a second raw `sqlite3*` handle; otherwise even `test_sqlite_audit` stays free of `<sqlite3.h>`).
   - Apply `lcc_apply_compiler_options(...)` and register both with `gtest_discover_tests(...)`.

---

## 12. Recommended Implementation Sequence (Small, Reviewable Steps)

1. **Step 1 — `EventBus` (`EventBus.hpp` + `EventBus.cpp` + `test_event_bus.cpp`):** Pure STL, zero SQLite dependency; verifies concurrency, RAII `SubscriptionHandle`, re-entrancy, exception isolation, and shutdown quiescence first.
2. **Step 2 — `Database` RAII & Migration Engine (`Database.hpp` + `Database.cpp`):** Links `PRIVATE unofficial::sqlite3::sqlite3`, implements UTF-8 path handling, PRAGMAs (`WAL`, `NORMAL`, `foreign_keys`, `busy_timeout`), `quick_check` corrupt recovery, `schema_version`, and Migration `v1` (all 4 tables + indexes).
3. **Step 3 — `SqliteAuditRepository` (`SqliteAuditRepository.cpp` + header decision):** Implements frozen `IAuditRepository` over `Database` with prepared statements, typed `AuditResult` bijection, atomic write-ahead transitions, and one-time `markRolledBack`.
4. **Step 4 — SQLite & Audit Test Suite (`test_sqlite_audit.cpp` + `tests/CMakeLists.txt`):** Implements all 16 SQLite/migration/audit/corruption/concurrency tests.
5. **Step 5 — Full Verification (`Debug`, `Release`, `CI /WX`):** Run `cmake --build` and `ctest --output-on-failure` across `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci`, verify zero `<windows.h>` in `src/core/` and zero `file(GLOB)`, and update `TASKS.md` + atomic commit `feat(LCC-002): ...`.

---

## 13. Risks, Unresolved Decisions & Contract Blockers

### 13.1. Frozen Contract Blockers
- **NONE.** The frozen contracts at commit `b0778e1` (`IAuditRepository`, `AuditTypes`, `Error`, `Result`) fully support `LCC-002` with zero modifications required.

### 13.2. Unresolved Decisions for Human Approval Before Coding
1. **Separate `SqliteAuditRepository.hpp` header vs. declaring in `Database.hpp`:**
   - `TASKS.md` line 70 lists `Database.hpp` and `SqliteAuditRepository.cpp`, omitting `SqliteAuditRepository.hpp`.
   - *Recommendation:* Approve adding `src/core/include/lcc/services/SqliteAuditRepository.hpp` (plus updating `tests/CMakeLists.txt` and `PRIVATE` SQLite linkage in `src/core/CMakeLists.txt`) for clean modularity.
2. **Corrupt `lcc.db` Recovery Behavior:**
   - Docs specify `.corrupt.bak` recovery for `config.json`, but do not specify recovery for `lcc.db`.
   - *Recommendation:* Approve quarantine-to-`.corrupt.bak` + clean v1 recreation + `recoveredFromCorrupt()` flag (preserving forensic backup while preventing crash-loop on startup).
3. **Audit Log Retention Policy:**
   - Not specified in any document.
   - *Recommendation:* Keep unbounded in `LCC-002` (no silent data loss) and defer any optional retention/pruning setting to a later explicit requirement.
4. **`audit_log.result_status` Storage Format:**
   - *Recommendation:* Canonical lowercase `TEXT` (`'pending'`, `'success'`, `'partial_success'`, `'failed'`, `'cancelled'`, `'system_reboot'`) with SQLite `CHECK` constraint, mapped strictly to/from `lcc::AuditResult`.
5. **External-Lock Test (`test_sqlite_audit.cpp`):**
   - Testing `SQLITE_BUSY` timeout requires either a second raw `sqlite3*` connection in `test_sqlite_audit.cpp` (linking `PRIVATE unofficial::sqlite3::sqlite3` in that test binary only) or a configurable busy-timeout parameter on `Database`. Confirm if linking `sqlite3` privately to `test_sqlite_audit` for the lock-contention test is acceptable.

### 13.3. Technical Risks & Mitigations
- **OneDrive / Antivirus file locks on `lcc.db-wal` / `lcc.db-shm`:** Mitigated by storing production DB in `%LOCALAPPDATA%\LegionControlCenter\data\lcc.db` (outside OneDrive), tests in `std::filesystem::temp_directory_path()`, and setting `busy_timeout = 5000 ms`.
- **Cross-DLL `sqlite3.dll` deployment in tests:** Handled automatically by `vcpkg z-applocal` post-build copy (already proven in `LCC-001` for `gtest`/`spdlog`/`fmt`).
- **Stale `vcpkg` binary cache or CMake reconfigure:** `sqlite3 3.53.4#2` is already installed in the `vcpkg` manifest cache from `LCC-001`, so linking `unofficial::sqlite3::sqlite3` requires zero new package downloads.
