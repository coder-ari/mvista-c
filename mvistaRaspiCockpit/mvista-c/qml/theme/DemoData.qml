pragma Singleton
import QtQuick

// PLACEHOLDER VALUES - NOT VEHICLE TELEMETRY.
//
// MotorcycleDataModel has no property for the items below, and the task forbids
// inventing backend properties. They are collected here, in one clearly named place,
// so they are easy to find and replace when the real source exists:
//   * trip / odometer / consumption   -> future STM32 SPI telemetry
//   * ambient temperature             -> future ambient sensor
//   * traction control                -> future TC state (no backend flag yet)
//
// Start the app with --demo-markers to tag these values on screen.
QtObject {
    readonly property bool markersVisible: Qt.application.arguments.indexOf("--demo-markers") >= 0

    readonly property real   ambientTempC: 28
    readonly property real   tripAKm: 125.4
    readonly property real   odometerKm: 4860
    readonly property real   consumptionL100: 4.9
    readonly property bool   tractionControlActive: false   // no backend signal yet
}
