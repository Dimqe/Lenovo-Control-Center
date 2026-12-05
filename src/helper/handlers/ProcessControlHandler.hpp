#pragma once

#include "HelperServer.hpp"
#include "ProcessSnapshotService.hpp"

#include <memory>

namespace lcc::helper {

/// Elevated Helper command handler for `process.terminate_elevated` and
/// `process.set_priority_elevated`.
///
/// Security guarantee (SECURITY.md §5 / TASKS.md LCC-015):
/// Independently re-verifies (PID + CreationTime) and ProtectedProcessGuard on
/// the elevated Helper side before executing any mutation. Realtime priority is
/// never expressible or permitted.
class ProcessControlHandler final : public IHelperCommandHandler {
public:
    ProcessControlHandler(
        PrivilegedCommand handledCommand,
        std::shared_ptr<processes::ProcessSnapshotService> service);

    [[nodiscard]] PrivilegedCommand supportedCommand() const noexcept override;
    [[nodiscard]] Result<std::string> execute(const lcc::ipc::ValidatedCommand& command) override;

private:
    PrivilegedCommand handledCommand_;
    std::shared_ptr<processes::ProcessSnapshotService> service_;
};

} // namespace lcc::helper
