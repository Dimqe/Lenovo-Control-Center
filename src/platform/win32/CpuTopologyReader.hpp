#pragma once

#include "HardwareTypes.hpp"
#include "lcc/contracts/Result.hpp"

namespace lcc::platform::win32 {

/// Reads CPU core/thread/cache/NUMA topology via GetLogicalProcessorInformationEx
/// and read-only processor brand strings under Standard User (`asInvoker`).
class CpuTopologyReader final {
public:
    [[nodiscard]] static Result<hardware::CpuTopologyInfo> readSystem();
};

} // namespace lcc::platform::win32
