import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import "../theme"

// Material 3 outlined field: the label floats into the border as the field is
// focused or filled. Set label and the normal TextField properties (text,
// echoMode, validator, inputMethodHints...).
TextField {
    id: root

    property string label: ""

    implicitHeight: 56
    placeholderText: label
    font.pixelSize: Theme.fontBodyLarge
    font.weight: Theme.weightRegular
    selectByMouse: true
    leftPadding: Theme.spacingMedium
    rightPadding: Theme.spacingMedium
    topPadding: Theme.spacingSmall
    bottomPadding: Theme.spacingSmall
    Material.containerStyle: Material.Outlined
    Material.accent: Theme.primary
    Material.foreground: Theme.onSurface
    Material.elevation: 0
    color: Theme.onSurface
    selectionColor: Theme.primaryContainer
    selectedTextColor: Theme.onPrimaryContainer
}
