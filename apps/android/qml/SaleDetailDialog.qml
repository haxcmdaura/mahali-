import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// The header of a sale is always available (it came from the PC's sales table),
// but its lines live in sale_items, which this phone may not have for a sale
// that was recorded on another device. An empty list is therefore shown as
// "lines unavailable", never as "the sale was empty".
Dialog {
    id: root

    property var saleData: ({})
    property var itemRows: []

    function money(cents) {
        return ((cents || 0) / 100).toFixed(2)
    }

    function displayDate(iso) {
        if (!iso || iso.length === 0)
            return "—"
        return iso.replace("T", " ").substring(0, 19)
    }

    function reload() {
        // Sale ids are per-database, so a PC sale id can collide with an
        // unrelated local sale id. Only look up lines for a sale this phone
        // recorded itself; a sale from another device is header-only rather
        // than risk showing another sale's lines.
        itemRows = root.saleData
                   && root.saleData.id !== undefined
                   && root.saleData.deviceId === backend.deviceId
                   ? backend.saleItems(root.saleData.id)
                   : []
    }

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: Math.round((parent.height - height) / 2)
    width: Math.min(parent.width - 24, 520)
    height: Math.min(parent.height - 32, 640)
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    title: qsTr("تفاصيل البيع")
    standardButtons: Dialog.Close
    background: Rectangle {
        color: Theme.surface
        radius: Theme.radiusLarge
    }

    onOpened: reload()

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        Label {
            Layout.fillWidth: true
            text: root.saleData.receiptNumber && root.saleData.receiptNumber.length > 0
                  ? root.saleData.receiptNumber
                  : qsTr("بدون رقم")
            font.bold: true
            font.pixelSize: Theme.fontSubtitle
            color: Theme.text
            elide: Text.ElideRight
        }

        Label {
            Layout.fillWidth: true
            text: root.displayDate(root.saleData.createdAt)
            color: Theme.textMuted
        }

        RowLayout {
            Layout.fillWidth: true

            Label {
                text: qsTr("الإجمالي")
                color: Theme.textMuted
            }

            Item {
                Layout.fillWidth: true
            }

            Label {
                text: root.money(root.saleData.totalCents)
                font.bold: true
                font.pixelSize: Theme.fontTitle
                color: Theme.primary
            }
        }

        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: Theme.divider
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: itemsList
                anchors.fill: parent
                clip: true
                model: root.itemRows

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 58
                    color: "transparent"

                    RowLayout {
                        anchors.fill: parent
                        spacing: 8

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0

                            Label {
                                Layout.fillWidth: true
                                text: modelData.name
                                font.bold: true
                                color: Theme.text
                                elide: Text.ElideRight
                            }

                            Label {
                                Layout.fillWidth: true
                                font.pixelSize: Theme.fontCaption
                                color: Theme.textMuted
                                text: modelData.unitKind === "weight"
                                      ? modelData.quantity + qsTr(" غ")
                                      : modelData.quantity + " × " + root.money(modelData.unitPriceCents)
                            }
                        }

                        Label {
                            text: root.money(modelData.lineTotalCents)
                            font.bold: true
                            color: Theme.text
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: Theme.divider
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            visible: root.itemRows.length === 0
            text: qsTr("تفاصيل الأسطر غير متاحة لهذا البيع (من جهاز آخر)")
            color: Theme.warning
        }
    }
}
