#include "StartupService.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>

namespace lcc::optimizer {

namespace {

using json = nlohmann::json;

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    const std::string h = toLowerAscii(haystack);
    const std::string n = toLowerAscii(needle);
    return h.find(n) != std::string::npos;
}

bool startsWithCaseInsensitive(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) {
        return false;
    }
    return toLowerAscii(s.substr(0, prefix.size())) == toLowerAscii(prefix);
}

int64_t nowUnixMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::optional<std::string_view> helperScopeName(StartupLocation loc) noexcept {
    switch (loc) {
        case StartupLocation::HklmRun:
            return "hklm_run";
        case StartupLocation::HklmRunOnce:
            return "hklm_run_once";
        case StartupLocation::CommonStartupFolder:
            return "common_startup";
        case StartupLocation::ScheduledTask:
            return "scheduled_task";
        default:
            return std::nullopt;
    }
}

struct SerializedStartupState {
    StartupLocation location{StartupLocation::HkcuRun};
    std::string entryName;
    std::string command;
    bool enabled{true};
    bool hasApprovalRecord{false};
    std::optional<std::array<uint8_t, 12>> rawApprovalBytes;
};

std::string serializeStartupState(const StartupEntry& e) {
    json j;
    j["location"] = startupLocationToString(e.location);
    j["entryName"] = e.entryName;
    j["command"] = e.command;
    j["enabled"] = e.enabled;
    j["hasApprovalRecord"] = (e.approvalFormat == StartupApprovalFormat::Valid && e.rawApprovalBytes.has_value());
    if (e.rawApprovalBytes.has_value()) {
        j["rawApprovalHex"] = encodeApprovalHex(*e.rawApprovalBytes);
    } else {
        j["rawApprovalHex"] = "";
    }
    return j.dump();
}

std::optional<SerializedStartupState> parseSerializedStartupState(std::string_view rawJson) {
    if (rawJson.empty()) {
        return std::nullopt;
    }
    try {
        const json j = json::parse(rawJson);
        if (!j.is_object()
            || !j.contains("location") || !j["location"].is_string()
            || !j.contains("entryName") || !j["entryName"].is_string()
            || !j.contains("command") || !j["command"].is_string()
            || !j.contains("enabled") || !j["enabled"].is_boolean()
            || !j.contains("hasApprovalRecord") || !j["hasApprovalRecord"].is_boolean()) {
            return std::nullopt;
        }
        const auto loc = startupLocationFromString(j["location"].get<std::string>());
        if (!loc.has_value()) {
            return std::nullopt;
        }
        SerializedStartupState st;
        st.location = *loc;
        st.entryName = j["entryName"].get<std::string>();
        st.command = j["command"].get<std::string>();
        st.enabled = j["enabled"].get<bool>();
        st.hasApprovalRecord = j["hasApprovalRecord"].get<bool>();
        if (st.hasApprovalRecord) {
            if (!j.contains("rawApprovalHex") || !j["rawApprovalHex"].is_string()) {
                return std::nullopt;
            }
            const auto decoded = decodeApprovalHex(j["rawApprovalHex"].get<std::string>());
            if (!decoded.has_value()) {
                return std::nullopt;
            }
            st.rawApprovalBytes = *decoded;
        }
        return st;
    } catch (...) {
        return std::nullopt;
    }
}

bool usesStartupApproved(StartupLocation loc) noexcept {
    return loc == StartupLocation::HkcuRun
        || loc == StartupLocation::HklmRun
        || loc == StartupLocation::UserStartupFolder
        || loc == StartupLocation::CommonStartupFolder;
}

} // namespace

