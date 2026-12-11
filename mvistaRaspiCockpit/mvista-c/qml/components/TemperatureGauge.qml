import QtQuick
import MotorcycleCockpit

GaugeRow {
    property var model
    // bar spans 0-130 degC; amber from 105, red from 110 (same limit as the old panel)
    readonly property bool hot: model.engineTempC >= 110
    readonly property bool warm: model.engineTempC >= 105
    iconPath: Icons.temperature
    valueText: Math.round(model.engineTempC).toString()
    unit: "°C"
    fraction: model.engineTempC / 130
    barColor: hot ? Theme.red : (warm ? Theme.amber : Theme.green)
    valueColor: hot ? Theme.red : Theme.text
}
