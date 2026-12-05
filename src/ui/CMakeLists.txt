find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick)

set(CMAKE_AUTOMOC ON)

qt_add_qml_module(lcc_ui_shell
    URI LegionControlCenter.Shell
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    QML_FILES
        qml/Shell/MainWindow.qml
)

add_library(lcc::ui_shell ALIAS lcc_ui_shell)
