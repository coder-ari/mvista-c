import QtQuick
import MotorcycleCockpit

// Sharp, chamfered instrument-panel frame. Drawn once (and again only when resized
// or restyled), so it costs nothing per frame.
//
// cuts: [[dx,dy] top-left, top-right, bottom-right, bottom-left] chamfers in design px.
// vertices: may be overridden with explicit polygon points in item pixels.
Canvas {
    id: root

    property var cuts: [[0, 0], [0, 0], [0, 0], [0, 0]]
    property color fillTop: Theme.panelTop
    property color fillBottom: Theme.panelBottom
    property color borderColor: Theme.cyan
    property real borderAlpha: 0.85
    property real borderWidth: Theme.borderWidth
    property real glow: 0                    // glow radius in design px (0 = none)
    property color glowColor: Theme.cyan
    // Optional second, inset hairline for the "double edge" instrument look.
    property real innerLineAlpha: 0
    // Fade the border out toward the bottom (used by the main speed pod).
    property bool fadeBorderBottom: false
    // Bright short strokes at every corner (HUD look). Off for small elements.
    property bool brackets: true

    readonly property real pad: Math.ceil(borderWidth * Theme.px) + glow * Theme.px
    property var vertices: buildVertices()

    function buildVertices() {
        var p = pad, w = width - 2 * p, h = height - 2 * p, s = Theme.px
        // Scale chamfers to the mode, then clamp so opposite cuts never overlap.
        var k = Theme.cutScale
        var c = [[cuts[0][0] * k, cuts[0][1] * k], [cuts[1][0] * k, cuts[1][1] * k],
                 [cuts[2][0] * k, cuts[2][1] * k], [cuts[3][0] * k, cuts[3][1] * k]]
        var v = []
        function fit(sum, limit, idx, axis) {
            if (sum > limit && sum > 0) { var f = limit / sum; c[idx[0]][axis] *= f; c[idx[1]][axis] *= f }
        }
        fit((c[0][1] + c[3][1]) * s, h * 0.9, [0, 3], 1)    // left edge
        fit((c[1][1] + c[2][1]) * s, h * 0.9, [1, 2], 1)    // right edge
        fit((c[0][0] + c[1][0]) * s, w * 0.9, [0, 1], 0)    // top edge
        fit((c[3][0] + c[2][0]) * s, w * 0.9, [3, 2], 0)    // bottom edge
        // top-left
        if (c[0][0] > 0 || c[0][1] > 0) v.push([p, p + c[0][1] * s], [p + c[0][0] * s, p]); else v.push([p, p])
        // top-right
        if (c[1][0] > 0 || c[1][1] > 0) v.push([p + w - c[1][0] * s, p], [p + w, p + c[1][1] * s]); else v.push([p + w, p])
        // bottom-right
        if (c[2][0] > 0 || c[2][1] > 0) v.push([p + w, p + h - c[2][1] * s], [p + w - c[2][0] * s, p + h]); else v.push([p + w, p + h])
        // bottom-left
        if (c[3][0] > 0 || c[3][1] > 0) v.push([p + c[3][0] * s, p + h], [p, p + h - c[3][1] * s]); else v.push([p, p + h])
        return v
    }

    function tracePath(ctx, v, inset) {
        ctx.beginPath()
        if (inset === 0) {
            ctx.moveTo(v[0][0], v[0][1])
            for (var i = 1; i < v.length; ++i) ctx.lineTo(v[i][0], v[i][1])
            ctx.closePath()
            return
        }
        // inward offset by moving every vertex toward the centroid
        var cx = 0, cy = 0
        for (var k = 0; k < v.length; ++k) { cx += v[k][0]; cy += v[k][1] }
        cx /= v.length; cy /= v.length
        for (var j = 0; j < v.length; ++j) {
            var dx = cx - v[j][0], dy = cy - v[j][1], d = Math.sqrt(dx * dx + dy * dy)
            var x = v[j][0] + dx / d * inset, y = v[j][1] + dy / d * inset
            if (j === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y)
        }
        ctx.closePath()
    }

    onVerticesChanged: requestPaint()
    onFillTopChanged: requestPaint()
    onFillBottomChanged: requestPaint()
    onBorderColorChanged: requestPaint()
    onBorderAlphaChanged: requestPaint()
    onGlowChanged: requestPaint()
    onBracketsChanged: requestPaint()
    Component.onCompleted: requestPaint()

    onPaint: {
        var ctx = getContext("2d")
        ctx.clearRect(0, 0, width, height)
        var v = vertices
        if (!v || v.length < 3) return

        var g = ctx.createLinearGradient(0, 0, 0, height)
        g.addColorStop(0, fillTop)
        g.addColorStop(1, fillBottom)
        tracePath(ctx, v, 0)
        ctx.fillStyle = g
        ctx.fill()

        if (glow > 0) {
            ctx.shadowColor = Qt.rgba(glowColor.r, glowColor.g, glowColor.b, 0.55)
            ctx.shadowBlur = glow * Theme.px * Theme.glowScale
        }
        var sg = ctx.createLinearGradient(0, 0, 0, height)
        sg.addColorStop(0, Qt.rgba(borderColor.r, borderColor.g, borderColor.b, borderAlpha))
        sg.addColorStop(1, Qt.rgba(borderColor.r, borderColor.g, borderColor.b, fadeBorderBottom ? borderAlpha * 0.25 : borderAlpha))
        ctx.strokeStyle = sg
        ctx.lineWidth = borderWidth * Theme.px
        ctx.lineJoin = "miter"
        tracePath(ctx, v, 0)
        ctx.stroke()

        if (brackets) {
            ctx.shadowBlur = 0
            ctx.shadowColor = "transparent"
            ctx.lineWidth = 2.8 * Theme.px
            ctx.lineCap = "butt"
            ctx.strokeStyle = Theme.mix(borderColor, "#ffffff", 0.35)
            for (var i = 0; i < v.length; ++i) {
                var a = v[(i + v.length - 1) % v.length], b = v[i], c = v[(i + 1) % v.length]
                var segs = [a, c]
                ctx.beginPath()
                for (var j = 0; j < 2; ++j) {
                    var dx = segs[j][0] - b[0], dy = segs[j][1] - b[1], len = Math.sqrt(dx * dx + dy * dy)
                    if (len < 1) continue
                    var L = Math.min(16 * Theme.px, len * 0.45)
                    ctx.moveTo(b[0], b[1]); ctx.lineTo(b[0] + dx / len * L, b[1] + dy / len * L)
                }
                ctx.stroke()
            }
        }

        if (innerLineAlpha > 0) {
            ctx.shadowBlur = 0
            ctx.shadowColor = "transparent"
            ctx.strokeStyle = Qt.rgba(borderColor.r, borderColor.g, borderColor.b, innerLineAlpha)
            ctx.lineWidth = 1
            tracePath(ctx, v, 4 * Theme.px)
            ctx.stroke()
        }
    }
}
