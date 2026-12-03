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

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TabBar {
            id: tabs
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMedium
            Layout.rightMargin: Theme.spacingMedium
            Layout.topMargin: Theme.spacingSmall
            Material.background: "transparent"

            background: Rectangle {
                color: Theme.surfaceContainerLow
                radius: Theme.radiusPill
                implicitHeight: 44
            }

            TabButton {
                text: qsTr("مبيعاتي")
                font.pixelSize: Theme.fontLabelLarge
                font.weight: checked ? Theme.weightBold : Theme.weightMedium
                Material.foreground: checked ? Theme.primary : Theme.textMuted
            }

            TabButton {
                text: qsTr("كل المتجر")
                font.pixelSize: Theme.fontLabelLarge
                font.weight: checked ? Theme.weightBold : Theme.weightMedium
                Material.foreground: checked ? Theme.primary : Theme.textMuted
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

                    EmptyState {
                        anchors.centerIn: parent
                        visible: backend.localSales.length === 0
                        icon: "receipt"
                        title: qsTr("Aucune vente")
                        description: qsTr("Les ventes enregistrées sur ce téléphone apparaîtront ici.")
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

                    EmptyState {
                        anchors.centerIn: parent
                        visible: backend.storeSales.length === 0
                                 && !backend.loadingStoreSales
                        icon: backend.lastError.length > 0 ? "warning" : "cloud"
                        title: backend.lastError.length > 0
                               ? qsTr("Connexion impossible")
                               : qsTr("Aucune vente chargée")
                        description: backend.lastError.length > 0
                                     ? qsTr("Vérifiez l'adresse du PC dans Réglages.")
                                     : qsTr("Choisissez une période puis touchez Télécharger.")
                        accent: backend.lastError.length > 0 ? Theme.error : Theme.primary
                    }
                }
            }
        }
    }

    Component {
        id: saleRowDelegate

        Item {
            width: ListView.view.width
            height: 92

            Rectangle {
                x: Theme.spacingSmall
                y: 5
                width: parent.width - Theme.spacingMedium
                height: parent.height - 10
                radius: Theme.radiusLarge
                color: Theme.surfaceContainerLow
                border.width: 1
                border.color: Theme.cardBorder

                MouseArea {
                    anchors.fill: parent
                    onClicked: root.openDetail(modelData)
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.spacingSmall + 2
                    spacing: Theme.spacingSmall

                    Rectangle {
                        Layout.preferredWidth: 42
                        Layout.preferredHeight: 42
                        radius: Theme.radiusMedium
                        color: Theme.primaryContainer

                        M3Icon {
                            anchors.centerIn: parent
                            width: 20
                            height: 20
                            kind: "receipt"
                            color: Theme.onPrimaryContainer
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Text {
                            Layout.fillWidth: true
                            text: modelData.receiptNumber && modelData.receiptNumber.length > 0
                                  ? modelData.receiptNumber
                                  : qsTr("Sans numéro")
                            color: Theme.onSurface
                            font.pixelSize: Theme.fontBodyMedium
                            font.weight: Theme.weightBold
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.displayDate(modelData.createdAt)
                                  + "  ·  " + qsTr("%1 article(s)").arg(modelData.itemsCount)
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontLabelSmall
                            elide: Text.ElideRight
                        }
                    }

                    Text {
                        text: root.money(modelData.totalCents)
                        color: Theme.primary
                        font.pixelSize: Theme.fontBodyLarge
                        font.weight: Theme.weightBold
                    }

                    Text {
                        text: "›"
                        color: Theme.textMuted
                        font.pixelSize: 22
                    }
                }
            }
        }
    }

    SaleDetailDialog {
        id: saleDialog
    }
}
