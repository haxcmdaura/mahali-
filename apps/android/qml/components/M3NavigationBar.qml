import QtQuick
import QtQuick.Layouts
import "../theme"

// Material 3 navigation bar: five compact destinations, a pill-shaped active
// indicator and a tonal surface separated from the page by a hairline.
Rectangle {
    id: root

    property int currentIndex: 0
    signal selected(int index)
    signal plusClicked()

    implicitHeight: 78
    color: Theme.surfaceContainer

    readonly property var destinations: [
        { icon: "cart", label: qsTr("Vente") },
        { icon: "box", label: qsTr("Produits") },
        { icon: "person", label: qsTr("Clients") },
        { icon: "receipt", label: qsTr("Factures") },
        { icon: "plus", label: qsTr("Plus") }
    ]

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: Theme.outlineVariant
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.spacingTiny
        anchors.rightMargin: Theme.spacingTiny
        spacing: 0

        Repeater {
            model: root.destinations

            Item {
                id: destination

                Layout.fillWidth: true
                Layout.fillHeight: true

                readonly property bool active: index === 4
                                               ? root.currentIndex >= 4
                                               : index === root.currentIndex

                scale: navMouse.pressed ? 0.96 : 1.0
                Behavior on scale { NumberAnimation { duration: 90 } }

                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: 2

                    Rectangle {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 56
                        Layout.preferredHeight: 30
                        radius: Theme.radiusPill
                        color: destination.active ? Theme.primaryContainer
                                                  : "transparent"

                        Behavior on color { ColorAnimation { duration: Theme.animationFast } }

                        M3Icon {
                            anchors.centerIn: parent
                            width: 22
                            height: 22
                            kind: modelData.icon
                            color: destination.active
                                   ? Theme.onPrimaryContainer
                                   : Theme.onSurfaceVariant
                        }
                    }

                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: modelData.label
                        font.pixelSize: Theme.fontLabelSmall
                        font.weight: destination.active ? Theme.weightBold : Theme.weightMedium
                        color: destination.active ? Theme.primary : Theme.textMuted
                    }
                }

                MouseArea {
                    id: navMouse
                    anchors.fill: parent
                    onClicked: {
                        if (index === 4) {
                            root.plusClicked()
                        } else {
                            root.selected(index)
                        }
                    }
                }
            }
        }
    }
}
