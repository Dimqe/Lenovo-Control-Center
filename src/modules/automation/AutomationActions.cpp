#include "AutomationActions.hpp"

#include "ScriptApproval.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lcc::automation {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool isValidGuidFormat(std::string_view guid) noexcept {
    // Expects "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}" (38 chars)
    if (guid.size() != 38u || guid.front() != '{' || guid.back() != '}') {
        return false;
    }
    for (size_t i = 1; i < 37u; ++i) {
        if (i == 9u || i == 14u || i == 19u || i == 24u) {
            if (guid[i] != '-') {
                return false;
            }
        } else if (!std::isxdigit(static_cast<unsigned char>(guid[i]))) {
            return false;
        }
    }
    return true;
}

Result<nlohmann::json> parseParamsJson(std::string_view paramsJson, const char* context) {
    try {
        auto parsed = nlohmann::json::parse(paramsJson.empty() ? "{}" : paramsJson);
        if (!parsed.is_object()) {
            return Result<nlohmann::json>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Action parameters must be a JSON object.",
                .win32Error = 0,
                .context = context,
            });
        }
        return Result<nlohmann::json>::ok(std::move(parsed));
    } catch (const std::exception& ex) {
        return Result<nlohmann::json>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = std::string("Invalid action paramsJson: ") + ex.what(),
            .win32Error = 0,
            .context = context,
        });
    }
}

AudioDataFlow parseAudioFlow(std::string_view s) noexcept {
    return (toLowerAscii(s) == "capture") ? AudioDataFlow::Capture : AudioDataFlow::Render;
}

AudioEndpointRole parseAudioRole(std::string_view s) noexcept {
    const std::string low = toLowerAscii(s);
    if (low == "multimedia") return AudioEndpointRole::Multimedia;
    if (low == "communications") return AudioEndpointRole::Communications;
    return AudioEndpointRole::Console;
}

std::string formatVolumePercent(float scalar, bool muted) {
    const int pct = static_cast<int>(std::lround(std::clamp(scalar, 0.0f, 1.0f) * 100.0f));
    return std::to_string(pct) + "% (" + (muted ? "muted" : "unmuted") + ")";
}

bool containsShellMetachars(std::string_view s) noexcept {
    for (char c : s) {
        if (c == '&' || c == '|' || c == '<' || c == '>' || c == '^' || c == '\r' || c == '\n' || c == '\0') {
            return true;
        }
    }
    return false;
}

} // namespace

// ============================================================================
// 1. PowerPlanAction + PowerPlanRollbackHandler
// ============================================================================

PowerPlanAction::PowerPlanAction(
    std::shared_ptr<IPowerPlanAdapter> adapter,
    std::shared_ptr<ActionCoordinator> coordinator)
    : adapter_(std::move(adapter))
    , coordinator_(std::move(coordinator)) {}

Result<ActionPreview> PowerPlanAction::preview(const ActionConfig& cfg) const {
    if (!adapter_) {
        return Result<ActionPreview>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "PowerPlanAdapter is not configured.",
            .win32Error = 0,
            .context = "PowerPlanAction::preview",
        });
    }
    auto paramsRes = parseParamsJson(cfg.paramsJson, "PowerPlanAction::preview");
    if (!paramsRes) {
        return Result<ActionPreview>::err(paramsRes.error());
    }
    const std::string targetGuid = toLowerAscii(paramsRes.value().value("schemeGuid", std::string{}));
    if (!isValidGuidFormat(targetGuid)) {
        return Result<ActionPreview>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Invalid Windows power scheme GUID format.",
            .win32Error = 0,
            .context = "PowerPlanAction::preview",
        });
    }

    auto activeRes = adapter_->activePowerPlanGuid();
    const std::string currentGuid = activeRes ? toLowerAscii(activeRes.value()) : "<unknown>";

    ActionPreview pv;
    pv.title = "Switch Windows Power Plan";
    pv.summary = "Changes the active Windows power plan under Standard User privileges.";
    pv.risk = ActionRiskLevel::Safe;
    pv.requiresElevation = false;
    pv.reversible = true;
    pv.diffs.push_back(ActionDiffItem{
        .target = "Active Power Scheme",
        .oldValue = currentGuid,
        .newValue = targetGuid,
    });
    return Result<ActionPreview>::ok(std::move(pv));
}

Result<void> PowerPlanAction::execute(const ActionConfig& cfg, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<void>::err(Error{ErrorCode::Cancelled, "Power plan action cancelled.", 0, "PowerPlanAction::execute"});
    }
    if (!adapter_) {
        return Result<void>::err(Error{ErrorCode::InternalError, "PowerPlanAdapter is not configured.", 0, "PowerPlanAction::execute"});
    }
    auto paramsRes = parseParamsJson(cfg.paramsJson, "PowerPlanAction::execute");
    if (!paramsRes) {
        return Result<void>::err(paramsRes.error());
    }
    const std::string targetGuid = toLowerAscii(paramsRes.value().value("schemeGuid", std::string{}));
    if (!isValidGuidFormat(targetGuid)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Invalid Windows power scheme GUID format.",
            .win32Error = 0,
            .context = "PowerPlanAction::execute",
        });
    }

    auto prevRes = adapter_->activePowerPlanGuid();
    if (!prevRes) {
        return Result<void>::err(prevRes.error());
    }
    const std::string prevGuid = toLowerAscii(prevRes.value());

    const nlohmann::json prevJson = {{"schemeGuid", prevGuid}};
    const nlohmann::json nextJson = {{"schemeGuid", targetGuid}};

    if (coordinator_) {
        ActionRequest req;
        req.operationKey = "automation:power_plan";
        req.module = "automation";
        req.action = std::string(kAuditAction);
        req.target = targetGuid;
        req.previousStateJson = prevJson.dump();
        req.newStateJson = nextJson.dump();
        req.elevated = false;
        req.reversible = true;

        auto res = coordinator_->execute(req, [&]() -> Result<ActionOutput> {
            auto setRes = adapter_->setActivePowerPlan(targetGuid);
            if (!setRes) {
                return Result<ActionOutput>::err(setRes.error());
            }
            return Result<ActionOutput>::ok(ActionOutput{});
        });
        if (!res) {
            return Result<void>::err(res.error());
        }
        return Result<void>::ok();
    }

    return adapter_->setActivePowerPlan(targetGuid);
}

