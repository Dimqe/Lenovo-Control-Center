#include "StartupService.hpp"
#include "StartupWin32Adapter.hpp"
#include "handlers/StartupHandler.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/ipc/CommandAllowlistValidator.hpp"
#include "lcc/services/RollbackEngine.hpp"

#include <gtest/gtest.h>
#include <windows.h>

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using lcc::AuditEntry;
using lcc::AuditResult;
using lcc::Error;
using lcc::ErrorCode;
using lcc::IAuditRepository;
using lcc::IPrivilegedActionClient;
using lcc::PrivilegedCommand;
using lcc::Result;
using lcc::RollbackEngine;
using lcc::RollbackMode;
using namespace lcc::optimizer;

class InMemoryAuditRepository final : public IAuditRepository {
public:
    int64_t nextId{1};
    std::vector<AuditEntry> entries;

    Result<int64_t> append(const AuditEntry& entry) override {
        AuditEntry copy = entry;
        copy.id = nextId++;
        entries.push_back(copy);
        return Result<int64_t>::ok(copy.id);
    }

    Result<void> updateResult(
        int64_t auditId,
        AuditResult status,
        std::string_view errorMessage) override {
        for (auto& e : entries) {
            if (e.id == auditId) {
                e.resultStatus = status;
                e.errorMessage = std::string(errorMessage);
                return Result<void>::ok();
            }
        }
        return Result<void>::err(Error{ErrorCode::NotFound, "Audit entry not found", 0, "test"});
    }

    Result<std::vector<AuditEntry>> queryRecent(size_t, std::optional<std::string_view>) override {
        return Result<std::vector<AuditEntry>>::ok(entries);
    }

    Result<std::optional<AuditEntry>> findById(int64_t auditId) override {
        for (const auto& e : entries) {
            if (e.id == auditId) {
                return Result<std::optional<AuditEntry>>::ok(e);
            }
        }
        return Result<std::optional<AuditEntry>>::ok(std::nullopt);
    }

    Result<void> markRolledBack(int64_t auditId) override {
        for (auto& e : entries) {
            if (e.id == auditId) {
                e.rolledBack = true;
                return Result<void>::ok();
            }
        }
        return Result<void>::err(Error{ErrorCode::NotFound, "Audit entry not found", 0, "test"});
    }
};

class FakeStartupAdapter final : public IStartupAdapter {
public:
    std::map<std::string, StartupEntry> store;
    uint64_t fakeFileTime{0x01DB45C112358C2BULL};
    int writeCalls{0};
    int deleteCalls{0};
    int taskToggleCalls{0};

    void put(StartupEntry& e) {
        StartupService::applyPolicy(e);
        store[e.id] = e;
    }

    Result<std::vector<StartupEntry>> enumerateEntries() override {
        std::vector<StartupEntry> out;
        for (const auto& [_, e] : store) {
            out.push_back(e);
        }
        return Result<std::vector<StartupEntry>>::ok(std::move(out));
    }

    Result<StartupEntry> readEntry(StartupLocation loc, std::string_view entryName) override {
        const std::string id = makeStartupEntryId(loc, entryName);
        auto it = store.find(id);
        if (it == store.end()) {
            return Result<StartupEntry>::err(Error{ErrorCode::NotFound, "Entry not found", 0, "fake"});
        }
        return Result<StartupEntry>::ok(it->second);
    }

    Result<void> writeStartupApproved(
        StartupLocation loc,
        std::string_view entryName,
        const std::array<uint8_t, 12>& bytes) override {
        ++writeCalls;
        const std::string id = makeStartupEntryId(loc, entryName);
        auto it = store.find(id);
        if (it == store.end()) {
            return Result<void>::err(Error{ErrorCode::NotFound, "Entry not found", 0, "fake"});
        }
        const auto parsed = parseStartupApprovedBytes(bytes);
        it->second.approvalFormat = parsed.format;
        it->second.enabled = parsed.enabled;
        it->second.rawApprovalBytes = bytes;
        return Result<void>::ok();
    }

