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
        background: Rectangle { color: Theme.background }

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
                    text: "＋"
                    font.pixelSize: 22
                    implicitWidth: 54
                    implicitHeight: 54
                    pill: true
                    Accessible.name: qsTr("Ajouter")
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
        anchors.topMargin: Theme.spacingSmall
        anchors.bottomMargin: Theme.spacingSmall
        clip: true
        model: root.visibleCustomers
        spacing: 0

        delegate: SwipeDelegate {
            id: swipe

            width: ListView.view.width
            height: 98
            padding: 0
            background: null

            contentItem: Rectangle {
                x: Theme.spacingSmall
                y: 5
                width: swipe.width - Theme.spacingMedium
                height: swipe.height - 10
                radius: Theme.radiusLarge
                color: Theme.surfaceContainerLow
                border.width: 1
                border.color: Theme.cardBorder

                MouseArea {
                    anchors.fill: parent
                    onClicked: editor.openFor(modelData)
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.spacingSmall + 2
                    spacing: Theme.spacingSmall + 2

                    Rectangle {
                        Layout.preferredWidth: 46
                        Layout.preferredHeight: 46
                        radius: 23
                        color: Theme.secondaryContainer

                        Text {
                            anchors.centerIn: parent
                            text: (modelData.name || "?").substring(0, 1).toUpperCase()
                            color: Theme.onSecondaryContainer
                            font.pixelSize: Theme.fontTitleMedium
                            font.weight: Theme.weightBold
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacingSmall

                            Text {
                                Layout.fillWidth: true
                                text: modelData.name
                                color: Theme.onSurface
                                font.pixelSize: Theme.fontBodyLarge
                                font.weight: Theme.weightBold
                                elide: Text.ElideRight
                            }

                            Rectangle {
                                visible: modelData.id < 0
                                color: Theme.warningContainer
                                radius: Theme.radiusPill
                                implicitHeight: 22
                                implicitWidth: unsyncedLabel.implicitWidth + 14

                                Text {
                                    id: unsyncedLabel
                                    anchors.centerIn: parent
                                    text: qsTr("Non synchronisé")
                                    color: Theme.onWarningContainer
                                    font.pixelSize: 9
                                    font.weight: Theme.weightBold
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: modelData.phone && modelData.phone.length > 0
                                  ? modelData.phone : qsTr("Sans téléphone")
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontLabelSmall
                            elide: Text.ElideRight
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacingSmall

                            Rectangle {
                                color: Number(modelData.balanceCents || 0) > 0
                                       ? Theme.errorContainer
                                       : Theme.successContainer
                                radius: Theme.radiusPill
                                implicitHeight: 24
                                implicitWidth: balanceText.implicitWidth + 18

                                Text {
                                    id: balanceText
                                    anchors.centerIn: parent
                                    text: qsTr("Solde %1").arg(root.money(modelData.balanceCents))
                                    color: Number(modelData.balanceCents || 0) > 0
                                           ? Theme.onErrorContainer
                                           : Theme.onSuccessContainer
                                    font.pixelSize: Theme.fontLabelSmall
                                    font.weight: Theme.weightBold
                                }
                            }
                        }
                    }

                    Text {
                        text: "›"
                        color: Theme.textMuted
                        font.pixelSize: 24
                    }
                }
            }

            swipe.right: Rectangle {
                width: 88
                anchors.right: parent.right
                height: swipe.height
                color: Theme.primary
                radius: Theme.radiusLarge

                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: 2
                    M3Icon {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 20
                        Layout.preferredHeight: 20
                        kind: "edit"
                        color: Theme.onPrimary
                    }
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Modifier")
                        color: Theme.onPrimary
                        font.pixelSize: Theme.fontLabelSmall
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        swipe.close()
                        editor.openFor(modelData)
                    }
                }
            }
        }
    }

    EmptyState {
        anchors.centerIn: parent
        visible: customerList.count === 0
        icon: "person"
        title: searchField.text.trim().length > 0
               ? qsTr("Aucun client trouvé")
               : qsTr("Aucun client")
        description: searchField.text.trim().length > 0
                     ? qsTr("Essayez un autre nom ou numéro de téléphone.")
                     : qsTr("Ajoutez un client pour suivre ses dettes et paiements.")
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
