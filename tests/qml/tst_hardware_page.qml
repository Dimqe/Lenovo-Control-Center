import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Pages

Item {
    id: root
    width: 1100
    height: 700

    HardwarePage {
        id: page
        width: root.width
        hardwareViewModel: testHardwareVm
    }

    TestCase {
        name: "HardwarePageTests"
        when: windowShown

        function test_01_loads_all_six_tabs_cleanly() {
            compare(testHardwareVm.state, "available")
            compare(testHardwareVm.maskSerialNumbers, true)
            compare(testHardwareVm.systemSerial, "****CDEF")

            for (var tab = 0; tab < 6; ++tab) {
                testHardwareVm.activeTab = tab
                waitForRendering(root, 2000)
                compare(page.currentTab, tab)
            }
        }

        function test_02_serial_mask_toggle_and_export_strings() {
            var maskedJson = testHardwareVm.exportJsonString()
            verify(maskedJson.indexOf("PF4ABCDEF") === -1)
            verify(maskedJson.indexOf("****CDEF") !== -1)

            testHardwareVm.maskSerialNumbers = false
            compare(testHardwareVm.systemSerial, "PF4ABCDEF")

            var md = testHardwareVm.exportMarkdownString()
            verify(md.indexOf("Unknown (BIOS)") !== -1)
            verify(md.indexOf("RS-03") !== -1)

            testHardwareVm.maskSerialNumbers = true
        }
    }
}
