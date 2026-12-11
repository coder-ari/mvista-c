pragma Singleton
import QtQuick

// Real system time (not simulated). One timer for the whole UI.
QtObject {
    id: clock
    property date now: new Date()
    readonly property string text: Qt.formatTime(now, "hh:mm")
    function textPlus(minutes) { return Qt.formatTime(new Date(now.getTime() + minutes * 60000), "hh:mm") }

    property Timer ticker: Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: clock.now = new Date()
    }
}
