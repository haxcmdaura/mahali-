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
        searchField.forceActiveFocus()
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
            searchField.forceActiveFocus()
        } else {
            root.checkoutStatus = root.lastBackendStatus.length > 0
                    ? root.lastBackendStatus
                    : qsTr("Échec de l'envoi de la vente")
        }
    }

    header: ToolBar {
        background: Rectangle { color: Theme.surface }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingMedium
            anchors.rightMargin: Theme.spacingMedium
            spacing: Theme.spacingSmall

            Label {
                Layout.fillWidth: true
                verticalAlignment: Text.AlignVCenter
                text: qsTr("Vente")
                font.bold: true
                font.pixelSize: Theme.fontTitle
                color: Theme.text
            }

            Label {
                visible: backend.currentOccasion.name !== undefined
                         && backend.currentOccasion.name.length > 0
                text: (backend.currentOccasion.icon || "")
                      + " " + (backend.currentOccasion.name || "")
                font.pixelSize: Theme.fontCaption
                color: Theme.primary
                elide: Text.ElideRight
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Label {
            id: syncIndicator
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMedium
            Layout.rightMargin: Theme.spacingMedium
            Layout.topMargin: Theme.spacingSmall
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.WordWrap
            text: backend.syncing
                  ? qsTr("جاري المزامنة...")
                  : backend.pendingCount > 0
                    ? qsTr("غير متصل — %1 بيع في الانتظار").arg(backend.pendingCount)
                    : qsTr("متزامن")
            color: backend.syncing
                   ? Theme.primary
                   : backend.pendingCount > 0 ? Theme.warning : Theme.success
            opacity: backend.syncing ? 1.0 : 0.85
            Behavior on opacity { NumberAnimation { duration: Theme.animationMedium } }
            Behavior on color { ColorAnimation { duration: Theme.animationMedium } }
        }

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
                kind: "secondary"
                text: qsTr("Scanner")
                implicitWidth: 96
                onClicked: barcodeScanner.openScanner()
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: searchField.text.trim().length > 0
                                    && root.visibleProducts.length > 0
                                    ? Math.min(root.visibleProducts.length * 60
                                               + Theme.spacingSmall * 4, 260)
                                    : 0
            visible: searchField.text.trim().length > 0 && root.visibleProducts.length > 0
            clip: true

            Rectangle {
                anchors.fill: parent
                anchors.margins: Theme.spacingSmall
                radius: Theme.radiusMedium
                color: Theme.surface
                border.color: Theme.border

                ListView {
                    id: resultsList
                    anchors.fill: parent
                    anchors.margins: Theme.spacingSmall
                    clip: true
                    model: root.visibleProducts

                    delegate: Rectangle {
                        width: ListView.view.width
                        height: 60
                        color: resultMouse.pressed
                               ? (Theme.dark ? "#26344A" : "#EEF2FF")
                               : "transparent"
                        radius: Theme.radiusSmall

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 8

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.name
                                    font.bold: true
                                    color: Theme.text
                                    elide: Text.ElideRight
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: (modelData.barcode || "")
                                          + "  ·  " + root.money(root.unitPriceCents(modelData))
                                    font.pixelSize: Theme.fontCaption
                                    color: Theme.textMuted
                                    elide: Text.ElideRight
                                }
                            }

                            Label {
                                text: "+"
                                font.pixelSize: 26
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
                            id: resultMouse
                            anchors.fill: parent
                            onClicked: {
                                root.addProduct(modelData)
                                root.clearSearch()
                            }
                        }
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Rectangle {
                anchors.fill: parent
                anchors.margins: Theme.spacingSmall
                radius: Theme.radiusLarge
                color: Theme.surface
                border.color: Theme.border
            }

            RowLayout {
                id: cartHeader
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: Theme.spacingMedium
                anchors.rightMargin: Theme.spacingMedium
                anchors.topMargin: Theme.spacingMedium

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Panier")
                    font.bold: true
                    font.pixelSize: Theme.fontSubtitle
                    color: Theme.text
                }

                Label {
                    text: qsTr("%1 article(s)").arg(root.cartItemCount)
                    font.pixelSize: Theme.fontCaption
                    color: Theme.textMuted
                }
            }

            ListView {
                id: cartList
                anchors.fill: parent
                anchors.margins: Theme.spacingMedium
                anchors.topMargin: cartHeader.height + Theme.spacingMedium
                clip: true
                model: ListModel { id: cartModel }

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 84
                    color: "transparent"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacingSmall
                        anchors.rightMargin: Theme.spacingSmall
                        spacing: Theme.spacingTiny

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2

                            Label {
                                Layout.fillWidth: true
                                text: model.name
                                font.bold: true
                                color: Theme.text
                                elide: Text.ElideRight
                            }

                            Label {
                                Layout.fillWidth: true
                                text: model.unitKind === "weight"
                                      ? model.name + " — " + model.quantity + " غ"
                                      : root.money(model.unitPriceCents) + " × " + model.quantity
                                font.pixelSize: Theme.fontCaption
                                color: Theme.textMuted
                            }
                        }

                        AppButton {
                            kind: "secondary"
                            text: "−"
                            implicitWidth: 44
                            implicitHeight: 44
                            visible: model.unitKind !== "weight"
                            onClicked: root.changeQuantity(index, -1)
                        }

                        Label {
                            text: model.quantity
                            Layout.preferredWidth: 28
                            horizontalAlignment: Text.AlignHCenter
                            font.bold: true
                            color: Theme.text
                        }

                        AppButton {
                            kind: "secondary"
                            text: "+"
                            implicitWidth: 44
                            implicitHeight: 44
                            visible: model.unitKind !== "weight"
                            onClicked: root.changeQuantity(index, 1)
                        }

                        Label {
                            text: model.unitKind === "weight"
                                  ? root.money(Math.floor(model.unitPriceCents * model.quantity / 1000))
                                  : root.money(model.unitPriceCents * model.quantity)
                            Layout.preferredWidth: 76
                            horizontalAlignment: Text.AlignRight
                            font.bold: true
                            color: Theme.text
                        }

                        AppButton {
                            kind: "danger"
                            text: "×"
                            implicitWidth: 42
                            implicitHeight: 42
                            onClicked: root.removeItem(index)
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

            Label {
                anchors.centerIn: parent
                visible: cartModel.count === 0
                text: qsTr("Le panier est vide")
                color: Theme.textMuted
                font.pixelSize: Theme.fontSubtitle
            }
        }

        Pane {
            Layout.fillWidth: true
            padding: Theme.spacingMedium
            background: Rectangle {
                color: Theme.surface
                radius: Theme.radiusLarge
                border.color: Theme.border
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.spacingSmall

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: Theme.divider
                }

                RowLayout {
                    Layout.fillWidth: true

                    Label {
                        text: qsTr("Total")
                        font.pixelSize: Theme.fontSubtitle
                        color: Theme.textMuted
                    }

                    Item {
                        Layout.fillWidth: true
                    }

                    Label {
                        id: totalValue
                        text: root.money(root.cartTotalCents)
                        font.pixelSize: 28
                        font.bold: true
                        color: Theme.primary
                        transformOrigin: Item.Center
                    }
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    visible: text.length > 0
                    text: root.printRequested && backend.printerStatus.length > 0
                          ? backend.printerStatus
                          : root.checkoutStatus
                    color: root.printRequested
                           ? Theme.textMuted
                           : (root.checkoutOk ? Theme.success : Theme.error)
                    font.pixelSize: Theme.fontBody
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingSmall

                    AppButton {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 58
                        text: qsTr("Payer")
                        font.pixelSize: 16
                        enabled: cartModel.count > 0
                        onClicked: root.checkout()
                    }

                    AppButton {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 58
                        kind: "secondary"
                        text: qsTr("Crédit")
                        font.pixelSize: 16
                        enabled: cartModel.count > 0
                        onClicked: root.openCreditDialog()
                    }
                }

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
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
