import QtQuick
import MotorcycleCockpit

// One warning / indicator symbol with clear on / off states:
//   off    : dark slate, no glow
//   active : full colour with a soft halo (no box around the symbol)
Item {
    id: root
    property string path: ""
    property bool filled: false
    property string label: ""             // text overlay (ABS, TC)
    property real labelSize: 8.4
    property real strokeWidth: 2
    property bool active: false
    property color activeColor: Theme.amber

    readonly property color shown: active ? activeColor : Theme.telltaleOff

    implicitWidth: 44 * Theme.px
    implicitHeight: 44 * Theme.px

    VectorIcon {   // soft halo behind a lit icon
        anchors.centerIn: parent
        width: parent.width * (root.filled ? 1.22 : 1.0); height: width
        visible: root.active
        path: root.path
        filled: root.filled
        color: root.activeColor
        strokeWidth: root.filled ? 0 : root.strokeWidth * 3.2
        opacity: 0.2
    }
    VectorIcon {
        id: icon
        anchors.fill: parent
        path: root.filled ? root.path : root.path
        filled: root.filled
        color: root.shown
        strokeWidth: root.strokeWidth
    }
    HmiText {
        visible: root.label.length > 0
        anchors.centerIn: parent
        text: root.label
        color: root.shown
        font.weight: Font.Bold
        font.pixelSize: root.labelSize * icon.k
    }
}
