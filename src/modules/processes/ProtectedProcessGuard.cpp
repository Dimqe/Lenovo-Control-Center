#include "ProtectedProcessGuard.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>

namespace lcc::processes {

ProtectedProcessGuard::ProtectedProcessGuard(uint32_t selfPid)
    : selfPid_(selfPid) {
    seedBuiltInDefaults();
}

void ProtectedProcessGuard::seedBuiltInDefaults() {
    protectedPids_.insert(0u);
    protectedPids_.insert(4u);

    static constexpr const char* kDefaults[] = {
        "system",
        "registry",
        "memory compression",
        "smss.exe",
        "csrss.exe",
        "wininit.exe",
        "services.exe",
        "lsass.exe",
        "lsm.exe",
        "winlogon.exe",
        "dwm.exe",
        "svchost.exe",
        "fontdrvhost.exe",
        "sihost.exe",
        "msmpeng.exe",
        "mpdefendercoreservice.exe",
        "securityhealthservice.exe",
        "legion-ui.exe",
        "legion-helper.exe"
    };
    for (const char* name : kDefaults) {
        protectedNames_.insert(name);
    }
}

std::string ProtectedProcessGuard::normalizeImageName(std::string_view name) {
    // Strip any directory prefix just in case a full path was passed.
    const size_t slash = name.find_last_of("\\/");
    const std::string_view base = (slash == std::string_view::npos) ? name : name.substr(slash + 1);
    std::string out(base);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

Result<void> ProtectedProcessGuard::loadRulesFromFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return Result<void>::err(Error{
            ErrorCode::NotFound,
            "Protected processes rule file not found; using built-in defaults.",
            0,
            "ProtectedProcessGuard::loadRulesFromFile"});
    }
    const std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return loadRulesFromJson(content);
}

Result<void> ProtectedProcessGuard::loadRulesFromJson(std::string_view jsonText) {
    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(jsonText);
    } catch (const std::exception&) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Malformed protected_processes.json.",
            0,
            "JSON parse error"});
    }

    if (!doc.is_object()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "protected_processes.json root must be an object.",
            0,
            "Invalid JSON root"});
    }

    if (doc.contains("protectedPids") && doc["protectedPids"].is_array()) {
        for (const auto& item : doc["protectedPids"]) {
            if (item.is_number_unsigned()) {
                protectedPids_.insert(item.get<uint32_t>());
            }
        }
    }

    if (doc.contains("protectedImageNames") && doc["protectedImageNames"].is_array()) {
        for (const auto& item : doc["protectedImageNames"]) {
            if (item.is_string()) {
                const std::string norm = normalizeImageName(item.get<std::string>());
                if (!norm.empty()) {
                    protectedNames_.insert(norm);
                }
            }
        }
    }

    return Result<void>::ok();
}

bool ProtectedProcessGuard::isProtected(const ProcessInfo& info) const noexcept {
    return isProtectedByIdentity(info.pid, info.name, info.isProtectedCritical);
}

bool ProtectedProcessGuard::isProtectedByIdentity(
    uint32_t pid,
    std::string_view imageName,
    bool isOsCritical) const noexcept {
    if (isOsCritical) {
        return true;
    }
    if (selfPid_ != 0 && pid == selfPid_) {
        return true;
    }
    if (protectedPids_.contains(pid)) {
        return true;
    }
    const std::string norm = normalizeImageName(imageName);
    return !norm.empty() && protectedNames_.contains(norm);
}

Result<void> ProtectedProcessGuard::validateMutationTarget(
    const ProcessInfo& liveTarget,
    uint32_t expectedPid,
    uint64_t expectedCreationTimeFileTime) const {
    if (expectedPid == 0 || expectedCreationTimeFileTime == 0) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Process PID and creation time must be non-zero.",
            0,
            "Invalid target identity"});
    }
    if (liveTarget.pid != expectedPid
        || liveTarget.creationTimeFileTime != expectedCreationTimeFileTime) {
        return Result<void>::err(Error{
            ErrorCode::StaleTarget,
            "Target process identity changed (PID reuse detected).",
            0,
            "PID or CreationTime mismatch"});
    }
    if (isProtected(liveTarget)) {
        return Result<void>::err(Error{
            ErrorCode::ProtectedTarget,
            "Action blocked: target is a protected critical process.",
            0,
            "ProtectedProcessGuard blocked mutation"});
    }
    return Result<void>::ok();
}

} // namespace lcc::processes
