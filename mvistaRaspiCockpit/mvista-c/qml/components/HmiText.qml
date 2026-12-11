import QtQuick
import MotorcycleCockpit

// Text with the cluster typography defaults. Set font.weight / font.italic per use:
//   Font.Medium            labels and units
//   Font.DemiBold          values
//   Font.Bold + italic     logo, mode chips
//   Font.ExtraBold + italic  speed and gear digits
Text {
    color: Theme.text
    font.family: Theme.family
    font.weight: Font.Medium
    textFormat: Text.PlainText
    antialiasing: true
}
