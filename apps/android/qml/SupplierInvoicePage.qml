import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Page {
    id: root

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
            return Material.color(Material.Green)
        if (status === "upload_failed")
            return Material.color(Material.Red)
        return Material.color(Material.Orange)
    }

    function displayDate(iso) {
        if (!iso || iso.length === 0)
            return "—"
        return iso.replace("T", " ").substring(0, 16)
    }

    header: ToolBar {
        Label {
            anchors.fill: parent
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            verticalAlignment: Text.AlignVCenter
            text: qsTr("Achats")
            font.bold: true
            font.pixelSize: 20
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

            Button {
                Layout.fillWidth: true
                text: qsTr("Prendre une photo")
                highlighted: true
                onClicked: cameraDialog.open()
            }

            Button {
                Layout.fillWidth: true
                text: qsTr("Tout envoyer")
                enabled: backend.supplierInvoices.length > 0
                onClicked: backend.uploadPendingSupplierInvoices()
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            visible: text.length > 0
            text: backend.lastError
            color: Material.color(Material.Red)
            wrapMode: Text.WordWrap
        }

        ListView {
            id: list

            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 12
            clip: true
            spacing: 8
            model: backend.supplierInvoices

            delegate: Rectangle {
                width: list.width
                height: 104
                radius: 10
                color: Material.dialogColor
                border.color: "#22000000"

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 8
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
                            color: "#f0f0f0"
                            visible: parent.status !== Image.Ready
                            radius: 6

                            Label {
                                anchors.centerIn: parent
                                text: qsTr("Facture")
                                opacity: 0.5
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
                            elide: Text.ElideRight
                        }

                        Label {
                            Layout.fillWidth: true
                            text: modelData.uuid
                            opacity: 0.55
                            font.pixelSize: 11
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