PowerPlanRollbackHandler::PowerPlanRollbackHandler(std::shared_ptr<IPowerPlanAdapter> adapter)
    : adapter_(std::move(adapter)) {}

Result<void> PowerPlanRollbackHandler::verifyCanRollback(const AuditEntry& entry) const {
    if (!adapter_) {
        return Result<void>::err(Error{ErrorCode::InternalError, "PowerPlanAdapter is null.", 0, "PowerPlanRollbackHandler::verifyCanRollback"});
    }
    auto prevJson = parseParamsJson(entry.previousStateJson, "PowerPlanRollbackHandler::verifyCanRollback");
    auto newJson = parseParamsJson(entry.newStateJson, "PowerPlanRollbackHandler::verifyCanRollback");
    if (!prevJson || !newJson) {
        return Result<void>::err(Error{ErrorCode::InvalidArgument, "Malformed audit state JSON for power plan.", 0, "PowerPlanRollbackHandler::verifyCanRollback"});
    }

    const std::string prevGuid = toLowerAscii(prevJson.value().value("schemeGuid", std::string{}));
    const std::string appliedGuid = toLowerAscii(newJson.value().value("schemeGuid", std::string{}));
    if (!isValidGuidFormat(prevGuid) || !isValidGuidFormat(appliedGuid)) {
        return Result<void>::err(Error{ErrorCode::InvalidArgument, "Invalid GUID in power plan audit state.", 0, "PowerPlanRollbackHandler::verifyCanRollback"});
    }

    auto liveRes = adapter_->activePowerPlanGuid();
    if (!liveRes) {
        return Result<void>::err(liveRes.error());
    }
    const std::string liveGuid = toLowerAscii(liveRes.value());
    if (liveGuid != appliedGuid) {
        return Result<void>::err(Error{
            .code = ErrorCode::RollbackConflict,
            .message = "Active Windows power plan was modified externally since this action ran.",
            .win32Error = 0,
            .context = "PowerPlanRollbackHandler::verifyCanRollback",
        });
    }
    return Result<void>::ok();
}

Result<void> PowerPlanRollbackHandler::rollback(const AuditEntry& entry, RollbackMode mode) {
    if (mode == RollbackMode::VerifyFirst) {
        auto v = verifyCanRollback(entry);
        if (!v) {
            return v;
        }
    }
    auto prevJson = parseParamsJson(entry.previousStateJson, "PowerPlanRollbackHandler::rollback");
    if (!prevJson) {
        return Result<void>::err(prevJson.error());
    }
    const std::string prevGuid = toLowerAscii(prevJson.value().value("schemeGuid", std::string{}));
    if (!isValidGuidFormat(prevGuid)) {
        return Result<void>::err(Error{ErrorCode::InvalidArgument, "Invalid previous power plan GUID.", 0, "PowerPlanRollbackHandler::rollback"});
    }
    return adapter_->setActivePowerPlan(prevGuid);
}

// ============================================================================
// 2. AudioVolumeAction + AudioVolumeRollbackHandler (RS-09 public WASAPI only)
// ============================================================================

AudioVolumeAction::AudioVolumeAction(
    std::shared_ptr<IAudioAdapter> adapter,
    std::shared_ptr<ActionCoordinator> coordinator)
    : adapter_(std::move(adapter))
    , coordinator_(std::move(coordinator)) {}

