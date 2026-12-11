import QtQuick
import MotorcycleCockpit

GaugeRow {
    property var model
    iconPath: Icons.fuel
    valueText: Math.round(model.fuelPercent).toString()
    unit: "%"
    fraction: model.fuelPercent / 100
    barColor: model.lowFuelWarning ? Theme.amber : Theme.green
    valueColor: model.lowFuelWarning ? Theme.amber : Theme.text
}
