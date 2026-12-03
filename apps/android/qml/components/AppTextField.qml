import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import "../theme"

// Material outlined field: the label floats into the border as the field is
// focused or filled. Set label and the normal TextField properties (text,
// echoMode, validator, inputMethodHints...).
TextField {
    id: root

    property string label: ""

    implicitHeight: 56
    placeholderText: label
    font.pixelSize: Theme.fontBody
    selectByMouse: true
    leftPadding: Theme.spacingMedium
    rightPadding: Theme.spacingMedium
    Material.containerStyle: Material.Outlined
    Material.accent: Theme.primary
    Material.foreground: Theme.text
}
