import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

Page {
    id: root

    background: Rectangle { color: Theme.background }

    function statusText(status) {
        if (status === "uploaded")
            return qsTr("Envoyée")
        if (status === "pending")
            return qsTr("En attente")
        if (status === "upload_failed")
            return qsTr("Échec, à renvoyer")
        return status
    }

    function statusColor(status) {
        if (status === "uploaded")
            return Theme.success
        if (status === "upload_failed")
            return Theme.error
        return Theme.warning
    }

    function displayDate(iso) {
        if (!iso || iso.length === 0)
            return "—"
        return iso.replace("T", " ").substring(0, 16)
    }

    header: ToolBar {
        background: Rectangle { color: Theme.surface }

        Label {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingMedium
            anchors.rightMargin: Theme.spacingMedium
            verticalAlignment: Text.AlignVCenter
            text: qsTr("Achats")
            font.bold: true
            font.pixelSize: Theme.fontTitle
            color: Theme.text
        }
    }

    CameraDialog {
        id: cameraDialog
        onPhotoSaved: backend.refreshSupplierInvoices()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 12
            spacing: 8

            AppButton {
                Layout.fillWidth: true
                text: qsTr("Prendre une photo")
                onClicked: cameraDialog.open()
            }

            AppButton {
                Layout.fillWidth: true
                kind: "secondary"
                text: qsTr("Tout envoyer")
                enabled: backend.supplierInvoices.length > 0
                onClicked: backend.uploadPendingSupplierInvoices()
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMedium
            Layout.rightMargin: Theme.spacingMedium
            visible: text.length > 0
            text: backend.lastError
            color: Theme.error
            wrapMode: Text.WordWrap
        }

        ListView {
            id: list

            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: Theme.spacingMedium
            clip: true
            spacing: Theme.spacingSmall
            model: backend.supplierInvoices

            delegate: Rectangle {
                width: list.width
                height: 104
                radius: Theme.radiusLarge
                color: Theme.surface
                border.color: Theme.border

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.spacingSmall
                    spacing: 10

                    Image {
                        Layout.preferredWidth: 88
                        Layout.preferredHeight: 88
                        source: modelData.imageUrl
                        sourceSize.width: 88
                        sourceSize.height: 88
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                        cache: false

                        Rectangle {
                            anchors.fill: parent
                            color: Theme.surfaceAlt
                            visible: parent.status !== Image.Ready
                            radius: Theme.radiusSmall

                            Label {
                                anchors.centerIn: parent
                                text: qsTr("Facture")
                                color: Theme.textMuted
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            Layout.fillWidth: true
                            text: root.displayDate(modelData.createdAt)
                            font.bold: true
                            color: Theme.text
                            elide: Text.ElideRight
                        }

                        Label {
                            Layout.fillWidth: true
                            text: modelData.uuid
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                            elide: Text.ElideRight
                        }

                        Label {
                            Layout.fillWidth: true
                            text: root.statusText(modelData.status)
                            color: root.statusColor(modelData.status)
                            font.pixelSize: 12
                        }
                    }

                    Button {
                        text: qsTr("Upload")
                        enabled: modelData.status === "pending"
                                 || modelData.status === "upload_failed"
                        onClicked: backend.uploadSupplierInvoice(modelData.uuid)
                    }
                }
            }

            Label {
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                opacity: 0.6
                text: qsTr("Aucune facture. Prenez une photo du bon fournisseur.")
                visible: list.count === 0
            }
        }
    }
}
