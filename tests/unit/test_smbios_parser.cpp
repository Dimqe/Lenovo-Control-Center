#include "CpuTopologyReader.hpp"
#include "HardwareInventoryService.hpp"
#include "LenovoWmiReader.hpp"
#include "SmbiosReader.hpp"
#include "StorageInfoProvider.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace lcc;
using namespace lcc::hardware;
using namespace lcc::platform::win32;

void appendU16Le(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void appendU32Le(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
}

void appendSmbiosStrings(std::vector<uint8_t>& buf, const std::vector<std::string>& strings) {
    if (strings.empty()) {
        buf.push_back(0);
        buf.push_back(0);
        return;
    }
    for (const auto& s : strings) {
        buf.insert(buf.end(), s.begin(), s.end());
        buf.push_back(0);
    }
    buf.push_back(0);
}

std::vector<uint8_t> wrapRawSmbios(uint8_t majorVer, uint8_t minorVer, const std::vector<uint8_t>& table) {
    std::vector<uint8_t> raw;
    raw.push_back(0); // Used20CallingMethod
    raw.push_back(majorVer);
    raw.push_back(minorVer);
    raw.push_back(0); // DmiRevision
    appendU32Le(raw, static_cast<uint32_t>(table.size()));
    raw.insert(raw.end(), table.begin(), table.end());
    return raw;
}

std::vector<uint8_t> buildValidDdr5Fixture() {
    std::vector<uint8_t> t;

    // Type 0: BIOS Information (length 18)
    {
        std::vector<uint8_t> s(18, 0);
        s[0] = 0;
        s[1] = 18;
        s[4] = 1; // vendor
        s[5] = 2; // version
        s[8] = 3; // release date
        t.insert(t.end(), s.begin(), s.end());
        appendSmbiosStrings(t, {"LENOVO", "KWCN42WW", "08/15/2025"});
    }

    // Type 1: System Information (length 27)
    {
        std::vector<uint8_t> s(27, 0);
        s[0] = 1;
        s[1] = 27;
        s[4] = 1; // manufacturer
        s[5] = 2; // product
        s[6] = 3; // version
        s[7] = 4; // serial
        s[25] = 5; // SKU
        s[26] = 6; // family
        t.insert(t.end(), s.begin(), s.end());
        appendSmbiosStrings(t, {"LENOVO", "82Y9", "Legion Slim 5", "PF4ABCDEF", "LENOVO_MT_82Y9", "Legion"});
    }

    // Type 2: Baseboard Information (length 15)
    {
        std::vector<uint8_t> s(15, 0);
        s[0] = 2;
        s[1] = 15;
        s[4] = 1; // manufacturer
        s[5] = 2; // product
        s[6] = 3; // version
        s[7] = 4; // serial
        t.insert(t.end(), s.begin(), s.end());
        appendSmbiosStrings(t, {"LENOVO", "LNVNB161216", "SDK0T76463", "BB987654321"});
    }

    // Type 16: Physical Memory Array (length 23)
    {
        std::vector<uint8_t> s(23, 0);
        s[0] = 16;
        s[1] = 23;
        // Max capacity = 64 GiB = 67108864 KiB
        const uint32_t maxKb = 67108864u;
        s[7] = static_cast<uint8_t>(maxKb & 0xFFu);
        s[8] = static_cast<uint8_t>((maxKb >> 8u) & 0xFFu);
        s[9] = static_cast<uint8_t>((maxKb >> 16u) & 0xFFu);
        s[10] = static_cast<uint8_t>((maxKb >> 24u) & 0xFFu);
        s[13] = 2; // 2 slots
        t.insert(t.end(), s.begin(), s.end());
        appendSmbiosStrings(t, {});
    }

    // Type 17: Memory Device #0 — 16 GiB DDR5 SODIMM, 5600 rated / 4800 configured, 1100 mV
    {
        std::vector<uint8_t> s(40, 0);
        s[0] = 17;
        s[1] = 40;
        // size = 16384 MiB (0x4000)
        s[0x0C] = 0x00;
        s[0x0D] = 0x40;
        s[0x0E] = 0x0D; // SODIMM
        s[0x10] = 1;    // Device Locator
        s[0x11] = 2;    // Bank Locator
        s[0x12] = 0x22; // DDR5
        // Rated speed = 5600 MT/s
        s[0x15] = static_cast<uint8_t>(5600u & 0xFFu);
        s[0x16] = static_cast<uint8_t>((5600u >> 8u) & 0xFFu);
        s[0x17] = 3; // Manufacturer
        s[0x18] = 4; // Serial
        s[0x1A] = 5; // Part Number
        // Configured speed = 4800 MT/s
        s[0x20] = static_cast<uint8_t>(4800u & 0xFFu);
        s[0x21] = static_cast<uint8_t>((4800u >> 8u) & 0xFFu);
        // Configured voltage = 1100 mV
        s[0x26] = static_cast<uint8_t>(1100u & 0xFFu);
        s[0x27] = static_cast<uint8_t>((1100u >> 8u) & 0xFFu);
        t.insert(t.end(), s.begin(), s.end());
        appendSmbiosStrings(t, {"DIMM 0", "P0 CHANNEL A", "SK Hynix", "RAMSN123456", "HMCG78AGBSA092N"});
    }

    // Type 17: Memory Device #1 — Soldered LPDDR5X with 0/0xFFFF speeds & 0 mV voltage
    {
        std::vector<uint8_t> s(40, 0);
        s[0] = 17;
        s[1] = 40;
        s[0x0C] = 0x00;
        s[0x0D] = 0x40; // 16384 MiB
        s[0x0E] = 0x0F; // Row of chips
        s[0x10] = 1;
        s[0x12] = 0x24; // LPDDR5X
        s[0x15] = 0xFF;
        s[0x16] = 0xFF; // Unknown rated speed
        s[0x20] = 0x00;
        s[0x21] = 0x00; // Unknown configured speed
        s[0x26] = 0x00;
        s[0x27] = 0x00; // Missing voltage
        t.insert(t.end(), s.begin(), s.end());
        appendSmbiosStrings(t, {"SOLDERED_0"});
    }

    // Type 127: End of table
    t.push_back(127);
    t.push_back(4);
    appendU16Le(t, 0xFFFFu);
    appendSmbiosStrings(t, {});

    return wrapRawSmbios(3, 5, t);
}

TEST(SmbiosParserTest, ParsesValidBiosSystemBaseboardAndType17Memory) {
    const auto raw = buildValidDdr5Fixture();
    const auto res = SmbiosReader::parseRawSmbios(raw);
    ASSERT_TRUE(res.hasValue());

    const auto& sm = res.value();
    EXPECT_EQ(sm.majorVersion, 3);
    EXPECT_EQ(sm.minorVersion, 5);
    EXPECT_EQ(sm.malformedStructureCount, 0u);

    EXPECT_EQ(sm.bios.vendor, "LENOVO");
    EXPECT_EQ(sm.bios.version, "KWCN42WW");
    EXPECT_EQ(sm.bios.releaseDate, "08/15/2025");

    EXPECT_EQ(sm.system.manufacturer, "LENOVO");
    EXPECT_EQ(sm.system.productName, "82Y9");
    EXPECT_EQ(sm.system.serialNumber, "PF4ABCDEF");
    EXPECT_EQ(sm.baseboard.product, "LNVNB161216");
    EXPECT_EQ(sm.baseboard.serialNumber, "BB987654321");

    ASSERT_EQ(sm.memoryArrays.size(), 1u);
    EXPECT_EQ(sm.memoryArrays[0].numberOfDevices, 2u);

    ASSERT_EQ(sm.memoryDevices.size(), 2u);
    // Slot 0: DDR5 with distinct rated vs configured speed and voltage
    const auto& d0 = sm.memoryDevices[0];
    EXPECT_TRUE(d0.populated);
    EXPECT_EQ(d0.sizeBytes, 16ULL * 1024ULL * 1024ULL * 1024ULL);
    EXPECT_EQ(d0.memoryType, "DDR5");
    EXPECT_EQ(d0.formFactor, "SODIMM");
    ASSERT_TRUE(d0.speedMTs.has_value());
    EXPECT_EQ(*d0.speedMTs, 5600u);
    ASSERT_TRUE(d0.configuredSpeedMTs.has_value());
    EXPECT_EQ(*d0.configuredSpeedMTs, 4800u);
    ASSERT_TRUE(d0.configuredVoltageMv.has_value());
    EXPECT_EQ(*d0.configuredVoltageMv, 1100u);

    // Slot 1: LPDDR5X with unknown 0/0xFFFF speeds & missing voltage -> std::nullopt
    const auto& d1 = sm.memoryDevices[1];
    EXPECT_TRUE(d1.populated);
    EXPECT_EQ(d1.memoryType, "LPDDR5X");
    EXPECT_FALSE(d1.speedMTs.has_value());
    EXPECT_FALSE(d1.configuredSpeedMTs.has_value());
    EXPECT_FALSE(d1.configuredVoltageMv.has_value());
}

TEST(SmbiosParserTest, HandlesCorruptAndTruncatedBuffersWithoutOutOfBounds) {
    // 1. Empty / header-truncated
    EXPECT_FALSE(SmbiosReader::parseRawSmbios({}).hasValue());
    const std::vector<uint8_t> tooShort{0, 3, 2, 0};
    EXPECT_FALSE(SmbiosReader::parseRawSmbios(tooShort).hasValue());

    // 2. Declared length larger than buffer
    {
        std::vector<uint8_t> badHeader{0, 3, 4, 0, 0xFF, 0x00, 0x00, 0x00, 1, 2, 0, 0};
        auto res = SmbiosReader::parseRawSmbios(badHeader);
        ASSERT_TRUE(res.hasValue());
        EXPECT_GE(res.value().malformedStructureCount, 1u);
    }

    // 3. Zero-length / <4-byte structure length (infinite-loop guard)
    {
        std::vector<uint8_t> badStruct{17, 2, 0, 0, 0, 0};
        auto res = SmbiosReader::parseRawSmbios(wrapRawSmbios(3, 0, badStruct));
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().malformedStructureCount, 1u);
    }

    // 4. Unterminated string table
    {
        std::vector<uint8_t> unterminated{1, 8, 0, 0, 1, 0, 0, 0, 'A', 'B', 'C'};
        auto res = SmbiosReader::parseRawSmbios(wrapRawSmbios(3, 0, unterminated));
        ASSERT_TRUE(res.hasValue());
        EXPECT_GE(res.value().malformedStructureCount, 1u);
    }

    // 5. Out-of-range string index safely resolves to empty string
    {
        std::vector<uint8_t> badStrIdx(16, 0);
        badStrIdx[0] = 1;
        badStrIdx[1] = 16;
        badStrIdx[4] = 99; // non-existent string index
        appendSmbiosStrings(badStrIdx, {"OnlyOne"});
        auto res = SmbiosReader::parseRawSmbios(wrapRawSmbios(3, 0, badStrIdx));
        ASSERT_TRUE(res.hasValue());
        EXPECT_TRUE(res.value().system.manufacturer.empty());
    }
}

