#include "ConfirmDialogBridge.hpp"
#include "ProcessSnapshotService.hpp"
#include "ProcessSortFilterProxyModel.hpp"
#include "ProcessTableModel.hpp"
#include "ProcessViewModel.hpp"

#include "lcc/contracts/IProcessAdapter.hpp"

#include <QCoreApplication>
#include <QSignalSpy>

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace {

class FakeProcessAdapter final : public lcc::IProcessAdapter {
public:
    std::vector<lcc::ProcessInfo> processes;
    int terminateCalls{0};
    int setPriorityCalls{0};
    uint32_t lastTerminatedPid{0};
    uint64_t lastTerminatedCreation{0};
    lcc::ProcessPriority lastSetPriority{lcc::ProcessPriority::Normal};

    lcc::Result<std::vector<lcc::ProcessInfo>> enumerateProcesses() override {
        return lcc::Result<std::vector<lcc::ProcessInfo>>::ok(processes);
    }

    lcc::Result<void> terminateProcess(uint32_t pid, uint64_t creationTimeFileTime, bool) override {
        ++terminateCalls;
        lastTerminatedPid = pid;
        lastTerminatedCreation = creationTimeFileTime;
        return lcc::Result<void>::ok();
    }

    lcc::Result<void> setPriorityClass(
        uint32_t,
        uint64_t,
        lcc::ProcessPriority priority) override {
        ++setPriorityCalls;
        lastSetPriority = priority;
        return lcc::Result<void>::ok();
    }
};

lcc::ProcessInfo makeProc(
    uint32_t pid,
    uint64_t creationTime,
    const char* name,
    double cpu,
    uint64_t memBytes,
    bool elevated = false,
    bool isProtected = false,
    lcc::SignatureStatus sig = lcc::SignatureStatus::ValidTrusted,
    const char* publisher = "Microsoft Corporation") {
    lcc::ProcessInfo p;
    p.pid = pid;
    p.creationTimeFileTime = creationTime;
    p.name = name;
    p.executablePath = std::string("C:\\Program Files\\") + name;
    p.publisher = publisher;
    p.cpuPercent = cpu;
    p.privateWorkingSetBytes = memBytes;
    p.priority = lcc::ProcessPriority::Normal;
    p.signature = sig;
    p.elevated = elevated;
    p.isProtectedCritical = isProtected;
    p.ownedByCurrentUser = !elevated;
    return p;
}

TEST(ProcessTableModelTest, DifferentialUpdateNeverEmitsModelReset) {
    lcc::app::ProcessTableModel model;
    QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
    QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy removeSpy(&model, &QAbstractItemModel::rowsRemoved);
    QSignalSpy dataSpy(&model, &QAbstractItemModel::dataChanged);

    model.applySnapshot({
        makeProc(100, 1000, "alpha.exe", 5.0, 50ULL * 1024 * 1024),
        makeProc(200, 2000, "beta.exe", 10.0, 120ULL * 1024 * 1024),
    });
    EXPECT_EQ(resetSpy.count(), 0);
    EXPECT_EQ(insertSpy.count(), 1);
    EXPECT_EQ(model.rowCount(), 2);

    // Update alpha in-place, remove beta, insert gamma
    model.applySnapshot({
        makeProc(100, 1000, "alpha.exe", 22.5, 64ULL * 1024 * 1024),
        makeProc(300, 3000, "gamma.exe", 1.5, 30ULL * 1024 * 1024),
    });
    EXPECT_EQ(resetSpy.count(), 0);
    EXPECT_EQ(removeSpy.count(), 1);
    EXPECT_GE(dataSpy.count(), 1);
    EXPECT_EQ(insertSpy.count(), 2);
    EXPECT_EQ(model.rowCount(), 2);
    ASSERT_NE(model.findByIdentity(100, 1000), nullptr);
    EXPECT_DOUBLE_EQ(model.findByIdentity(100, 1000)->cpuPercent, 22.5);
    EXPECT_EQ(model.findByIdentity(200, 2000), nullptr);
    EXPECT_NE(model.findByIdentity(300, 3000), nullptr);
}

TEST(ProcessSortFilterProxyTest, FiltersBySearchElevatedUnsignedAndSorts) {
    lcc::app::ProcessTableModel model;
    model.applySnapshot({
        makeProc(10, 1, "chrome.exe", 15.0, 400ULL * 1024 * 1024, false, false, lcc::SignatureStatus::ValidTrusted, "Google LLC"),
        makeProc(20, 2, "custom_tool.exe", 45.0, 100ULL * 1024 * 1024, true, false, lcc::SignatureStatus::Unsigned, ""),
        makeProc(30, 3, "csrss.exe", 2.0, 20ULL * 1024 * 1024, true, true, lcc::SignatureStatus::ValidTrusted, "Microsoft Windows"),
    });

    lcc::app::ProcessSortFilterProxyModel proxy;
    proxy.setSourceModel(&model);
    EXPECT_EQ(proxy.rowCount(), 3);

    // Default sort is CPU descending: custom_tool (45%) first
    EXPECT_EQ(proxy.data(proxy.index(0, 0), lcc::app::ProcessTableModel::PidRole).toUInt(), 20u);

    // Sort by memory descending: chrome (400MB) first
    proxy.setSortField(QStringLiteral("memory"));
    EXPECT_EQ(proxy.data(proxy.index(0, 0), lcc::app::ProcessTableModel::PidRole).toUInt(), 10u);

    // Filter elevated only -> 2 rows
    proxy.setElevatedOnly(true);
    EXPECT_EQ(proxy.rowCount(), 2);

    // Filter unsigned only -> 1 row (custom_tool)
    proxy.setUnsignedOnly(true);
    EXPECT_EQ(proxy.rowCount(), 1);
    EXPECT_EQ(proxy.data(proxy.index(0, 0), lcc::app::ProcessTableModel::NameRole).toString(),
        QStringLiteral("custom_tool.exe"));

    // Reset toggles and search by publisher
    proxy.setElevatedOnly(false);
    proxy.setUnsignedOnly(false);
    proxy.setSearchQuery(QStringLiteral("google"));
    EXPECT_EQ(proxy.rowCount(), 1);
    EXPECT_EQ(proxy.data(proxy.index(0, 0), lcc::app::ProcessTableModel::PidRole).toUInt(), 10u);
}

TEST(ProcessViewModelTest, SelectionPersistsAndRespectsProtectionAndConfirmDialog) {
    auto adapter = std::make_shared<FakeProcessAdapter>();
    adapter->processes = {
        makeProc(4, 100, "csrss.exe", 0.5, 16ULL * 1024 * 1024, true, true),
        makeProc(500, 5000, "notepad.exe", 1.0, 32ULL * 1024 * 1024, false, false),
    };

    auto service = std::make_shared<lcc::processes::ProcessSnapshotService>(
        adapter,
        lcc::processes::ProtectedProcessGuard(0));
    lcc::app::ConfirmDialogBridge dialog;
    lcc::app::ProcessViewModel vm(service, &dialog);

    vm.refreshSync();
    EXPECT_EQ(vm.totalProcessCount(), 2);

    // Select protected process -> actions must be blocked before opening confirm dialog
    vm.selectProcess(4, 100);
    EXPECT_TRUE(vm.hasSelection());
    EXPECT_TRUE(vm.selectedProtected());
    vm.requestTerminateSelected(true);
    EXPECT_FALSE(dialog.isOpen());
    EXPECT_EQ(adapter->terminateCalls, 0);
    EXPECT_TRUE(vm.lastStatusIsError());

    // Select normal process -> differential refresh preserves selection
    vm.selectProcess(500, 5000);
    EXPECT_FALSE(vm.selectedProtected());
    adapter->processes[1].cpuPercent = 12.5;
    vm.refreshSync();
    EXPECT_TRUE(vm.hasSelection());
    EXPECT_EQ(vm.selectedPid(), 500u);
    EXPECT_EQ(vm.selectedCpuText(), QStringLiteral("12.5%"));

    // Realtime priority (>= 5) is strictly rejected
    vm.requestSetPrioritySelected(5);
    EXPECT_FALSE(dialog.isOpen());
    EXPECT_EQ(adapter->setPriorityCalls, 0);

    // Valid priority (High = 4) opens ConfirmDialogBridge and applies on accept
    vm.requestSetPrioritySelected(static_cast<int>(lcc::ProcessPriority::High));
    EXPECT_TRUE(dialog.isOpen());
    dialog.accept();
    QCoreApplication::processEvents();
    EXPECT_EQ(adapter->setPriorityCalls, 1);
    EXPECT_EQ(adapter->lastSetPriority, lcc::ProcessPriority::High);

    // Terminate opens ConfirmDialogBridge and does NOT fire on reject
    vm.requestTerminateSelected(true);
    EXPECT_TRUE(dialog.isOpen());
    dialog.reject();
    QCoreApplication::processEvents();
    EXPECT_EQ(adapter->terminateCalls, 0);

    // Terminate fires on accept
    vm.requestTerminateSelected(true);
    EXPECT_TRUE(dialog.isOpen());
    dialog.accept();
    QCoreApplication::processEvents();
    EXPECT_EQ(adapter->terminateCalls, 1);
    EXPECT_EQ(adapter->lastTerminatedPid, 500u);
    EXPECT_EQ(adapter->lastTerminatedCreation, 5000ULL);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
