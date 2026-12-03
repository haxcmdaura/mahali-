import QtQuick
import QtQuick.Layouts
import "../theme"

// Rounded M3 surface used for lists, settings groups and receipt sections.
// Children are laid out vertically by default. `elevated` swaps the low
// container role for the main surface and strengthens the outline, giving the
// same tonal separation M3 gets from elevation without a GPU blur effect.
Rectangle {
    id: root

    default property alias contentData: content.data
    property real padding: Theme.spacingMedium
    property bool elevated: false
    property color cardColor: elevated ? Theme.surface : Theme.surfaceContainerLow

    color: root.cardColor
    radius: Theme.radiusLarge
    border.width: 1
    border.color: root.elevated ? Theme.outlineVariant : Theme.cardBorder
    implicitWidth: content.implicitWidth + root.padding * 2
    implicitHeight: content.implicitHeight + root.padding * 2

    ColumnLayout {
        id: content
        anchors.fill: parent
        anchors.margins: root.padding
        spacing: Theme.spacingSmall
    }
}