Result<ActionPreview> AudioVolumeAction::preview(const ActionConfig& cfg) const {
    if (!adapter_) {
        return Result<ActionPreview>::err(Error{ErrorCode::InternalError, "AudioAdapter is not configured.", 0, "AudioVolumeAction::preview"});
    }
    auto paramsRes = parseParamsJson(cfg.paramsJson, "AudioVolumeAction::preview");
    if (!paramsRes) {
        return Result<ActionPreview>::err(paramsRes.error());
    }
    const auto& p = paramsRes.value();
    if (p.contains("setDefaultDevice") || p.contains("switchDefaultDevice")) {
        return Result<ActionPreview>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Default audio device switching (IPolicyConfig) is excluded in v1.0 per RS-09.",
            .win32Error = 0,
            .context = "AudioVolumeAction::preview",
        });
    }

    const std::string deviceId = p.value("deviceId", std::string{});
    const AudioDataFlow flow = parseAudioFlow(p.value("flow", std::string{"render"}));
    const AudioEndpointRole role = parseAudioRole(p.value("role", std::string{"console"}));

    std::optional<float> targetVol;
    if (p.contains("volumePercent") && p["volumePercent"].is_number()) {
        const double pct = p["volumePercent"].get<double>();
        if (pct < 0.0 || pct > 100.0) {
            return Result<ActionPreview>::err(Error{ErrorCode::InvalidArgument, "volumePercent must be in [0, 100].", 0, "AudioVolumeAction::preview"});
        }
        targetVol = static_cast<float>(pct / 100.0);
    }
    std::optional<bool> targetMute;
    if (p.contains("muted") && p["muted"].is_boolean()) {
        targetMute = p["muted"].get<bool>();
    }
    if (!targetVol.has_value() && !targetMute.has_value()) {
        return Result<ActionPreview>::err(Error{ErrorCode::InvalidArgument, "Audio action requires volumePercent and/or muted.", 0, "AudioVolumeAction::preview"});
    }

    auto stateRes = adapter_->readEndpointState(deviceId, flow, role);
    if (!stateRes) {
        return Result<ActionPreview>::err(stateRes.error());
    }
    const auto& cur = stateRes.value();

    ActionPreview pv;
    pv.title = "Adjust Audio Endpoint Volume / Mute";
    pv.summary = "Updates master volume or mute state via public Windows Core Audio (WASAPI).";
    pv.risk = ActionRiskLevel::Safe;
    pv.requiresElevation = false;
    pv.reversible = true;
    pv.diffs.push_back(ActionDiffItem{
        .target = cur.friendlyName.empty() ? cur.deviceId : cur.friendlyName,
        .oldValue = formatVolumePercent(cur.volumeScalar, cur.muted),
        .newValue = formatVolumePercent(targetVol.value_or(cur.volumeScalar), targetMute.value_or(cur.muted)),
    });
    return Result<ActionPreview>::ok(std::move(pv));
}

Result<void> AudioVolumeAction::execute(const ActionConfig& cfg, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<void>::err(Error{ErrorCode::Cancelled, "Audio action cancelled.", 0, "AudioVolumeAction::execute"});
    }
    if (!adapter_) {
        return Result<void>::err(Error{ErrorCode::InternalError, "AudioAdapter is not configured.", 0, "AudioVolumeAction::execute"});
    }
    auto paramsRes = parseParamsJson(cfg.paramsJson, "AudioVolumeAction::execute");
    if (!paramsRes) {
        return Result<void>::err(paramsRes.error());
    }
    const auto& p = paramsRes.value();
    if (p.contains("setDefaultDevice") || p.contains("switchDefaultDevice")) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Default audio device switching (IPolicyConfig) is excluded in v1.0 per RS-09.",
            .win32Error = 0,
            .context = "AudioVolumeAction::execute",
        });
    }

    const std::string deviceId = p.value("deviceId", std::string{});
    const AudioDataFlow flow = parseAudioFlow(p.value("flow", std::string{"render"}));
    const AudioEndpointRole role = parseAudioRole(p.value("role", std::string{"console"}));

    std::optional<float> targetVol;
    if (p.contains("volumePercent") && p["volumePercent"].is_number()) {
        const double pct = p["volumePercent"].get<double>();
        if (pct < 0.0 || pct > 100.0) {
            return Result<void>::err(Error{ErrorCode::InvalidArgument, "volumePercent must be in [0, 100].", 0, "AudioVolumeAction::execute"});
        }
        targetVol = static_cast<float>(pct / 100.0);
    }
    std::optional<bool> targetMute;
    if (p.contains("muted") && p["muted"].is_boolean()) {
        targetMute = p["muted"].get<bool>();
    }
    if (!targetVol.has_value() && !targetMute.has_value()) {
        return Result<void>::err(Error{ErrorCode::InvalidArgument, "Audio action requires volumePercent and/or muted.", 0, "AudioVolumeAction::execute"});
    }

    auto prevRes = adapter_->readEndpointState(deviceId, flow, role);
    if (!prevRes) {
        return Result<void>::err(prevRes.error());
    }
    const auto prev = prevRes.value();
    if (!prev.isActive) {
        return Result<void>::err(Error{
            .code = ErrorCode::StaleTarget,
            .message = "Audio endpoint is currently inactive or unplugged.",
            .win32Error = 0,
            .context = "AudioVolumeAction::execute",
        });
    }

    const nlohmann::json prevJson = {
        {"deviceId", prev.deviceId},
        {"flow", flow == AudioDataFlow::Capture ? "capture" : "render"},
        {"volumeScalar", prev.volumeScalar},
        {"muted", prev.muted},
    };
    const nlohmann::json desiredJson = {
        {"deviceId", prev.deviceId},
        {"flow", flow == AudioDataFlow::Capture ? "capture" : "render"},
        {"volumeScalar", targetVol.value_or(prev.volumeScalar)},
        {"muted", targetMute.value_or(prev.muted)},
    };

    if (coordinator_) {
        ActionRequest req;
        req.operationKey = "automation:audio_volume:" + prev.deviceId;
        req.module = "automation";
        req.action = std::string(kAuditAction);
        req.target = prev.deviceId;
        req.previousStateJson = prevJson.dump();
        req.newStateJson = desiredJson.dump();
        req.elevated = false;
        req.reversible = true;

        auto res = coordinator_->execute(req, [&]() -> Result<ActionOutput> {
            auto applyRes = adapter_->applyEndpointState(prev.deviceId, flow, role, targetVol, targetMute);
            if (!applyRes) {
                return Result<ActionOutput>::err(applyRes.error());
            }
            return Result<ActionOutput>::ok(ActionOutput{});
        });
        if (!res) {
            return Result<void>::err(res.error());
        }
        return Result<void>::ok();
    }

    auto applyRes = adapter_->applyEndpointState(prev.deviceId, flow, role, targetVol, targetMute);
    if (!applyRes) {
        return Result<void>::err(applyRes.error());
    }
    return Result<void>::ok();
}

