#include "LenovoWmiReader.hpp"

#include <algorithm>
#include <cctype>
#include <string>

namespace lcc::platform::win32 {

hardware::LenovoOemInfo LenovoWmiReader::readStatus(const std::string& systemManufacturer) {
    std::string lower = systemManufacturer;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    hardware::LenovoOemInfo info;
    info.isLenovoHardware = (lower.find("lenovo") != std::string::npos);
    info.wmiAvailability = SensorAvailability::Unavailable;
    if (!info.isLenovoHardware) {
        info.unavailableReason = "Unavailable: non-Lenovo hardware";
    } else {
        info.unavailableReason = "Deferred: blocked by unverified Research Spike RS-06";
    }
    return info;
}

} // namespace lcc::platform::win32
