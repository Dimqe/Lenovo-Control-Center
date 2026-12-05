#pragma once

#include "CleanerService.hpp"
#include "HelperServer.hpp"

#include <memory>

namespace lcc::helper {

/// Elevated Helper command handler for `cleaner.purge_windows_temp`.
///
/// Security guarantee (SECURITY.md §2, §5 / TASKS.md LCC-018):
/// Strictly ignores any external path input (none is permitted by the allowlist
/// schema); resolves canonical `%SystemRoot%\Temp` internally, enforces
/// minAgeHours >= 24, skips reparse points, and reports partial_success for
/// locked files.
class TempCleanerHandler final : public IHelperCommandHandler {
public:
    explicit TempCleanerHandler(std::shared_ptr<optimizer::ITempCleanerAdapter> adapter);

    [[nodiscard]] PrivilegedCommand supportedCommand() const noexcept override;
    [[nodiscard]] Result<std::string> execute(const lcc::ipc::ValidatedCommand& command) override;

private:
    std::shared_ptr<optimizer::ITempCleanerAdapter> adapter_;
};

} // namespace lcc::helper
