pragma ComponentBehavior: Bound
import QtQuick
import MotorcycleCockpit

// Gear number inside an open, angular cyan frame (right side fades out).
Item {
    id: root
    property string gearLabel: "N"
    property bool neutral: true
    property int gear: 0

    Canvas {
        id: frame
        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        Component.onCompleted: requestPaint()
        Connections { target: Theme; function onAccentChanged() { frame.requestPaint() } }
        onPaint: {
            var ctx = getContext("2d"), w = width, h = height, s = Theme.px
            ctx.clearRect(0, 0, w, h)
            var pad = 6 * s
            function rgba(a) { return Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, Math.min(1, a)) }
            function outline() {
                ctx.beginPath()
                ctx.moveTo(w - pad, pad + 2 * s)
                ctx.lineTo(w * (Theme.sport ? 0.50 : (Theme.rain ? 0.36 : 0.465)), pad + 2 * s)
                ctx.lineTo(pad + 2 * s, h * 0.815)
                ctx.quadraticCurveTo(pad - 2 * s, h * 0.96, w * 0.075, h - pad - 2 * s)
                ctx.lineTo(w - pad, h - pad - 2 * s)
            }
            // faint fill
            outline()
            ctx.lineTo(w - pad, pad + 2 * s)
            var fill = ctx.createLinearGradient(0, 0, w, 0)
            fill.addColorStop(0, rgba(0.10))
            fill.addColorStop(1, rgba(0.0))
            ctx.fillStyle = fill
            ctx.fill()
            // glow + stroke
            var g = ctx.createLinearGradient(0, 0, w, 0)
            g.addColorStop(0, rgba(1))
            g.addColorStop(0.7, rgba(0.85))
            g.addColorStop(1, rgba(0.15))
            ctx.shadowColor = rgba(0.65 * Theme.glowScale)
            ctx.shadowBlur = 9 * s * Theme.glowScale
            ctx.strokeStyle = g
            ctx.lineWidth = 3 * s
            ctx.lineJoin = "round"
            outline()
            ctx.stroke()
        }
    }
    HmiText {
        x: root.width * 0.655 - width / 2
        y: root.height * 0.43 - height / 2
        text: root.gearLabel
        font.pixelSize: root.height * 0.62
        font.weight: Font.ExtraBold
        font.italic: true
        color: root.neutral ? Theme.green : Theme.text
    }
    HmiText {
        x: root.width * 0.655 - width / 2
        y: root.height * 0.755 - height / 2
        text: "GEAR"
        font.pixelSize: root.height * 0.115
        font.weight: Font.DemiBold
        font.italic: true
        font.letterSpacing: 0.5
        color: "#BFD6EA"
    }

    // gear ladder: six pips, current gear lit
    Row {
        x: root.width * 0.655 - width / 2
        y: root.height * 0.865
        spacing: 4 * Theme.px
        Repeater {
            model: 6
            Rectangle {
                required property int index
                readonly property bool on: root.gear === index + 1
                width: root.width * 0.062; height: root.height * 0.035
                color: on ? Theme.accent : "#22384A"
                transform: Matrix4x4 { matrix: Qt.matrix4x4(1, -0.6, 0, 0.6 * height, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1) }
            }
        }
    }
}