AudioVolumeRollbackHandler::AudioVolumeRollbackHandler(std::shared_ptr<IAudioAdapter> adapter)
    : adapter_(std::move(adapter)) {}

Result<void> AudioVolumeRollbackHandler::verifyCanRollback(const AuditEntry& entry) const {
    if (!adapter_) {
        return Result<void>::err(Error{ErrorCode::InternalError, "AudioAdapter is null.", 0, "AudioVolumeRollbackHandler::verifyCanRollback"});
    }
    auto prevJson = parseParamsJson(entry.previousStateJson, "AudioVolumeRollbackHandler::verifyCanRollback");
    auto newJson = parseParamsJson(entry.newStateJson, "AudioVolumeRollbackHandler::verifyCanRollback");
    if (!prevJson || !newJson) {
        return Result<void>::err(Error{ErrorCode::InvalidArgument, "Malformed audio audit state JSON.", 0, "AudioVolumeRollbackHandler::verifyCanRollback"});
    }

    const std::string deviceId = newJson.value().value("deviceId", std::string{});
    if (deviceId.empty()) {
        return Result<void>::err(Error{ErrorCode::InvalidArgument, "Missing audio deviceId in audit state.", 0, "AudioVolumeRollbackHandler::verifyCanRollback"});
    }
    const AudioDataFlow flow = parseAudioFlow(newJson.value().value("flow", std::string{"render"}));
    const float appliedVol = newJson.value().value("volumeScalar", -1.0f);
    const bool appliedMuted = newJson.value().value("muted", false);

    auto liveRes = adapter_->readEndpointState(deviceId, flow, AudioEndpointRole::Console);
    if (!liveRes) {
        return Result<void>::err(liveRes.error());
    }
    const auto& live = liveRes.value();
    if (!live.isActive) {
        return Result<void>::err(Error{
            .code = ErrorCode::StaleTarget,
            .message = "Audio endpoint is disconnected or inactive; cannot roll back safely.",
            .win32Error = 0,
            .context = "AudioVolumeRollbackHandler::verifyCanRollback",
        });
    }

    const bool volMatches = std::fabs(live.volumeScalar - appliedVol) <= kAudioVolumeVerifyEpsilon;
    const bool muteMatches = (live.muted == appliedMuted);
    if (!volMatches || !muteMatches) {
        return Result<void>::err(Error{
            .code = ErrorCode::RollbackConflict,
            .message = "Audio endpoint volume or mute state was modified externally since this action ran.",
            .win32Error = 0,
            .context = "AudioVolumeRollbackHandler::verifyCanRollback",
        });
    }
    return Result<void>::ok();
}

Result<void> AudioVolumeRollbackHandler::rollback(const AuditEntry& entry, RollbackMode mode) {
    if (mode == RollbackMode::VerifyFirst) {
        auto v = verifyCanRollback(entry);
        if (!v) {
            return v;
        }
    }
    auto prevJson = parseParamsJson(entry.previousStateJson, "AudioVolumeRollbackHandler::rollback");
    if (!prevJson) {
        return Result<void>::err(prevJson.error());
    }
    const std::string deviceId = prevJson.value().value("deviceId", std::string{});
    const AudioDataFlow flow = parseAudioFlow(prevJson.value().value("flow", std::string{"render"}));
    const float prevVol = prevJson.value().value("volumeScalar", 0.5f);
    const bool prevMuted = prevJson.value().value("muted", false);

    auto res = adapter_->applyEndpointState(deviceId, flow, AudioEndpointRole::Console, prevVol, prevMuted);
    if (!res) {
        return Result<void>::err(res.error());
    }
    return Result<void>::ok();
}

// ============================================================================
// 3. LaunchAppAction
// ============================================================================

LaunchAppAction::LaunchAppAction(
    std::shared_ptr<IAutomationAppLauncher> launcher,
    std::shared_ptr<ActionCoordinator> coordinator)
    : launcher_(std::move(launcher))
    , coordinator_(std::move(coordinator)) {}

bool LaunchAppAction::isAllowedExecutablePath(std::string_view pathUtf8) noexcept {
    if (pathUtf8.empty() || pathUtf8.size() > 512u) {
        return false;
    }
    if (pathUtf8.find("..") != std::string_view::npos || containsShellMetachars(pathUtf8)) {
        return false;
    }
    const bool hasDrive = (pathUtf8.size() >= 3u &&
                           std::isalpha(static_cast<unsigned char>(pathUtf8[0])) &&
                           pathUtf8[1] == ':' &&
                           (pathUtf8[2] == '\\' || pathUtf8[2] == '/'));
    if (!hasDrive) {
        return false;
    }

    const std::string low = toLowerAscii(pathUtf8);
    if (!low.ends_with(".exe")) {
        return false;
    }
    const std::string fileName = toLowerAscii(std::filesystem::path(low).filename().string());
    static constexpr std::array<std::string_view, 10> kBlockedInterpreters = {
        "cmd.exe", "powershell.exe", "pwsh.exe", "wscript.exe", "cscript.exe",
        "mshta.exe", "regsvr32.exe", "rundll32.exe", "msiexec.exe", "wmic.exe",
    };
    for (std::string_view blocked : kBlockedInterpreters) {
        if (fileName == blocked) {
            return false;
        }
    }
    return true;
}

