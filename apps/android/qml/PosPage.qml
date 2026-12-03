import QtQml
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// Sales are offline-first now: backend.sendSale() commits the sale and its
// outbox row locally before returning. The network flush is asynchronous, so a
// true return means "saved on this phone", not "the PC already has it".
Page {
    id: root

    property int cartItemCount: 0
    property int cartTotalCents: 0
    property string lastBackendStatus: ""
    property string checkoutStatus: ""
    property bool checkoutOk: false
    property var pendingWeightProduct: null
    property bool printRequested: false
    property bool creditSaleCompleted: false

    ListModel { id: cartModel }

    background: Rectangle { color: Theme.background }

    function money(cents) {
        return (cents / 100).toFixed(2)
    }

    // The backend already folded the active occasion's offer into this figure,
    // so the cart shows the discounted price the moment a product is added.
    function unitPriceCents(product) {
        return (product && product.effectivePriceCents !== undefined
                && product.effectivePriceCents !== null)
               ? product.effectivePriceCents
               : (product ? product.salePriceCents : 0)
    }

    function recalculateCart() {
        var cents = 0
        for (var i = 0; i < cartModel.count; ++i) {
            var row = cartModel.get(i)
            if (row.unitKind === "weight")
                cents += Math.floor(row.unitPriceCents * row.quantity / 1000)
            else
                cents += row.unitPriceCents * row.quantity
        }
        root.cartTotalCents = cents
        root.cartItemCount = cartModel.count
    }

    function clearSearch() {
        searchField.text = ""
        searchField.forceActiveFocus()
    }

    function weightLineTotalCents(product, grams) {
        if (!product || grams <= 0)
            return 0
        return Math.floor(root.unitPriceCents(product) * grams / 1000)
    }

    function cartGramsFor(productId) {
        var grams = 0
        for (var i = 0; i < cartModel.count; ++i) {
            var row = cartModel.get(i)
            if (row.productId === productId && row.unitKind === "weight")
                grams += row.quantity
        }
        return grams
    }

    function openWeightDialog(product) {
        root.pendingWeightProduct = product
        weightField.text = ""
        weightDialog.open()
        weightField.forceActiveFocus()
    }

    function addWeightProduct(product, grams) {
        if (!product || grams <= 0)
            return
        for (var i = 0; i < cartModel.count; ++i) {
            var row = cartModel.get(i)
            if (row.productId === product.id && row.unitKind === "weight") {
                cartModel.setProperty(i, "quantity", row.quantity + grams)
                recalculateCart()
                cartBounce.restart()
                return
            }
        }
        cartModel.append({
            productId: product.id,
            name: product.name,
            unitPriceCents: root.unitPriceCents(product),
            basePriceCents: product.salePriceCents,
            quantity: grams,
            unitKind: "weight"
        })
        recalculateCart()
        cartBounce.restart()
    }

    function addProduct(product) {
        if (!product || product.id === undefined)
            return
        if (product.soldByWeight) {
            openWeightDialog(product)
            return
        }

        root.checkoutStatus = ""
        for (var i = 0; i < cartModel.count; ++i) {
            if (cartModel.get(i).productId === product.id
                    && cartModel.get(i).unitKind !== "weight") {
                cartModel.setProperty(i, "quantity", cartModel.get(i).quantity + 1)
                recalculateCart()
                cartBounce.restart()
                return
            }
        }

        cartModel.append({
            productId: product.id,
            name: product.name,
            unitPriceCents: root.unitPriceCents(product),
            basePriceCents: product.salePriceCents,
            quantity: 1,
            unitKind: "piece"
        })
        recalculateCart()
        cartBounce.restart()
    }

    function changeQuantity(index, delta) {
        if (index < 0 || index >= cartModel.count)
            return

        root.checkoutStatus = ""
        var quantity = cartModel.get(index).quantity + delta
        if (quantity <= 0)
            cartModel.remove(index)
        else
            cartModel.setProperty(index, "quantity", quantity)
        recalculateCart()
        if (delta > 0)
            cartBounce.restart()
    }

    function removeItem(index) {
        if (index < 0 || index >= cartModel.count)
            return
        root.checkoutStatus = ""
        cartModel.remove(index)
        recalculateCart()
    }

    function clearCart() {
        cartModel.clear()
        recalculateCart()
    }

    // Exact barcode first, then name/barcode substring. Empty query shows no list
    // so the cart keeps the whole middle of the screen.
    readonly property var visibleProducts: {
        var query = searchField.text.trim().toLowerCase()
        if (query.length === 0)
            return []

        var all = backend.products
        var exact = []
        var fuzzy = []
        for (var i = 0; i < all.length; ++i) {
            var product = all[i]
            var barcode = (product.barcode || "").toLowerCase()
            var name = (product.name || "").toLowerCase()
            if (barcode === query)
                exact.push(product)
            else if (barcode.indexOf(query) !== -1 || name.indexOf(query) !== -1)
                fuzzy.push(product)
        }
        return exact.concat(fuzzy).slice(0, 8)
    }

    // Empty search shows the till's catalogue as a fast tap grid, the way
    // Square/Shopify keep popular items one tap from checkout. A query narrows
    // the same grid instead of opening a separate dropdown.
    readonly property var browseProducts: {
        if (searchField.text.trim().length > 0)
            return root.visibleProducts
        return backend.products.slice(0, 60)
    }

    function addFirstMatch() {
        if (searchField.text.trim().length === 0)
            return
        var matches = root.visibleProducts
        if (matches.length === 0) {
            root.checkoutOk = false
            root.checkoutStatus = qsTr("Produit introuvable")
            return
        }
        addProduct(matches[0])
        searchField.text = ""
        searchField.forceActiveFocus()
    }

    // A hardware/keyboard scanner still goes through the text field; the camera
    // scanner calls this directly so a scanned barcode is added without a
    // second tap. Unknown codes fall back to the search field for a manual look.
    function addScannedBarcode(text) {
        var code = text.trim().toLowerCase()
        if (code.length === 0)
            return
        var all = backend.products
        for (var i = 0; i < all.length; ++i) {
            var product = all[i]
            if ((product.barcode || "").toLowerCase() === code
                    || (product.packageBarcode || "").toLowerCase() === code) {
                addProduct(product)
                return
            }
        }
        searchField.text = text
    }

    function cartPayload() {
        var payload = []
        for (var i = 0; i < cartModel.count; ++i) {
            var row = cartModel.get(i)
            payload.push({
                productId: row.productId,
                quantity: row.quantity,
                unitPriceCents: (row.basePriceCents !== undefined
                                 && row.basePriceCents !== null)
                                ? row.basePriceCents : row.unitPriceCents,
                unitKind: row.unitKind,
                piecesConsumed: row.quantity
            })
        }
        return payload
    }

    function openCreditDialog() {
        if (cartModel.count === 0) {
            root.checkoutOk = false
            root.checkoutStatus = qsTr("Le panier est vide")
            return
        }
        creditDialog.statusText = ""
        creditDialog.open()
    }

    function completeCreditSale(customer) {
        if (!customer || customer.id === undefined) {
            return
        }
        var ok = backend.sendDebtSale(root.cartPayload(),
                                      root.cartTotalCents / 100.0,
                                      customer.id)
        if (ok) {
            root.checkoutOk = true
            root.checkoutStatus = qsTr("Vente à crédit enregistrée")
            root.creditSaleCompleted = true
            root.printRequested = false
            clearCart()
            creditDialog.close()
            cartSheet.close()
        } else {
            var message = backend.lastError.length > 0
                          ? backend.lastError
                          : qsTr("Vente à crédit impossible.")
            root.checkoutOk = false
            root.checkoutStatus = message
            creditDialog.statusText = message
        }
    }

    function checkout() {
        if (cartModel.count === 0) {
            root.checkoutOk = false
            root.checkoutStatus = qsTr("Le panier est vide")
            return
        }
        var payload = root.cartPayload()

        root.lastBackendStatus = ""
        var ok = backend.sendSale(payload, root.cartTotalCents / 100.0)
        root.checkoutOk = ok
        if (ok) {
            root.checkoutStatus = root.lastBackendStatus.length > 0
                    ? root.lastBackendStatus
                    : qsTr("Vente enregistrée localement")
            clearCart()
            root.printRequested = false
            root.creditSaleCompleted = false
            cartSheet.close()
            searchField.forceActiveFocus()
        } else {
            root.checkoutStatus = root.lastBackendStatus.length > 0
                    ? root.lastBackendStatus
                    : qsTr("Échec de l'envoi de la vente")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.spacingMedium
            spacing: Theme.spacingSmall

            AppTextField {
                id: searchField
                Layout.fillWidth: true
                label: qsTr("Scanner ou chercher un produit…")
                inputMethodHints: Qt.ImhNoPredictiveText
                onAccepted: root.addFirstMatch()
            }

            AppButton {
                kind: "tonal"
                text: ""
                implicitWidth: 54
                implicitHeight: 54
                pill: true
                Accessible.name: qsTr("Scanner un code-barres")
                onClicked: barcodeScanner.openScanner()

                M3Icon {
                    anchors.centerIn: parent
                    width: 24
                    height: 24
                    kind: "camera"
                    color: Theme.onSecondaryContainer
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            GridView {
                id: productGrid
                anchors.fill: parent
                anchors.leftMargin: Theme.spacingMedium
                anchors.rightMargin: Theme.spacingMedium
                anchors.bottomMargin: cartFab.visible ? 92 : Theme.spacingMedium
                clip: true
                cellWidth: Math.max(150, Math.floor(width / (width > 620 ? 3 : 2)))
                cellHeight: 172
                model: root.browseProducts
                visible: count > 0

                delegate: Item {
                    width: productGrid.cellWidth
                    height: productGrid.cellHeight

                    Rectangle {
                        id: productCard
                        anchors.fill: parent
                        anchors.margins: Theme.spacingTiny + 2
                        radius: Theme.radiusLarge
                        color: productMouse.pressed ? Theme.primaryContainer : Theme.surface
                        border.width: 1
                        border.color: Theme.cardBorder
                        scale: productMouse.pressed ? 0.98 : 1.0

                        Behavior on color { ColorAnimation { duration: Theme.animationFast } }
                        Behavior on scale { NumberAnimation { duration: 90 } }

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: Theme.spacingSmall + 2
                            spacing: 2

                            Rectangle {
                                Layout.preferredWidth: 40
                                Layout.preferredHeight: 40
                                radius: Theme.radiusMedium
                                color: Theme.primaryContainer

                                Text {
                                    anchors.centerIn: parent
                                    text: (modelData.name || "?").substring(0, 1).toUpperCase()
                                    color: Theme.onPrimaryContainer
                                    font.pixelSize: Theme.fontTitleMedium
                                    font.weight: Theme.weightBold
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                Layout.topMargin: 2
                                text: modelData.name || ""
                                color: Theme.onSurface
                                font.pixelSize: Theme.fontBodyMedium
                                font.weight: Theme.weightBold
                                elide: Text.ElideRight
                                maximumLineCount: 2
                                wrapMode: Text.Wrap
                            }

                            Item { Layout.fillHeight: true }

                            Text {
                                Layout.fillWidth: true
                                text: root.money(root.unitPriceCents(modelData))
                                      + (modelData.soldByWeight ? " /kg" : "")
                                color: Theme.primary
                                font.pixelSize: Theme.fontTitleMedium
                                font.weight: Theme.weightBold
                            }

                            Text {
                                Layout.fillWidth: true
                                text: modelData.soldByWeight
                                      ? qsTr("%1 g en stock").arg(modelData.quantity || 0)
                                      : qsTr("%1 en stock").arg(modelData.quantity || 0)
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontLabelSmall
                                elide: Text.ElideRight
                            }
                        }

                        Rectangle {
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: Theme.spacingSmall
                            width: 36
                            height: 36
                            radius: width / 2
                            color: Theme.primary

                            Text {
                                anchors.centerIn: parent
                                text: "+"
                                color: Theme.onPrimary
                                font.pixelSize: 22
                                font.weight: Theme.weightBold
                            }
                        }

                        MouseArea {
                            id: productMouse
                            anchors.fill: parent
                            onClicked: root.addProduct(modelData)
                        }
                    }
                }
            }

            EmptyState {
                anchors.centerIn: parent
                visible: productGrid.count === 0
                icon: "cart"
                title: searchField.text.trim().length > 0
                       ? qsTr("Aucun produit trouvé")
                       : qsTr("Prêt à vendre")
                description: searchField.text.trim().length > 0
                             ? qsTr("Essayez un autre nom ou scannez le code-barres.")
                             : qsTr("Scannez un article ou touchez un produit pour l'ajouter au panier.")
            }
        }
    }

    // Floating cart summary. Tapping it opens the bottom sheet with the full
    // line items, totals and the two large checkout actions.
    Rectangle {
        id: cartFab
        visible: cartModel.count > 0
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spacingMedium
        width: Math.max(168, fabRow.implicitWidth + Theme.spacingLarge)
        height: 58
        radius: height / 2
        color: Theme.primary
        scale: fabMouse.pressed ? 0.96 : 1.0

        Behavior on scale { NumberAnimation { duration: 90 } }

        RowLayout {
            id: fabRow
            anchors.centerIn: parent
            spacing: Theme.spacingSmall

            M3Icon {
                Layout.preferredWidth: 22
                Layout.preferredHeight: 22
                kind: "cart"
                color: Theme.onPrimary
            }

            Rectangle {
                Layout.preferredWidth: 24
                Layout.preferredHeight: 24
                radius: 12
                color: Theme.onPrimary
                Text {
                    anchors.centerIn: parent
                    text: root.cartItemCount
                    color: Theme.primary
                    font.pixelSize: Theme.fontLabelMedium
                    font.weight: Theme.weightBold
                }
            }

            Text {
                text: root.money(root.cartTotalCents)
                color: Theme.onPrimary
                font.pixelSize: Theme.fontTitleMedium
                font.weight: Theme.weightBold
            }
        }

        MouseArea {
            id: fabMouse
            anchors.fill: parent
            onClicked: cartSheet.open()
        }
    }

    Popup {
        id: cartSheet
        parent: Overlay.overlay
        width: parent ? parent.width : 0
        height: parent ? Math.min(parent.height * 0.84, 680) : 0
        x: 0
        y: parent ? parent.height - height : 0
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0
        background: Rectangle {
            color: Theme.surface
            radius: Theme.radiusExtraLarge
            border.width: 1
            border.color: Theme.cardBorder
        }

        contentItem: ColumnLayout {
            anchors.fill: parent
            anchors.margins: Theme.spacingMedium
            spacing: Theme.spacingSmall

            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: 44
                Layout.preferredHeight: 5
                radius: 3
                color: Theme.outline
            }

            RowLayout {
                Layout.fillWidth: true

                Text {
                    Layout.fillWidth: true
                    text: qsTr("Panier")
                    color: Theme.onSurface
                    font.pixelSize: Theme.fontTitleLarge
                    font.weight: Theme.weightBold
                }

                Text {
                    text: qsTr("%1 article(s)").arg(root.cartItemCount)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontLabelMedium
                }

                AppButton {
                    kind: "ghost"
                    text: ""
                    implicitWidth: 40
                    implicitHeight: 40
                    pill: true
                    Accessible.name: qsTr("Fermer")
                    onClicked: cartSheet.close()

                    M3Icon {
                        anchors.centerIn: parent
                        width: 20
                        height: 20
                        kind: "close"
                        color: Theme.onSurfaceVariant
                    }
                }
            }

            ListView {
                id: cartList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: cartModel
                spacing: Theme.spacingSmall

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 74
                    radius: Theme.radiusMedium
                    color: Theme.surfaceContainerLow
                    border.width: 1
                    border.color: Theme.cardBorder

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacingSmall
                        anchors.rightMargin: Theme.spacingSmall
                        spacing: Theme.spacingTiny

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2

                            Text {
                                Layout.fillWidth: true
                                text: model.name
                                color: Theme.onSurface
                                font.pixelSize: Theme.fontBodyMedium
                                font.weight: Theme.weightBold
                                elide: Text.ElideRight
                            }

                            Text {
                                Layout.fillWidth: true
                                text: model.unitKind === "weight"
                                      ? model.quantity + " g"
                                      : root.money(model.unitPriceCents) + " × " + model.quantity
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontLabelSmall
                                elide: Text.ElideRight
                            }
                        }

                        AppButton {
                            kind: "secondary"
                            text: "−"
                            implicitWidth: 38
                            implicitHeight: 38
                            pill: true
                            visible: model.unitKind !== "weight"
                            onClicked: root.changeQuantity(index, -1)
                        }

                        Text {
                            text: model.quantity
                            Layout.preferredWidth: 26
                            horizontalAlignment: Text.AlignHCenter
                            color: Theme.onSurface
                            font.pixelSize: Theme.fontBodyMedium
                            font.weight: Theme.weightBold
                        }

                        AppButton {
                            kind: "secondary"
                            text: "+"
                            implicitWidth: 38
                            implicitHeight: 38
                            pill: true
                            visible: model.unitKind !== "weight"
                            onClicked: root.changeQuantity(index, 1)
                        }

                        Text {
                            text: model.unitKind === "weight"
                                  ? root.money(Math.floor(model.unitPriceCents * model.quantity / 1000))
                                  : root.money(model.unitPriceCents * model.quantity)
                            Layout.preferredWidth: 70
                            horizontalAlignment: Text.AlignRight
                            color: Theme.onSurface
                            font.pixelSize: Theme.fontBodyMedium
                            font.weight: Theme.weightBold
                        }

                        AppButton {
                            kind: "ghost"
                            text: ""
                            implicitWidth: 34
                            implicitHeight: 34
                            pill: true
                            Accessible.name: qsTr("Retirer")
                            onClicked: root.removeItem(index)

                            M3Icon {
                                anchors.centerIn: parent
                                width: 17
                                height: 17
                                kind: "close"
                                color: Theme.error
                            }
                        }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                visible: cartList.count === 0
                text: qsTr("Le panier est vide")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBodyMedium
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: Theme.divider
            }

            RowLayout {
                Layout.fillWidth: true

                Text {
                    text: qsTr("Total")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBodyLarge
                }

                Item { Layout.fillWidth: true }

                Text {
                    id: totalValue
                    text: root.money(root.cartTotalCents)
                    color: Theme.primary
                    font.pixelSize: Theme.fontHeadlineSmall
                    font.weight: Theme.weightBold
                    transformOrigin: Item.Center
                }
            }

            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                visible: text.length > 0
                text: root.printRequested && backend.printerStatus.length > 0
                      ? backend.printerStatus
                      : root.checkoutStatus
                color: root.printRequested
                       ? Theme.textMuted
                       : (root.checkoutOk ? Theme.success : Theme.error)
                font.pixelSize: Theme.fontBodyMedium
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSmall

                AppButton {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 58
                    pill: true
                    text: qsTr("Payer")
                    font.pixelSize: Theme.fontTitleMedium
                    enabled: cartModel.count > 0
                    onClicked: root.checkout()
                }

                AppButton {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 58
                    kind: "secondary"
                    pill: true
                    text: qsTr("Crédit")
                    font.pixelSize: Theme.fontTitleMedium
                    enabled: cartModel.count > 0
                    onClicked: root.openCreditDialog()
                }
            }

            AppButton {
                Layout.fillWidth: true
                kind: "tonal"
                visible: backend.lastSaleId > 0 && !root.creditSaleCompleted
                text: qsTr("Imprimer le ticket")
                onClicked: {
                    root.printRequested = true
                    root.checkoutStatus = qsTr("Impression en cours…")
                    backend.printReceipt(backend.lastSaleId)
                }
            }
        }
    }

    SequentialAnimation {
        id: cartBounce

        NumberAnimation {
            target: totalValue
            property: "scale"
            from: 1.0
            to: 1.08
            duration: Theme.animationFast
            easing.type: Easing.OutQuad
        }

        NumberAnimation {
            target: totalValue
            property: "scale"
            from: 1.08
            to: 1.0
            duration: Theme.animationMedium
            easing.type: Easing.OutBack
        }
    }

    Dialog {
        id: weightDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 32, 420)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        title: qsTr("بيع بالوزن — ")
               + (root.pendingWeightProduct ? root.pendingWeightProduct.name : "")
        readonly property int gramsValue: parseInt(weightField.text) || 0

        ColumnLayout {
            anchors.fill: parent
            spacing: 12

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: qsTr("السعر/كغ: %1 — الإجمالي: %2")
                      .arg(root.money(root.pendingWeightProduct
                                      ? root.unitPriceCents(root.pendingWeightProduct) : 0))
                      .arg(root.money(root.weightLineTotalCents(root.pendingWeightProduct,
                                                                weightDialog.gramsValue)))
            }

            TextField {
                id: weightField
                objectName: "weightField"
                Layout.fillWidth: true
                Layout.minimumHeight: 48
                placeholderText: qsTr("الوزن (غرام)")
                inputMethodHints: Qt.ImhDigitsOnly
                validator: IntValidator { bottom: 1; top: 100000 }

                function currentGrams() {
                    return parseInt(text) || 0
                }
            }

            Label {
                Layout.fillWidth: true
                visible: root.pendingWeightProduct
                         && root.cartGramsFor(root.pendingWeightProduct.id) > 0
                text: qsTr("في السلة حالياً: %1 غ")
                      .arg(root.pendingWeightProduct
                           ? root.cartGramsFor(root.pendingWeightProduct.id) : 0)
                opacity: 0.7
            }

            RowLayout {
                Layout.fillWidth: true

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("إلغاء")
                    onClicked: weightDialog.close()
                }

                AppButton {
                    Layout.fillWidth: true
                    text: qsTr("إضافة للسلة")
                    enabled: weightDialog.gramsValue > 0
                    onClicked: {
                        var grams = weightDialog.gramsValue
                        if (grams <= 0)
                            return
                        if (grams > 2000) {
                            weightConfirmDialog.grams = grams
                            weightConfirmDialog.open()
                            return
                        }
                        root.addWeightProduct(root.pendingWeightProduct, grams)
                        weightDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: weightConfirmDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 32, 360)
        modal: true
        focus: true
        property int grams: 0
        title: qsTr("تأكيد الوزن")

        ColumnLayout {
            anchors.fill: parent
            spacing: 12

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: qsTr("هل الوزن %1 غرام صحيح ؟").arg(weightConfirmDialog.grams)
            }

            RowLayout {
                Layout.fillWidth: true

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("إلغاء")
                    onClicked: weightConfirmDialog.close()
                }

                AppButton {
                    Layout.fillWidth: true
                    text: qsTr("نعم")
                    onClicked: {
                        root.addWeightProduct(root.pendingWeightProduct,
                                              weightConfirmDialog.grams)
                        weightConfirmDialog.close()
                        weightDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: creditDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 24, 460)
        height: Math.min(parent.height - 96, 640)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 0
        background: Rectangle {
            color: Theme.surface
            radius: Theme.radiusLarge
        }

        property string statusText: ""

        readonly property var filteredCustomers: {
            var query = creditSearch.text.trim().toLowerCase()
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

        onOpened: {
            creditSearch.text = ""
            statusText = ""
        }

        header: ToolBar {
            background: Rectangle { color: Theme.surface }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.spacingMedium
                anchors.rightMargin: Theme.spacingMedium

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Vendre à crédit")
                    font.bold: true
                    font.pixelSize: Theme.fontTitle
                    color: Theme.text
                    elide: Text.ElideRight
                }

                AppButton {
                    kind: "secondary"
                    text: qsTr("Fermer")
                    implicitWidth: 88
                    onClicked: creditDialog.close()
                }
            }
        }

        contentItem: ColumnLayout {
            spacing: Theme.spacingSmall

            AppTextField {
                id: creditSearch
                Layout.fillWidth: true
                Layout.margins: Theme.spacingMedium
                label: qsTr("Rechercher un client…")
                inputMethodHints: Qt.ImhNoPredictiveText
            }

            Label {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.spacingMedium
                Layout.rightMargin: Theme.spacingMedium
                text: qsTr("Total à crédit : %1").arg(root.money(root.cartTotalCents))
                font.bold: true
                font.pixelSize: Theme.fontBody
                color: Theme.primary
            }

            Label {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.spacingMedium
                Layout.rightMargin: Theme.spacingMedium
                visible: creditDialog.statusText.length > 0
                text: creditDialog.statusText
                color: Theme.error
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontBody
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ListView {
                    id: creditList
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacingMedium
                    anchors.rightMargin: Theme.spacingMedium
                    clip: true
                    model: creditDialog.filteredCustomers

                    delegate: Item {
                        width: ListView.view.width
                        height: 68

                        RowLayout {
                            anchors.fill: parent
                            spacing: Theme.spacingSmall

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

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
                                        implicitHeight: 20
                                        implicitWidth: creditUnsynced.implicitWidth + 10

                                        Label {
                                            id: creditUnsynced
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
                                    text: modelData.phone && modelData.phone.length > 0
                                          ? modelData.phone : qsTr("Sans téléphone")
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fontCaption
                                    elide: Text.ElideRight
                                }
                            }

                            ColumnLayout {
                                spacing: 2

                                Label {
                                    text: root.money(modelData.balanceCents)
                                    horizontalAlignment: Text.AlignRight
                                    font.bold: true
                                    font.pixelSize: Theme.fontBody
                                    color: Number(modelData.balanceCents || 0) > 0
                                           ? Theme.error : Theme.textMuted
                                }

                                Label {
                                    text: qsTr("Solde")
                                    horizontalAlignment: Text.AlignRight
                                    font.pixelSize: 9
                                    color: Theme.textMuted
                                }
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
                            anchors.fill: parent
                            onClicked: root.completeCreditSale(modelData)
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    width: parent.width - 48
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    visible: creditList.count === 0
                    text: creditSearch.text.trim().length > 0
                          ? qsTr("Aucun client ne correspond à la recherche.")
                          : qsTr("Aucun client. Ajoutez-en dans l'onglet Clients.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                }
            }
        }

        footer: ToolBar {
            background: Rectangle { color: Theme.surface }

            RowLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacingMedium

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("Annuler")
                    onClicked: creditDialog.close()
                }
            }
        }
    }

    BarcodeScanner {
        id: barcodeScanner
        onScanned: function(text) {
            root.addScannedBarcode(text)
        }
    }

    Connections {
        target: backend

        function onSyncStatusChanged(status) {
            root.lastBackendStatus = status
        }
    }
}
