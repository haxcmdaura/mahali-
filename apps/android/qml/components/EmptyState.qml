import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Shared empty-state block: a large tonal glyph, a title and one short hint.
// Keeps "nothing here yet" from looking like a broken list.
ColumnLayout {
    id: root

    property string glyph: "✦"
    property string icon: ""
    property string title: ""
    property string description: ""
    property color accent: Theme.primary

    spacing: Theme.spacingSmall
    width: parent ? Math.min(parent.width - 48, 360) : 280

    Rectangle {
        Layout.alignment: Qt.AlignHCenter
        Layout.preferredWidth: 84
        Layout.preferredHeight: 84
        radius: width / 2
        color: Theme.dark ? Theme.surfaceContainerHigh : Theme.primaryContainer
        opacity: 0.9

        M3Icon {
            anchors.centerIn: parent
            width: 38
            height: 38
            kind: root.icon
            color: root.accent
            visible: root.icon.length > 0
        }

        Text {
            anchors.centerIn: parent
            text: root.glyph
            font.pixelSize: 38
            color: root.accent
            visible: root.icon.length === 0
        }
    }

    Text {
        Layout.fillWidth: true
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        text: root.title
        color: Theme.onSurface
        font.pixelSize: Theme.fontTitleMedium
        font.weight: Theme.weightBold
    }

    Text {
        Layout.fillWidth: true
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        text: root.description
        color: Theme.textMuted
        font.pixelSize: Theme.fontBodyMedium
    }
}
