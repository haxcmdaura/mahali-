import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// Customer accounts. Pulled customers keep the PC's id and balance snapshot;
// phone-created rows are negative until syncCustomers() remaps them, and carry
// the same "Non synchronisé" badge as staged products.
Page {
    id: root

    property string syncStatus: ""

    background: Rectangle { color: Theme.background }

    function money(cents) {
        return (Number(cents || 0) / 100).toFixed(2)
    }

    readonly property var visibleCustomers: {
        var query = searchField.text.trim().toLowerCase()
        var all = backend.customers
        var out = []
        for (var i = 0; i < all.length; ++i) {
            var customer = all[i]
            if (customer.active === false) {
                continue
            }
            var name = (customer.name || "").toLowerCase()
            var phone = (customer.phone || "").toLowerCase()
            if (query.length === 0
                    || name.indexOf(query) !== -1
                    || phone.indexOf(query) !== -1) {
                out.push(customer)
            }
        }
        return out
    }

    header: ToolBar {
        background: Rectangle { color: Theme.surface }

        leftPadding: Theme.spacingMedium
        rightPadding: Theme.spacingMedium
        topPadding: Theme.spacingSmall
        bottomPadding: Theme.spacingSmall

        contentItem: ColumnLayout {
            spacing: Theme.spacingSmall

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSmall

                AppTextField {
                    id: searchField
                    Layout.fillWidth: true
                    label: qsTr("Rechercher un client…")
                    inputMethodHints: Qt.ImhNoPredictiveText
                }

                AppButton {
                    text: qsTr("Ajouter")
                    implicitWidth: 104
                    onClicked: editor.openNew()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSmall

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("Synchroniser les clients")
                    font.pixelSize: Theme.fontCaption
                    visible: backend.serverUrl.length > 0
                    onClicked: {
                        root.syncStatus = qsTr("Synchronisation…")
                        backend.syncCustomers()
                    }
                }

                Label {
                    text: qsTr("%1 client(s)").arg(root.visibleCustomers.length)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
            }

            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: root.syncStatus
                elide: Text.ElideRight
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
        }
    }

    ListView {
        id: customerList
        anchors.fill: parent
        clip: true
        model: root.visibleCustomers

        delegate: Item {
            width: ListView.view.width
            height: card.implicitHeight + Theme.spacingSmall * 2

            AppCard {
                id: card
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.margins: Theme.spacingSmall

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingSmall

                    Item {
                        Layout.fillWidth: true
                        implicitHeight: textColumn.implicitHeight

                        ColumnLayout {
                            id: textColumn
                            anchors.fill: parent
                            spacing: Theme.spacingTiny

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacingSmall

                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.name
                                    font.bold: true
                                    font.pixelSize: Theme.fontBody
                                    color: Theme.text
                                    elide: Text.ElideRight
                                }

                                Rectangle {
                                    visible: modelData.id < 0
                                    color: Theme.dark ? "#3B2F17" : "#FFF3CD"
                                    radius: Theme.radiusSmall
                                    implicitHeight: 22
                                    implicitWidth: unsyncedLabel.implicitWidth + 12

                                    Label {
                                        id: unsyncedLabel
                                        anchors.centerIn: parent
                                        text: qsTr("Non synchronisé")
                                        color: Theme.warning
                                        font.pixelSize: 9
                                        font.bold: true
                                    }
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                text: modelData.phone && modelData.phone.length > 0
                                      ? modelData.phone : qsTr("Sans téléphone")
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                                elide: Text.ElideRight
                            }

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Solde : %1").arg(root.money(modelData.balanceCents))
                                font.bold: Number(modelData.balanceCents || 0) !== 0
                                color: Number(modelData.balanceCents || 0) > 0
                                       ? Theme.error
                                       : (Number(modelData.balanceCents || 0) < 0
                                          ? Theme.success : Theme.textMuted)
                                font.pixelSize: Theme.fontCaption
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: editor.openFor(modelData)
                        }
                    }

                    Label {
                        text: "›"
                        color: Theme.textMuted
                        font.pixelSize: 24
                    }
                }
            }
        }
    }

    Label {
        anchors.centerIn: parent
        width: parent.width - 48
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        text: searchField.text.trim().length > 0
              ? qsTr("Aucun client ne correspond à la recherche.")
              : qsTr("Aucun client. Ajoutez-en un ou synchronisez depuis le PC.")
        visible: customerList.count === 0
    }

    CustomerEditorDialog {
        id: editor
        onSaved: root.syncStatus = qsTr("Client enregistré")
    }

    Connections {
        target: backend

        function onCustomerSyncFinished(ok) {
            root.syncStatus = ok
                ? qsTr("Clients synchronisés")
                : (backend.lastError.length > 0
                   ? backend.lastError : qsTr("Synchronisation impossible"))
        }
    }
}
