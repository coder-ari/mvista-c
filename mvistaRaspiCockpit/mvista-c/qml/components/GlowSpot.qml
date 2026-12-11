import QtQuick
import MotorcycleCockpit

// Soft radial glow, painted once. Replaces per-frame blur/shadow effects.
Canvas {
    id: root
    property color color: Theme.cyan
    property real intensity: 0.18

    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()
    onIntensityChanged: requestPaint()
    onColorChanged: requestPaint()
    Component.onCompleted: requestPaint()

    onPaint: {
        var ctx = getContext("2d")
        ctx.clearRect(0, 0, width, height)
        if (width < 2 || height < 2) return
        ctx.save()
        ctx.translate(width / 2, height / 2)
        ctx.scale(width / 2, height / 2)        // unit circle -> ellipse
        var g = ctx.createRadialGradient(0, 0, 0, 0, 0, 1)
        g.addColorStop(0, Qt.rgba(color.r, color.g, color.b, intensity))
        g.addColorStop(0.55, Qt.rgba(color.r, color.g, color.b, intensity * 0.35))
        g.addColorStop(1, Qt.rgba(color.r, color.g, color.b, 0))
        ctx.fillStyle = g
        ctx.beginPath()
        ctx.arc(0, 0, 1, 0, Math.PI * 2)
        ctx.fill()
        ctx.restore()
    }
}
