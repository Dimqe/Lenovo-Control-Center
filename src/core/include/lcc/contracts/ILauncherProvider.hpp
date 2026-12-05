#pragma once

#include "lcc/contracts/LauncherTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace lcc {

/// Contract for App Launcher item providers (installed apps, files, commands).
///
/// Threading & encoding:
/// - collectItems() performs blocking I/O on worker threads (never on the UI
///   thread) and MUST honor stopToken.
/// - executeItem() performs OS launch / shell operations and MUST NOT block the
///   UI thread.
/// - All std::string values (including paths and URIs) are UTF-8 encoded.
class ILauncherProvider {
public:
    virtual ~ILauncherProvider() = default;
    virtual std::string providerId() const = 0;
    virtual Result<std::vector<LauncherItem>> collectItems(std::stop_token stopToken) = 0;
    virtual Result<void> executeItem(const LauncherItem& item, bool runElevated) = 0;
};

} // namespace lcc
