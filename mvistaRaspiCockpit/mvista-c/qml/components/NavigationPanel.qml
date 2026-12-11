pragma ComponentBehavior: Bound
import QtQuick
import MotorcycleCockpit

// Compact turn-by-turn panel (no map). Everything shown is a live model property:
//   hardware mode  -> instruction / road / distance / remaining / ETA written by the Android app over BLE
//                     (BLE -> backend_service.py -> IPC "navigation" -> SpiBackend -> MotorcycleDataModel)
//   demo mode      -> the built-in simulator's navigation
// With no navigation the panel shows an honest standby text - never a made-up instruction.
Item {
    id: root
    property var model

    readonly property int meters: root.model.navigationDistanceM
    readonly property string distanceValue: meters >= 1000 ? (meters / 1000).toFixed(1) : meters.toString()
    readonly property string distanceUnit: meters >= 1000 ? "km" : "m"
    readonly property string icon: root.model.navigationIcon
    readonly property bool active: root.model.navigationActive
    readonly property bool arrived: root.active && root.model.navigationStatus === "arrived"
    readonly property bool hardware: root.model.dataSource === "hardware"
    readonly property int eta: root.model.navigationEtaMinutes
    // what to say when there is no navigation
    readonly property string standbyText: !root.hardware ? "Navigation unavailable"
        : (root.model.bleReady ? "Waiting for navigation from phone"
           : (root.model.bleEverReady ? "Phone disconnected \u2013 reconnecting\u2026" : "Phone not connected"))
    readonly property string standbyHint: !root.hardware ? "" : (root.model.bleReady ? "Pick a destination in the MVISTA app" : "Open the MVISTA app and connect to MVistaPi")

    AngularPanel {
        anchors.fill: parent
        cuts: [[62, 92], [62, 92], [16, 12], [16, 12]]
        fillTop: Theme.mix(Theme.panelTop, Theme.accent, 0.04)
        fillBottom: Theme.panelBottom
        borderWidth: 2
        borderAlpha: 0.95
        glow: 5
        innerLineAlpha: 0.22
    }

    // stylised road / lane graphic (static)
    Canvas {
        id: road
        x: root.width * 0.47; y: root.height * 0.04
        width: root.width * 0.28; height: root.height * 0.94
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        Component.onCompleted: requestPaint()
        Connections { target: Theme; function onAccentChanged() { road.requestPaint() } }
        onPaint: {
            var ctx = getContext("2d"), w = width, h = height
            ctx.clearRect(0, 0, w, h)
            // right road edge: pale curve sweeping down-right
            var g = ctx.createLinearGradient(w * 0.4, 0, w * 0.9, h)
            g.addColorStop(0, "rgba(190,215,235,0.0)")
            g.addColorStop(1, "rgba(190,215,235,0.55)")
            ctx.strokeStyle = g
            ctx.lineWidth = 3 * Theme.px
            ctx.lineCap = "round"
            ctx.beginPath()
            ctx.moveTo(w * 0.40, h * 0.12)
            ctx.quadraticCurveTo(w * 0.52, h * 0.55, w * 0.82, h * 0.96)
            ctx.stroke()
            // centre line: dashes growing toward the viewer
            ctx.fillStyle = Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.75)
            var dashes = [[0.370, 0.10, 0.015], [0.360, 0.27, 0.022], [0.345, 0.47, 0.034], [0.318, 0.72, 0.050]]
            for (var i = 0; i < dashes.length; ++i) {
                var d = dashes[i], cx = w * d[0], top = h * d[1], len = h * (0.07 + i * 0.045), t = w * d[2]
                ctx.beginPath()
                ctx.moveTo(cx - t, top + len)
                ctx.lineTo(cx + t * 0.6, top)
                ctx.lineTo(cx + t * 1.6, top)
                ctx.lineTo(cx + t, top + len)
                ctx.closePath()
                ctx.fill()
            }
        }
    }

    // manoeuvre arrow
    VectorIcon {
        id: arrow
        x: root.width * 0.105 - width / 2
        y: root.height * 0.54 - height / 2
        width: root.height * 0.66; height: width
        viewBox: Icons.navBox
        path: root.icon === "uturn" ? Icons.navUturn
              : (root.icon === "left" || root.icon === "right") ? Icons.navRight : Icons.navStraight
        fillPath: root.icon === "uturn" ? Icons.navUturnHead
              : (root.icon === "left" || root.icon === "right") ? Icons.navRightHead : Icons.navStraightHead
        strokeWidth: 8
        color: Theme.text
        mirror: root.icon === "left"
        rotation: root.icon === "slight-left" ? -38 : (root.icon === "slight-right" ? 38 : 0)
        opacity: root.model.navigationActive && root.icon !== "none" ? 1 : 0.25
    }

    // ---- active navigation: instruction / distance / road --------------------------------------
    HmiText {
        visible: root.active
        x: root.width * 0.19
        y: root.height * 0.18 - height / 2
        width: root.width * 0.28
        elide: Text.ElideRight
        text: root.arrived ? "YOU HAVE ARRIVED" : root.model.navigationInstruction.toUpperCase()
        font.pixelSize: root.height * 0.15
        font.weight: Font.DemiBold
        color: Theme.accent
    }
    Row {
        x: root.width * 0.19
        y: root.height * 0.50 - height / 2
        spacing: 7 * Theme.px
        visible: root.active && !root.arrived
        HmiText {
            text: "In"
            font.pixelSize: root.height * 0.16
            color: Theme.secondary
            anchors.baseline: dist.baseline
        }
        HmiText {
            id: dist
            text: root.distanceValue
            font.pixelSize: root.height * 0.36
            font.weight: Font.DemiBold
        }
        HmiText {
            text: root.distanceUnit
            font.pixelSize: root.height * 0.22
            anchors.baseline: dist.baseline
        }
    }
    HmiText {
        visible: root.active
        x: root.width * 0.19
        y: root.height * 0.84 - height / 2
        width: root.width * 0.28
        elide: Text.ElideRight
        text: root.arrived ? root.model.navigationDestination : root.model.navigationRoadName
        font.pixelSize: root.height * 0.19
        color: Theme.text
    }

    // ---- standby ------------------------------------------------------------------------------------
    HmiText {
        visible: !root.active
        x: root.width * 0.19
        y: root.height * 0.38 - height / 2
        width: root.width * 0.55
        wrapMode: Text.WordWrap
        maximumLineCount: 2
        elide: Text.ElideRight
        text: root.standbyText
        font.pixelSize: root.height * 0.19
        font.weight: Font.DemiBold
        color: root.hardware && !root.model.bleReady ? Theme.amber : Theme.text
    }
    HmiText {
        visible: !root.active && root.standbyHint.length > 0
        x: root.width * 0.19
        y: root.height * 0.78 - height / 2
        width: root.width * 0.55
        elide: Text.ElideRight
        text: root.standbyHint
        font.pixelSize: root.height * 0.14
        color: Theme.secondary
    }

    // ---- ETA + remaining distance -------------------------------------------------------------
    Item {
        visible: root.active
        anchors.right: parent.right
        anchors.rightMargin: root.width * 0.105
        y: 0; height: root.height; width: root.width * 0.2
        Row {
            anchors.right: parent.right
            y: root.height * 0.36 - height / 2
            spacing: 14 * Theme.px
            HmiText {
                id: etaLabel
                text: "ETA"
                font.pixelSize: root.height * 0.19
                color: "#A9C6DC"
                anchors.baseline: etaValue.baseline
            }
            HmiText {
                id: etaValue
                text: root.eta >= 0 ? root.eta.toString() : "--"
                font.pixelSize: root.height * 0.27
                font.weight: Font.DemiBold
            }
            HmiText {
                text: "min"
                font.pixelSize: root.height * 0.17
                anchors.baseline: etaValue.baseline
            }
        }
        Row {
            anchors.right: parent.right
            y: root.height * 0.72 - height / 2
            spacing: 5 * Theme.px
            HmiText {
                text: "Remaining"
                font.pixelSize: root.height * 0.15
                color: "#A9C6DC"
                anchors.baseline: remVal.baseline
            }
            HmiText {
                id: remVal
                text: root.model.navigationRemainingDistanceKm.toFixed(1)
                font.pixelSize: root.height * 0.27
                font.weight: Font.DemiBold
            }
            HmiText {
                text: "km"
                font.pixelSize: root.height * 0.19
                anchors.baseline: remVal.baseline
            }
        }
    }
}
