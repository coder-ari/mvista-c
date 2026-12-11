import QtQuick
import QtQuick.Shapes
import MotorcycleCockpit

// Draws SVG path data (see Icons.qml). `path` is stroked, `fillPath` is filled.
// The shape is built at final pixel size (the path is scaled, not the item) so curves
// stay smooth at any resolution.
Item {
    id: root
    property string path: ""
    property string fillPath: ""
    property color color: Theme.cyan
    property real strokeWidth: 2          // in path units
    property real viewBox: Icons.box
    property bool mirror: false
    property bool filled: false           // fill `path` instead of stroking it

    readonly property real k: Math.min(width, height) / viewBox

    implicitWidth: 32 * Theme.px
    implicitHeight: 32 * Theme.px
    transform: Scale { xScale: root.mirror ? -1 : 1; origin.x: root.width / 2 }

    Shape {
        anchors.fill: parent
        // QtQuick.Shapes' default generic renderer; edges are smoothed by MSAA.
        ShapePath {
            strokeColor: root.filled ? "transparent" : root.color
            strokeWidth: root.filled ? 0 : root.strokeWidth * root.k
            fillColor: root.filled ? root.color : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            scale: Qt.size(root.k, root.k)
            PathSvg { path: root.path }
        }
        ShapePath {
            strokeColor: "transparent"
            strokeWidth: 0
            fillColor: root.fillPath.length > 0 ? root.color : "transparent"
            scale: Qt.size(root.k, root.k)
            PathSvg { path: root.fillPath }
        }
    }
}
