import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// Phone-side wholesale receiving. A scan resolves the piece, carton or pallet
// barcode to a product, the operator confirms quantity and total cost, and the
// purchase raises stock locally while queuing a Purchase operation for the PC.
Page {
    id: root

    property string notice: ""
    property var scanProduct: null
    property string scanKind: "piece"
    property int scanPiecesPerUnit: 1

    background: Rectangle { color: Theme.background }

    function money(cents) {
        return (Number(cents || 0) / 100).toFixed(2)
    }

    function parseMoney(text) {
        var cleaned = text.trim().replace(",", ".")
        if (cleaned.length === 0)
            return null
        var value = Number(cleaned)
        if (!isFinite(value) || value < 0)
            return null
        return Math.round(value * 100)
    }

    function unitLabel(kind, product, pieces) {
        if (kind === "pallet")
            return qsTr("Palette (%1 pièces)").arg(pieces)
        if (kind === "package")
            return (product && product.packageName ? product.packageName : qsTr("Carton"))
                   + " (" + pieces + " " + qsTr("pièces") + ")"
        return qsTr("Pièce")
    }

    function findScanned(text) {
        var code = text.trim().toLowerCase()
        if (code.length === 0)
            return null
        var products = backend.products
        for (var i = 0; i < products.length; ++i) {
            var product = products[i]
            if ((product.barcode || "").toLowerCase() === code) {
                return { product: product, kind: "piece",
                         piecesPerUnit: 1 }
            }
            if ((product.packageBarcode || "").toLowerCase() === code) {
                return { product: product, kind: "package",
                         piecesPerUnit: Math.max(1, product.piecesPerPackage || 1) }
            }
            if ((product.palletBarcode || "").toLowerCase() === code) {
                return { product: product, kind: "pallet",
                         piecesPerUnit: Math.max(1, product.piecesPerPallet || 1) }
            }
        }
        return null
    }

    function openForScan(text) {
        var match = findScanned(text)
        if (!match) {
            root.notice = qsTr("Code inconnu : %1").arg(text)
            return
        }
        root.notice = ""
        root.scanProduct = match.product
        root.scanKind = match.kind
        root.scanPiecesPerUnit = match.piecesPerUnit
        purchaseDialog.openFor(match.product, match.kind, match.piecesPerUnit)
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

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.spacingMedium
            spacing: Theme.spacingSmall

            AppButton {
                Layout.fillWidth: true
                text: qsTr("Scanner un code-barres")
                onClicked: barcodeScanner.openScanner()
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMedium
            Layout.rightMargin: Theme.spacingMedium
            wrapMode: Text.WordWrap
            text: root.notice
            color: Theme.error
            font.pixelSize: Theme.fontCaption
            visible: text.length > 0
        }

        Label {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMedium
            Layout.rightMargin: Theme.spacingMedium
            Layout.topMargin: Theme.spacingSmall
            text: qsTr("Achats récents")
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            font.bold: true
        }

        ListView {
            id: purchaseList
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: Theme.spacingMedium
            clip: true
            model: backend.recentPurchases
            spacing: Theme.spacingSmall

            delegate: Rectangle {
                width: ListView.view.width
                height: 72
                radius: Theme.radiusMedium
                color: Theme.surface
                border.width: 1
                border.color: Theme.border

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.spacingSmall
                    spacing: 2

                    Label {
                        Layout.fillWidth: true
                        text: modelData.productName || "—"
                        color: Theme.text
                        font.bold: true
                        font.pixelSize: Theme.fontBody
                        elide: Text.ElideRight
                    }

                    Label {
                        Layout.fillWidth: true
                        text: (modelData.supplierName || qsTr("Achats téléphone"))
                              + " · " + (modelData.pieces || 0) + " " + qsTr("pièces")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        elide: Text.ElideRight
                    }
                }

                Label {
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.spacingSmall
                    text: root.money(modelData.totalCents)
                    color: Theme.primary
                    font.bold: true
                    font.pixelSize: Theme.fontBody
                }

                Label {
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: Theme.spacingSmall
                    text: (modelData.date || "").replace("T", " ").substring(0, 16)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
            }

            Label {
                anchors.centerIn: parent
                width: parent.width - 48
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                visible: purchaseList.count === 0
                text: qsTr("Aucun achat enregistré sur ce téléphone.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
            }
        }
    }

    Dialog {
        id: purchaseDialog

        parent: Overlay.overlay
        x: 0
        y: 0
        width: parent ? parent.width : 0
        height: parent ? parent.height : 0
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 0
        background: Rectangle { color: Theme.surface }

        property var product: null
        property string kind: "piece"
        property int piecesPerUnit: 1
        property bool costEdited: false

        function openFor(product, kind, piecesPerUnit) {
            purchaseDialog.product = product
            purchaseDialog.kind = kind
            purchaseDialog.piecesPerUnit = piecesPerUnit
            purchaseDialog.costEdited = false
            quantitySpin.value = 1
            refreshCost()
            purchaseError.text = ""
            open()
        }

        function piecesConsumed() {
            return Math.max(1, quantitySpin.value) * Math.max(1, purchaseDialog.piecesPerUnit)
        }

        function suggestedCost() {
            var product = purchaseDialog.product
            if (!product)
                return 0
            return (Number(product.costPriceCents || 0) / 100.0) * piecesConsumed()
        }

        function refreshCost() {
            if (!purchaseDialog.costEdited) {
                costField.text = suggestedCost().toFixed(2)
            }
            piecesLabel.text = qsTr("%1 pièce(s) au total").arg(piecesConsumed())
        }

        header: ToolBar {
            background: Rectangle { color: Theme.surface }
            Label {
                anchors.fill: parent
                anchors.leftMargin: Theme.spacingMedium
                anchors.rightMargin: Theme.spacingMedium
                verticalAlignment: Text.AlignVCenter
                text: qsTr("Nouvel achat")
                font.bold: true
                font.pixelSize: Theme.fontSubtitle
                color: Theme.text
            }
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Theme.spacingMedium
            spacing: Theme.spacingSmall

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: qsTr("Produit : %1").arg(purchaseDialog.product
                                               ? purchaseDialog.product.name : "")
                color: Theme.text
                font.pixelSize: Theme.fontSubtitle
                font.bold: true
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: qsTr("Type : %1").arg(root.unitLabel(
                    purchaseDialog.kind, purchaseDialog.product,
                    purchaseDialog.piecesPerUnit))
                color: Theme.primary
                font.pixelSize: Theme.fontBody
            }

            Label {
                text: qsTr("Quantité")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }

            SpinBox {
                id: quantitySpin
                Layout.fillWidth: true
                Layout.minimumHeight: Theme.touchTarget
                from: 1
                to: 100000
                editable: true
                font.pixelSize: Theme.fontBody
                onValueChanged: purchaseDialog.refreshCost()
            }

            Label {
                id: piecesLabel
                Layout.fillWidth: true
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }

            AppTextField {
                id: costField
                Layout.fillWidth: true
                label: qsTr("Coût total")
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                onTextEdited: purchaseDialog.costEdited = true
            }

            Label {
                Layout.fillWidth: true
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.WordWrap
                text: qsTr("Le stock augmente immédiatement et l'achat sera synchronisé avec le PC.")
            }

            Label {
                id: purchaseError
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.error
                font.pixelSize: Theme.fontBody
                visible: text.length > 0
            }

            Item { Layout.fillHeight: true }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSmall

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("Annuler")
                    onClicked: purchaseDialog.close()
                }

                AppButton {
                    Layout.fillWidth: true
                    text: qsTr("Enregistrer l'achat")
                    onClicked: {
                        var cents = root.parseMoney(costField.text)
                        if (cents === null) {
                            purchaseError.text = qsTr("Coût total invalide.")
                            return
                        }
                        if (!purchaseDialog.product) {
                            return
                        }
                        var pieces = purchaseDialog.piecesConsumed()
                        if (!backend.recordPurchase(purchaseDialog.product.id, pieces,
                                                    cents / 100.0)) {
                            purchaseError.text = backend.lastError.length > 0
                                ? backend.lastError
                                : qsTr("Achat impossible.")
                            return
                        }
                        root.notice = qsTr("Achat enregistré.")
                        purchaseDialog.close()
                    }
                }
            }
        }
    }

    BarcodeScanner {
        id: barcodeScanner
        onScanned: function(text) {
            root.openForScan(text)
        }
    }
}
