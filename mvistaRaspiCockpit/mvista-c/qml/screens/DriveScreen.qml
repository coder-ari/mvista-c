import QtQuick
import MotorcycleCockpit

// The Drive screen: four regions laid out from the design reference (1672 x 941).
//   A status bar      B tachometer      C main instruments
//   D navigation (always visible)
Item {
    id: root
    property var model
    property var simulator
    property bool panelOpen: Qt.application.arguments.indexOf("--show-panel") >= 0   // dev aid

    readonly property real rx: width / 1672
    readonly property real ry: height / 941

    // ---- background ---------------------------------------------------------------
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.00; color: Theme.background }
            GradientStop { position: 0.45; color: Theme.bgMid }
            GradientStop { position: 1.00; color: Theme.background }
        }
    }
    BackgroundPattern { anchors.fill: parent }
    GlowSpot {   // faint light behind the tachometer
        x: root.width * 0.10; y: root.height * 0.10
        width: root.width * 0.80; height: root.height * 0.26
        intensity: 0.07
    }

    // ---- A: status bar ------------------------------------------------------------
    StatusBar {
        x: 0; y: 0
        width: root.width; height: 108 * root.ry
        model: root.model
        onSettingsRequested: root.panelOpen = !root.panelOpen
        onRideModeRequested: function (mode) { if (root.simulator) root.simulator.setRideMode(mode) }
    }

    // ---- B: full-width RPM bar -------------------------------------------------------
    TachometerBar {
        x: 0; y: 112 * root.ry
        width: root.width; height: 230 * root.ry
        model: root.model
    }

    // ---- turn indicators, either side of the tachometer ---------------------------------
    Telltale {
        readonly property real side: Math.min(112 * root.rx, 118 * root.ry)
        x: 96 * root.rx - width / 2; y: 205 * root.ry - height / 2
        width: side; height: side
        path: Icons.arrowLeftFill; filled: true
        active: root.model.leftIndicator && root.model.demoBlinkPhase
        activeColor: Theme.green
    }
    Telltale {
        readonly property real side: Math.min(112 * root.rx, 118 * root.ry)
        x: (1672 - 96) * root.rx - width / 2; y: 205 * root.ry - height / 2
        width: side; height: side
        path: Icons.arrowRightFill; filled: true
        active: root.model.rightIndicator && root.model.demoBlinkPhase
        activeColor: Theme.green
    }

    // ---- C: speed / gear / telemetry ---------------------------------------------------
    MainInstruments {
        x: 0; y: 335 * root.ry
        width: root.width; height: 430 * root.ry
        model: root.model
    }

    // ---- D: navigation (never hidden) --------------------------------------------------
    NavigationPanel {
        x: 226 * root.rx; y: 758 * root.ry
        width: 1220 * root.rx; height: 176 * root.ry
        model: root.model
    }

    // ---- development controls (hidden by default; gear icon in the status bar) -----------
    SimulationPanel {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.topMargin: parent.height * 0.10
        width: Math.min(parent.width * 0.46, 410)
        height: parent.height * 0.82
        z: 20
        visible: root.panelOpen
        model: root.model
        simulator: root.simulator
        onCloseRequested: root.panelOpen = false
    }
}
