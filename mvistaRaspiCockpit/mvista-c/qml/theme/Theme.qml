pragma Singleton
import QtQuick

// Central design system: colours, typography, metrics and proportional scaling.
//
// Every dimension in the cluster is expressed in "design pixels" (1 dp = 1 px on a
// 1280x720 canvas) multiplied by Theme.px, so the layout keeps its proportions on
// any 16:9 display and stays usable on smaller ones.
QtObject {
    id: root

    // ---- Viewport (bound from Main.qml) -------------------------------------
    property real viewWidth: 1280
    property real viewHeight: 720
    readonly property real px: Math.min(viewWidth / 1280, viewHeight / 720)

    // ---- Ride mode (bound from Main.qml to vehicle.rideMode) -------------------
    // SPORT: red, sharp, aggressive.  ROAD: cyan, balanced.  RAIN: cool blue, soft.
    property string rideMode: "ROAD"
    readonly property bool sport: rideMode === "SPORT"
    readonly property bool rain: rideMode === "RAIN"
    readonly property color accentTarget: sport ? "#FF3B2F" : (rain ? "#3D9BFF" : "#00C8FF")
    property color accent: accentTarget
    Behavior on accent { ColorAnimation { duration: 350 } }
    readonly property color accentDeep: mix(accent, "#000000", 0.45)
    readonly property real cutScale: sport ? 1.45 : (rain ? 0.45 : 1.0)      // chamfer size
    readonly property real glowScale: sport ? 1.6 : (rain ? 0.6 : 1.0)       // glow strength
    readonly property real segmentFill: sport ? 0.80 : (rain ? 0.48 : 0.64)  // LED width / pitch
    readonly property real segmentRadius: sport ? 0 : (rain ? 3 : 1.2)
    readonly property real barThickness: sport ? 1.18 : (rain ? 0.82 : 1.0)
    readonly property color bgMid: mix("#061320", accent, sport ? 0.10 : 0.05)

    // ---- Colours ------------------------------------------------------------
    readonly property color background:   "#030B12"
    readonly property color backgroundAlt: "#081522"
    readonly property color panel:        "#071725"
    readonly property color panelTop:     mix("#0A1E31", accent, sport ? 0.14 : 0.04)
    readonly property color panelBottom:  mix("#050F1A", accent, sport ? 0.06 : 0.02)
    readonly property color edge:         mix(accent, "#000000", 0.30)   // thin inner outlines
    readonly property color cyan:         accent      // legacy name: the mode accent
    readonly property color cyanDeep:     accentDeep
    readonly property color text:         "#F4F8FC"
    readonly property color secondary:    "#9CB6C9"
    readonly property color green:        "#00E878"
    readonly property color amber:        "#FFB000"
    readonly property color red:          "#FF2525"
    readonly property color highBeam:     "#2E9BFF"
    readonly property color telltaleOff:  "#2A3E50"
    readonly property color track:        "#1B2E3F"
    readonly property color divider:      mix("#16384F", accent, 0.15)
    readonly property color modeSport:    "#E0161F"
    readonly property color modeRoad:     "#00C8FF"
    readonly property color modeRain:     "#4C9BFF"
    // legacy aliases used by the development panel
    readonly property color border:       "#1E4A63"
    readonly property color surface:      panel

    // ---- Vehicle profile (config/sport_1000cc.json) -------------------------
    readonly property real maxRpm:      15000
    readonly property real shiftRpm:    11500
    readonly property real redlineRpm:  12500
    readonly property real maxSpeedDemo: 220

    // ---- Typography (Inter, bundled in qml/fonts) ---------------------------
    // Chakra Petch: angular, motorsport-style (SIL OFL, bundled in qml/fonts). One family,
    // four faces (Medium, SemiBold, SemiBold Italic, Bold Italic), chosen by font.weight / font.italic.
    readonly property FontLoader fontMedium:     FontLoader { source: "../fonts/ChakraPetch-Medium.ttf" }
    readonly property FontLoader fontSemiBold:   FontLoader { source: "../fonts/ChakraPetch-SemiBold.ttf" }
    readonly property FontLoader fontSemiItalic: FontLoader { source: "../fonts/ChakraPetch-SemiBoldItalic.ttf" }
    readonly property FontLoader fontBoldItalic: FontLoader { source: "../fonts/ChakraPetch-BoldItalic.ttf" }
    readonly property string family: fontMedium.status === FontLoader.Ready ? fontMedium.name : "DejaVu Sans"

    // ---- Shared metrics (design pixels) -------------------------------------
    readonly property real borderWidth: 1.6
    readonly property real statusBarHeight: 0.097   // fractions of screen height
    readonly property real signalSpacing: 4

    // Linear interpolation helper for colour ramps.
    function mix(ca, cb, t) {
        var a = Qt.color(ca), b = Qt.color(cb)
        return Qt.rgba(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                       a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t)
    }
}
