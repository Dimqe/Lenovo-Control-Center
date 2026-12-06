#include "ScriptApproval.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace lcc::automation {

namespace {

constexpr std::array<uint32_t, 64> kSha256K = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

constexpr uint32_t rotr(uint32_t x, uint32_t n) noexcept {
    return (x >> n) | (x << (32u - n));
}

Result<AutomationProfile> parseProfileJsonImpl(std::string_view jsonText, bool isExternalImport) {
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(jsonText);
    } catch (const std::exception& ex) {
        return Result<AutomationProfile>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = std::string("Invalid automation profile JSON: ") + ex.what(),
            .win32Error = 0,
            .context = "parseProfileJsonImpl",
        });
    }

    if (!root.is_object()) {
        return Result<AutomationProfile>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Automation profile root must be a JSON object.",
            .win32Error = 0,
            .context = "parseProfileJsonImpl",
        });
    }

    AutomationProfile profile;
    profile.schemaVersion = root.value("schemaVersion", 1u);
    profile.id = root.value("id", std::string{});
    profile.name = root.value("name", std::string{});
    profile.enabled = root.value("enabled", true);

    if (profile.id.empty() || profile.name.empty()) {
        return Result<AutomationProfile>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Automation profile requires non-empty id and name.",
            .win32Error = 0,
            .context = "parseProfileJsonImpl",
        });
    }

    if (root.contains("rules") && root["rules"].is_array()) {
        for (const auto& rj : root["rules"]) {
            if (!rj.is_object()) {
                continue;
            }
            AutomationRule rule;
            rule.id = rj.value("id", std::string{});
            rule.name = rj.value("name", std::string{});
            rule.enabled = rj.value("enabled", true);
            rule.requiresReview = rj.value("requiresReview", false);
            rule.triggerType = rj.value("triggerType", std::string{"manual"});
            if (rj.contains("triggerParamsJson") && rj["triggerParamsJson"].is_string()) {
                rule.triggerParamsJson = rj["triggerParamsJson"].get<std::string>();
            } else if (rj.contains("triggerParams") && rj["triggerParams"].is_object()) {
                rule.triggerParamsJson = rj["triggerParams"].dump();
            }
            rule.cooldownMs = rj.value("cooldownMs", 500u);

            bool hasApprovalGatedAction = false;
            if (rj.contains("actions") && rj["actions"].is_array()) {
                for (const auto& aj : rj["actions"]) {
                    if (!aj.is_object()) {
                        continue;
                    }
                    ActionConfig cfg;
                    cfg.actionId = aj.value("actionId", std::string{});
                    cfg.actionType = aj.value("actionType", std::string{});
                    if (aj.contains("paramsJson") && aj["paramsJson"].is_string()) {
                        cfg.paramsJson = aj["paramsJson"].get<std::string>();
                    } else if (aj.contains("params") && aj["params"].is_object()) {
                        cfg.paramsJson = aj["params"].dump();
                    }
                    cfg.timeoutMs = aj.value("timeoutMs", 30000u);
                    cfg.approvedContentSha256 = aj.value("approvedContentSha256", std::string{});

                    if (isExternalImport) {
                        // SECURITY INVARIANT: Imported actions ALWAYS clear approval!
                        cfg.clearApproval();
                    }

                    if (actionRequiresPreviewApproval(cfg.actionType)) {
                        hasApprovalGatedAction = true;
                    }

                    rule.actions.push_back(std::move(cfg));
                }
            }

            if (isExternalImport && hasApprovalGatedAction) {
                rule.enabled = false;
                rule.requiresReview = true;
            }

            if (!rule.id.empty()) {
                profile.rules.push_back(std::move(rule));
            }
        }
    }

    return Result<AutomationProfile>::ok(std::move(profile));
}

} // namespace

