#include "HardwareInventoryService.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <sstream>
#include <utility>

namespace lcc::hardware {

namespace {

[[nodiscard]] int64_t nowUtcMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

[[nodiscard]] std::string availabilityToString(SensorAvailability a) {
    switch (a) {
        case SensorAvailability::Available: return "available";
        case SensorAvailability::Stale: return "stale";
        case SensorAvailability::ReadError: return "read_error";
        case SensorAvailability::TimedOut: return "timed_out";
        case SensorAvailability::Unavailable:
        default: return "unavailable";
    }
}

[[nodiscard]] std::string maybeMask(const std::string& serial, bool mask) {
    if (!mask) {
        return serial;
    }
    return HardwareInventoryService::maskSerial(serial);
}

[[nodiscard]] std::string formatOptionalU32(const std::optional<uint32_t>& val, const char* unit) {
    if (!val.has_value()) {
        return "Unknown (BIOS)";
    }
    return std::to_string(*val) + " " + unit;
}

} // namespace

HardwareInventoryService::HardwareInventoryService(HardwareAdapters adapters)
    : adapters_(std::move(adapters)) {}

HardwareInventorySnapshot HardwareInventoryService::capture() const {
    HardwareInventorySnapshot snap;
    snap.capturedUtcMs = nowUtcMs();

    if (adapters_.readSmbios) {
        auto res = adapters_.readSmbios();
        if (res.hasValue()) {
            snap.smbios = std::move(res).value();
            snap.smbiosError = ErrorCode::None;
        } else {
            snap.smbiosError = res.error().code;
        }
    } else {
        snap.smbiosError = ErrorCode::UnsupportedHardware;
    }

    if (adapters_.readCpuTopology) {
        auto res = adapters_.readCpuTopology();
        if (res.hasValue()) {
            snap.cpu = std::move(res).value();
            snap.cpuError = ErrorCode::None;
        } else {
            snap.cpuError = res.error().code;
        }
    } else {
        snap.cpuError = ErrorCode::UnsupportedHardware;
    }

    if (adapters_.readStorage) {
        snap.storage = adapters_.readStorage();
    }

    const std::string manufacturer = snap.smbios.has_value()
        ? snap.smbios->system.manufacturer
        : std::string{};
    if (adapters_.readLenovoOem) {
        snap.lenovoOem = adapters_.readLenovoOem(manufacturer);
    }

    return snap;
}

std::string HardwareInventoryService::maskSerial(const std::string& serial) {
    if (serial.empty()) {
        return {};
    }
    if (serial.size() <= 4) {
        return "[MASKED]";
    }
    return "****" + serial.substr(serial.size() - 4);
}

std::string HardwareInventoryService::exportJson(
    const HardwareInventorySnapshot& snapshot,
    ExportOptions options) {
    nlohmann::json root;
    root["capturedUtcMs"] = snapshot.capturedUtcMs;
    root["serialsMasked"] = options.maskSerialNumbers;

    if (snapshot.smbios.has_value()) {
        const auto& sm = *snapshot.smbios;
        nlohmann::json smJson;
        smJson["version"] = std::to_string(sm.majorVersion) + "." + std::to_string(sm.minorVersion);
        smJson["bios"] = {
            {"vendor", sm.bios.vendor},
            {"version", sm.bios.version},
            {"releaseDate", sm.bios.releaseDate}
        };
        smJson["system"] = {
            {"manufacturer", sm.system.manufacturer},
            {"productName", sm.system.productName},
            {"version", sm.system.version},
            {"serialNumber", maybeMask(sm.system.serialNumber, options.maskSerialNumbers)},
            {"skuNumber", sm.system.skuNumber},
            {"family", sm.system.family}
        };
        smJson["baseboard"] = {
            {"manufacturer", sm.baseboard.manufacturer},
            {"product", sm.baseboard.product},
            {"version", sm.baseboard.version},
            {"serialNumber", maybeMask(sm.baseboard.serialNumber, options.maskSerialNumbers)}
        };

        nlohmann::json devicesJson = nlohmann::json::array();
        for (const auto& d : sm.memoryDevices) {
            nlohmann::json dj;
            dj["deviceLocator"] = d.deviceLocator;
            dj["bankLocator"] = d.bankLocator;
            dj["manufacturer"] = d.manufacturer;
            dj["serialNumber"] = maybeMask(d.serialNumber, options.maskSerialNumbers);
            dj["partNumber"] = d.partNumber;
            dj["memoryType"] = d.memoryType;
            dj["formFactor"] = d.formFactor;
            dj["sizeBytes"] = d.sizeBytes;
            dj["populated"] = d.populated;
            dj["speedMTs"] = d.speedMTs.has_value() ? nlohmann::json(*d.speedMTs) : nlohmann::json(nullptr);
            dj["configuredSpeedMTs"] = d.configuredSpeedMTs.has_value()
                ? nlohmann::json(*d.configuredSpeedMTs)
                : nlohmann::json(nullptr);
            dj["configuredVoltageMv"] = d.configuredVoltageMv.has_value()
                ? nlohmann::json(*d.configuredVoltageMv)
                : nlohmann::json(nullptr);
            devicesJson.push_back(std::move(dj));
        }
        smJson["memoryDevices"] = std::move(devicesJson);
        root["smbios"] = std::move(smJson);
    } else {
        root["smbios"] = nullptr;
    }

    if (snapshot.cpu.has_value()) {
        const auto& c = *snapshot.cpu;
        nlohmann::json cachesJson = nlohmann::json::array();
        for (const auto& cache : c.caches) {
            cachesJson.push_back({
                {"level", cache.level},
                {"type", cache.type},
                {"sizeBytes", cache.sizeBytes},
                {"instanceCount", cache.instanceCount}
            });
        }
        root["cpu"] = {
            {"brandName", c.brandName},
            {"identifier", c.identifier},
            {"nominalMhz", c.nominalMhz},
            {"packageCount", c.packageCount},
            {"physicalCoreCount", c.physicalCoreCount},
            {"logicalProcessorCount", c.logicalProcessorCount},
            {"performanceCoreCount", c.performanceCoreCount},
            {"efficiencyCoreCount", c.efficiencyCoreCount},
            {"numaNodeCount", c.numaNodeCount},
            {"caches", std::move(cachesJson)}
        };
    } else {
        root["cpu"] = nullptr;
    }

    nlohmann::json volsJson = nlohmann::json::array();
    for (const auto& v : snapshot.storage.volumes) {
        volsJson.push_back({
            {"rootPath", v.rootPath},
            {"volumeName", v.volumeName},
            {"fileSystem", v.fileSystem},
            {"driveType", v.driveType},
            {"totalBytes", v.totalBytes},
            {"freeBytes", v.freeBytes},
            {"accessible", v.accessible}
        });
    }
    root["storage"] = {
        {"volumes", std::move(volsJson)},
        {"smartAvailability", availabilityToString(snapshot.storage.smartAvailability)},
        {"smartUnavailableReason", snapshot.storage.smartUnavailableReason}
    };

    root["lenovoOem"] = {
        {"isLenovoHardware", snapshot.lenovoOem.isLenovoHardware},
        {"wmiAvailability", availabilityToString(snapshot.lenovoOem.wmiAvailability)},
        {"unavailableReason", snapshot.lenovoOem.unavailableReason}
    };

    return root.dump(2);
}

std::string HardwareInventoryService::exportMarkdown(
    const HardwareInventorySnapshot& snapshot,
    ExportOptions options) {
    std::ostringstream oss;
    oss << "# Legion Control Center — Hardware Inventory Report\n\n";

    if (snapshot.cpu.has_value()) {
        const auto& c = *snapshot.cpu;
        oss << "## CPU\n"
            << "- **Model:** " << (c.brandName.empty() ? "Unknown" : c.brandName) << "\n"
            << "- **Physical Cores / Logical Processors:** " << c.physicalCoreCount
            << " / " << c.logicalProcessorCount << "\n";
        if (c.efficiencyCoreCount > 0) {
            oss << "- **Hybrid Topology:** " << c.performanceCoreCount
                << " P-cores / " << c.efficiencyCoreCount << " E-cores\n";
        }
        oss << "\n";
    }

    if (snapshot.smbios.has_value()) {
        const auto& sm = *snapshot.smbios;
        oss << "## System & Baseboard (SMBIOS " << static_cast<int>(sm.majorVersion)
            << "." << static_cast<int>(sm.minorVersion) << ")\n"
            << "- **System:** " << sm.system.manufacturer << " " << sm.system.productName << "\n"
            << "- **System Serial:** " << maybeMask(sm.system.serialNumber, options.maskSerialNumbers) << "\n"
            << "- **Baseboard:** " << sm.baseboard.manufacturer << " " << sm.baseboard.product << "\n"
            << "- **Baseboard Serial:** " << maybeMask(sm.baseboard.serialNumber, options.maskSerialNumbers) << "\n"
            << "- **BIOS:** " << sm.bios.vendor << " " << sm.bios.version << " (" << sm.bios.releaseDate << ")\n\n";

        oss << "## Memory (SMBIOS Type 17 — Static Firmware Data)\n";
        for (const auto& d : sm.memoryDevices) {
            if (!d.populated) {
                continue;
            }
            oss << "- **" << d.deviceLocator << ":** "
                << (d.sizeBytes / (1024ULL * 1024ULL)) << " MiB " << d.memoryType
                << " | Rated: " << formatOptionalU32(d.speedMTs, "MT/s")
                << " | Configured: " << formatOptionalU32(d.configuredSpeedMTs, "MT/s")
                << " | Voltage: " << formatOptionalU32(d.configuredVoltageMv, "mV")
                << " | Serial: " << maybeMask(d.serialNumber, options.maskSerialNumbers) << "\n";
        }
        oss << "\n";
    }

    oss << "## Storage\n";
    for (const auto& v : snapshot.storage.volumes) {
        oss << "- **" << v.rootPath << "** (" << v.driveType << ", " << v.fileSystem << "): ";
        if (v.accessible) {
            oss << (v.freeBytes / (1024ULL * 1024ULL * 1024ULL)) << " GiB free / "
                << (v.totalBytes / (1024ULL * 1024ULL * 1024ULL)) << " GiB total\n";
        } else {
            oss << "Unavailable\n";
        }
    }
    oss << "- **SMART / Temperatures:** " << availabilityToString(snapshot.storage.smartAvailability)
        << " (" << snapshot.storage.smartUnavailableReason << ")\n\n";

    oss << "## Lenovo OEM WMI\n"
        << "- **Status:** " << availabilityToString(snapshot.lenovoOem.wmiAvailability)
        << " (" << snapshot.lenovoOem.unavailableReason << ")\n";

    return oss.str();
}

} // namespace lcc::hardware