ParsedApprovalState parseStartupApprovedBytes(std::span<const uint8_t> raw) noexcept {
    if (raw.size() != 12u) {
        return {StartupApprovalFormat::Unsupported, true};
    }
    // Windows 11 StartupApproved 12-byte REG_BINARY:
    // bytes [1..3] are always 0x00; byte[0] is 0x02 / 0x06 (enabled) or 0x03 / 0x07 (disabled).
    if (raw[1] != 0x00u || raw[2] != 0x00u || raw[3] != 0x00u) {
        return {StartupApprovalFormat::Unsupported, true};
    }
    switch (raw[0]) {
        case 0x02u:
        case 0x06u:
            return {StartupApprovalFormat::Valid, true};
        case 0x03u:
        case 0x07u:
            return {StartupApprovalFormat::Valid, false};
        default:
            return {StartupApprovalFormat::Unsupported, true};
    }
}

std::array<uint8_t, 12> buildToggledApprovalBytes(
    const std::optional<std::array<uint8_t, 12>>& original,
    bool enable,
    uint64_t currentFileTimeUtc) noexcept {
    std::array<uint8_t, 12> out{};
    uint8_t baseFlag = 0x02u;
    if (original.has_value()) {
        const auto parsed = parseStartupApprovedBytes(*original);
        if (parsed.format == StartupApprovalFormat::Valid) {
            // Preserve bit 2 (0x04) if present (e.g. 0x06 <-> 0x07), keep base 0x02.
            baseFlag = static_cast<uint8_t>(((*original)[0] & 0x04u) | 0x02u);
        }
    }
    out[0] = enable ? baseFlag : static_cast<uint8_t>(baseFlag | 0x01u);
    out[1] = 0x00u;
    out[2] = 0x00u;
    out[3] = 0x00u;

    const uint64_t ts = enable ? 0ULL : currentFileTimeUtc;
    for (size_t i = 0; i < 8; ++i) {
        out[4 + i] = static_cast<uint8_t>((ts >> (i * 8u)) & 0xFFu);
    }
    return out;
}

