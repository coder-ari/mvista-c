pragma ComponentBehavior: Bound
import QtQuick
import MotorcycleCockpit

// The focal point: very large bold-italic speed with a static cyan glow.
// Three fixed-width digit cells, right aligned, so the number never jitters
// (Inter's default digits are proportional).
Item {
    id: root
    property real speed: 0
    readonly property string digits: Math.round(speed).toString()
    readonly property real cell: width * 0.322
    readonly property real fontPx: height * 0.88

    GlowSpot {
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -root.height * 0.08
        width: root.width * 1.15; height: root.height * 0.95
        intensity: 0.17
    }

    Row {
        id: row
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.horizontalCenterOffset: -root.width * 0.045
        y: 0
        Repeater {
            model: 3
            Item {
                required property int index
                width: root.cell
                height: root.height * 0.80
                HmiText {
                    anchors.centerIn: parent
                    text: {
                        var pos = index - (3 - root.digits.length)
                        return pos >= 0 ? root.digits.charAt(pos) : ""
                    }
                    font.pixelSize: root.fontPx
                    font.weight: Font.ExtraBold
                    font.italic: true
                    color: Theme.text
                    transform: Scale { xScale: 0.93; origin.x: width / 2 }
                }
            }
        }
    }
    HmiText {
        x: root.width * 0.74 - width / 2       // sits under the right-hand digits, as in the reference
        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.height * 0.005
        text: "km/h"
        font.pixelSize: root.height * 0.165
        font.weight: Font.Medium
        font.italic: true
        color: "#CFE2F4"
    }
}
