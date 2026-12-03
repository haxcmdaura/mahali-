import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "theme"

// First-run choice. It is an overlay rather than a tab so the footer is not
// reachable until the owner has said whether this phone belongs to a PC or
// works on its own.
Rectangle {
    id: root

    signal choosePc()
    signal chooseStandalone()

    color: Theme.background

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacingLarge
        spacing: Theme.spacingMedium

        Item {
            Layout.fillHeight: true
        }

        Image {
            source: "logo.jpg"
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: Math.min(parent.width * 0.45, 180)
            Layout.preferredHeight: width
            fillMode: Image.PreserveAspectFit
            asynchronous: true
        }

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: qsTr("Bienvenue dans Mahali")
            color: Theme.text
            font.pixelSize: Theme.fontHeadline
            font.bold: true
        }

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: qsTr("Comment allez-vous utiliser ce téléphone ?")
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 126
            color: Theme.surface
            radius: Theme.radiusLarge
            border.width: 1
            border.color: Theme.primary

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacingMedium
                spacing: Theme.spacingTiny

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("J'ai un PC (Synchronisation)")
                    color: Theme.text
                    font.pixelSize: Theme.fontSubtitle
                    font.bold: true
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Reliez ce téléphone au PC du magasin pour partager les ventes, le stock et les clients.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Vous pourrez saisir l'adresse du PC dans Réglages.")
                    color: Theme.primary
                    font.pixelSize: Theme.fontCaption
                    font.bold: true
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.choosePc()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 126
            color: Theme.surface
            radius: Theme.radiusLarge
            border.width: 1
            border.color: Theme.border

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacingMedium
                spacing: Theme.spacingTiny

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Téléphone uniquement (Standalone)")
                    color: Theme.text
                    font.pixelSize: Theme.fontSubtitle
                    font.bold: true
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Travaillez entièrement sur ce téléphone. Les boutons de synchronisation seront masqués.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Les ventes et le stock restent enregistrés localement.")
                    color: Theme.secondary
                    font.pixelSize: Theme.fontCaption
                    font.bold: true
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.chooseStandalone()
            }
        }

        Item {
            Layout.fillHeight: true
        }
    }
}
