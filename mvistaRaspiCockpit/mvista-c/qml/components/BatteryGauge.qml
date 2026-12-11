import QtQuick
import MotorcycleCockpit

GaugeRow {
    property var model
    // bar spans 0-20 V; amber below 12.0 V (discharging)
    readonly property bool low: model.batteryVoltage < 12.0
    iconPath: Icons.battery
    valueText: model.batteryVoltage.toFixed(1)
    unit: "V"
    fraction: model.batteryVoltage / 20
    barColor: low ? Theme.amber : Theme.green
    valueColor: low ? Theme.amber : Theme.text
}
