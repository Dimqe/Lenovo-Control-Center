#pragma once

#include "HardwareTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <functional>
#include <string>

namespace lcc::hardware {

/// Injectable platform adapters for HardwareInventoryService (Layer 3 remains
/// strictly free of <windows.h> and fully unit-testable).
struct HardwareAdapters {
    std::function<Result<SmbiosSnapshot>()> readSmbios;
    std::function<Result<CpuTopologyInfo>()> readCpuTopology;
    std::function<StorageInventory()> readStorage;
    std::function<LenovoOemInfo(const std::string& systemManufacturer)> readLenovoOem;
};

/// Aggregates hardware inventory (SMBIOS, CPU topology, Storage, optional OEM info)
/// and exports diagnostic reports in JSON or Markdown with optional serial masking.
class HardwareInventoryService final {
public:
    explicit HardwareInventoryService(HardwareAdapters adapters);

    [[nodiscard]] HardwareInventorySnapshot capture() const;

    [[nodiscard]] static std::string maskSerial(const std::string& serial);
    [[nodiscard]] static std::string exportJson(
        const HardwareInventorySnapshot& snapshot,
        ExportOptions options = {});
    [[nodiscard]] static std::string exportMarkdown(
        const HardwareInventorySnapshot& snapshot,
        ExportOptions options = {});

private:
    HardwareAdapters adapters_;
};

} // namespace lcc::hardware
