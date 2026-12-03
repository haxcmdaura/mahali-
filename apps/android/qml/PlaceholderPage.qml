import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

Page {
    id: root

    background: Rectangle { color: Theme.background }

    header: ToolBar {
        background: Rectangle { color: Theme.background }

        Label {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingMedium
            verticalAlignment: Text.AlignVCenter
            text: root.title
            font.bold: true
            font.pixelSize: Theme.fontTitle
            color: Theme.text
            elide: Text.ElideRight
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        Item {
            Layout.fillHeight: true
        }

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("قيد الإنشاء")
            font.pixelSize: 24
            font.bold: true
        }

        Label {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: root.title
            opacity: 0.6
        }

        Item {
            Layout.fillHeight: true
        }
    }
}
