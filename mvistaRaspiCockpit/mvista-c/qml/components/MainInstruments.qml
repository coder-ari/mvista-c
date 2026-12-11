import QtQuick
import MotorcycleCockpit

// Central instrument region: left telemetry panel, speed + gear pod, right telemetry
// panel. Fractions are taken from the design reference (1672 x 941).
Item {
    id: root
    property var model

    readonly property real rx: width / 1672
    readonly property real ry: height / 430     // this item spans reference y 335..765

    // ---- centre pod (dark octagon with glowing top / bottom rails) ---------------
    AngularPanel {
        x: 380 * root.rx; y: 0
        width: 910 * root.rx; height: 405 * root.ry
        cuts: [[150, 82], [150, 82], [150, 82], [150, 82]]
        fillTop: "#02080F"; fillBottom: "#030C14"
        borderColor: Theme.cyanDeep; borderAlpha: 0.30; borderWidth: 1.2
        fadeBorderBottom: false
    }
    Rectangle {   // top glow rail
        x: 520 * root.rx; y: 0; width: 660 * root.rx; height: Math.max(1, 1.6 * Theme.px)
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 0.5; color: Theme.accent }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }
    Rectangle {   // bottom glow rail
        x: 520 * root.rx; y: 377 * root.ry; width: 660 * root.rx; height: Math.max(1, 2 * Theme.px)
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 0.5; color: Theme.accent }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }

    // ---- speed progress rail (0..220 km/h) -------------------------------------------
    Rectangle {
        x: 520 * root.rx; y: 368 * root.ry
        width: 660 * root.rx; height: Math.max(2, 4 * Theme.px)
        color: Theme.track; opacity: 0.7
    }
    Rectangle {
        x: 520 * root.rx; y: 368 * root.ry
        width: 660 * root.rx * Math.min(1, root.model.speedKph / Theme.maxSpeedDemo)
        height: Math.max(2, 4 * Theme.px)
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: Theme.accentDeep }
            GradientStop { position: 1; color: Theme.mix(Theme.accent, "#ffffff", 0.4) }
        }
    }

    // ---- left telemetry panel -----------------------------------------------------
    Item {
        id: leftPanel
        x: 10 * root.rx; y: 3 * root.ry
        width: 418 * root.rx; height: 410 * root.ry
        AngularPanel {
            anchors.fill: parent
            cuts: [[26, 20], [34, 30], [34, 30], [26, 20]]
            fillTop: Theme.panelTop; fillBottom: Theme.panelBottom
            borderAlpha: 0.8
        }
        readonly property real rowH: height / 3
        FuelGauge        { model: root.model; x: 0; y: 6 * root.ry;               width: parent.width; height: parent.rowH }
        Rectangle { x: parent.width * 0.04; y: parent.rowH - 1;     width: parent.width * 0.74; height: 1; color: Theme.divider }
        TemperatureGauge { model: root.model; x: 0; y: parent.rowH + 6 * root.ry;  width: parent.width; height: parent.rowH }
        Rectangle { x: parent.width * 0.04; y: parent.rowH * 2 - 1; width: parent.width * 0.74; height: 1; color: Theme.divider }
        BatteryGauge     { model: root.model; x: 0; y: parent.rowH * 2 + 6 * root.ry; width: parent.width; height: parent.rowH }
    }

    // ---- speed + gear ------------------------------------------------------------
    Speedometer {
        x: 468 * root.rx; y: 55 * root.ry
        width: 500 * root.rx; height: 300 * root.ry
        speed: root.model.speedKph
    }
    GearIndicator {
        x: 968 * root.rx; y: 77 * root.ry
        width: 247 * root.rx; height: 243 * root.ry
        gearLabel: root.model.gearLabel
        gear: root.model.gear
        neutral: root.model.neutral
    }

    // ---- right telemetry panel -----------------------------------------------------
    RightTelemetryPanel {
        x: 1236 * root.rx; y: 3 * root.ry
        width: 416 * root.rx; height: 410 * root.ry
        model: root.model
    }
}