std::string encodeApprovalHex(const std::array<uint8_t, 12>& bytes) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(24);
    for (uint8_t b : bytes) {
        out.push_back(kHex[(b >> 4u) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

std::optional<std::array<uint8_t, 12>> decodeApprovalHex(std::string_view hex) {
    if (hex.size() != 24u) {
        return std::nullopt;
    }
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    std::array<uint8_t, 12> out{};
    for (size_t i = 0; i < 12; ++i) {
        const int hi = nibble(hex[i * 2]);
        const int lo = nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return out;
}

std::string_view startupLocationToString(StartupLocation loc) noexcept {
    switch (loc) {
        case StartupLocation::HkcuRun:
            return "hkcu_run";
        case StartupLocation::HkcuRunOnce:
            return "hkcu_run_once";
        case StartupLocation::HklmRun:
            return "hklm_run";
        case StartupLocation::HklmRunOnce:
            return "hklm_run_once";
        case StartupLocation::UserStartupFolder:
            return "user_startup";
        case StartupLocation::CommonStartupFolder:
            return "common_startup";
        case StartupLocation::ScheduledTask:
            return "scheduled_task";
    }
    return "unknown";
}

std::optional<StartupLocation> startupLocationFromString(std::string_view s) noexcept {
    if (s == "hkcu_run") return StartupLocation::HkcuRun;
    if (s == "hkcu_run_once") return StartupLocation::HkcuRunOnce;
    if (s == "hklm_run") return StartupLocation::HklmRun;
    if (s == "hklm_run_once") return StartupLocation::HklmRunOnce;
    if (s == "user_startup") return StartupLocation::UserStartupFolder;
    if (s == "common_startup") return StartupLocation::CommonStartupFolder;
    if (s == "scheduled_task") return StartupLocation::ScheduledTask;
    return std::nullopt;
}

std::string makeStartupEntryId(StartupLocation loc, std::string_view entryName) {
    return std::string(startupLocationToString(loc)) + ":" + std::string(entryName);
}

bool isProtectedSecurityStartupEntry(StartupLocation loc, std::string_view entryName) noexcept {
    if (loc != StartupLocation::HklmRun && loc != StartupLocation::HkcuRun) {
        return false;
    }
    const std::string lower = toLowerAscii(entryName);
    return lower == "securityhealth"
        || lower == "windowsdefender"
        || lower == "msascuil"
        || lower == "windows security notification icon";
}

bool isSystemScheduledTask(
    std::string_view taskPath,
    std::string_view author,
    std::string_view principalUserId,
    bool isHidden) noexcept {
    if (isHidden) {
        return true;
    }
    if (startsWithCaseInsensitive(taskPath, "\\microsoft\\")
        || startsWithCaseInsensitive(taskPath, "\\windows\\")
        || startsWithCaseInsensitive(taskPath, "\\wpd\\")
        || startsWithCaseInsensitive(taskPath, "\\microsoft")) {
        return true;
    }
    if (!author.empty()) {
        if (containsCaseInsensitive(author, "microsoft")
            || startsWithCaseInsensitive(author, "$(@%systemroot%")
            || startsWithCaseInsensitive(author, "$(@%windir%")) {
            return true;
        }
    }
    if (!principalUserId.empty()) {
        const std::string p = toLowerAscii(principalUserId);
        if (p == "system"
            || p == "nt authority\\system"
            || p == "local service"
            || p == "nt authority\\local service"
            || p == "network service"
            || p == "nt authority\\network service"
            || p == "s-1-5-18"
            || p == "s-1-5-19"
            || p == "s-1-5-20"
            || containsCaseInsensitive(p, "trustedinstaller")) {
            return true;
        }
    }
    return false;
}

bool isValidStartupEntryName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 255u) {
        return false;
    }
    for (unsigned char c : name) {
        if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    if (name.find('\\') != std::string_view::npos || name.find('/') != std::string_view::npos) {
        return false;
    }
    if (name.find("..") != std::string_view::npos) {
        return false;
    }
    return true;
}

void StartupService::applyPolicy(StartupEntry& entry) {
    entry.id = makeStartupEntryId(entry.location, entry.entryName);
    entry.requiresElevation = (entry.location == StartupLocation::HklmRun
        || entry.location == StartupLocation::HklmRunOnce
        || entry.location == StartupLocation::CommonStartupFolder
        || entry.location == StartupLocation::ScheduledTask);

    entry.canToggle = true;
    entry.readOnlyReason.clear();

    if (entry.location == StartupLocation::HkcuRunOnce || entry.location == StartupLocation::HklmRunOnce) {
        entry.approvalFormat = StartupApprovalFormat::NotApplicable;
        entry.canToggle = false;
        entry.readOnlyReason = "RunOnce entries have no reversible StartupApproved state.";
        return;
    }

    if (isProtectedSecurityStartupEntry(entry.location, entry.entryName)) {
        entry.canToggle = false;
        entry.readOnlyReason = "Protected Windows security component (read-only).";
        return;
    }

    if (usesStartupApproved(entry.location) && entry.approvalFormat == StartupApprovalFormat::Unsupported) {
        entry.canToggle = false;
        entry.readOnlyReason = "Unsupported or malformed StartupApproved record (read-only).";
        return;
    }

    if (entry.location == StartupLocation::ScheduledTask) {
        entry.approvalFormat = StartupApprovalFormat::NotApplicable;
        if (!entry.taskFolder.empty() && entry.taskFolder != "\\") {
            entry.canToggle = false;
            entry.readOnlyReason = "Nested folder task is read-only under IPC allowlist.";
            return;
        }
        if (!isValidStartupEntryName(entry.entryName)) {
            entry.canToggle = false;
            entry.readOnlyReason = "Task name is not eligible for allowlisted IPC toggle.";
            return;
        }
    } else if (!isValidStartupEntryName(entry.entryName)) {
        entry.canToggle = false;
        entry.readOnlyReason = "Entry name contains unsupported path/control characters.";
    }
}

StartupService::StartupService(
    std::shared_ptr<IStartupAdapter> adapter,
    std::shared_ptr<IPrivilegedActionClient> privilegedClient,
    std::shared_ptr<IAuditRepository> auditRepository)
    : adapter_(std::move(adapter)),
      privilegedClient_(std::move(privilegedClient)),
      auditRepository_(std::move(auditRepository)) {}

Result<std::vector<StartupEntry>> StartupService::listEntries() const {
    if (!adapter_) {
        return Result<std::vector<StartupEntry>>::err(Error{
            ErrorCode::InvalidArgument,
            "Startup adapter is not configured",
            0,
            "optimizer.startup.list"});
    }
    auto res = adapter_->enumerateEntries();
    if (!res.hasValue()) {
        return res;
    }
    auto entries = std::move(res).value();
    for (auto& entry : entries) {
        applyPolicy(entry);
    }
    return Result<std::vector<StartupEntry>>::ok(std::move(entries));
}

Result<StartupEntry> StartupService::setEntryEnabled(
    const StartupEntry& expectedEntry,
    bool targetEnabled) {
    if (!adapter_) {
        return Result<StartupEntry>::err(Error{
            ErrorCode::InvalidArgument,
            "Startup adapter is not configured",
            0,
            "optimizer.startup.toggle"});
    }

    // 1. Re-read live OS entry to verify target still exists and identity matches
    auto liveRes = adapter_->readEntry(expectedEntry.location, expectedEntry.entryName);
    if (!liveRes.hasValue()) {
        return Result<StartupEntry>::err(liveRes.error());
    }
    StartupEntry live = std::move(liveRes).value();
    applyPolicy(live);

    if (live.command != expectedEntry.command) {
        return Result<StartupEntry>::err(Error{
            ErrorCode::RollbackConflict,
            "Startup entry command changed externally before toggle; refresh required",
            0,
            "optimizer.startup.identity_mismatch"});
    }
    if (!live.canToggle) {
        return Result<StartupEntry>::err(Error{
            ErrorCode::ProtectedTarget,
            live.readOnlyReason.empty() ? "Startup entry is read-only" : live.readOnlyReason,
            0,
            "optimizer.startup.read_only"});
    }

    // 2. Compute exact expected post-mutation state for write-ahead audit entry
    const std::string previousStateJson = serializeStartupState(live);
    std::optional<std::array<uint8_t, 12>> plannedHkcuBytes;
    StartupEntry plannedAfter = live;
    plannedAfter.enabled = targetEnabled;
    if (!live.requiresElevation) {
        plannedHkcuBytes = buildToggledApprovalBytes(
            live.rawApprovalBytes,
            targetEnabled,
            adapter_->currentUtcFileTime());
        plannedAfter.approvalFormat = StartupApprovalFormat::Valid;
        plannedAfter.rawApprovalBytes = *plannedHkcuBytes;
    } else {
        // For elevated Helper mutations, exact timestamp bytes [4..11] are generated on Helper side.
        plannedAfter.rawApprovalBytes.reset();
    }
    const std::string plannedNewStateJson = serializeStartupState(plannedAfter);

    int64_t auditId = -1;
    if (auditRepository_) {
        AuditEntry pending;
        pending.timestampUtcMs = nowUnixMs();
        pending.module = std::string(kAuditModule);
        pending.action = std::string(kAuditAction);
        pending.target = live.id;
        pending.previousStateJson = previousStateJson;
        pending.newStateJson = plannedNewStateJson;
        pending.resultStatus = AuditResult::Pending;
        pending.reversible = true;
        pending.elevated = live.requiresElevation;
        if (auto idRes = auditRepository_->append(pending); idRes.hasValue()) {
            auditId = idRes.value();
        }
    }

    const auto finalizeAudit = [&](AuditResult status, std::string_view errMsg) {
        if (auditRepository_ && auditId >= 0) {
            (void)auditRepository_->updateResult(auditId, status, errMsg);
        }
    };

    // 3. Execute mutation (direct HKCU vs elevated Helper)
    if (!live.requiresElevation) {
        auto writeRes = adapter_->writeStartupApproved(live.location, live.entryName, *plannedHkcuBytes);
        if (!writeRes.hasValue()) {
            finalizeAudit(AuditResult::Failed, writeRes.error().message);
            return Result<StartupEntry>::err(writeRes.error());
        }
    } else {
        if (!privilegedClient_) {
            const Error err{
                ErrorCode::ElevationRequired,
                "Administrator elevation helper is unavailable for machine-wide startup changes",
                0,
                "optimizer.startup.no_helper"};
            finalizeAudit(AuditResult::Failed, err.message);
            return Result<StartupEntry>::err(err);
        }
        const auto scopeName = helperScopeName(live.location);
        if (!scopeName.has_value()) {
            const Error err{
                ErrorCode::InvalidArgument,
                "Unsupported elevated startup scope",
                0,
                "optimizer.startup.scope"};
            finalizeAudit(AuditResult::Failed, err.message);
            return Result<StartupEntry>::err(err);
        }
        json params;
        params["entryName"] = live.entryName;
        params["scope"] = *scopeName;
        params["enabled"] = targetEnabled;

        auto execRes = privilegedClient_->execute(
            PrivilegedCommand::StartupSetHklmEnabled,
            params.dump());
        if (!execRes.hasValue()) {
            const AuditResult st = (execRes.error().code == ErrorCode::ElevationCancelled)
                ? AuditResult::Cancelled
                : AuditResult::Failed;
            finalizeAudit(st, execRes.error().message);
            return Result<StartupEntry>::err(execRes.error());
        }
    }

    // 4. Re-read live entry to return verified post-mutation state
    auto updatedRes = adapter_->readEntry(live.location, live.entryName);
    if (!updatedRes.hasValue()) {
        finalizeAudit(AuditResult::Failed, "Failed to verify post-mutation startup state");
        return Result<StartupEntry>::err(updatedRes.error());
    }
    StartupEntry updated = std::move(updatedRes).value();
    applyPolicy(updated);
    finalizeAudit(AuditResult::Success, "");
    return Result<StartupEntry>::ok(std::move(updated));
}

// ============================================================================
// StartupRollbackHandler
// ============================================================================

StartupRollbackHandler::StartupRollbackHandler(
    std::shared_ptr<IStartupAdapter> adapter,
    std::shared_ptr<IPrivilegedActionClient> privilegedClient)
    : adapter_(std::move(adapter)),
      privilegedClient_(std::move(privilegedClient)) {}

std::string StartupRollbackHandler::supportedAction() const {
    return std::string(StartupService::kAuditAction);
}

Result<void> StartupRollbackHandler::verifyCanRollback(const AuditEntry& entry) const {
    if (!adapter_) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Startup adapter is not configured for rollback",
            0,
            "optimizer.startup.rollback.adapter"});
    }

    const auto oldState = parseSerializedStartupState(entry.previousStateJson);
    const auto newState = parseSerializedStartupState(entry.newStateJson);
    if (!oldState.has_value() || !newState.has_value()) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Audit entry lacks valid startup identity/state metadata; cannot safely verify rollback",
            0,
            "optimizer.startup.rollback.invalid_metadata"});
    }
    if (oldState->location != newState->location
        || oldState->entryName != newState->entryName
        || oldState->command != newState->command) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Audit oldState/newState target identity is inconsistent",
            0,
            "optimizer.startup.rollback.inconsistent_identity"});
    }

    auto liveRes = adapter_->readEntry(newState->location, newState->entryName);
    if (!liveRes.hasValue()) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Startup target no longer exists in Windows (" + liveRes.error().message + ")",
            liveRes.error().win32Error,
            "optimizer.startup.rollback.target_missing"});
    }

    StartupEntry live = std::move(liveRes).value();
    StartupService::applyPolicy(live);

    if (live.command != newState->command) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Startup target command was replaced or modified externally",
            0,
            "optimizer.startup.rollback.target_replaced"});
    }
    if (!live.canToggle) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Startup target is now protected or has unsupported StartupApproved format",
            0,
            "optimizer.startup.rollback.read_only"});
    }
    if (live.enabled != newState->enabled) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Startup entry enabled state was modified externally since LCC changed it",
            0,
            "optimizer.startup.rollback.state_changed"});
    }

    if (usesStartupApproved(live.location) && newState->hasApprovalRecord && newState->rawApprovalBytes.has_value()) {
        const bool liveHas = (live.approvalFormat == StartupApprovalFormat::Valid && live.rawApprovalBytes.has_value());
        if (!liveHas) {
            return Result<void>::err(Error{
                ErrorCode::RollbackConflict,
                "StartupApproved record presence changed externally",
                0,
                "optimizer.startup.rollback.approval_presence_changed"});
        }
        if (*live.rawApprovalBytes != *newState->rawApprovalBytes) {
            return Result<void>::err(Error{
                ErrorCode::RollbackConflict,
                "StartupApproved binary record bytes were modified externally",
                0,
                "optimizer.startup.rollback.approval_bytes_changed"});
        }
    }

    return Result<void>::ok();
}

