pragma ComponentBehavior: Bound
import QtQuick
import MotorcycleCockpit

// One left-panel measurement: icon, value + unit, and a slanted level bar.
// FuelGauge / TemperatureGauge / BatteryGauge bind this to their backend property.
Item {
    id: root
    property string iconPath
    property string valueText: "--"
    property string unit: ""
    property real fraction: 0                 // 0..1
    property color barColor: Theme.green
    property color valueColor: Theme.text
    property real iconStroke: 2

    readonly property real rowH: height
    readonly property real barH: rowH * 0.17
    readonly property real skew: 0.55

    VectorIcon {
        x: parent.width * 0.04
        y: root.rowH * 0.36 - height / 2
        width: root.rowH * 0.40; height: width
        path: root.iconPath
        strokeWidth: root.iconStroke
        color: Theme.text
    }
    // value + unit, right-aligned on a fixed edge so digits do not jump around
    Row {
        id: valueRow
        anchors.right: parent.left
        anchors.rightMargin: -root.width * 0.70
        y: root.rowH * 0.36 - height / 2
        spacing: 3 * Theme.px
        HmiText {
            id: valueLabel
            text: root.valueText
            color: root.valueColor
            font.pixelSize: root.rowH * 0.36
            font.weight: Font.DemiBold
        }
        HmiText {
            text: root.unit
            color: Theme.secondary
            font.pixelSize: root.rowH * 0.20
            anchors.baseline: valueLabel.baseline
        }
    }
    // segmented LED level bar (slanted)
    Item {
        id: bar
        readonly property int count: 22
        x: root.width * 0.04
        y: root.rowH * 0.74 - root.barH / 2
        width: root.width * 0.74
        height: root.barH
        transform: Matrix4x4 { matrix: Qt.matrix4x4(1, -root.skew, 0, root.skew * root.barH, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1) }
        Repeater {
            model: bar.count
            Rectangle {
                required property int index
                readonly property bool lit: (index + 0.5) / bar.count <= root.fraction
                x: index * bar.width / bar.count
                width: bar.width / bar.count - 2 * Theme.px
                height: bar.height
                color: lit ? Theme.mix(root.barColor, "#ffffff", 0.18 * (1 - index / bar.count)) : Theme.track
                opacity: lit ? 1 : 0.8
            }
        }
    }
}