    Result<void> deleteStartupApproved(StartupLocation loc, std::string_view entryName) override {
        ++deleteCalls;
        const std::string id = makeStartupEntryId(loc, entryName);
        auto it = store.find(id);
        if (it == store.end()) {
            return Result<void>::err(Error{ErrorCode::NotFound, "Entry not found", 0, "fake"});
        }
        it->second.approvalFormat = StartupApprovalFormat::Absent;
        it->second.enabled = true;
        it->second.rawApprovalBytes.reset();
        return Result<void>::ok();
    }

    Result<void> setScheduledTaskEnabled(std::string_view taskName, bool enabled) override {
        ++taskToggleCalls;
        const std::string id = makeStartupEntryId(StartupLocation::ScheduledTask, taskName);
        auto it = store.find(id);
        if (it == store.end()) {
            return Result<void>::err(Error{ErrorCode::NotFound, "Task not found", 0, "fake"});
        }
        it->second.enabled = enabled;
        return Result<void>::ok();
    }

    uint64_t currentUtcFileTime() const noexcept override { return fakeFileTime; }
};

class StubPrivilegedClient final : public IPrivilegedActionClient {
public:
    Result<std::string> nextResult = Result<std::string>::ok(R"({"ok":true})");
    int calls{0};
    PrivilegedCommand lastCommand{PrivilegedCommand::StartupSetHklmEnabled};
    std::string lastParamsJson;

    Result<std::string> execute(PrivilegedCommand command, std::string_view paramsJson) override {
        ++calls;
        lastCommand = command;
        lastParamsJson = std::string(paramsJson);
        return nextResult;
    }
    bool isHelperActive() const override { return true; }
    void shutdown() override {}
};

