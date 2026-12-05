#include "HardwareInventoryService.hpp"
#include "HardwareViewModel.hpp"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace lcc;
using namespace lcc::hardware;
using namespace lcc::app;

std::shared_ptr<HardwareInventoryService> makeMockService(bool failAll = false) {
    HardwareAdapters adapters;
    if (failAll) {
        adapters.readSmbios = []() {
            return Result<SmbiosSnapshot>::err(Error{ErrorCode::SystemApiFailed, "SMBIOS read failed", 5, "mock"});
        };
        adapters.readCpuTopology = []() {
            return Result<CpuTopologyInfo>::err(Error{ErrorCode::SystemApiFailed, "CPU read failed", 5, "mock"});
        };
        adapters.readStorage = []() {
            return StorageInventory{};
        };
        adapters.readLenovoOem = [](const std::string&) {
            return LenovoOemInfo{};
        };
    } else {
        adapters.readSmbios = []() {
            SmbiosSnapshot sm;
            sm.majorVersion = 3;
            sm.minorVersion = 5;
            sm.parsedStructureCount = 42;
            sm.bios = {"LENOVO", "KWCN42WW", "08/15/2025"};
            sm.system = {"LENOVO", "82Y9", "Legion Slim 5", "PF4ABCDEF", "SKU_01", "Legion"};
            sm.baseboard = {"LENOVO", "LNVNB161216", "REV1", "BB987654321"};
            sm.memoryArrays.push_back(MemoryArrayInfo{64ULL * 1024ULL * 1024ULL * 1024ULL, 2});

            MemoryDeviceInfo d0;
            d0.deviceLocator = "DIMM 0";
            d0.bankLocator = "P0 CHANNEL A";
            d0.manufacturer = "SK Hynix";
            d0.partNumber = "HMCG78";
            d0.serialNumber = "RAMSN123456";
            d0.memoryType = "DDR5";
            d0.formFactor = "SODIMM";
            d0.sizeBytes = 16ULL * 1024ULL * 1024ULL * 1024ULL;
            d0.populated = true;
            d0.speedMTs = 5600;
            d0.configuredSpeedMTs = 4800;
            d0.configuredVoltageMv = 1100;
            sm.memoryDevices.push_back(d0);

            MemoryDeviceInfo d1;
            d1.deviceLocator = "SOLDERED_1";
            d1.memoryType = "LPDDR5X";
            d1.formFactor = "Row of chips";
            d1.sizeBytes = 16ULL * 1024ULL * 1024ULL * 1024ULL;
            d1.populated = true;
            // Deliberately leave speeds & voltage std::nullopt -> "Unknown (BIOS)"
            sm.memoryDevices.push_back(d1);

            return Result<SmbiosSnapshot>::ok(sm);
        };
        adapters.readCpuTopology = []() {
            CpuTopologyInfo cpu;
            cpu.brandName = "AMD Ryzen 7 7840HS";
            cpu.identifier = "AMD64 Family 25";
            cpu.nominalMhz = 3800;
            cpu.packageCount = 1;
            cpu.physicalCoreCount = 8;
            cpu.logicalProcessorCount = 16;
            cpu.performanceCoreCount = 8;
            cpu.efficiencyCoreCount = 0;
            cpu.numaNodeCount = 1;
            cpu.caches.push_back(CpuCacheInfo{3, "Unified", 16ULL * 1024ULL * 1024ULL, 1});
            return Result<CpuTopologyInfo>::ok(cpu);
        };
        adapters.readStorage = []() {
            StorageInventory inv;
            LogicalVolumeInfo cVol;
            cVol.rootPath = "C:\\";
            cVol.volumeName = "Windows";
            cVol.fileSystem = "NTFS";
            cVol.driveType = "Fixed";
            cVol.totalBytes = 500ULL * 1024ULL * 1024ULL * 1024ULL;
            cVol.freeBytes = 200ULL * 1024ULL * 1024ULL * 1024ULL;
            cVol.accessible = true;
            inv.volumes.push_back(cVol);

            LogicalVolumeInfo dVol;
            dVol.rootPath = "D:\\";
            dVol.driveType = "Fixed";
            dVol.accessible = false;
            dVol.errorCode = ErrorCode::AccessDenied;
            inv.volumes.push_back(dVol);
            return inv;
        };
        adapters.readLenovoOem = [](const std::string& m) {
            LenovoOemInfo oem;
            oem.isLenovoHardware = (m == "LENOVO");
            oem.wmiAvailability = SensorAvailability::Unavailable;
            oem.unavailableReason = "Deferred: blocked by unverified Research Spike RS-06";
            return oem;
        };
    }
    return std::make_shared<HardwareInventoryService>(std::move(adapters));
}