TEST(HardwareWin32AdaptersTest, LiveSmbiosAndCpuTopologyWorkUnderStandardUser) {
    const auto smRes = SmbiosReader::readSystem();
    ASSERT_TRUE(smRes.hasValue()) << smRes.error().message;
    EXPECT_GT(smRes.value().parsedStructureCount, 0u);

    const auto cpuRes = CpuTopologyReader::readSystem();
    ASSERT_TRUE(cpuRes.hasValue()) << cpuRes.error().message;
    EXPECT_GT(cpuRes.value().physicalCoreCount, 0u);
    EXPECT_GE(cpuRes.value().logicalProcessorCount, cpuRes.value().physicalCoreCount);
}

TEST(StorageInfoProviderTest, HandlesAccessDeniedAndReportsRs03Deferred) {
    StorageInfoProvider provider([]() {
        LogicalVolumeInfo okVol;
        okVol.rootPath = "C:\\";
        okVol.volumeName = "Windows";
        okVol.fileSystem = "NTFS";
        okVol.driveType = "Fixed";
        okVol.totalBytes = 500ULL * 1024ULL * 1024ULL * 1024ULL;
        okVol.freeBytes = 200ULL * 1024ULL * 1024ULL * 1024ULL;
        okVol.accessible = true;

        LogicalVolumeInfo deniedVol;
        deniedVol.rootPath = "D:\\";
        deniedVol.driveType = "Fixed";
        deniedVol.accessible = false;
        deniedVol.errorCode = ErrorCode::AccessDenied;

        return std::vector<LogicalVolumeInfo>{okVol, deniedVol};
    });

    const auto inv = provider.readInventory();
    ASSERT_EQ(inv.volumes.size(), 2u);
    EXPECT_TRUE(inv.volumes[0].accessible);
    EXPECT_FALSE(inv.volumes[1].accessible);
    EXPECT_EQ(inv.volumes[1].errorCode, ErrorCode::AccessDenied);
    EXPECT_EQ(inv.smartAvailability, SensorAvailability::Unavailable);
    EXPECT_NE(inv.smartUnavailableReason.find("RS-03"), std::string::npos);
}