Result<ActionPreview> LaunchAppAction::preview(const ActionConfig& cfg) const {
    auto paramsRes = parseParamsJson(cfg.paramsJson, "LaunchAppAction::preview");
    if (!paramsRes) {
        return Result<ActionPreview>::err(paramsRes.error());
    }
    const std::string exePath = paramsRes.value().value("executablePath", std::string{});
    const std::string args = paramsRes.value().value("arguments", std::string{});
    if (!isAllowedExecutablePath(exePath) || containsShellMetachars(args)) {
        return Result<ActionPreview>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Blocked executable path or disallowed shell metacharacters in launch_app action.",
            .win32Error = 0,
            .context = "LaunchAppAction::preview",
        });
    }

    ActionPreview pv;
    pv.title = "Launch Application";
    pv.summary = "Launches a validated desktop executable without shell execution.";
    pv.risk = ActionRiskLevel::Safe;
    pv.requiresElevation = false;
    pv.reversible = false;
    pv.diffs.push_back(ActionDiffItem{.target = exePath, .oldValue = "Stopped", .newValue = "Running"});
    return Result<ActionPreview>::ok(std::move(pv));
}

Result<void> LaunchAppAction::execute(const ActionConfig& cfg, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<void>::err(Error{ErrorCode::Cancelled, "launch_app cancelled.", 0, "LaunchAppAction::execute"});
    }
    if (!launcher_) {
        return Result<void>::err(Error{ErrorCode::InternalError, "App launcher adapter is null.", 0, "LaunchAppAction::execute"});
    }
    auto paramsRes = parseParamsJson(cfg.paramsJson, "LaunchAppAction::execute");
    if (!paramsRes) {
        return Result<void>::err(paramsRes.error());
    }
    const std::string exePath = paramsRes.value().value("executablePath", std::string{});
    const std::string args = paramsRes.value().value("arguments", std::string{});
    if (!isAllowedExecutablePath(exePath) || containsShellMetachars(args)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Blocked executable path or shell metacharacters in launch_app action.",
            .win32Error = 0,
            .context = "LaunchAppAction::execute",
        });
    }

    if (coordinator_) {
        ActionRequest req;
        req.operationKey = "automation:launch_app:" + toLowerAscii(exePath);
        req.module = "automation";
        req.action = std::string(kAuditAction);
        req.target = exePath;
        req.previousStateJson = "{}";
        req.newStateJson = nlohmann::json({{"executablePath", exePath}}).dump();
        req.elevated = false;
        req.reversible = false;
        auto res = coordinator_->execute(req, [&]() -> Result<ActionOutput> {
            auto r = launcher_->launchExecutable(exePath, args);
            if (!r) return Result<ActionOutput>::err(r.error());
            return Result<ActionOutput>::ok(ActionOutput{});
        });
        if (!res) return Result<void>::err(res.error());
        return Result<void>::ok();
    }

    return launcher_->launchExecutable(exePath, args);
}

// ============================================================================
// 4. CloseAppAction (ProtectedProcessGuard + (PID + CreationTime))
// ============================================================================

CloseAppAction::CloseAppAction(
    std::shared_ptr<IProcessAdapter> processAdapter,
    processes::ProtectedProcessGuard guard,
    std::shared_ptr<ActionCoordinator> coordinator)
    : processAdapter_(std::move(processAdapter))
    , guard_(std::move(guard))
    , coordinator_(std::move(coordinator)) {}

Result<ActionPreview> CloseAppAction::preview(const ActionConfig& cfg) const {
    auto paramsRes = parseParamsJson(cfg.paramsJson, "CloseAppAction::preview");
    if (!paramsRes) {
        return Result<ActionPreview>::err(paramsRes.error());
    }
    const std::string procName = paramsRes.value().value("processName", std::string{});
    if (procName.empty()) {
        return Result<ActionPreview>::err(Error{ErrorCode::InvalidArgument, "close_app requires processName.", 0, "CloseAppAction::preview"});
    }
    // Use sentinel non-system PID (0xFFFFFFFF) for name-only pre-check since PID 0/4 are system PIDs.
    if (guard_.isProtectedByIdentity(0xFFFFFFFFu, procName, false)) {
        return Result<ActionPreview>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Cannot close a protected Windows system or security process.",
            .win32Error = 0,
            .context = "CloseAppAction::preview",
        });
    }

    ActionPreview pv;
    pv.title = "Close Application";
    pv.summary = "Gracefully closes matching non-protected user process instances.";
    pv.risk = ActionRiskLevel::Caution;
    pv.requiresElevation = false;
    pv.reversible = false;
    pv.diffs.push_back(ActionDiffItem{.target = procName, .oldValue = "Running", .newValue = "Closed"});
    return Result<ActionPreview>::ok(std::move(pv));
}

