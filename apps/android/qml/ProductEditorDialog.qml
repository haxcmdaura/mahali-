import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// Full-screen form so the keyboard does not squeeze the fields on a phone.
// The hidden fields (package barcode/cost, last restock date) are carried back
// from the product map untouched; saveProduct rebuilds the whole row.
Dialog {
    id: root

    signal saved()

    property var initialProduct: ({})
    property bool editing: false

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

    function normalizeDigits(text) {
        var arabic = "٠١٢٣٤٥٦٧٨٩"
        var persian = "۰۱۲۳۴۵۶۷۸۹"
        var out = ""
        for (var i = 0; i < text.length; ++i) {
            var ch = text.charAt(i)
            var ai = arabic.indexOf(ch)
            if (ai >= 0) {
                out += ai
                continue
            }
            var pi = persian.indexOf(ch)
            if (pi >= 0) {
                out += pi
                continue
            }
            out += ch
        }
        return out
    }

    function centsFrom(text) {
        var cleaned = normalizeDigits(text).trim().replace(/\s/g, "")
        cleaned = cleaned.replace(/\u066B/g, ".")
        if (cleaned.length === 0) {
            return null
        }
        var last = Math.max(cleaned.lastIndexOf("."), cleaned.lastIndexOf(","))
        if (last >= 0) {
            var major = cleaned.slice(0, last).replace(/[.,]/g, "")
            var minor = cleaned.slice(last + 1).replace(/[.,]/g, "")
            cleaned = major + "." + minor
        }
        var value = Number(cleaned)
        if (!isFinite(value) || value < 0) {
            return null
        }
        return Math.round(value * 100)
    }

    function money(cents) {
        return (Number(cents || 0) / 100).toFixed(2)
    }

    function populate(product) {
        barcodeField.text = product.barcode || ""
        nameField.text = product.name || ""
        saleField.text = product.salePriceCents !== undefined
                         ? money(product.salePriceCents) : ""
        costField.text = product.costPriceCents !== undefined
                         ? money(product.costPriceCents) : ""
        stockSpin.value = product.quantity !== undefined ? product.quantity : 0
        weightCheck.checked = product.soldByWeight === true
        unitField.text = product.unit || (product.soldByWeight ? "kg" : "piece")
        packageField.text = product.packageName || ""
        piecesSpin.value = Math.max(1, product.piecesPerPackage
                                       || product.packageSize || 1)
        palletBarcodeField.text = product.palletBarcode || ""
        palletPiecesSpin.value = Math.max(1, product.piecesPerPallet || 1)
        activeCheck.checked = product.active !== false
        quickCheck.checked = product.isQuickItem === true
        restockSpin.value = Math.max(1, product.restockDays || 1)
        errorLabel.text = ""
    }

    function openNew() {
        initialProduct = ({})
        editing = false
        populate({})
        open()
    }

    function openFor(product) {
        initialProduct = product || ({})
        editing = product !== undefined && product !== null
                  && product.id !== undefined
        populate(initialProduct)
        open()
    }

    function saveProduct() {
        var name = nameField.text.trim()
        if (name.length === 0) {
            errorLabel.text = qsTr("Le nom du produit est obligatoire.")
            return
        }
        var saleCents = centsFrom(saleField.text)
        if (saleCents === null) {
            errorLabel.text = qsTr("Prix de vente invalide.")
            return
        }
        var costCents = 0
        if (costField.text.trim().length > 0) {
            costCents = centsFrom(costField.text)
            if (costCents === null) {
                errorLabel.text = qsTr("Prix d'achat invalide.")
                return
            }
        }

        var barcode = barcodeField.text.trim()
        var weighted = weightCheck.checked
        var pieces = Math.max(1, piecesSpin.value)
        // Preserve a custom carton barcode; refresh the usual barcode+"c" form
        // when the product barcode changed.
        var oldBarcode = root.initialProduct.barcode || ""
        var packageBarcode = root.initialProduct.packageBarcode || ""
        if (packageBarcode.length === 0 || packageBarcode === oldBarcode + "c") {
            packageBarcode = barcode.length > 0 ? barcode + "c" : ""
        }
        var payload = {
            id: root.editing ? (root.initialProduct.id || 0) : 0,
            barcode: barcode,
            name: name,
            salePriceCents: saleCents,
            costPriceCents: costCents,
            quantity: stockSpin.value,
            soldByWeight: weighted,
            unit: weighted ? "kg" : (unitField.text.trim() || "piece"),
            packageSize: pieces,
            piecesPerPackage: pieces,
            packageName: packageField.text.trim(),
            packageBarcode: packageBarcode,
            packageCostCents: root.initialProduct.packageCostCents || 0,
            palletBarcode: palletBarcodeField.text.trim(),
            piecesPerPallet: Math.max(1, palletPiecesSpin.value),
            active: activeCheck.checked,
            isQuickItem: quickCheck.checked,
            restockDays: restockSpin.value,
            lastRestockedAt: root.initialProduct.lastRestockedAt || ""
        }

        if (!backend.saveProduct(payload)) {
            errorLabel.text = backend.lastError.length > 0
                              ? backend.lastError
                              : qsTr("Enregistrement impossible.")
            return
        }
        root.saved()
        root.close()
    }

    header: ToolBar {
        background: Rectangle { color: Theme.background }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingMedium
            anchors.rightMargin: Theme.spacingMedium

            Label {
                Layout.fillWidth: true
                text: root.editing ? qsTr("Modifier le produit")
                                   : qsTr("Nouveau produit")
                font.bold: true
                font.pixelSize: Theme.fontTitle
                color: Theme.text
                elide: Text.ElideRight
            }

            AppButton {
                kind: "secondary"
                text: qsTr("Fermer")
                implicitWidth: 88
                onClicked: root.close()
            }
        }
    }

    contentItem: ScrollView {
        id: scroll
        contentWidth: availableWidth
        ScrollBar.vertical.policy: ScrollBar.AsNeeded

        Item {
            width: scroll.availableWidth
            implicitHeight: form.implicitHeight + Theme.spacingLarge

            ColumnLayout {
                id: form
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.spacingMedium
                spacing: Theme.spacingSmall

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingSmall

                    AppTextField {
                        id: barcodeField
                        Layout.fillWidth: true
                        label: qsTr("Code-barres (optionnel)")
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
                            width: 22
                            height: 22
                            kind: "camera"
                            color: Theme.secondaryContainerOn
                        }
                    }
                }

                AppTextField {
                    id: nameField
                    Layout.fillWidth: true
                    label: qsTr("Nom du produit")
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingSmall

                    AppTextField {
                        id: saleField
                        Layout.fillWidth: true
                        label: qsTr("Prix de vente")
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                    }

                    AppTextField {
                        id: costField
                        Layout.fillWidth: true
                        label: qsTr("Prix d'achat")
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                    }
                }

                Label {
                    Layout.topMargin: Theme.spacingSmall
                    text: weightCheck.checked ? qsTr("Stock (grammes)")
                                              : qsTr("Stock (pièces)")
                    font.pixelSize: Theme.fontBody
                    color: Theme.textMuted
                }

                SpinBox {
                    id: stockSpin
                    Layout.fillWidth: true
                    Layout.minimumHeight: Theme.touchTarget
                    from: 0
                    to: 1000000000
                    editable: true
                    font.pixelSize: Theme.fontBody
                }

                CheckBox {
                    id: weightCheck
                    Layout.minimumHeight: Theme.touchTarget
                    text: qsTr("Vendu au poids (stock en grammes)")
                    onToggled: {
                        if (checked) {
                            unitField.text = "kg"
                        } else if (unitField.text.trim() === "kg") {
                            unitField.text = "piece"
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.spacingSmall
                    height: 1
                    color: Theme.divider
                }

                Label {
                    Layout.topMargin: Theme.spacingSmall
                    text: qsTr("Conditionnement et options")
                    font.bold: true
                    font.pixelSize: Theme.fontSubtitle
                    color: Theme.primary
                }

                AppTextField {
                    id: unitField
                    Layout.fillWidth: true
                    label: qsTr("Unité")
                    enabled: !weightCheck.checked
                }

                AppTextField {
                    id: packageField
                    Layout.fillWidth: true
                    label: qsTr("Nom de l'emballage")
                }

                Label {
                    text: qsTr("Pièces par emballage")
                    font.pixelSize: Theme.fontBody
                    color: Theme.textMuted
                }
                SpinBox {
                    id: piecesSpin
                    Layout.fillWidth: true
                    Layout.minimumHeight: Theme.touchTarget
                    from: 1
                    to: 1000000
                    editable: true
                    font.pixelSize: Theme.fontBody
                }

                AppTextField {
                    id: palletBarcodeField
                    Layout.fillWidth: true
                    label: qsTr("Code-barres palette (optionnel)")
                    inputMethodHints: Qt.ImhNoPredictiveText
                }

                Label {
                    text: qsTr("Pièces par palette")
                    font.pixelSize: Theme.fontBody
                    color: Theme.textMuted
                }
                SpinBox {
                    id: palletPiecesSpin
                    Layout.fillWidth: true
                    Layout.minimumHeight: Theme.touchTarget
                    from: 1
                    to: 100000000
                    editable: true
                    font.pixelSize: Theme.fontBody
                }

                CheckBox {
                    id: activeCheck
                    Layout.minimumHeight: Theme.touchTarget
                    text: qsTr("Produit actif")
                    checked: true
                }

                CheckBox {
                    id: quickCheck
                    Layout.minimumHeight: Theme.touchTarget
                    text: qsTr("Afficher dans les articles rapides")
                }

                Label {
                    text: qsTr("Jours avant réapprovisionnement")
                    font.pixelSize: Theme.fontBody
                    color: Theme.textMuted
                }
                SpinBox {
                    id: restockSpin
                    Layout.fillWidth: true
                    Layout.minimumHeight: Theme.touchTarget
                    from: 1
                    to: 3650
                    editable: true
                    font.pixelSize: Theme.fontBody
                }
            }
        }
    }

    footer: ToolBar {
        background: Rectangle { color: Theme.surface }

        contentItem: ColumnLayout {
            spacing: Theme.spacingTiny

            Label {
                id: errorLabel
                Layout.fillWidth: true
                Layout.leftMargin: Theme.spacingMedium
                Layout.rightMargin: Theme.spacingMedium
                Layout.topMargin: Theme.spacingSmall
                wrapMode: Text.WordWrap
                color: Theme.error
                font.pixelSize: Theme.fontBody
                visible: text.length > 0
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.margins: Theme.spacingMedium
                spacing: Theme.spacingSmall

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("Annuler")
                    onClicked: root.close()
                }

                AppButton {
                    Layout.fillWidth: true
                    text: qsTr("Enregistrer")
                    onClicked: root.saveProduct()
                }
            }
        }
    }

    BarcodeScanner {
        id: barcodeScanner
        onScanned: function(text) {
            if (text.length > 0) {
                barcodeField.text = text
            }
        }
    }
}
