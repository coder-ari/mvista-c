import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MotorcycleCockpit
Item {
    id:root
    property var model
    property var simulator
    signal closeRequested()
    Rectangle { anchors.fill:parent; radius:12; color:"#101D2B"; border.color:"#2D526D" }
    ColumnLayout {
        anchors.fill:parent; anchors.margins:10; spacing:6
        RowLayout {
            Label { text:"DEMO CONTROLS"; color:Theme.text; font.bold:true }
            Item { Layout.fillWidth:true }
            ToolButton { text:"✕"; palette.buttonText: Theme.text; onClicked:root.closeRequested() }
        }
        RowLayout {
            Button { text:"Pause"; onClicked:root.simulator.pause() }
            Button { text:"Resume"; onClicked:root.simulator.resume() }
            Button { text:"Restart"; onClicked: { root.simulator.restart(); root.simulator.start() } }
        }
        Label { text:"Target speed: "+Math.round(root.model.speedKph)+" km/h"; color:Theme.secondary }
        Slider { Layout.fillWidth:true; from:0; to:220; value:root.model.speedKph; onMoved:root.simulator.setTargetSpeed(value) }
        Label { text:"Fuel: "+Math.round(root.model.fuelPercent)+"%"; color:Theme.secondary }
        Slider { Layout.fillWidth:true; from:0; to:100; value:root.model.fuelPercent; onMoved:root.simulator.setFuel(value) }
        Label { text:"Engine temperature: "+Math.round(root.model.engineTempC)+"°C"; color:Theme.secondary }
        Slider { Layout.fillWidth:true; from:60; to:130; value:root.model.engineTempC; onMoved:root.simulator.setTemperature(value) }
        Label { text:"Ride mode"; color:Theme.secondary }
        RowLayout {
            Button { text:"SPORT"; onClicked:root.simulator.setRideMode("SPORT") }
            Button { text:"ROAD"; onClicked:root.simulator.setRideMode("ROAD") }
            Button { text:"RAIN"; onClicked:root.simulator.setRideMode("RAIN") }
        }
        Label { text:"Telltale demo"; color:Theme.secondary }
        GridLayout {
            columns:3; Layout.fillWidth:true
            Button { text:"Left"; onClicked:root.simulator.triggerDemoEvent("left") }
            Button { text:"Right"; onClicked:root.simulator.triggerDemoEvent("right") }
            Button { text:"Hazard"; onClicked:root.simulator.triggerDemoEvent("hazard") }
            Button { text:"High beam"; onClicked:root.simulator.triggerDemoEvent("highbeam") }
            Button { text:"ABS fault"; onClicked:root.simulator.triggerDemoEvent("abs") }
            Button { text:"Oil"; onClicked:root.simulator.triggerDemoEvent("oil") }
            Button { text:"Engine"; onClicked:root.simulator.triggerDemoEvent("engine") }
            Button { text:"Side stand"; onClicked:root.simulator.triggerDemoEvent("stand") }
            Button { text:"Brake"; onClicked:root.simulator.triggerDemoEvent("brake") }
            Button { text:"Low fuel"; onClicked:root.simulator.triggerDemoEvent("lowfuel") }
            Button { text:"Normal"; onClicked:root.simulator.triggerDemoEvent("normal") }
        }
        Item { Layout.fillHeight:true }
        Text { text:"Simulation only. Not connected to vehicle hardware."; color:Theme.amber; wrapMode:Text.WordWrap; font.pixelSize:10; Layout.fillWidth:true }
    }
}
