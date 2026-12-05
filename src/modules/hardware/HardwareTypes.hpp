#pragma once

#include "lcc/contracts/TelemetryTypes.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lcc::hardware {

struct BiosInfo {
    std::string vendor;
    std::string version;
    std::string releaseDate;
};

struct SystemInfo {
    std::string manufacturer;
    std::string productName;
    std::string version;
    std::string serialNumber;
    std::string skuNumber;
    std::string family;
};

struct BaseboardInfo {
    std::string manufacturer;
    std::string product;
    std::string version;
    std::string serialNumber;
};

struct MemoryArrayInfo {
    uint64_t maxCapacityBytes{0};
    uint16_t numberOfDevices{0};
};

/// Static firmware data from SMBIOS Type 17 (boot-time BIOS snapshot, NOT a live frequency sensor).
struct MemoryDeviceInfo {
    std::string deviceLocator;
    std::string bankLocator;
    std::string manufacturer;
    std::string serialNumber;
    std::string partNumber;
    std::string memoryType;
    std::string formFactor;
    uint64_t sizeBytes{0};
    bool populated{false};
    /// Nominal module rated speed in MT/s (std::nullopt if BIOS reports 0 or 0xFFFF).
    std::optional<uint32_t> speedMTs;
    /// BIOS-configured speed in MT/s (std::nullopt if BIOS reports 0 or 0xFFFF).
    std::optional<uint32_t> configuredSpeedMTs;
    /// Configured voltage in millivolts (std::nullopt if BIOS reports 0 — common for LPDDR5/LPDDR5X).
    std::optional<uint32_t> configuredVoltageMv;
};

struct SmbiosSnapshot {
    uint8_t majorVersion{0};
    uint8_t minorVersion{0};
    BiosInfo bios;
    SystemInfo system;
    BaseboardInfo baseboard;
    std::vector<MemoryArrayInfo> memoryArrays;
    std::vector<MemoryDeviceInfo> memoryDevices;
    uint32_t parsedStructureCount{0};
    uint32_t malformedStructureCount{0};
};

struct CpuCacheInfo {
    uint8_t level{0};
    std::string type; // "Unified", "Instruction", "Data", "Trace"
    uint64_t sizeBytes{0};
    uint32_t instanceCount{0};
};

struct CpuTopologyInfo {
    std::string brandName;
    std::string identifier;
    uint32_t nominalMhz{0};
    uint32_t packageCount{0};
    uint32_t physicalCoreCount{0};
    uint32_t logicalProcessorCount{0};
    uint32_t performanceCoreCount{0};
    uint32_t efficiencyCoreCount{0};
    uint32_t numaNodeCount{0};
    std::vector<CpuCacheInfo> caches;
};

struct LogicalVolumeInfo {
    std::string rootPath;   // e.g. "C:\\"
    std::string volumeName; // UTF-8 volume label
    std::string fileSystem; // e.g. "NTFS"
    std::string driveType;  // "Fixed", "Removable", "Network", etc.
    uint64_t totalBytes{0};
    uint64_t freeBytes{0};
    bool accessible{false};
    ErrorCode errorCode{ErrorCode::None};
};

struct StorageInventory {
    std::vector<LogicalVolumeInfo> volumes;
    /// NVMe/SATA SMART & temperatures are deferred until Research Spike RS-03 is VERIFIED.
    SensorAvailability smartAvailability{SensorAvailability::Unavailable};
    std::string smartUnavailableReason{"Deferred: blocked by unverified Research Spike RS-03"};
};

struct LenovoOemInfo {
    bool isLenovoHardware{false};
    SensorAvailability wmiAvailability{SensorAvailability::Unavailable};
    std::string unavailableReason{"Deferred: blocked by unverified Research Spike RS-06"};
};

struct HardwareInventorySnapshot {
    int64_t capturedUtcMs{0};
    std::optional<SmbiosSnapshot> smbios;
    ErrorCode smbiosError{ErrorCode::None};
    std::optional<CpuTopologyInfo> cpu;
    ErrorCode cpuError{ErrorCode::None};
    StorageInventory storage;
    LenovoOemInfo lenovoOem;
};

struct ExportOptions {
    bool maskSerialNumbers{true};
};

} // namespace lcc::hardware
