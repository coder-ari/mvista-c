pragma ComponentBehavior: Bound
import QtQuick
import MotorcycleCockpit

// Three stacked information boxes. RANGE is live (model.rangeKm); the others have no
// backend property yet and come from DemoData.
Item {
    id: root
    property var model

    AngularPanel {
        anchors.fill: parent
        cuts: [[34, 34], [0, 0], [0, 0], [34, 30]]
        fillTop: Theme.panelTop
        fillBottom: Theme.panelBottom
        borderAlpha: 0.75
        glow: 0
    }

    component InfoBox: Item {
        id: box
        property string label
        property string value
        property string unit
        property bool demo: false
        AngularPanel {
            anchors.fill: parent
            cuts: [[0, 0], [0, 0], [10, 10], [10, 10]]
            brackets: false
            fillTop: Theme.mix(Theme.panelTop, "#ffffff", 0.03)
            fillBottom: Theme.panelBottom
            borderColor: Theme.mix(Theme.accent, "#000000", 0.2)
            borderAlpha: 0.75
            borderWidth: 1.2
        }
        Rectangle {   // accent strip
            x: 0; y: box.height * 0.14
            width: 3.5 * Theme.px; height: box.height * 0.72
            color: Theme.accent
        }
        HmiText {
            x: box.width * 0.055
            y: box.height * 0.5 - height / 2 - (box.demo && DemoData.markersVisible ? box.height * 0.10 : 0)
            text: box.label
            font.pixelSize: box.height * 0.28
            font.weight: Font.DemiBold
            font.italic: true
            color: "#8DB1CC"
        }
        HmiText {
            visible: box.demo && DemoData.markersVisible
            x: box.width * 0.055
            y: box.height * 0.64
            text: "DEMO"
            font.pixelSize: box.height * 0.15
            font.weight: Font.Bold
            color: Theme.amber
        }
        Row {
            anchors.right: parent.right
            anchors.rightMargin: box.width * 0.025
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4 * Theme.px
            HmiText {
                id: valueText
                text: box.value
                font.pixelSize: box.height * 0.50
                font.weight: Font.DemiBold
            }
            HmiText {
                text: box.unit
                font.pixelSize: box.height * 0.29
                anchors.baseline: valueText.baseline
            }
        }
    }

    readonly property real boxH: height * 0.255
    readonly property real pitch: height * 0.325
    Repeater {
        model: [
            { label: "TRIP A", demo: true },
            { label: "ODO", demo: true },
            { label: "RANGE", demo: false }
        ]
        InfoBox {
            required property var modelData
            required property int index
            x: root.width * 0.142
            y: root.height * 0.06 + index * root.pitch
            width: root.width * 0.832
            height: root.boxH
            label: modelData.label
            demo: modelData.demo
            value: {
                switch (index) {
                case 0: return DemoData.tripAKm.toFixed(1)
                case 1: return Number(DemoData.odometerKm).toLocaleString(Qt.locale("en_US"), "f", 0)
                default: return Math.round(root.model.rangeKm).toString()
                }
            }
            unit: "km"
        }
    }
}