Result<void> StartupRollbackHandler::rollback(const AuditEntry& entry, RollbackMode mode) {
    if (!adapter_) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Startup adapter is not configured for rollback",
            0,
            "optimizer.startup.rollback.adapter"});
    }

    if (mode == RollbackMode::VerifyFirst) {
        if (auto verifyRes = verifyCanRollback(entry); !verifyRes.hasValue()) {
            return verifyRes;
        }
    }

    const auto oldState = parseSerializedStartupState(entry.previousStateJson);
    if (!oldState.has_value()) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Audit previousStateJson is invalid; cannot restore original startup state",
            0,
            "optimizer.startup.rollback.invalid_old_state"});
    }

    // Even in OverwriteConfirmed mode, verify target still exists and is non-protected/non-malformed.
    auto liveRes = adapter_->readEntry(oldState->location, oldState->entryName);
    if (!liveRes.hasValue()) {
        return Result<void>::err(Error{
            ErrorCode::NotFound,
            "Startup target no longer exists; cannot restore",
            liveRes.error().win32Error,
            "optimizer.startup.rollback.missing"});
    }
    StartupEntry live = std::move(liveRes).value();
    StartupService::applyPolicy(live);
    if (!live.canToggle) {
        return Result<void>::err(Error{
            ErrorCode::ProtectedTarget,
            live.readOnlyReason.empty() ? "Startup target is read-only" : live.readOnlyReason,
            0,
            "optimizer.startup.rollback.protected"});
    }

    if (!live.requiresElevation) {
        if (oldState->hasApprovalRecord && oldState->rawApprovalBytes.has_value()) {
            return adapter_->writeStartupApproved(
                oldState->location,
                oldState->entryName,
                *oldState->rawApprovalBytes);
        }
        return adapter_->deleteStartupApproved(oldState->location, oldState->entryName);
    }

    if (!privilegedClient_) {
        return Result<void>::err(Error{
            ErrorCode::ElevationRequired,
            "Administrator elevation helper is unavailable for machine-wide startup rollback",
            0,
            "optimizer.startup.rollback.no_helper"});
    }

    const auto scopeName = helperScopeName(oldState->location);
    if (!scopeName.has_value()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Unsupported elevated startup scope for rollback",
            0,
            "optimizer.startup.rollback.scope"});
    }

    json params;
    params["entryName"] = oldState->entryName;
    params["scope"] = *scopeName;
    params["enabled"] = oldState->enabled;

    auto execRes = privilegedClient_->execute(
        PrivilegedCommand::StartupSetHklmEnabled,
        params.dump());
    if (!execRes.hasValue()) {
        return Result<void>::err(execRes.error());
    }
    return Result<void>::ok();
}

} // namespace lcc::optimizer
