#pragma once

#include "HardwareTypes.hpp"

#include <string>

namespace lcc::platform::win32 {

/// Read-only Lenovo WMI adapter boundary.
///
/// IMPORTANT (RS-06): `root\WMI` / `LENOVO_GAMEZONE_DATA` schema queries are
/// intentionally deferred until Research Spike `RS-06` is VERIFIED in
/// `DEPENDENCIES.md`. On non-Lenovo devices this cleanly reports `Unavailable`
/// with zero WMI overhead or errors.
class LenovoWmiReader final {
public:
    [[nodiscard]] static hardware::LenovoOemInfo readStatus(
        const std::string& systemManufacturer);
};

} // namespace lcc::platform::win32
