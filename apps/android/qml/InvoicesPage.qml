import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// Two tabs with two very different guarantees:
//   "مبيعاتي"  — this phone's own sales, read from SQLite, works with no network.
//   "كل المتجر" — the PC's sales for a day range, needs Réglages to be filled in.
Page {
    id: root

    background: Rectangle { color: Theme.background }

    function money(cents) {
        return ((cents || 0) / 100).toFixed(2)
    }

    function two(n) {
        return n < 10 ? "0" + n : "" + n
    }

    function todayIso() {
        var d = new Date()
        return d.getFullYear() + "-" + two(d.getMonth() + 1) + "-" + two(d.getDate())
    }

    function displayDate(iso) {
        if (!iso || iso.length === 0)
            return "—"
        return iso.replace("T", " ").substring(0, 19)
    }

    function openDetail(sale) {
        saleDialog.saleData = sale
        saleDialog.open()
    }

    header: ToolBar {
        background: Rectangle { color: Theme.surface }

        Label {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingMedium
            anchors.rightMargin: Theme.spacingMedium
            verticalAlignment: Text.AlignVCenter
            text: qsTr("Factures")
            font.bold: true
            font.pixelSize: Theme.fontTitle
            color: Theme.text
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TabBar {
            id: tabs
            Layout.fillWidth: true

            TabButton {
                text: qsTr("مبيعاتي")
            }

            TabButton {
                text: qsTr("كل المتجر")
            }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: tabs.currentIndex

            // ── مبيعاتي ── local, no network ──
            ColumnLayout {
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    Layout.margins: 12
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("%1 بيع").arg(backend.localSales.length)
                        font.bold: true
                    }

                    AppButton {
                        kind: "secondary"
                        text: qsTr("تحديث")
                        onClicked: backend.refreshLocalSales()
                    }
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ListView {
                        anchors.fill: parent
                        clip: true
                        model: backend.localSales
                        delegate: saleRowDelegate
                    }

                    Label {
                        anchors.centerIn: parent
                        width: parent.width - 48
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        visible: backend.localSales.length === 0
                        text: qsTr("لا مبيعات بعد")
                        opacity: 0.6
                        font.pixelSize: 18
                    }
                }
            }

            // ── كل المتجر ── fetched from the PC ──
            ColumnLayout {
                spacing: 8
                // Standalone phones have no central sales feed.
                visible: backend.serverUrl.length > 0

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: Theme.spacingMedium
                    spacing: Theme.spacingSmall

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingSmall

                        AppTextField {
                            id: fromField
                            Layout.fillWidth: true
                            label: qsTr("من (YYYY-MM-DD)")
                            text: root.todayIso()
                            inputMethodHints: Qt.ImhDate | Qt.ImhNoPredictiveText
                        }

                        AppTextField {
                            id: toField
                            Layout.fillWidth: true
                            label: qsTr("إلى (YYYY-MM-DD)")
                            text: root.todayIso()
                            inputMethodHints: Qt.ImhDate | Qt.ImhNoPredictiveText
                        }
                    }

                    AppButton {
                        Layout.fillWidth: true
                        text: qsTr("تحميل")
                        enabled: !backend.loadingStoreSales
                        onClicked: backend.fetchStoreSales(fromField.text.trim(),
                                                           toField.text.trim())
                    }
                }

                BusyIndicator {
                    Layout.alignment: Qt.AlignHCenter
                    running: backend.loadingStoreSales
                    visible: running
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ListView {
                        anchors.fill: parent
                        clip: true
                        model: backend.storeSales
                        delegate: saleRowDelegate
                    }

                    Label {
                        anchors.centerIn: parent
                        width: parent.width - 48
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        visible: backend.storeSales.length === 0
                                 && !backend.loadingStoreSales
                        text: backend.lastError.length > 0
                              ? qsTr("تعذر الاتصال — تحقق من Réglages")
                              : qsTr("لم يتم التحميل بعد")
                        color: backend.lastError.length > 0 ? Theme.error : Theme.text
                        opacity: backend.lastError.length > 0 ? 1.0 : 0.6
                        font.pixelSize: 18
                    }
                }
            }
        }
    }

    Component {
        id: saleRowDelegate

        Rectangle {
            width: ListView.view.width
            height: 72
            color: saleMouse.pressed ? "#eef2ff" : "transparent"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                spacing: 8

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        Layout.fillWidth: true
                        text: modelData.receiptNumber && modelData.receiptNumber.length > 0
                              ? modelData.receiptNumber
                              : qsTr("بدون رقم")
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    Label {
                        Layout.fillWidth: true
                        text: root.displayDate(modelData.createdAt)
                              + "  ·  " + qsTr("%1 مقالة").arg(modelData.itemsCount)
                        font.pixelSize: 12
                        opacity: 0.6
                        elide: Text.ElideRight
                    }
                }

                Label {
                    text: root.money(modelData.totalCents)
                    font.bold: true
                    color: Theme.primary
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.divider
            }

            MouseArea {
                id: saleMouse
                anchors.fill: parent
                onClicked: root.openDetail(modelData)
            }
        }
    }

    SaleDetailDialog {
        id: saleDialog
    }
}
