#pragma once

#include "HelperServer.hpp"
#include "StartupService.hpp"

#include <memory>

namespace lcc::helper {

/// Elevated Helper command handler for `startup.set_hklm_enabled`.
///
/// Security guarantee (SECURITY.md §3, §5 / TASKS.md LCC-017):
/// Independently re-validates scope, entryName, target existence, protected
/// Windows security entries, system scheduled tasks, and StartupApproved
/// binary format on the elevated Helper side without trusting UI payloads.
class StartupHandler final : public IHelperCommandHandler {
public:
    explicit StartupHandler(std::shared_ptr<optimizer::IStartupAdapter> adapter);

    [[nodiscard]] PrivilegedCommand supportedCommand() const noexcept override;
    [[nodiscard]] Result<std::string> execute(const lcc::ipc::ValidatedCommand& command) override;

private:
    std::shared_ptr<optimizer::IStartupAdapter> adapter_;
};

} // namespace lcc::helper