TEST(HardwareViewModelTest, SyncRefreshPopulatesAllTabsAndMasksSerialsByDefault) {
    HardwareViewModel vm(makeMockService(false));
    EXPECT_TRUE(vm.maskSerialNumbers());

    vm.refreshSync();
    EXPECT_EQ(vm.state(), QStringLiteral("available"));
    EXPECT_FALSE(vm.loading());
    EXPECT_TRUE(vm.smbiosAvailable());
    EXPECT_TRUE(vm.cpuAvailable());

    EXPECT_EQ(vm.systemManufacturer(), QStringLiteral("LENOVO"));
    EXPECT_EQ(vm.systemSerial(), QStringLiteral("****CDEF"));
    EXPECT_EQ(vm.baseboardSerial(), QStringLiteral("****4321"));
    EXPECT_EQ(vm.cpuBrand(), QStringLiteral("AMD Ryzen 7 7840HS"));
    EXPECT_EQ(vm.cpuPhysicalCores(), 8);
    EXPECT_EQ(vm.cpuLogicalProcessors(), 16);
    EXPECT_EQ(vm.memoryPopulatedSlots(), 2);
    EXPECT_EQ(vm.memoryTotalText(), QStringLiteral("32.0 GiB"));
    EXPECT_EQ(vm.storageVolumes().size(), 2);
    EXPECT_EQ(vm.storageSmartStatus(), QStringLiteral("unavailable"));
    EXPECT_TRUE(vm.isLenovoHardware());
    EXPECT_EQ(vm.lenovoWmiStatus(), QStringLiteral("unavailable"));

    // Verify LPDDR5X unknown BIOS fields do not invent zeros
    const auto mod1 = vm.memoryModules()[1].toMap();
    EXPECT_EQ(mod1.value(QStringLiteral("speedText")).toString(), QStringLiteral("Unknown (BIOS)"));
    EXPECT_EQ(mod1.value(QStringLiteral("configuredSpeedText")).toString(), QStringLiteral("Unknown (BIOS)"));
    EXPECT_EQ(mod1.value(QStringLiteral("voltageText")).toString(), QStringLiteral("Unknown (BIOS)"));

    // Toggle serial masking off -> reveals raw serials
    vm.setMaskSerialNumbers(false);
    EXPECT_EQ(vm.systemSerial(), QStringLiteral("PF4ABCDEF"));
    EXPECT_EQ(vm.baseboardSerial(), QStringLiteral("BB987654321"));
}

TEST(HardwareViewModelTest, ReportsErrorStateWhenAllReadersFail) {
    HardwareViewModel vm(makeMockService(true));
    vm.refreshSync();

    EXPECT_EQ(vm.state(), QStringLiteral("error"));
    EXPECT_FALSE(vm.errorMessage().isEmpty());
    EXPECT_FALSE(vm.smbiosAvailable());
    EXPECT_FALSE(vm.cpuAvailable());
    EXPECT_EQ(vm.systemManufacturer(), QStringLiteral("Unavailable"));
    EXPECT_EQ(vm.cpuBrand(), QStringLiteral("Unavailable"));
}

TEST(HardwareViewModelTest, AsyncRefreshTransitionsLoadingToAvailable) {
    HardwareViewModel vm(makeMockService(false));
    QSignalSpy dataSpy(&vm, &HardwareViewModel::dataChanged);

    vm.refresh();
    EXPECT_TRUE(QTest::qWaitFor([&]() { return !vm.loading() && dataSpy.count() >= 1; }, 3000));
    EXPECT_EQ(vm.state(), QStringLiteral("available"));
    EXPECT_EQ(vm.cpuPhysicalCores(), 8);
}

TEST(HardwareViewModelTest, ExportsJsonAndMarkdownFilesWithMasking) {
    const auto tempDir = std::filesystem::temp_directory_path() / L"lcc_test_hw_exports";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);

    HardwareViewModel vm(makeMockService(false), tempDir);
    vm.refreshSync();

    EXPECT_TRUE(vm.exportToFile(QStringLiteral("json")));
    const std::filesystem::path jsonPath(vm.lastExportPath().toStdWString());
    ASSERT_TRUE(std::filesystem::exists(jsonPath));

    {
        std::ifstream ifs(jsonPath);
        const std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        EXPECT_EQ(content.find("PF4ABCDEF"), std::string::npos);
        EXPECT_NE(content.find("****CDEF"), std::string::npos);
        EXPECT_NE(content.find("RS-03"), std::string::npos);
    }

    EXPECT_TRUE(vm.exportToFile(QStringLiteral("markdown")));
    const std::filesystem::path mdPath(vm.lastExportPath().toStdWString());
    ASSERT_TRUE(std::filesystem::exists(mdPath));

    std::filesystem::remove_all(tempDir, ec);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
