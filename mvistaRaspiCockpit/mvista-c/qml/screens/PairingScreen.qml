import QtQuick
import MotorcycleCockpit

// Full-screen phone pairing / connection screen, shown in hardware mode until an Android phone has connected AND subscribed
// to the vehicle-data notifications (model.bleReady). Everything displayed is the REAL state reported by the Python BlueZ
// server - "advertising" is never presented as "connected".
//
//   advertising  -> "Waiting for phone connection"      (animated rings)
//   connected    -> "Phone connected - setting up data link"
//   ready        -> "Connected", then completed() after a short success animation -> Main.qml fades to the cockpit
//   disconnected -> "Phone disconnected"
//   unavailable  -> error text + reason (BlueZ not running, no adapter, ...)
Item {
    id: root
    property var model

    signal completed()      // phone is ready: leave the pairing screen
    signal skipped()        // rider chose to continue without a phone

    readonly property real rx: width / 1672
    readonly property real ry: height / 941
    readonly property real u: Math.min(rx, ry)

    readonly property string state: root.model.bleState
    readonly property bool ready: root.model.bleReady
    readonly property bool linkConnected: root.model.bleConnected
    readonly property bool broken: state === "unavailable" || state === "disabled"
    readonly property bool waiting: !ready && !linkConnected && !broken

    readonly property color okColor: Theme.green
    readonly property color warnColor: Theme.amber
    readonly property color badColor: Theme.red
    readonly property color headlineColor: ready ? okColor : (broken ? badColor : (linkConnected || state === "disconnected" ? warnColor : Theme.accent))
    readonly property string headline: {
        switch (state) {
        case "ready": return "CONNECTED"
        case "connected": return "PHONE CONNECTED"
        case "disconnected": return "PHONE DISCONNECTED"
        case "unavailable": return "BLUETOOTH UNAVAILABLE"
        case "disabled": return "PHONE LINK DISABLED"
        case "advertising": return "WAITING FOR PHONE CONNECTION"
        default: return "STARTING BLUETOOTH…"
        }
    }
    readonly property string subline: {
        switch (state) {
        case "ready": return "Vehicle data link established"
        case "connected": return "Setting up the data link… keep the MVISTA app open"
        case "disconnected": return "Waiting for the phone to reconnect…"
        case "unavailable": return root.model.bleDetail
        case "disabled": return root.model.bleDetail
        case "advertising": return "Visible to phones as “" + root.model.bleDeviceName + "”"
        default: return "Preparing the Bluetooth Low Energy service"
        }
    }

    // ---- background (same family as the cockpit) -------------------------------------------------------------
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: Theme.background }
            GradientStop { position: 0.5; color: Theme.bgMid }
            GradientStop { position: 1.0; color: Theme.background }
        }
    }
    BackgroundPattern { anchors.fill: parent }
    GlowSpot {
        x: root.width * 0.02; y: root.height * 0.18
        width: root.width * 0.56; height: root.height * 0.70
        intensity: 0.11
        color: root.headlineColor
    }

    // ---- branding ---------------------------------------------------------------------------------------------
    Row {
        x: 80 * root.rx; y: 60 * root.ry
        spacing: 22 * root.u
        HmiText {
            id: logo
            text: "MVISTA"
            font.pixelSize: 78 * root.u
            font.weight: Font.Bold
            font.italic: true
            font.letterSpacing: 4 * root.u
        }
        HmiText {
            text: "PHONE LINK"
            anchors.baseline: logo.baseline
            font.pixelSize: 30 * root.u
            font.letterSpacing: 6 * root.u
            color: Theme.accent
        }
    }
    Rectangle {
        x: 80 * root.rx; y: 160 * root.ry
        width: root.width - 160 * root.rx; height: Math.max(1, 2 * root.u)
        color: Theme.divider
    }

    // ---- left: Bluetooth emblem with connection animation --------------------------------------------------
    Item {
        id: emblem
        x: root.width * 0.05; y: root.height * 0.24
        width: root.width * 0.36; height: root.height * 0.62
        readonly property real d: Math.min(width, height)

        Repeater {
            model: 3
            Rectangle {
                id: ring
                required property int index
                anchors.centerIn: parent
                width: emblem.d * 0.46; height: width; radius: width / 2
                color: "transparent"
                border.width: Math.max(2, 3 * root.u)
                border.color: root.headlineColor
                opacity: 0
                scale: 1
                SequentialAnimation {
                    running: root.waiting && root.visible
                    loops: Animation.Infinite
                    PauseAnimation { duration: ring.index * 800 }
                    ParallelAnimation {
                        NumberAnimation { target: ring; property: "scale"; from: 1.0; to: 2.1; duration: 2400; easing.type: Easing.OutQuad }
                        SequentialAnimation {
                            NumberAnimation { target: ring; property: "opacity"; from: 0.0; to: 0.55; duration: 400 }
                            NumberAnimation { target: ring; property: "opacity"; from: 0.55; to: 0.0; duration: 2000 }
                        }
                    }
                    onRunningChanged: if (!running) { ring.opacity = 0; ring.scale = 1 }
                }
            }
        }
        // static halo once a phone is connected
        Rectangle {
            anchors.centerIn: parent
            width: emblem.d * 0.62; height: width; radius: width / 2
            color: "transparent"
            border.width: Math.max(2, 3 * root.u)
            border.color: root.headlineColor
            opacity: root.waiting ? 0.0 : 0.85
            Behavior on opacity { NumberAnimation { duration: 400 } }
        }
        Rectangle {
            anchors.centerIn: parent
            width: emblem.d * 0.46; height: width; radius: width / 2
            color: Theme.mix(Theme.panelTop, root.headlineColor, 0.12)
            border.width: Math.max(2, 3 * root.u)
            border.color: root.headlineColor
            SequentialAnimation on scale {
                running: root.waiting && root.visible
                loops: Animation.Infinite
                NumberAnimation { to: 1.05; duration: 900; easing.type: Easing.InOutSine }
                NumberAnimation { to: 1.0; duration: 900; easing.type: Easing.InOutSine }
            }
        }
        VectorIcon {
            anchors.centerIn: parent
            width: emblem.d * 0.26; height: width
            path: root.ready ? Icons.check : Icons.bluetooth
            color: root.headlineColor
            strokeWidth: root.ready ? 3 : 2.4
        }
    }

    // ---- right: status panel -----------------------------------------------------------------------------------
    AngularPanel {
        id: panel
        x: root.width * 0.46; y: root.height * 0.20
        width: root.width * 0.50; height: root.height * 0.62
        cuts: [[46, 46], [10, 10], [46, 46], [10, 10]]
        fillTop: Theme.mix(Theme.panelTop, root.headlineColor, 0.05)
        fillBottom: Theme.panelBottom
        borderColor: root.headlineColor
        borderWidth: 2
        borderAlpha: 0.9
        glow: 5
        glowColor: root.headlineColor
        innerLineAlpha: 0.2
    }
    Item {
        id: content
        x: panel.x + 44 * root.u; y: panel.y + 30 * root.u
        width: panel.width - 88 * root.u; height: panel.height - 60 * root.u

        HmiText {
            id: nameLabel
            text: "DEVICE NAME"
            font.pixelSize: 22 * root.u
            font.letterSpacing: 3 * root.u
            color: Theme.secondary
        }
        HmiText {
            id: deviceName
            y: nameLabel.height + 2 * root.u
            text: root.model.bleDeviceName
            font.pixelSize: 78 * root.u
            font.weight: Font.Bold
            font.italic: true
        }
        HmiText {
            id: headlineText
            y: deviceName.y + deviceName.height + 10 * root.u
            width: content.width
            text: root.headline
            font.pixelSize: 36 * root.u
            font.weight: Font.DemiBold
            font.letterSpacing: 2 * root.u
            color: root.headlineColor
            elide: Text.ElideRight
        }
        HmiText {
            id: sublineText
            y: headlineText.y + headlineText.height + 2 * root.u
            width: content.width
            text: root.subline
            font.pixelSize: 24 * root.u
            color: root.broken ? root.badColor : Theme.secondary
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
        }

        // connection indicator: three real, independent states
        Column {
            id: steps
            y: sublineText.y + Math.max(sublineText.height, 30 * root.u) + 18 * root.u
            spacing: 10 * root.u
            width: content.width

            component Step: Row {
                id: step
                property bool on: false
                property bool pulsing: false
                property string label: ""
                property string value: ""
                spacing: 16 * root.u
                height: 34 * root.u
                Rectangle {
                    id: led
                    anchors.verticalCenter: parent.verticalCenter
                    width: 18 * root.u; height: width; radius: width / 2
                    color: step.on ? root.okColor : Theme.telltaleOff
                    border.width: 1
                    border.color: step.on ? root.okColor : Theme.track
                    SequentialAnimation on opacity {
                        running: step.pulsing && !step.on && root.visible
                        loops: Animation.Infinite
                        NumberAnimation { to: 0.25; duration: 700 }
                        NumberAnimation { to: 1.0; duration: 700 }
                    }
                }
                HmiText {
                    anchors.verticalCenter: parent.verticalCenter
                    text: step.label
                    font.pixelSize: 26 * root.u
                    color: step.on ? Theme.text : Theme.secondary
                    width: 330 * root.u
                }
                HmiText {
                    anchors.verticalCenter: parent.verticalCenter
                    text: step.value
                    font.pixelSize: 24 * root.u
                    color: Theme.secondary
                }
            }
            Step { on: root.model.bleAdvertising || root.linkConnected; pulsing: root.state === "advertising" || root.state === "starting"
                   label: "Bluetooth advertising"; value: on ? "ON" : "OFF" }
            Step { on: root.linkConnected; pulsing: root.model.bleAdvertising && !root.linkConnected
                   label: "Phone connected"
                   value: root.linkConnected ? (root.model.blePhoneName.length > 0 ? root.model.blePhoneName : root.model.blePhoneAddress) : "–" }
            Step { on: root.model.bleSubscribed; pulsing: root.linkConnected && !root.model.bleSubscribed
                   label: "Vehicle data link"; value: root.model.bleSubscribed ? "READY" : "–" }
        }

        HmiText {
            visible: root.model.blePhoneAddress.length > 0 && root.model.blePhoneName.length > 0
            anchors.bottom: parent.bottom
            width: parent.width
            text: "PHONE  " + root.model.blePhoneName + "   " + root.model.blePhoneAddress
            font.pixelSize: 20 * root.u
            color: Theme.secondary
            elide: Text.ElideRight
        }
    }

    // ---- instructions ---------------------------------------------------------------------------------------------
    Column {
        x: 80 * root.rx; y: root.height * 0.855
        spacing: 6 * root.u
        visible: !root.ready
        HmiText {
            text: "1   Open the MVISTA app on your Android phone"
            font.pixelSize: 26 * root.u
        }
        HmiText {
            text: "2   Scan for devices and connect to “" + root.model.bleDeviceName + "”"
            font.pixelSize: 26 * root.u
        }
        HmiText {
            text: "3   Wait for “Connected” – the cockpit opens automatically"
            font.pixelSize: 26 * root.u
            color: Theme.secondary
        }
    }

    // ---- continue without a phone (never automatic) --------------------------------------------------------------------
    property int waitedS: 0
    Timer {
        interval: 1000; repeat: true
        running: root.visible && !root.ready
        onTriggered: root.waitedS++
    }
    Item {
        id: skipButton
        visible: !root.ready && (root.waitedS >= 30 || root.broken)
        anchors.right: parent.right; anchors.rightMargin: 80 * root.rx
        anchors.bottom: parent.bottom; anchors.bottomMargin: 50 * root.ry
        width: skipText.width + 56 * root.u; height: skipText.height + 28 * root.u
        Rectangle {
            anchors.fill: parent
            color: skipArea.pressed ? Theme.mix(Theme.panelTop, Theme.accent, 0.25) : "transparent"
            border.width: Math.max(1, 2 * root.u)
            border.color: Theme.edge
            radius: 4 * root.u
        }
        HmiText {
            id: skipText
            anchors.centerIn: parent
            text: "CONTINUE WITHOUT PHONE"
            font.pixelSize: 22 * root.u
            font.letterSpacing: 2 * root.u
            color: Theme.secondary
        }
        MouseArea { id: skipArea; anchors.fill: parent; onClicked: root.skipped() }
    }

    // ---- success -> cockpit -----------------------------------------------------------------------------------------------
    Timer {
        interval: 1500
        running: root.ready && root.visible
        onTriggered: root.completed()
    }
}
