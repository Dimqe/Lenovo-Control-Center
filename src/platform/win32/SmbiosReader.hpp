#pragma once

#include "HardwareTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <span>

namespace lcc::platform::win32 {

/// Bounds-checked SMBIOS parser (Types 0, 1, 2, 16, 17) reading via
/// GetSystemFirmwareTable('RSMB', 0, ...) under Standard User (`asInvoker`).
class SmbiosReader final {
public:
    /// Reads and parses the local machine's raw SMBIOS firmware table.
    [[nodiscard]] static Result<hardware::SmbiosSnapshot> readSystem();

    /// Pure bounds-checked parser over a RawSMBIOSData binary buffer (8-byte header
    /// followed by SMBIOS structures). Never reads out of bounds on malformed input.
    [[nodiscard]] static Result<hardware::SmbiosSnapshot> parseRawSmbios(
        std::span<const uint8_t> rawBuffer);
};

} // namespace lcc::platform::win32
