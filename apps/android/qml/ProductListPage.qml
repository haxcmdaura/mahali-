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
                    label: qsTr("Rechercher un produit…")
                    inputMethodHints: Qt.ImhNoPredictiveText
                }

                AppButton {
                    kind: "tonal"
                    text: ""
                    implicitWidth: 54
                    implicitHeight: 54
                    pill: true
                    Accessible.name: qsTr("Scanner")
                    onClicked: barcodeScanner.openScanner()

                    M3Icon {
                        anchors.centerIn: parent
                        width: 24
                        height: 24
                        kind: "camera"
                        color: Theme.secondaryContainerOn
                    }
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
        anchors.topMargin: Theme.spacingSmall
        anchors.bottomMargin: Theme.spacingSmall
        clip: true
        model: root.visibleProducts
        spacing: 0

        delegate: SwipeDelegate {
            id: swipe

            width: ListView.view.width
            height: 106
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
                        radius: Theme.radiusMedium
                        color: Theme.primaryContainer

                        Text {
                            anchors.centerIn: parent
                            text: (modelData.name || "?").substring(0, 1).toUpperCase()
                            color: Theme.primaryContainerOn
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
                                color: Theme.surfaceOn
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
                                    color: Theme.warningContainerOn
                                    font.pixelSize: 9
                                    font.weight: Theme.weightBold
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: (modelData.barcode || "—")
                                  + "  ·  "
                                  + (modelData.soldByWeight
                                     ? qsTr("%1 g").arg(modelData.quantity || 0)
                                     : qsTr("%1 en stock").arg(modelData.quantity || 0))
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontLabelSmall
                            elide: Text.ElideRight
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacingSmall

                            Text {
                                text: root.money(modelData.salePriceCents)
                                      + (modelData.soldByWeight ? " /kg" : "")
                                color: Theme.primary
                                font.pixelSize: Theme.fontBodyMedium
                                font.weight: Theme.weightBold
                            }

                            Rectangle {
                                visible: modelData.active === false
                                color: Theme.surfaceVariant
                                radius: Theme.radiusPill
                                implicitHeight: 20
                                implicitWidth: 54
                                Text {
                                    anchors.centerIn: parent
                                    text: qsTr("Inactif")
                                    color: Theme.textMuted
                                    font.pixelSize: 9
                                }
                            }

                            Rectangle {
                                visible: modelData.isQuickItem === true
                                color: Theme.secondaryContainer
                                radius: Theme.radiusPill
                                implicitHeight: 20
                                implicitWidth: 76
                                Text {
                                    anchors.centerIn: parent
                                    text: qsTr("Article rapide")
                                    color: Theme.secondaryContainerOn
                                    font.pixelSize: 9
                                }
                            }
                        }
                    }

                    Rectangle {
                        Layout.preferredWidth: 38
                        Layout.preferredHeight: 38
                        radius: 19
                        color: Theme.primaryContainer

                        Text {
                            anchors.centerIn: parent
                            text: "+"
                            color: Theme.primaryContainerOn
                            font.pixelSize: 22
                            font.weight: Theme.weightBold
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.openRestock(modelData)
                        }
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
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "＋"
                        color: Theme.primaryOn
                        font.pixelSize: 20
                    }
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Stock")
                        color: Theme.primaryOn
                        font.pixelSize: Theme.fontLabelSmall
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        swipe.close()
                        root.openRestock(modelData)
                    }
                }
            }
        }
    }

    EmptyState {
        anchors.centerIn: parent
        visible: productList.count === 0
        icon: "box"
        title: searchField.text.trim().length > 0
               ? qsTr("Aucun produit trouvé")
               : qsTr("Catalogue vide")
        description: searchField.text.trim().length > 0
                     ? qsTr("Essayez un autre nom ou scannez le code-barres.")
                     : qsTr("Ajoutez un produit pour commencer le catalogue.")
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
