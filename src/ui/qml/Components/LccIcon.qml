import QtQuick
import LegionControlCenter.DesignSystem

Image {
    id: root

    property string name: ""
    property color color: Theme.textPrimary
    property int iconSize: 16

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property int clampedSize: Math.max(8, Math.min(128, Math.round(iconSize)))
    readonly property int physicalPixels: Math.max(1, Math.ceil(clampedSize * effectiveDpr))

    width: clampedSize
    height: clampedSize
    fillMode: Image.PreserveAspectFit
    mipmap: false
    smooth: true
    asynchronous: false
    cache: false

    sourceSize: Qt.size(physicalPixels, physicalPixels)
    source: name.length > 0
        ? ("image://lcc-icons/" + name
            + "?color=" + Theme.colorToHex(color)
            + "&size=" + clampedSize
            + "&dpr=" + effectiveDpr.toFixed(2))
        : ""

    Accessible.role: Accessible.Graphic
    Accessible.name: name
}
