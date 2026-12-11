pragma ComponentBehavior: Bound
import QtQuick
import MotorcycleCockpit

// Top status bar: logo, ride-mode selector, telltales, ambient temp, clock, settings.
// Horizontal positions come from the design reference (1672 px wide) as fractions.
Item {
    id: root
    property var model
    signal settingsRequested()
    signal rideModeRequested(string mode)

    readonly property real rx: width / 1672          // reference x -> pixels
    readonly property real iconSize: Math.min(height * 0.80, 112 * rx)
    readonly property real centerY: height * 0.49

    // ---- bottom rule -----------------------------------------------------------
    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: Math.max(1, Math.round(1.4 * Theme.px))
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.00; color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.95) }
            GradientStop { position: 0.16; color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.55) }
            GradientStop { position: 0.55; color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.22) }
            GradientStop { position: 1.00; color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.10) }
        }
    }

    // ---- logo ------------------------------------------------------------------
    // ---- ride mode selector -------------------------------------------------------
    component ModeChip: Item {
        id: chip
        property string mode
        property color accent: Theme.cyan
        readonly property bool selected: root.model.rideMode === mode
        readonly property real glowPad: 8 * Theme.px     // canvas margin so the glow is not clipped
        AngularPanel {
            anchors.fill: parent
            anchors.margins: -chip.glowPad
            brackets: false
            fillTop: chip.selected ? Theme.mix(chip.accent, "#000000", 0.18) : "#13202D"
            fillBottom: chip.selected ? Theme.mix(chip.accent, "#000000", 0.55) : "#0B141E"
            borderColor: chip.selected ? Theme.mix(chip.accent, "#ffffff", 0.15) : "#3A5064"
            borderAlpha: chip.selected ? 1 : 0.9
            glow: chip.selected ? 6 : 0
            glowColor: chip.accent
            vertices: {
                var p = Math.ceil(Theme.borderWidth * Theme.px) + chip.glowPad
                var sk = height * 0.2, w = width - 2 * p, h = height - 2 * p
                return [[p + sk, p], [p + w, p], [p + w - sk, p + h], [p, p + h]]
            }
        }
        HmiText {
            anchors.centerIn: parent
            text: chip.mode
            font.pixelSize: chip.height * 0.46
            font.weight: chip.selected ? Font.Bold : Font.DemiBold
            font.italic: true
            color: chip.selected ? "#FFFFFF" : "#7D93A6"
        }
        MouseArea { anchors.fill: parent; onClicked: root.rideModeRequested(chip.mode) }
    }

    ModeChip { x: 24 * root.rx; y: root.height * 0.20; width: 164 * root.rx; height: root.height * 0.60; mode: "SPORT"; accent: Theme.modeSport }
    ModeChip { x: 192 * root.rx; y: root.height * 0.20; width: 140 * root.rx; height: root.height * 0.60; mode: "ROAD";  accent: Theme.modeRoad }
    ModeChip { x: 336 * root.rx; y: root.height * 0.20; width: 128 * root.rx; height: root.height * 0.60; mode: "RAIN";  accent: Theme.modeRain }

    // ---- telltales -------------------------------------------------------------
    // Large icons on tiles: lit tiles are tinted and outlined, so state reads at a glance.
    // (Turn indicators live beside the tachometer, see DriveScreen.)
    // Extra backend warnings (oil, side stand) share one slot and only appear when active.
    Telltale {
        x: 560 * root.rx - width / 2; y: root.centerY - height / 2
        width: root.iconSize; height: width
        path: root.model.oilPressureWarning ? Icons.oil : Icons.sideStand
        active: root.model.oilPressureWarning || root.model.sideStandDown
        activeColor: root.model.oilPressureWarning ? Theme.red : Theme.amber
        visible: active
    }
    Telltale {   // high beam
        x: 700 * root.rx - width / 2; y: root.centerY - height / 2
        width: root.iconSize; height: width
        path: Icons.highBeam; strokeWidth: 2.6
        active: root.model.highBeam; activeColor: Theme.highBeam
    }
    Telltale {   // ABS
        x: 850 * root.rx - width / 2; y: root.centerY - height / 2
        width: root.iconSize; height: width
        path: Icons.abs; label: "ABS"; labelSize: 8.6; strokeWidth: 2.4
        active: root.model.absWarning
    }
    Telltale {   // traction control (no backend flag yet - see DemoData)
        x: 1000 * root.rx - width / 2; y: root.centerY - height / 2
        width: root.iconSize; height: width
        path: Icons.traction; label: "TC"; labelSize: 11; strokeWidth: 2.6
        active: DemoData.tractionControlActive
    }
    Telltale {   // engine warning
        x: 1150 * root.rx - width / 2; y: root.centerY - height / 2
        width: root.iconSize; height: width
        path: Icons.engine; strokeWidth: 2.5
        active: root.model.engineFault
    }

    // ---- right block: temperature | clock | settings ----------------------------
    Repeater {
        model: [1292, 1440, 1583]
        Rectangle {
            required property int modelData
            x: modelData * root.rx
            y: root.height * 0.2
            width: Math.max(1, Math.round(Theme.px))
            height: root.height * 0.55
            color: Theme.divider
        }
    }
    HmiText {
        x: 1366 * root.rx - width / 2
        y: root.centerY - height / 2
        text: Math.round(DemoData.ambientTempC) + "°C"
        font.pixelSize: root.height * 0.36
        font.weight: Font.DemiBold
    }
    HmiText {
        x: 1511 * root.rx - width / 2
        y: root.centerY - height / 2
        text: SystemClock.text
        font.pixelSize: root.height * 0.40
        font.weight: Font.DemiBold
    }
    Item {
        id: settingsButton
        x: 1626 * root.rx - width / 2
        y: root.centerY - height / 2
        width: root.height * 0.9; height: width       // generous touch target
        VectorIcon {
            anchors.centerIn: parent
            width: root.iconSize * 0.95; height: width
            path: Icons.gear
            filled: false
            strokeWidth: 2.2
            color: Theme.text
        }
        MouseArea { anchors.fill: parent; onClicked: root.settingsRequested() }
    }
}
