#pragma once

#include "HardwareTypes.hpp"

#include <functional>
#include <string>
#include <vector>

namespace lcc::platform::win32 {

/// Standard-user (`asInvoker`) logical volume inventory provider.
///
/// IMPORTANT (RS-03): NVMe/SATA SMART & temperature IOCTL queries
/// (`IOCTL_STORAGE_QUERY_PROPERTY`) are intentionally deferred until Research
/// Spike `RS-03` is VERIFIED in `DEPENDENCIES.md`. This provider never invents
/// unverified IOCTLs or fake temperatures.
class StorageInfoProvider final {
public:
    using VolumeEnumerator = std::function<std::vector<hardware::LogicalVolumeInfo>()>;

    StorageInfoProvider();
    explicit StorageInfoProvider(VolumeEnumerator customEnumerator);

    [[nodiscard]] hardware::StorageInventory readInventory() const;

private:
    VolumeEnumerator enumerator_;
};

} // namespace lcc::platform::win32
