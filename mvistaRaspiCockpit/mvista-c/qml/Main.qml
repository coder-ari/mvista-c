import QtQuick
import QtQuick.Controls
import QtQuick.Window
import MotorcycleCockpit

ApplicationWindow {
    id: window

    // Command line: --windowed [--size 1280x720]. Default is borderless full screen.
    readonly property var args: Qt.application.arguments
    readonly property bool windowed: args.indexOf("--windowed") >= 0
    readonly property var requestedSize: {
        var i = args.indexOf("--size")
        var m = (i >= 0 && i + 1 < args.length) ? /^(\d+)x(\d+)$/.exec(args[i + 1]) : null
        return m ? [parseInt(m[1]), parseInt(m[2])] : [1280, 720]
    }
    // Context property exposed from main.cpp. Aliased because inside DriveScreen the
    // name "simulator" would resolve to DriveScreen's own property.
    readonly property var simulatorBackend: simulator

    width: requestedSize[0]
    height: requestedSize[1]
    minimumWidth: 640
    minimumHeight: 360
    flags: windowed ? Qt.Window : (Qt.Window | Qt.FramelessWindowHint)
    title: "MVISTA-C Motorcycle Cockpit"
    color: Theme.background

    Component.onCompleted: { if (windowed) show(); else showFullScreen() }

    Binding { target: Theme; property: "rideMode"; value: vehicle.rideMode }
    Binding { target: Theme; property: "viewWidth"; value: window.width }
    Binding { target: Theme; property: "viewHeight"; value: window.height }

    // Hardware mode with BLE: the pairing screen covers the cockpit until a phone is connected AND subscribed.
    // It is not shown again on a later disconnect - a rider must never lose the speedometer because a phone dropped;
    // the NavigationPanel shows "Phone disconnected - reconnecting" instead.
    property bool pairingDone: false
    readonly property bool showPairing: vehicle.pairingRequired && !pairingDone

    DriveScreen {
        anchors.fill: parent
        model: vehicle
        simulator: window.simulatorBackend
        visible: !(window.showPairing && pairing.opacity > 0.99)
    }

    PairingScreen {
        id: pairing
        anchors.fill: parent
        model: vehicle
        z: 10
        opacity: window.showPairing ? 1 : 0
        visible: opacity > 0.01
        Behavior on opacity { NumberAnimation { duration: 500; easing.type: Easing.InOutQuad } }
        onCompleted: window.pairingDone = true
        onSkipped: window.pairingDone = true
    }
}