Result<void> CloseAppAction::execute(const ActionConfig& cfg, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<void>::err(Error{ErrorCode::Cancelled, "close_app cancelled.", 0, "CloseAppAction::execute"});
    }
    if (!processAdapter_) {
        return Result<void>::err(Error{ErrorCode::InternalError, "ProcessAdapter is null.", 0, "CloseAppAction::execute"});
    }
    auto paramsRes = parseParamsJson(cfg.paramsJson, "CloseAppAction::execute");
    if (!paramsRes) {
        return Result<void>::err(paramsRes.error());
    }
    const std::string targetName = toLowerAscii(paramsRes.value().value("processName", std::string{}));
    const bool gracefulFirst = paramsRes.value().value("gracefulFirst", true);
    if (targetName.empty()) {
        return Result<void>::err(Error{ErrorCode::InvalidArgument, "close_app requires processName.", 0, "CloseAppAction::execute"});
    }
    if (guard_.isProtectedByIdentity(0xFFFFFFFFu, targetName, false)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "ProtectedProcessGuard blocked terminating critical process.",
            .win32Error = 0,
            .context = "CloseAppAction::execute",
        });
    }

    auto snap = processAdapter_->enumerateProcesses();
    if (!snap) {
        return Result<void>::err(snap.error());
    }

    std::vector<ProcessInfo> matches;
    for (const auto& proc : snap.value()) {
        if (toLowerAscii(proc.name) == targetName) {
            if (guard_.isProtected(proc)) {
                return Result<void>::err(Error{
                    .code = ErrorCode::ProtectedTarget,
                    .message = "ProtectedProcessGuard blocked terminating live protected process.",
                    .win32Error = 0,
                    .context = "CloseAppAction::execute",
                });
            }
            matches.push_back(proc);
        }
    }

    if (matches.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "No matching running process found.",
            .win32Error = 0,
            .context = "CloseAppAction::execute",
        });
    }

    auto runTermination = [&]() -> Result<ActionOutput> {
        size_t closedCount = 0;
        size_t failedCount = 0;
        Error lastErr{};
        for (const auto& proc : matches) {
            if (stopToken.stop_requested()) {
                return Result<ActionOutput>::err(Error{ErrorCode::Cancelled, "close_app cancelled.", 0, "CloseAppAction::execute"});
            }
            auto v = guard_.validateMutationTarget(proc, proc.pid, proc.creationTimeFileTime);
            if (!v) {
                return Result<ActionOutput>::err(v.error());
            }
            auto termRes = processAdapter_->terminateProcess(proc.pid, proc.creationTimeFileTime, gracefulFirst);
            if (termRes) {
                ++closedCount;
            } else {
                ++failedCount;
                lastErr = termRes.error();
            }
        }
        if (closedCount == 0 && failedCount > 0) {
            return Result<ActionOutput>::err(lastErr);
        }
        ActionOutput out;
        out.partialSuccess = (failedCount > 0);
        return Result<ActionOutput>::ok(std::move(out));
    };

    if (coordinator_) {
        ActionRequest req;
        req.operationKey = "automation:close_app:" + targetName;
        req.module = "automation";
        req.action = std::string(kAuditAction);
        req.target = targetName;
        req.previousStateJson = nlohmann::json({{"count", matches.size()}}).dump();
        req.newStateJson = nlohmann::json({{"state", "closed"}}).dump();
        req.elevated = false;
        req.reversible = false;
        auto res = coordinator_->execute(req, runTermination);
        if (!res) return Result<void>::err(res.error());
        return Result<void>::ok();
    }

    auto res = runTermination();
    if (!res) return Result<void>::err(res.error());
    return Result<void>::ok();
}

// ============================================================================
// 5. ToastAction
// ============================================================================

ToastAction::ToastAction(ToastDispatchCallback onToast)
    : onToast_(std::move(onToast)) {}

Result<ActionPreview> ToastAction::preview(const ActionConfig& cfg) const {
    auto paramsRes = parseParamsJson(cfg.paramsJson, "ToastAction::preview");
    if (!paramsRes) {
        return Result<ActionPreview>::err(paramsRes.error());
    }
    const std::string title = paramsRes.value().value("title", std::string{"Legion Automation"});
    const std::string msg = paramsRes.value().value("message", std::string{});

    ActionPreview pv;
    pv.title = "Show Notification Toast";
    pv.summary = title + (msg.empty() ? "" : (": " + msg));
    pv.risk = ActionRiskLevel::Safe;
    pv.requiresElevation = false;
    pv.reversible = false;
    return Result<ActionPreview>::ok(std::move(pv));
}

Result<void> ToastAction::execute(const ActionConfig& cfg, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<void>::err(Error{ErrorCode::Cancelled, "Toast action cancelled.", 0, "ToastAction::execute"});
    }
    auto paramsRes = parseParamsJson(cfg.paramsJson, "ToastAction::execute");
    if (!paramsRes) {
        return Result<void>::err(paramsRes.error());
    }
    const std::string title = paramsRes.value().value("title", std::string{"Legion Automation"});
    const std::string msg = paramsRes.value().value("message", std::string{});
    if (onToast_) {
        onToast_(title, msg);
    }
    return Result<void>::ok();
}

// ============================================================================
// 6. MacroAction (opt-in + MacroRecursionGuard)
// ============================================================================

MacroAction::MacroAction(
    std::shared_ptr<IMacroSender> sender,
    std::shared_ptr<MacroRecursionGuard> recursionGuard,
    bool optInEnabled,
    std::shared_ptr<ActionCoordinator> coordinator)
    : sender_(std::move(sender))
    , recursionGuard_(std::move(recursionGuard))
    , optInEnabled_(optInEnabled)
    , coordinator_(std::move(coordinator)) {}

