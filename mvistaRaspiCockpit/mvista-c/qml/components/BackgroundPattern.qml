import QtQuick
import MotorcycleCockpit

// Static backdrop: fine diagonal hatching (tighter in SPORT) with accent light in two
// corners. Painted once and again only on resize or when the ride mode changes.
Item {
    id: root
    Canvas {
        id: hatch
        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        Component.onCompleted: requestPaint()
        Connections { target: Theme; function onAccentChanged() { hatch.requestPaint() } }
        onPaint: {
            var ctx = getContext("2d"), w = width, h = height
            ctx.clearRect(0, 0, w, h)
            var step = (Theme.sport ? 9 : (Theme.rain ? 18 : 13)) * Theme.px
            ctx.lineWidth = 1
            ctx.strokeStyle = Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.05)
            ctx.beginPath()
            for (var x = -h; x < w; x += step) { ctx.moveTo(x, h); ctx.lineTo(x + h * 0.7, 0) }
            ctx.stroke()
            // vignette
            var g = ctx.createRadialGradient(w / 2, h * 0.5, h * 0.35, w / 2, h * 0.5, w * 0.62)
            g.addColorStop(0, "rgba(3,11,18,0)")
            g.addColorStop(1, "rgba(3,11,18,0.75)")
            ctx.fillStyle = g
            ctx.fillRect(0, 0, w, h)
        }
    }
    GlowSpot { x: -root.width * 0.15; y: -root.height * 0.25; width: root.width * 0.6; height: root.height * 0.7; intensity: 0.16 * Theme.glowScale }
    GlowSpot { x: root.width * 0.60; y: root.height * 0.60; width: root.width * 0.6; height: root.height * 0.7; intensity: 0.10 * Theme.glowScale }
}