std::string computeSha256Hex(std::string_view data) {
    std::array<uint32_t, 8> h = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };

    const uint64_t bitLen = static_cast<uint64_t>(data.size()) * 8ULL;
    const size_t rem = data.size() % 64u;
    const size_t padZeros = (rem < 56u) ? (55u - rem) : (119u - rem);
    const size_t totalLen = data.size() + 1u + padZeros + 8u;

    std::vector<uint8_t> padded;
    padded.reserve(totalLen);
    padded.insert(padded.end(),
        reinterpret_cast<const uint8_t*>(data.data()),
        reinterpret_cast<const uint8_t*>(data.data()) + data.size());
    padded.push_back(0x80u);
    padded.insert(padded.end(), padZeros, 0x00u);
    for (int i = 7; i >= 0; --i) {
        padded.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFFu));
    }

    std::array<uint32_t, 64> w{};
    for (size_t offset = 0; offset < padded.size(); offset += 64u) {
        for (size_t i = 0; i < 16u; ++i) {
            const size_t j = offset + i * 4u;
            w[i] = (static_cast<uint32_t>(padded[j]) << 24u) |
                   (static_cast<uint32_t>(padded[j + 1u]) << 16u) |
                   (static_cast<uint32_t>(padded[j + 2u]) << 8u) |
                   static_cast<uint32_t>(padded[j + 3u]);
        }
        for (size_t i = 16u; i < 64u; ++i) {
            const uint32_t s0 = rotr(w[i - 15u], 7u) ^ rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
            const uint32_t s1 = rotr(w[i - 2u], 17u) ^ rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }

        uint32_t a = h[0];
        uint32_t b = h[1];
        uint32_t c = h[2];
        uint32_t d = h[3];
        uint32_t e = h[4];
        uint32_t f = h[5];
        uint32_t g = h[6];
        uint32_t hh = h[7];

        for (size_t i = 0; i < 64u; ++i) {
            const uint32_t S1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
            const uint32_t S0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;

            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(64u);
    for (uint32_t word : h) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            hex.push_back(kHex[(word >> shift) & 0xFu]);
        }
    }
    return hex;
}

std::string computeActionContentSha256(const ActionConfig& cfg) {
    std::string canonical;
    canonical.reserve(cfg.actionType.size() + 1u + cfg.paramsJson.size());
    canonical.append(cfg.actionType);
    canonical.push_back('\n');
    canonical.append(cfg.paramsJson);
    return computeSha256Hex(canonical);
}

void approveActionContent(ActionConfig& cfg) {
    cfg.approvedContentSha256 = computeActionContentSha256(cfg);
}

bool isActionContentApproved(const ActionConfig& cfg) noexcept {
    try {
        return cfg.isApprovalValidForHash(computeActionContentSha256(cfg));
    } catch (...) {
        return false;
    }
}

bool actionRequiresPreviewApproval(std::string_view actionType) noexcept {
    return actionType == "powershell";
}

std::string serializeProfileToJson(const AutomationProfile& profile) {
    nlohmann::json rulesArr = nlohmann::json::array();
    for (const auto& r : profile.rules) {
        nlohmann::json actionsArr = nlohmann::json::array();
        for (const auto& a : r.actions) {
            actionsArr.push_back({
                {"actionId", a.actionId},
                {"actionType", a.actionType},
                {"paramsJson", a.paramsJson},
                {"timeoutMs", a.timeoutMs},
                {"approvedContentSha256", a.approvedContentSha256},
            });
        }
        rulesArr.push_back({
            {"id", r.id},
            {"name", r.name},
            {"enabled", r.enabled},
            {"requiresReview", r.requiresReview},
            {"triggerType", r.triggerType},
            {"triggerParamsJson", r.triggerParamsJson},
            {"cooldownMs", r.cooldownMs},
            {"actions", std::move(actionsArr)},
        });
    }

    nlohmann::json root = {
        {"schemaVersion", profile.schemaVersion},
        {"id", profile.id},
        {"name", profile.name},
        {"enabled", profile.enabled},
        {"rules", std::move(rulesArr)},
    };
    return root.dump(2);
}

Result<AutomationProfile> deserializeLocalProfileJson(std::string_view jsonText) {
    return parseProfileJsonImpl(jsonText, false);
}

Result<AutomationProfile> importExternalProfileJson(std::string_view jsonText) {
    return parseProfileJsonImpl(jsonText, true);
}

} // namespace lcc::automation