namespace {

Result<std::vector<MacroStep>> parseMacroSteps(const nlohmann::json& p) {
    if (!p.contains("steps") || !p["steps"].is_array() || p["steps"].empty()) {
        return Result<std::vector<MacroStep>>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Macro action requires a non-empty steps array.",
            .win32Error = 0,
            .context = "parseMacroSteps",
        });
    }
    if (p["steps"].size() > MacroAction::kMaxMacroSteps) {
        return Result<std::vector<MacroStep>>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Macro exceeds maximum allowed step count (64).",
            .win32Error = 0,
            .context = "parseMacroSteps",
        });
    }

    std::vector<MacroStep> steps;
    steps.reserve(p["steps"].size());
    for (const auto& sj : p["steps"]) {
        if (!sj.is_object()) {
            return Result<std::vector<MacroStep>>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Each macro step must be a JSON object.",
                .win32Error = 0,
                .context = "parseMacroSteps",
            });
        }
        const std::string kind = toLowerAscii(sj.value("kind", std::string{"tap"}));
        MacroStep step;
        if (kind == "down") {
            step.kind = MacroStepKind::KeyDown;
            step.virtualKey = sj.value("vk", static_cast<uint16_t>(0));
        } else if (kind == "up") {
            step.kind = MacroStepKind::KeyUp;
            step.virtualKey = sj.value("vk", static_cast<uint16_t>(0));
        } else if (kind == "tap") {
            step.kind = MacroStepKind::KeyTap;
            step.virtualKey = sj.value("vk", static_cast<uint16_t>(0));
        } else if (kind == "delay") {
            step.kind = MacroStepKind::DelayMs;
            step.delayMs = sj.value("ms", 0u);
            if (step.delayMs > MacroAction::kMaxStepDelayMs) {
                return Result<std::vector<MacroStep>>::err(Error{
                    .code = ErrorCode::InvalidArgument,
                    .message = "Macro delay step exceeds 5000 ms limit.",
                    .win32Error = 0,
                    .context = "parseMacroSteps",
                });
            }
        } else {
            return Result<std::vector<MacroStep>>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Unsupported macro step kind.",
                .win32Error = 0,
                .context = "parseMacroSteps",
            });
        }

        if (step.kind != MacroStepKind::DelayMs && (step.virtualKey == 0u || step.virtualKey > 0xFEu)) {
            return Result<std::vector<MacroStep>>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Macro step requires a valid virtual key code.",
                .win32Error = 0,
                .context = "parseMacroSteps",
            });
        }
        steps.push_back(step);
    }
    return Result<std::vector<MacroStep>>::ok(std::move(steps));
}

} // namespace

Result<ActionPreview> MacroAction::preview(const ActionConfig& cfg) const {
    auto paramsRes = parseParamsJson(cfg.paramsJson, "MacroAction::preview");
    if (!paramsRes) {
        return Result<ActionPreview>::err(paramsRes.error());
    }
    auto stepsRes = parseMacroSteps(paramsRes.value());
    if (!stepsRes) {
        return Result<ActionPreview>::err(stepsRes.error());
    }

    ActionPreview pv;
    pv.title = "Send Keyboard Macro (Opt-In)";
    pv.summary = "Synthesizes " + std::to_string(stepsRes.value().size()) +
                 " keyboard step(s) with hotkey anti-recursion protection.";
    pv.risk = ActionRiskLevel::Caution;
    pv.requiresElevation = false;
    pv.reversible = false;
    return Result<ActionPreview>::ok(std::move(pv));
}

Result<void> MacroAction::execute(const ActionConfig& cfg, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<void>::err(Error{ErrorCode::Cancelled, "Macro cancelled.", 0, "MacroAction::execute"});
    }
    if (!isOptInEnabled()) {
        return Result<void>::err(Error{
            .code = ErrorCode::AccessDenied,
            .message = "Keyboard macros are disabled by default (opt-in setting required).",
            .win32Error = 0,
            .context = "MacroAction::execute",
        });
    }
    if (!sender_) {
        return Result<void>::err(Error{ErrorCode::InternalError, "MacroSender is not configured.", 0, "MacroAction::execute"});
    }
    auto paramsRes = parseParamsJson(cfg.paramsJson, "MacroAction::execute");
    if (!paramsRes) {
        return Result<void>::err(paramsRes.error());
    }
    auto stepsRes = parseMacroSteps(paramsRes.value());
    if (!stepsRes) {
        return Result<void>::err(stepsRes.error());
    }

    auto runMacro = [&]() -> Result<ActionOutput> {
        if (recursionGuard_) {
            auto guardScope = recursionGuard_->enter();
            auto r = sender_->sendMacro(stepsRes.value(), stopToken);
            if (!r) return Result<ActionOutput>::err(r.error());
            return Result<ActionOutput>::ok(ActionOutput{});
        }
        auto r = sender_->sendMacro(stepsRes.value(), stopToken);
        if (!r) return Result<ActionOutput>::err(r.error());
        return Result<ActionOutput>::ok(ActionOutput{});
    };

    if (coordinator_) {
        ActionRequest req;
        req.operationKey = "automation:macro";
        req.module = "automation";
        req.action = std::string(kAuditAction);
        req.target = cfg.actionId.empty() ? "macro" : cfg.actionId;
        req.previousStateJson = "{}";
        req.newStateJson = nlohmann::json({{"stepCount", stepsRes.value().size()}}).dump();
        req.elevated = false;
        req.reversible = false;
        auto res = coordinator_->execute(req, runMacro);
        if (!res) return Result<void>::err(res.error());
        return Result<void>::ok();
    }

    auto res = runMacro();
    if (!res) return Result<void>::err(res.error());
    return Result<void>::ok();
}

// ============================================================================
// 7. PowerShellAction (MANDATORY SHA-256 Content Approval + Job Object)
// ============================================================================

PowerShellAction::PowerShellAction(
    std::shared_ptr<IScriptJobRunner> jobRunner,
    std::shared_ptr<ActionCoordinator> coordinator,
    ScriptOutputCallback outputObserver)
    : jobRunner_(std::move(jobRunner))
    , coordinator_(std::move(coordinator))
    , outputObserver_(std::move(outputObserver)) {}

