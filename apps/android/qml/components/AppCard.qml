import QtQuick
import QtQuick.Layouts
import "../theme"

// Rounded surface used for lists, settings groups and receipt sections.
// Children are laid out vertically by default.
Rectangle {
    id: root

    default property alias contentData: content.data
    property real padding: Theme.spacingMedium
    property color cardColor: Theme.surface

    color: root.cardColor
    radius: Theme.radiusLarge
    border.width: 1
    border.color: Theme.border
    implicitWidth: content.implicitWidth + root.padding * 2
    implicitHeight: content.implicitHeight + root.padding * 2

    ColumnLayout {
        id: content
        anchors.fill: parent
        anchors.margins: root.padding
        spacing: Theme.spacingSmall
    }
}
