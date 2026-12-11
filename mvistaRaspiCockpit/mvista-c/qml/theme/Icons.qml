pragma Singleton
import QtQuick

// Custom vector icons as SVG path data. Rendered by VectorIcon (QtQuick.Shapes), so
// nothing is decoded at runtime and no SVG image plugin is required on the target.
//
// *_box = viewBox edge in path units. Paths are stroked unless named *Fill.
QtObject {
    id: icons

    readonly property real box: 32

    readonly property string fuel:
        "M6 28V7a3 3 0 0 1 3-3h9a3 3 0 0 1 3 3v21 M3.5 28h20 M9.5 8.5h8v6h-8z " +
        "M21 11h2.5a2 2 0 0 1 2 2v9a2 2 0 0 0 4 0v-10.5l-3.5-3.5"
    readonly property string temperature:
        "M11 4.5a2.5 2.5 0 0 1 5 0v10a4.5 4.5 0 1 1-5 0z M19.5 7h4 M19.5 11h4 M19.5 15h3 " +
        "M3 25.5q2.5-3 5 0t5 0t5 0t5 0t5 0 M3 30q2.5-3 5 0t5 0t5 0t5 0t5 0"
    readonly property string battery:
        "M3 10h26v17h-26z M8 10v-3.5h4v3.5 M20 10v-3.5h4v3.5 M8 18.5h5 M19 18.5h5 M21.5 16v5"
    readonly property string highBeam:
        "M17 7h3.5a9 9 0 0 1 0 18h-3.5z M2.5 9.5h10 M1 14h11.5 M1 18.5h11.5 M2.5 23h10"
    readonly property string abs:
        "M16 7.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17z M4.5 8a13 13 0 0 0 0 16 M27.5 8a13 13 0 0 1 0 16"
    readonly property string traction:
        "M4 10v-3a3 3 0 0 1 3-3h3 M22 4h3a3 3 0 0 1 3 3v3 M6 27q10 4.5 20 0"
    readonly property string engine:
        "M8 12h4l2-3h6v3h3l2 3h3v7h-3l-2 3H12l-3-3H8z M8 18H4 M4 15v6"
    readonly property string oil:
        "M4 18h15l3-3.5h5 M6 18v6.5h15V18 M12 12.5h6 M9.5 12.5h1 M27.5 19q2 2.7 0 4.6q-2-1.9 0-4.6z"
    readonly property string sideStand:
        "M13 4.5l7 17 M20 21.5h-8.5 M5 27.5h22 M24 4.5v8 M24 16v1.5"
    readonly property string bluetooth: "M8 9.5l15 13-7.5 6.5V3l7.5 6.5-15 13"
    readonly property string check: "M6 17.5l6.5 6.5L26 9"
    readonly property string arrowLeftFill:  "M2 16L14 4V11H30V21H14V28Z"
    readonly property string arrowRightFill: "M30 16L18 4V11H2V21H18V28Z"

    // Settings cog: eight-tooth gear outline + hub, generated once.
    readonly property string gear: {
        var pts = [], teeth = 8, cx = 16, cy = 16, rOut = 13.5, rIn = 10.5
        for (var i = 0; i < teeth; ++i) {
            var a0 = (i / teeth) * 2 * Math.PI
            var step = (2 * Math.PI) / teeth
            // outer plateau, flank down, inner valley
            pts.push([rOut, a0 - step * 0.16], [rOut, a0 + step * 0.16],
                     [rIn,  a0 + step * 0.26], [rIn,  a0 + step * 0.74])
        }
        var d = ""
        for (var j = 0; j < pts.length; ++j)
            d += (j === 0 ? "M" : "L") + (cx + pts[j][0] * Math.cos(pts[j][1])).toFixed(2) + " "
                 + (cy + pts[j][0] * Math.sin(pts[j][1])).toFixed(2) + " "
        return d + "Z M16 11.2a4.8 4.8 0 1 0 0 9.6a4.8 4.8 0 1 0 0-9.6z"
    }

    // ---- Navigation manoeuvres (48-unit box). stroke + filled arrow head -----
    readonly property real navBox: 48
    readonly property string navRight:    "M13 45V34C13 24 18 17 28 17H33"
    readonly property string navRightHead: "M30 5L47 17L30 29Z"
    readonly property string navStraight:  "M24 45V19"
    readonly property string navStraightHead: "M10 23L24 4L38 23Z"
    readonly property string navUturn:     "M12 45V20a10 10 0 0 1 20 0v13"
    readonly property string navUturnHead: "M21 31H43L32 46Z"
}
