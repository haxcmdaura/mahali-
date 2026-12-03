import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// Inventory management on the phone. Sales live in the Vente tab; this page
// owns the product rows, local CRUD, restock and the explicit PC sync buttons.
Page {
    id: root

    property string syncStatus: ""
    property var restockProduct: null

    background: Rectangle { color: Theme.background }

    function money(cents) {
        return (Number(cents || 0) / 100).toFixed(2)
    }

    function stockText(product) {
        var quantity = product && product.quantity !== undefined
                       ? product.quantity : 0
        return product && product.soldByWeight ? quantity + " g" : quantity
    }

    readonly property var visibleProducts: {
        var query = searchField.text.trim().toLowerCase()
        var all = backend.products
        if (query.length === 0) {
            return all
        }
        return all.filter(function (product) {
            var name = (product.name || "").toLowerCase()
            var barcode = (product.barcode || "").toLowerCase()
            return name.indexOf(query) !== -1 || barcode.indexOf(query) !== -1
        })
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
                    label: qsTr("Rechercher un produit…")
                    inputMethodHints: Qt.ImhNoPredictiveText
                }

                AppButton {
                    kind: "secondary"
                    text: qsTr("Scanner")
                    implicitWidth: 96
                    onClicked: barcodeScanner.openScanner()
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
                // Standalone phones have no PC to pull from or push to.
                visible: backend.serverUrl.length > 0

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("Mettre à jour depuis le PC")
                    font.pixelSize: Theme.fontCaption
                    onClicked: {
                        root.syncStatus = qsTr("Mise à jour…")
                        backend.syncProducts()
                    }
                }

                AppButton {
                    Layout.fillWidth: true
                    text: qsTr("Envoyer au PC")
                    font.pixelSize: Theme.fontCaption
                    enabled: backend.unsyncedProductCount > 0
                    onClicked: {
                        root.syncStatus = qsTr("Envoi…")
                        backend.syncProductsToPc()
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSmall

                Rectangle {
                    visible: backend.unsyncedProductCount > 0
                    color: Theme.dark ? "#3B2F17" : "#FFF3CD"
                    radius: Theme.radiusPill
                    implicitHeight: 30
                    implicitWidth: dirtyLabel.implicitWidth + 18

                    Label {
                        id: dirtyLabel
                        anchors.centerIn: parent
                        text: qsTr("%1 non synchronisé(s)").arg(backend.unsyncedProductCount)
                        color: Theme.warning
                        font.pixelSize: Theme.fontCaption
                        font.bold: true
                    }
                }

                Label {
                    id: pageSyncStatus
                    Layout.fillWidth: true
                    text: root.syncStatus
                    visible: text.length > 0
                    elide: Text.ElideRight
                    font.pixelSize: Theme.fontCaption
                    color: Theme.textMuted
                    onTextChanged: syncStatusFade.restart()

                    SequentialAnimation {
                        id: syncStatusFade
                        NumberAnimation {
                            target: pageSyncStatus
                            property: "opacity"
                            from: 0.2
                            to: 1
                            duration: Theme.animationMedium
                        }
                    }
                }
            }
        }
    }

    ListView {
        id: productList
        anchors.fill: parent
        clip: true
        model: root.visibleProducts
        spacing: 0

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
                                text: (modelData.barcode || "—")
                                      + "  ·  " + root.money(modelData.salePriceCents)
                                      + (modelData.soldByWeight ? " /kg" : "")
                                      + "  ·  " + root.stockText(modelData)
                                font.pixelSize: Theme.fontCaption
                                color: Theme.textMuted
                                elide: Text.ElideRight
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: modelData.active === false
                                         || modelData.isQuickItem === true
                                text: (modelData.active === false ? qsTr("Inactif")
                                                                  : qsTr("Actif"))
                                      + (modelData.isQuickItem === true
                                         ? qsTr("  ·  Article rapide") : "")
                                font.pixelSize: 10
                                color: Theme.textMuted
                                elide: Text.ElideRight
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: editor.openFor(modelData)
                        }
                    }

                    AppButton {
                        implicitWidth: 52
                        implicitHeight: 52
                        text: "+"
                        font.pixelSize: 24
                        Accessible.name: qsTr("Réapprovisionner")
                        onClicked: root.openRestock(modelData)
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
              ? qsTr("Aucun produit ne correspond à la recherche.")
              : qsTr("Aucun produit. Appuyez sur « Ajouter » pour en créer un.")
        visible: productList.count === 0
    }

    function openRestock(product) {
        if (!product || product.id === undefined) {
            return
        }
        root.restockProduct = product
        restockQuantity.value = 1
        restockError.text = ""
        restockDialog.open()
    }

    function handleScannedCode(text) {
        var code = text.trim().toLowerCase()
        if (code.length === 0) {
            return
        }
        var all = backend.products
        for (var i = 0; i < all.length; ++i) {
            var product = all[i]
            if ((product.barcode || "").toLowerCase() === code
                    || (product.packageBarcode || "").toLowerCase() === code) {
                root.openRestock(product)
                return
            }
        }
        searchField.text = text
    }

    ProductEditorDialog {
        id: editor
        onSaved: root.syncStatus = qsTr("Produit enregistré")
    }

    Dialog {
        id: restockDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 32, 380)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        title: qsTr("Réapprovisionner")
        background: Rectangle {
            color: Theme.surface
            radius: Theme.radiusLarge
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacingMedium

            Label {
                Layout.fillWidth: true
                text: root.restockProduct ? root.restockProduct.name : ""
                font.bold: true
                font.pixelSize: Theme.fontSubtitle
                color: Theme.text
                wrapMode: Text.WordWrap
            }

            Label {
                Layout.fillWidth: true
                text: qsTr("Quantité à ajouter (%1)")
                      .arg(root.restockProduct && root.restockProduct.soldByWeight
                           ? qsTr("grammes") : qsTr("pièces"))
                font.pixelSize: Theme.fontBody
                color: Theme.textMuted
            }

            SpinBox {
                id: restockQuantity
                Layout.fillWidth: true
                Layout.minimumHeight: Theme.touchTarget
                from: 1
                to: 1000000000
                editable: true
                font.pixelSize: Theme.fontBody
            }

            Label {
                id: restockError
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.error
                font.pixelSize: Theme.fontBody
                visible: text.length > 0
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSmall

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("Annuler")
                    onClicked: restockDialog.close()
                }

                AppButton {
                    Layout.fillWidth: true
                    text: qsTr("Ajouter")
                    onClicked: {
                        if (!root.restockProduct) {
                            return
                        }
                        if (!backend.adjustStock(root.restockProduct.id,
                                                 restockQuantity.value,
                                                 "phone restock")) {
                            restockError.text = backend.lastError.length > 0
                                                ? backend.lastError
                                                : qsTr("Réapprovisionnement impossible.")
                            return
                        }
                        restockDialog.close()
                    }
                }
            }
        }
    }

    BarcodeScanner {
        id: barcodeScanner
        onScanned: function(text) {
            root.handleScannedCode(text)
        }
    }

    Connections {
        target: backend
        function onSyncStatusChanged(status) {
            root.syncStatus = status
        }
    }
}
