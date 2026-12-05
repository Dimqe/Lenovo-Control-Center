#include "HelperServer.hpp"

#include "lcc/ipc/MutualSecurityVerifier.hpp"
#include "lcc/services/Logger.hpp"

#include <windows.h>
#include <shellapi.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

bool convertWideArgToUtf8(const wchar_t* wide, std::string& out) {
    if (wide == nullptr) {
        return false;
    }
    const int wideLen = lstrlenW(wide);
    if (wideLen == 0) {
        out.clear();
        return true;
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        wide, wideLen,
        nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return false;
    }
    out.assign(static_cast<size_t>(needed), '\0');
    return WideCharToMultiByte(
               CP_UTF8, WC_ERR_INVALID_CHARS,
               wide, wideLen,
               out.data(), needed, nullptr, nullptr) == needed;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argvW = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argvW == nullptr || argc <= 0) {
        return static_cast<int>(lcc::helper::HelperExitCode::InvalidArguments);
    }

    std::vector<std::string> utf8Storage;
    utf8Storage.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        std::string converted;
        if (!convertWideArgToUtf8(argvW[i], converted)) {
            LocalFree(argvW);
            return static_cast<int>(lcc::helper::HelperExitCode::InvalidArguments);
        }
        utf8Storage.push_back(std::move(converted));
    }
    LocalFree(argvW);

    std::vector<std::string_view> argViews;
    argViews.reserve(utf8Storage.size());
    for (const auto& s : utf8Storage) {
        argViews.emplace_back(s);
    }

    // Strict CLI validation before initializing logging or touching IPC.
    auto cliRes = lcc::helper::parseHelperCommandLine(argViews);
    if (!cliRes.hasValue()) {
        return static_cast<int>(lcc::helper::HelperExitCode::InvalidArguments);
    }

    // Best-effort rotating logger (%LOCALAPPDATA%\LegionControlCenter\logs\legion-helper.log).
    (void)lcc::Logger::init(lcc::Logger::defaultLogDirectory(), "legion-helper");

    if (!lcc::ipc::MutualSecurityVerifier::isUnsignedDevAllowedInBuild()
        && lcc::ipc::MutualSecurityVerifier::configuredReleaseCertPin().empty()) {
        if (auto log = lcc::Logger::get()) {
            log->warn(
                "legion-helper starting without configured LCC_RELEASE_CERT_SHA256 pin; "
                "peer authentication will fail closed as required by Release security policy");
        }
    }

    auto configRes = lcc::helper::HelperServer::createProductionConfig(std::move(cliRes).value().pipeId);
    if (!configRes.hasValue()) {
        if (auto log = lcc::Logger::get()) {
            log->error("legion-helper failed to initialize production config (errorCode={} win32={})",
                       static_cast<int32_t>(configRes.error().code),
                       configRes.error().win32Error);
        }
        lcc::Logger::shutdown();
        return static_cast<int>(lcc::helper::HelperExitCode::InitializationFailed);
    }

    lcc::helper::HelperServer server(std::move(configRes).value());
    const lcc::helper::HelperRunResult runRes = server.run();

    lcc::Logger::shutdown();
    return static_cast<int>(runRes.exitCode);
}