TEST(LenovoWmiReaderTest, ReportsUnavailableCleanlyOnNonLenovoAndDeferredOnLenovo) {
    const auto nonLenovo = LenovoWmiReader::readStatus("ASUSTeK COMPUTER INC.");
    EXPECT_FALSE(nonLenovo.isLenovoHardware);
    EXPECT_EQ(nonLenovo.wmiAvailability, SensorAvailability::Unavailable);

    const auto lenovo = LenovoWmiReader::readStatus("LENOVO");
    EXPECT_TRUE(lenovo.isLenovoHardware);
    EXPECT_EQ(lenovo.wmiAvailability, SensorAvailability::Unavailable);
    EXPECT_NE(lenovo.unavailableReason.find("RS-06"), std::string::npos);
}

TEST(HardwareInventoryServiceTest, ExportsJsonAndMarkdownWithSerialMasking) {
    HardwareAdapters adapters;
    adapters.readSmbios = []() { return SmbiosReader::parseRawSmbios(buildValidDdr5Fixture()); };
    adapters.readCpuTopology = []() {
        CpuTopologyInfo cpu;
        cpu.brandName = "AMD Ryzen 7 7840HS";
        cpu.physicalCoreCount = 8;
        cpu.logicalProcessorCount = 16;
        return Result<CpuTopologyInfo>::ok(cpu);
    };
    adapters.readStorage = []() {
        StorageInfoProvider p([]() { return std::vector<LogicalVolumeInfo>{}; });
        return p.readInventory();
    };
    adapters.readLenovoOem = [](const std::string& m) { return LenovoWmiReader::readStatus(m); };

    HardwareInventoryService service(std::move(adapters));
    const auto snap = service.capture();
    ASSERT_TRUE(snap.smbios.has_value());
    ASSERT_TRUE(snap.cpu.has_value());

    const std::string maskedJson = HardwareInventoryService::exportJson(snap, ExportOptions{true});
    EXPECT_EQ(maskedJson.find("PF4ABCDEF"), std::string::npos);
    EXPECT_NE(maskedJson.find("****CDEF"), std::string::npos);
    EXPECT_EQ(maskedJson.find("RAMSN123456"), std::string::npos);
    EXPECT_NE(maskedJson.find("****3456"), std::string::npos);

    const std::string unmaskedJson = HardwareInventoryService::exportJson(snap, ExportOptions{false});
    EXPECT_NE(unmaskedJson.find("PF4ABCDEF"), std::string::npos);

    const std::string md = HardwareInventoryService::exportMarkdown(snap, ExportOptions{true});
    EXPECT_EQ(md.find("PF4ABCDEF"), std::string::npos);
    EXPECT_NE(md.find("Unknown (BIOS)"), std::string::npos);
    EXPECT_NE(md.find("RS-03"), std::string::npos);
    EXPECT_NE(md.find("RS-06"), std::string::npos);
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