void PowerShellAction::setOutputObserver(ScriptOutputCallback observer) {
    std::lock_guard<std::mutex> lock(observerMutex_);
    outputObserver_ = std::move(observer);
}

Result<ActionPreview> PowerShellAction::preview(const ActionConfig& cfg) const {
    auto paramsRes = parseParamsJson(cfg.paramsJson, "PowerShellAction::preview");
    if (!paramsRes) {
        return Result<ActionPreview>::err(paramsRes.error());
    }
    const std::string script = paramsRes.value().value("script", std::string{});
    if (script.empty()) {
        return Result<ActionPreview>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "PowerShell action requires non-empty script content.",
            .win32Error = 0,
            .context = "PowerShellAction::preview",
        });
    }

    const std::string sha = computeActionContentSha256(cfg);
    const bool approved = cfg.isApprovalValidForHash(sha);

    ActionPreview pv;
    pv.title = "Execute PowerShell Script (Job Object Sandbox)";
    pv.summary = approved
        ? "Approved script runs with -NoProfile -NonInteractive inside a Win32 Job Object."
        : "UNAPPROVED script: manual preview confirmation is required before execution.";
    pv.risk = ActionRiskLevel::Destructive;
    pv.requiresElevation = false;
    pv.reversible = false;
    pv.diffs.push_back(ActionDiffItem{
        .target = "Content SHA-256",
        .oldValue = approved ? "Approved" : "Not Approved / Modified",
        .newValue = sha,
    });
    return Result<ActionPreview>::ok(std::move(pv));
}

Result<void> PowerShellAction::execute(const ActionConfig& cfg, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<void>::err(Error{ErrorCode::Cancelled, "PowerShell action cancelled.", 0, "PowerShellAction::execute"});
    }
    if (!jobRunner_) {
        return Result<void>::err(Error{ErrorCode::InternalError, "ScriptJobRunner is not configured.", 0, "PowerShellAction::execute"});
    }

    // SECURITY INVARIANT (IAutomationAction.hpp, SECURITY.md §5, TASKS.md LCC-023):
    // Compute fresh SHA-256 over exact current content and verify approvedContentSha256.
    const std::string currentSha256 = computeActionContentSha256(cfg);
    if (!cfg.isApprovalValidForHash(currentSha256)) {
        return Result<void>::err(Error{
            .code = ErrorCode::AccessDenied,
            .message = "PowerShell script is unapproved or modified since preview confirmation.",
            .win32Error = 0,
            .context = "PowerShellAction::execute",
        });
    }

    auto paramsRes = parseParamsJson(cfg.paramsJson, "PowerShellAction::execute");
    if (!paramsRes) {
        return Result<void>::err(paramsRes.error());
    }
    const std::string script = paramsRes.value().value("script", std::string{});
    if (script.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "PowerShell action requires non-empty script content.",
            .win32Error = 0,
            .context = "PowerShellAction::execute",
        });
    }

    ScriptRunRequest runReq;
    runReq.scriptContent = script;
    runReq.workingDirectory = paramsRes.value().value("workingDirectory", std::string{});
    runReq.timeoutMs = std::clamp(cfg.timeoutMs, 100u, 300000u);
    runReq.preferPwsh = paramsRes.value().value("preferPwsh", true);
    {
        std::lock_guard<std::mutex> lock(observerMutex_);
        runReq.onOutput = outputObserver_;
    }

    auto runScript = [&]() -> Result<ActionOutput> {
        auto r = jobRunner_->runScript(runReq, stopToken);
        if (!r) {
            return Result<ActionOutput>::err(r.error());
        }
        const auto& sr = r.value();
        if (sr.cancelled) {
            return Result<ActionOutput>::err(Error{
                .code = ErrorCode::Cancelled,
                .message = "PowerShell script stopped by user; process tree terminated.",
                .win32Error = 0,
                .context = "PowerShellAction::execute",
            });
        }
        if (sr.timedOut) {
            return Result<ActionOutput>::err(Error{
                .code = ErrorCode::Timeout,
                .message = "PowerShell script timed out; process tree terminated.",
                .win32Error = 0,
                .context = "PowerShellAction::execute",
            });
        }
        if (sr.exitCode != 0) {
            return Result<ActionOutput>::err(Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "PowerShell script exited with non-zero code " + std::to_string(sr.exitCode) + ".",
                .win32Error = static_cast<uint32_t>(sr.exitCode),
                .context = "PowerShellAction::execute",
            });
        }
        return Result<ActionOutput>::ok(ActionOutput{
            .resultPayload = nlohmann::json({{"exitCode", sr.exitCode}, {"sha256", currentSha256}}).dump(),
            .partialSuccess = false,
            .statusNote = {},
        });
    };

    if (coordinator_) {
        ActionRequest req;
        req.operationKey = "automation:powershell:" + (cfg.actionId.empty() ? currentSha256.substr(0, 12) : cfg.actionId);
        req.module = "automation";
        req.action = std::string(kAuditAction);
        req.target = cfg.actionId.empty() ? "powershell_script" : cfg.actionId;
        req.previousStateJson = "{}";
        req.newStateJson = nlohmann::json({{"contentSha256", currentSha256}, {"timeoutMs", runReq.timeoutMs}}).dump();
        req.elevated = false;
        req.reversible = false;
        auto res = coordinator_->execute(req, runScript);
        if (!res) return Result<void>::err(res.error());
        return Result<void>::ok();
    }

    auto res = runScript();
    if (!res) return Result<void>::err(res.error());
    return Result<void>::ok();
}

} // namespace lcc::automation