TEST(StartupApprovedFormatTest, ParsesValid12ByteRecordsAndRejectsMalformed) {
    const std::array<uint8_t, 12> enabled02 = {0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const std::array<uint8_t, 12> disabled03 = {0x03, 0, 0, 0, 0x11, 0x22, 0, 0, 0, 0, 0, 0};
    const std::array<uint8_t, 12> enabled06 = {0x06, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const std::array<uint8_t, 12> disabled07 = {0x07, 0, 0, 0, 0xAA, 0, 0, 0, 0, 0, 0, 0};

    EXPECT_EQ(parseStartupApprovedBytes(enabled02).format, StartupApprovalFormat::Valid);
    EXPECT_TRUE(parseStartupApprovedBytes(enabled02).enabled);
    EXPECT_EQ(parseStartupApprovedBytes(disabled03).format, StartupApprovalFormat::Valid);
    EXPECT_FALSE(parseStartupApprovedBytes(disabled03).enabled);
    EXPECT_EQ(parseStartupApprovedBytes(enabled06).format, StartupApprovalFormat::Valid);
    EXPECT_TRUE(parseStartupApprovedBytes(enabled06).enabled);
    EXPECT_EQ(parseStartupApprovedBytes(disabled07).format, StartupApprovalFormat::Valid);
    EXPECT_FALSE(parseStartupApprovedBytes(disabled07).enabled);

    // Preserves upper flag bit 0x04 when toggling 0x06 -> 0x07 -> 0x06
    const auto toggledOff = buildToggledApprovalBytes(enabled06, false, 0x01DB45C112358C2BULL);
    EXPECT_EQ(toggledOff[0], 0x07u);
    const auto toggledOn = buildToggledApprovalBytes(toggledOff, true, 0);
    EXPECT_EQ(toggledOn[0], 0x06u);

    // Malformed lengths & unknown flag bytes must be Unsupported (never corrupted)
    const std::array<uint8_t, 4> shortBuf = {0x02, 0, 0, 0};
    EXPECT_EQ(parseStartupApprovedBytes(shortBuf).format, StartupApprovalFormat::Unsupported);

    const std::array<uint8_t, 12> unknownFlag = {0x04, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(parseStartupApprovedBytes(unknownFlag).format, StartupApprovalFormat::Unsupported);

    const std::array<uint8_t, 12> nonZeroHeader = {0x02, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(parseStartupApprovedBytes(nonZeroHeader).format, StartupApprovalFormat::Unsupported);
}

TEST(SystemScheduledTaskFilterTest, MultiFactorSystemFilteringAndNestedReadOnly) {
    // Filtered by folder path
    EXPECT_TRUE(isSystemScheduledTask("\\Microsoft\\Windows\\UpdateOrchestrator\\Schedule", "User", "User", false));
    // Filtered by Author even outside \Microsoft folder
    EXPECT_TRUE(isSystemScheduledTask("\\CustomTask", "Microsoft Corporation", "User", false));
    EXPECT_TRUE(isSystemScheduledTask("\\CustomTask", "$(@%SystemRoot%\\system32\\schedsvc.dll,-100)", "User", false));
    // Filtered by SYSTEM / Service principal
    EXPECT_TRUE(isSystemScheduledTask("\\CustomTask", "Vendor", "NT AUTHORITY\\SYSTEM", false));
    EXPECT_TRUE(isSystemScheduledTask("\\CustomTask", "Vendor", "S-1-5-18", false));
    EXPECT_TRUE(isSystemScheduledTask("\\CustomTask", "Vendor", "LOCAL SERVICE", false));
    // Filtered by hidden flag
    EXPECT_TRUE(isSystemScheduledTask("\\CustomTask", "Vendor", "User", true));
    // Non-system user root task is allowed
    EXPECT_FALSE(isSystemScheduledTask("\\MyAppUpdater", "Acme Corp", "DESKTOP\\petrm", false));

    // Nested non-system task is marked read-only by policy (CommandAllowlistValidator forbids '\')
    StartupEntry nested;
    nested.location = StartupLocation::ScheduledTask;
    nested.entryName = "MyNestedTask";
    nested.taskFolder = "\\Acme";
    StartupService::applyPolicy(nested);
    EXPECT_FALSE(nested.canToggle);
    EXPECT_FALSE(nested.readOnlyReason.empty());
}

TEST(StartupServiceAndRollbackTest, ByteExactRestoreAndConflictDetection) {
    auto adapter = std::make_shared<FakeStartupAdapter>();
    auto audit = std::make_shared<InMemoryAuditRepository>();

    // Entry 1: HKCU Run with custom original 12 bytes (0x06 + non-zero timestamp)
    const std::array<uint8_t, 12> origBytes = {0x06, 0, 0, 0, 0xE3, 0xD8, 0xEA, 0xA7, 0xFD, 0x83, 0xDD, 0x01};
    StartupEntry e1;
    e1.location = StartupLocation::HkcuRun;
    e1.entryName = "OneDriveTest";
    e1.command = "\"C:\\Apps\\OneDrive.exe\" /background";
    e1.enabled = true;
    e1.approvalFormat = StartupApprovalFormat::Valid;
    e1.rawApprovalBytes = origBytes;
    adapter->put(e1);

    // Entry 2: HKCU Run with originally ABSENT StartupApproved
    StartupEntry e2;
    e2.location = StartupLocation::HkcuRun;
    e2.entryName = "FreshApp";
    e2.command = "\"C:\\Apps\\Fresh.exe\"";
    e2.enabled = true;
    e2.approvalFormat = StartupApprovalFormat::Absent;
    adapter->put(e2);

    // Entry 3: Malformed StartupApproved -> must be read-only
    StartupEntry e3;
    e3.location = StartupLocation::HkcuRun;
    e3.entryName = "CorruptEntry";
    e3.command = "\"C:\\Apps\\Corrupt.exe\"";
    e3.approvalFormat = StartupApprovalFormat::Unsupported;
    adapter->put(e3);

    // Entry 4: Protected Windows security component -> read-only
    StartupEntry e4;
    e4.location = StartupLocation::HklmRun;
    e4.entryName = "SecurityHealth";
    e4.command = "%windir%\\system32\\SecurityHealthSystray.exe";
    e4.approvalFormat = StartupApprovalFormat::Valid;
    e4.rawApprovalBytes = origBytes;
    adapter->put(e4);

    StartupService service(adapter, nullptr, audit);
    RollbackEngine rollbackEngine(audit);
    ASSERT_TRUE(rollbackEngine.registerHandler(std::make_shared<StartupRollbackHandler>(adapter, nullptr)).hasValue());

    // Malformed & protected entries are blocked from toggling
    EXPECT_EQ(service.setEntryEnabled(e3, false).error().code, ErrorCode::ProtectedTarget);
    EXPECT_EQ(service.setEntryEnabled(e4, false).error().code, ErrorCode::ProtectedTarget);

    // Disable Entry 1 -> audit recorded -> rollback restores EXACT original 12 bytes
    auto res1 = service.setEntryEnabled(e1, false);
    ASSERT_TRUE(res1.hasValue());
    EXPECT_FALSE(res1.value().enabled);
    ASSERT_EQ(audit->entries.size(), 1u);
    const int64_t audit1 = audit->entries[0].id;

    // External state mutation causes RollbackConflict!
    adapter->store[e1.id].enabled = true;
    adapter->store[e1.id].rawApprovalBytes = std::array<uint8_t, 12>{0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    auto conflictRes = rollbackEngine.verifyRollback(audit1);
    ASSERT_FALSE(conflictRes.hasValue());
    EXPECT_EQ(conflictRes.error().code, ErrorCode::RollbackConflict);

    // OverwriteConfirmed restores exact original 12 bytes byte-for-byte
    ASSERT_TRUE(rollbackEngine.rollback(audit1, RollbackMode::OverwriteConfirmed).hasValue());
    ASSERT_TRUE(adapter->store[e1.id].rawApprovalBytes.has_value());
    EXPECT_EQ(*adapter->store[e1.id].rawApprovalBytes, origBytes);

    // Disable Entry 2 (originally absent) -> rollback deletes StartupApproved value cleanly
    auto res2 = service.setEntryEnabled(e2, false);
    ASSERT_TRUE(res2.hasValue());
    EXPECT_EQ(adapter->store[e2.id].approvalFormat, StartupApprovalFormat::Valid);
    const int64_t audit2 = audit->entries.back().id;

    // Target command spoofing/replacement -> detected as RollbackConflict!
    adapter->store[e2.id].command = "\"C:\\Evil\\Spoofed.exe\"";
    auto spoofConflict = rollbackEngine.verifyRollback(audit2);
    ASSERT_FALSE(spoofConflict.hasValue());
    EXPECT_EQ(spoofConflict.error().code, ErrorCode::RollbackConflict);

    // Restore command and verify clean VerifyFirst rollback deletes StartupApproved
    adapter->store[e2.id].command = e2.command;
    ASSERT_TRUE(rollbackEngine.rollback(audit2, RollbackMode::VerifyFirst).hasValue());
    EXPECT_EQ(adapter->store[e2.id].approvalFormat, StartupApprovalFormat::Absent);
    EXPECT_GE(adapter->deleteCalls, 1);

    // Target disappearance -> RollbackConflict
    auto res2b = service.setEntryEnabled(e2, false);
    ASSERT_TRUE(res2b.hasValue());
    const int64_t audit2b = audit->entries.back().id;
    adapter->store.erase(e2.id);
    auto missingConflict = rollbackEngine.verifyRollback(audit2b);
    ASSERT_FALSE(missingConflict.hasValue());
    EXPECT_EQ(missingConflict.error().code, ErrorCode::RollbackConflict);
}

TEST(StartupServiceAndRollbackTest, HandlesElevationFailureCancellationAndMissingHelper) {
    auto adapter = std::make_shared<FakeStartupAdapter>();
    auto audit = std::make_shared<InMemoryAuditRepository>();

    StartupEntry hklm;
    hklm.location = StartupLocation::HklmRun;
    hklm.entryName = "VendorTool";
    hklm.command = "\"C:\\Program Files\\Vendor\\Tool.exe\"";
    hklm.enabled = true;
    hklm.approvalFormat = StartupApprovalFormat::Absent;
    adapter->put(hklm);

    // Missing helper -> ElevationRequired, never reports success
    StartupService noHelperSvc(adapter, nullptr, audit);
    auto noHelperRes = noHelperSvc.setEntryEnabled(hklm, false);
    ASSERT_FALSE(noHelperRes.hasValue());
    EXPECT_EQ(noHelperRes.error().code, ErrorCode::ElevationRequired);
    EXPECT_EQ(audit->entries.back().resultStatus, AuditResult::Failed);

    // UAC cancelled -> ElevationCancelled + AuditResult::Cancelled
    auto stubClient = std::make_shared<StubPrivilegedClient>();
    stubClient->nextResult = Result<std::string>::err(
        Error{ErrorCode::ElevationCancelled, "User declined UAC", 0, "uac"});
    StartupService svc(adapter, stubClient, audit);
    auto cancelRes = svc.setEntryEnabled(hklm, false);
    ASSERT_FALSE(cancelRes.hasValue());
    EXPECT_EQ(cancelRes.error().code, ErrorCode::ElevationCancelled);
    EXPECT_EQ(audit->entries.back().resultStatus, AuditResult::Cancelled);

    // AccessDenied -> Failed
    stubClient->nextResult = Result<std::string>::err(
        Error{ErrorCode::AccessDenied, "Access denied", 5, "reg"});
    auto deniedRes = svc.setEntryEnabled(hklm, false);
    ASSERT_FALSE(deniedRes.hasValue());
    EXPECT_EQ(deniedRes.error().code, ErrorCode::AccessDenied);
    EXPECT_EQ(audit->entries.back().resultStatus, AuditResult::Failed);
}

TEST(StartupHandlerHelperTest, IndependentlyValidatesScopeProtectedAndTargetExistence) {
    auto adapter = std::make_shared<FakeStartupAdapter>();

    StartupEntry hklm;
    hklm.location = StartupLocation::HklmRun;
    hklm.entryName = "MyDriverTray";
    hklm.command = "C:\\Program Files\\Tray\\tray.exe";
    hklm.enabled = true;
    hklm.approvalFormat = StartupApprovalFormat::Absent;
    adapter->put(hklm);

    StartupEntry sec;
    sec.location = StartupLocation::HklmRun;
    sec.entryName = "SecurityHealth";
    sec.command = "SecurityHealthSystray.exe";
    adapter->put(sec);

    lcc::helper::StartupHandler handler(adapter);
    EXPECT_EQ(handler.supportedCommand(), PrivilegedCommand::StartupSetHklmEnabled);

    // Valid HKLM Run toggle passes allowlist and executes
    auto validCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "startup.set_hklm_enabled",
        R"({"entryName":"MyDriverTray","scope":"hklm_run","enabled":false})");
    ASSERT_TRUE(validCmd.hasValue());
    auto execRes = handler.execute(validCmd.value());
    ASSERT_TRUE(execRes.hasValue());
    EXPECT_FALSE(adapter->store[hklm.id].enabled);

    // Protected SecurityHealth rejected on Helper side
    auto secCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "startup.set_hklm_enabled",
        R"({"entryName":"SecurityHealth","scope":"hklm_run","enabled":false})");
    ASSERT_TRUE(secCmd.hasValue());
    auto secRes = handler.execute(secCmd.value());
    ASSERT_FALSE(secRes.hasValue());
    EXPECT_EQ(secRes.error().code, ErrorCode::ProtectedTarget);

    // HklmRunOnce rejected (non-reversible)
    auto runOnceCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "startup.set_hklm_enabled",
        R"({"entryName":"SomeOnce","scope":"hklm_run_once","enabled":false})");
    ASSERT_TRUE(runOnceCmd.hasValue());
    auto runOnceRes = handler.execute(runOnceCmd.value());
    ASSERT_FALSE(runOnceRes.hasValue());
    EXPECT_EQ(runOnceRes.error().code, ErrorCode::ProtectedTarget);

    // Non-existent target rejected with NotFound
    auto missingCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "startup.set_hklm_enabled",
        R"({"entryName":"DoesNotExist","scope":"hklm_run","enabled":false})");
    ASSERT_TRUE(missingCmd.hasValue());
    auto missingRes = handler.execute(missingCmd.value());
    ASSERT_FALSE(missingRes.hasValue());
    EXPECT_EQ(missingRes.error().code, ErrorCode::NotFound);
}

TEST(StartupWin32AdapterLiveIntegrationTest, LiveEnumerateAndIsolatedHkcuRegistryRoundTrip) {
    using lcc::platform::win32::StartupWin32Adapter;

    // 1. Live read-only scan on actual Windows 11 under asInvoker
    StartupWin32Adapter liveAdapter;
    auto listRes = liveAdapter.enumerateEntries();
    ASSERT_TRUE(listRes.hasValue());
    for (const auto& entry : listRes.value()) {
        if (entry.location == StartupLocation::ScheduledTask) {
            EXPECT_FALSE(isSystemScheduledTask(
                entry.taskFolder + "\\" + entry.entryName, entry.publisher, "", false));
        }
    }

    // 2. Real Win32 Registry REG_BINARY round-trip on isolated HKCU test key (cleaned up after)
    const std::wstring testSubkey = L"Software\\LegionControlCenter_Test_LCC017_StartupApproved";
    const std::string valName = "RoundTripItem";
    const std::array<uint8_t, 12> expectedBytes = {
        0x06, 0x00, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88
    };

    ASSERT_TRUE(StartupWin32Adapter::writeApprovalToHkcuSubkey(testSubkey, valName, expectedBytes).hasValue());
    auto readRes = StartupWin32Adapter::readApprovalFromHkcuSubkey(testSubkey, valName);
    ASSERT_TRUE(readRes.hasValue());
    EXPECT_EQ(readRes.value().format, StartupApprovalFormat::Valid);
    EXPECT_TRUE(readRes.value().enabled);
    ASSERT_TRUE(readRes.value().rawBytes.has_value());
    EXPECT_EQ(*readRes.value().rawBytes, expectedBytes);

    // Write malformed 4-byte REG_BINARY directly via Win32 API and verify Unsupported classification
    HKEY hKey = nullptr;
    ASSERT_EQ(RegOpenKeyExW(HKEY_CURRENT_USER, testSubkey.c_str(), 0, KEY_SET_VALUE, &hKey), ERROR_SUCCESS);
    const std::array<uint8_t, 4> badBytes = {0x02, 0x00, 0x00, 0x00};
    ASSERT_EQ(RegSetValueExW(hKey, L"MalformedItem", 0, REG_BINARY, badBytes.data(), 4), ERROR_SUCCESS);
    RegCloseKey(hKey);

    auto badRead = StartupWin32Adapter::readApprovalFromHkcuSubkey(testSubkey, "MalformedItem");
    ASSERT_TRUE(badRead.hasValue());
    EXPECT_EQ(badRead.value().format, StartupApprovalFormat::Unsupported);

    // Delete value and confirm Absent
    ASSERT_TRUE(StartupWin32Adapter::deleteApprovalFromHkcuSubkey(testSubkey, valName).hasValue());
    auto absentRead = StartupWin32Adapter::readApprovalFromHkcuSubkey(testSubkey, valName);
    ASSERT_TRUE(absentRead.hasValue());
    EXPECT_EQ(absentRead.value().format, StartupApprovalFormat::Absent);

    // Clean up entire temporary test key
    (void)RegDeleteTreeW(HKEY_CURRENT_USER, testSubkey.c_str());
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
