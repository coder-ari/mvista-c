pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import MotorcycleCockpit

// Full-width, slightly curved, segmented LED-style RPM bar.
//
// Geometry: a cubic Bezier (control points taken from the design reference) is sampled
// once per resize into 60 equal-arc-length segments. Each segment is a rotated
// Rectangle; at runtime only the "lit" state of each one changes, so the per-frame cost
// is a handful of colour/opacity updates. No Canvas repaint, no shader effects.
Item {
    id: root
    property var model

    readonly property real maxRpm: Theme.maxRpm
    readonly property real shiftRpm: Theme.shiftRpm
    readonly property real redlineRpm: Theme.redlineRpm
    readonly property int segmentCount: 60

    // Smoothed value actually drawn (the simulator ticks at 50 Hz).
    property real displayRpm: model.engineRpm
    Behavior on displayRpm { NumberAnimation { duration: 90; easing.type: Easing.Linear } }

    // Bezier control points, normalised to this item (x / width, y / height).
    readonly property var ctrl: [[0.1216, 0.665], [0.2622, 0.250], [0.6031, 0.140], [0.8782, 0.480]]
    readonly property real thinFrac: 0.115 * Theme.barThickness     // bar thickness / item height at the left end
    readonly property real thickFrac: 0.300 * Theme.barThickness    // ... and at the right end

    // ---- geometry ---------------------------------------------------------------
    function bez(t) {
        var u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t
        var P = ctrl
        return [(a * P[0][0] + b * P[1][0] + c * P[2][0] + d * P[3][0]) * width,
                (a * P[0][1] + b * P[1][1] + c * P[2][1] + d * P[3][1]) * height]
    }
    function bezTangent(t) {
        var u = 1 - t, P = ctrl
        var dx = 3 * u * u * (P[1][0] - P[0][0]) + 6 * u * t * (P[2][0] - P[1][0]) + 3 * t * t * (P[3][0] - P[2][0])
        var dy = 3 * u * u * (P[1][1] - P[0][1]) + 6 * u * t * (P[2][1] - P[1][1]) + 3 * t * t * (P[3][1] - P[2][1])
        return Math.atan2(dy * height, dx * width)
    }

    // Arc-length lookup so segments are evenly spaced along the curve.
    readonly property var lut: {
        var n = 300, ts = [], ls = [], total = 0, prev = bez(0)
        ts.push(0); ls.push(0)
        for (var i = 1; i <= n; ++i) {
            var t = i / n, p = bez(t)
            total += Math.hypot(p[0] - prev[0], p[1] - prev[1])
            ts.push(t); ls.push(total); prev = p
        }
        return { t: ts, l: ls, total: total }
    }
    function tAt(s) {            // s in 0..1 of arc length -> bezier t
        var target = Math.max(0, Math.min(1, s)) * lut.total
        var lo = 0, hi = lut.l.length - 1
        while (hi - lo > 1) { var mid = (lo + hi) >> 1; if (lut.l[mid] < target) lo = mid; else hi = mid }
        var span = lut.l[hi] - lut.l[lo]
        var f = span > 0 ? (target - lut.l[lo]) / span : 0
        return lut.t[lo] + (lut.t[hi] - lut.t[lo]) * f
    }
    function thickness(s) { return height * (thinFrac + (thickFrac - thinFrac) * s) }
    function pose(s) {           // position, angle and thickness at arc fraction s
        var t = tAt(s), p = bez(t)
        return { x: p[0], y: p[1], a: bezTangent(t), h: thickness(s) }
    }

    // ---- colour ramp (rpm -> LED colour) --------------------------------------------
    readonly property var rampRoad: [
        [0,     "#14E050"], [5500,  "#2EE63C"], [7500,  "#A6E62A"], [9000,  "#FFD21F"],
        [10500, "#FFA51A"], [11500, "#FF7A1A"], [12500, "#FF2A22"], [15000, "#D3141C"]
    ]
    // SPORT: hotter, reaches amber/red earlier.  RAIN: calm cool tones, warning colours kept at the top.
    readonly property var rampSport: [
        [0,     "#2BE04A"], [4000,  "#9BE62A"], [6500,  "#FFD21F"], [8500,  "#FF8A1A"],
        [10500, "#FF4A1A"], [12500, "#FF1F1F"], [15000, "#C8101A"]
    ]
    readonly property var rampRain: [
        [0,     "#17D6C4"], [5000,  "#2CC4EA"], [8500,  "#4C9BFF"], [10500, "#7FA8FF"],
        [11500, "#FFB000"], [12500, "#FF2A22"], [15000, "#D3141C"]
    ]
    readonly property var ramp: Theme.sport ? rampSport : (Theme.rain ? rampRain : rampRoad)
    function ledColor(rpm) {
        for (var i = 1; i < ramp.length; ++i) {
            if (rpm <= ramp[i][0]) {
                var a = ramp[i - 1], b = ramp[i]
                return Theme.mix(Qt.color(a[1]), Qt.color(b[1]), (rpm - a[0]) / (b[0] - a[0]))
            }
        }
        return Qt.color(ramp[ramp.length - 1][1])
    }

    // ---- segments -------------------------------------------------------------------
    readonly property var segments: {
        var out = [], N = segmentCount
        for (var j = 0; j < N; ++j) {
            var s = (j + 0.5) / N, ps = pose(s)
            out.push({ x: ps.x, y: ps.y, a: ps.a * 180 / Math.PI, h: ps.h,
                       len: lut.total / N * Theme.segmentFill,
                       from: j / N * maxRpm, color: ledColor(s * maxRpm) })
        }
        return out
    }

    Repeater {
        model: root.segments
        Rectangle {
            required property var modelData
            readonly property bool lit: root.displayRpm > modelData.from + 1
            width: modelData.len
            height: modelData.h
            x: modelData.x - width / 2
            y: modelData.y - height / 2
            rotation: modelData.a
            radius: Theme.segmentRadius * Theme.px
            antialiasing: true
            color: modelData.color
            opacity: lit ? 1.0 : 0.16
            Rectangle {      // bloom behind lit segments
                z: -1
                visible: parent.lit
                anchors.fill: parent
                anchors.margins: -3.5 * Theme.px
                radius: parent.radius + 3 * Theme.px
                color: parent.color
                opacity: 0.22
            }
            Rectangle {      // glossy highlight along the upper edge
                width: parent.width
                height: parent.height * 0.34
                radius: parent.radius
                gradient: Gradient {
                    GradientStop { position: 0; color: Qt.rgba(1, 1, 1, 0.42) }
                    GradientStop { position: 1; color: Qt.rgba(1, 1, 1, 0.0) }
                }
            }
        }
    }

    // ---- outer rail (thin line above the bar; red past the redline) --------------------
    Canvas {
        id: rail
        anchors.fill: parent
        function trace(ctx, s0, s1) {
            var steps = Math.max(2, Math.round((s1 - s0) * 90))
            for (var i = 0; i <= steps; ++i) {
                var s = s0 + (s1 - s0) * i / steps, p = root.pose(s)
                var off = p.h / 2 + 4 * Theme.px
                var x = p.x + Math.sin(p.a) * off, y = p.y - Math.cos(p.a) * off
                if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y)
            }
        }
        onPaint: {
            var ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            var rs = root.redlineRpm / root.maxRpm, ss0 = root.shiftRpm / root.maxRpm
            ctx.lineWidth = 1.2 * Theme.px
            ctx.strokeStyle = Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.35)
            ctx.beginPath(); trace(ctx, 0, ss0); ctx.stroke()
            var ss = root.shiftRpm / root.maxRpm
            ctx.lineWidth = 1.6 * Theme.px
            ctx.strokeStyle = Qt.rgba(1, 0.48, 0.10, 0.9)
            ctx.beginPath(); trace(ctx, ss, rs); ctx.stroke()
            ctx.strokeStyle = Qt.rgba(1, 0.16, 0.14, 0.95)
            ctx.beginPath(); trace(ctx, rs, 1.0); ctx.stroke()
        }
        Connections { target: root; function onSegmentsChanged() { rail.requestPaint() } }
        Connections { target: Theme; function onAccentChanged() { rail.requestPaint() } }
        Component.onCompleted: requestPaint()
    }

    // ---- scale: tick marks and labels --------------------------------------------------
    // n = (-sin a, cos a) is the unit normal pointing below the bar.
    Repeater {
        model: [0, 2, 4, 6, 8, 10, 12, 14, 15]
        Item {
            id: tk
            required property int modelData
            readonly property var ps: root.pose(tk.modelData * 1000 / root.maxRpm)
            readonly property bool danger: tk.modelData * 1000 >= root.redlineRpm
            readonly property real nx: -Math.sin(tk.ps.a)
            readonly property real ny: Math.cos(tk.ps.a)
            readonly property real tickStart: tk.ps.h / 2 + 4 * Theme.px
            readonly property real labelDist: tk.ps.h / 2 + 29 * Theme.px

            Rectangle {      // tick, pivoting about its top-centre
                visible: tk.modelData > 0
                width: Math.max(1.5, 2 * Theme.px)
                height: 13 * Theme.px
                color: tk.danger ? Theme.red : "#E6F1FA"
                x: tk.ps.x + tk.nx * tk.tickStart - width / 2
                y: tk.ps.y + tk.ny * tk.tickStart
                transformOrigin: Item.Top
                rotation: tk.ps.a * 180 / Math.PI
            }
            HmiText {
                text: tk.modelData
                font.pixelSize: root.height * 0.17
                font.weight: Font.Bold
                font.italic: true
                color: tk.danger ? Theme.red : Theme.text
                x: tk.ps.x + tk.nx * tk.labelDist - width / 2
                y: tk.ps.y + tk.ny * tk.labelDist - height / 2
            }
        }
    }

    HmiText {
        text: "×1000 RPM"
        x: root.width * (1507 / 1672)
        y: root.height * 0.80 - height / 2
        font.pixelSize: root.height * 0.125
        font.weight: Font.Medium
        color: Theme.text
    }

    // ---- needle: bright line across the bar at the current value --------------------------
    Rectangle {
        readonly property var ps: root.pose(Math.min(1, Math.max(0, root.displayRpm / root.maxRpm)))
        width: Math.max(2, 2.4 * Theme.px)
        height: ps.h + 10 * Theme.px
        x: ps.x - width / 2
        y: ps.y - height / 2
        rotation: ps.a * 180 / Math.PI
        color: "#FFFFFF"
        opacity: 0.9
    }

    // ---- current-RPM marker (white triangle above the bar) ----------------------------
    Shape {
        id: marker
        readonly property var ps: root.pose(Math.min(1, Math.max(0, root.displayRpm / root.maxRpm)))
        readonly property real size: root.height * 0.15
        width: size; height: size * 0.85
        x: ps.x + Math.sin(ps.a) * (ps.h / 2 + 3 * Theme.px + height / 2) - width / 2
        y: ps.y - Math.cos(ps.a) * (ps.h / 2 + 3 * Theme.px + height / 2) - height / 2
        rotation: ps.a * 180 / Math.PI
        ShapePath {
            fillColor: root.displayRpm >= root.redlineRpm ? Theme.red
                     : (root.displayRpm >= root.shiftRpm ? Theme.amber : "#FFFFFF")
            strokeColor: "transparent"
            strokeWidth: 0
            PathSvg { path: "M0 0L" + marker.width + " 0L" + (marker.width / 2) + " " + marker.height + "Z" }
        }
    }
}
