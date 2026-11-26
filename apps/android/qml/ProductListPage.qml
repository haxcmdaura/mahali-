import QtQml
import QtQml.Models
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// This page also uses backend.sendSale(), which now stores locally first and
// syncs in the background. A true result means the sale is safe on the phone.
Page {
    id: root

    // Server pairing. The two text fields in the Connexion dialog write these,
    // and checkout reads them, so a sale always uses the address/key the owner
    // entered.
    property string serverAddress: "192.168.1.100"
    property string syncKey: ""
    readonly property string serverUrl: "http://" + serverAddress + ":8080"

    // Cart summary, kept as plain properties because ListModel.get() is not a
    // notifiable binding source for a running total.
    property int cartEntries: 0
    property int cartItemCount: 0
    property int cartTotalCents: 0
    property string lastBackendStatus: ""
    property string checkoutStatus: ""
    property bool checkoutOk: false
    property var pendingWeightProduct: null

    function money(cents) {
        return (cents / 100).toFixed(2)
    }

    function recalculateCart() {
        var entries = cartModel.count
        var units = 0
        var cents = 0
        for (var i = 0; i < entries; ++i) {
            var row = cartModel.get(i)
            if (row.unitKind === "weight") {
                units += 1
                cents += Math.floor(row.unitPriceCents * row.quantity / 1000)
            } else {
                units += row.quantity
                cents += row.unitPriceCents * row.quantity
            }
        }
        root.cartEntries = entries
        root.cartItemCount = units
        root.cartTotalCents = cents
    }

    function weightLineTotalCents(product, grams) {
        if (!product || grams <= 0)
            return 0
        return Math.floor(product.salePriceCents * grams / 1000)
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
                return
            }
        }
        cartModel.append({
            productId: product.id,
            name: product.name,
            unitPriceCents: product.salePriceCents,
            quantity: grams,
            unitKind: "weight"
        })
        recalculateCart()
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
                return
            }
        }

        cartModel.append({
            productId: product.id,
            name: product.name,
            unitPriceCents: product.salePriceCents,
            quantity: 1,
            unitKind: "piece"
        })
        recalculateCart()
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

    function checkout() {
        if (cartModel.count === 0) {
            root.checkoutOk = false
            root.checkoutStatus = qsTr("Le panier est vide")
            return
        }
        var payload = []
        for (var i = 0; i < cartModel.count; ++i) {
            var row = cartModel.get(i)
            payload.push({
                productId: row.productId,
                quantity: row.quantity,
                unitPriceCents: row.unitPriceCents,
                unitKind: row.unitKind,
                piecesConsumed: row.quantity
            })
        }

        root.lastBackendStatus = ""
        var ok = backend.sendSale(payload, root.cartTotalCents / 100.0,
                                  root.serverUrl, root.syncKey)
        root.checkoutOk = ok
        if (ok) {
            root.checkoutStatus = root.lastBackendStatus.length > 0
                    ? root.lastBackendStatus
                    : qsTr("Vente enregistrée localement")
            clearCart()
        } else {
            root.checkoutStatus = root.lastBackendStatus.length > 0
                    ? root.lastBackendStatus
                    : qsTr("Échec de l'envoi de la vente")
        }
    }

    header: RowLayout {
        spacing: 8

        TextField {
            id: searchField
            Layout.fillWidth: true
            Layout.minimumHeight: 48
            placeholderText: qsTr("Code-barres ou nom…")
        }

        Button {
            text: qsTr("Connexion")
            implicitHeight: 48
            onClicked: syncDialog.open()
        }
    }

    // Filtering is client-side on purpose: the backend hands over at most a
    // capped slice of the table, so narrowing it in QML costs nothing and a
    // scan never round-trips to C++ just to hide rows.
    readonly property var visibleProducts: {
        var query = searchField.text.trim().toLowerCase()
        var all = backend.products
        if (query.length === 0)
            return all
        return all.filter(function (product) {
            return product.name.toLowerCase().indexOf(query) !== -1
                || product.barcode.toLowerCase().indexOf(query) !== -1
        })
    }

    ListView {
        id: productList
        anchors.fill: parent
        clip: true
        model: root.visibleProducts

        delegate: Rectangle {
            width: ListView.view.width
            height: 76
            color: productMouse.pressed ? "#eef2ff" : "#ffffff"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                spacing: 12

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        Layout.fillWidth: true
                        text: modelData.name
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    Label {
                        Layout.fillWidth: true
                        text: modelData.barcode
                              + "  ·  " + root.money(modelData.salePriceCents)
                              + "  ·  " + modelData.quantity
                        font.pixelSize: 12
                        opacity: 0.6
                        elide: Text.ElideRight
                    }
                }

                Label {
                    text: "+"
                    font.pixelSize: 28
                    color: "#1d4ed8"
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: "#e5e5e5"
            }

            MouseArea {
                id: productMouse
                anchors.fill: parent
                onClicked: root.addProduct(modelData)
            }
        }
    }

    footer: Pane {
        padding: 8

        RowLayout {
            anchors.fill: parent
            spacing: 12

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                Label {
                    text: qsTr("Panier : %1 article(s)").arg(root.cartItemCount)
                    font.bold: true
                }

                Label {
                    text: qsTr("Total : %1").arg(root.money(root.cartTotalCents))
                    font.pixelSize: 16
                    color: "#1d4ed8"
                }
            }

            Button {
                text: qsTr("Panier")
                implicitHeight: 48
                implicitWidth: 104
                onClicked: cartDialog.open()
            }
        }
    }

    ListModel {
        id: cartModel
    }

    Dialog {
        id: cartDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 24, 520)
        height: Math.min(parent.height - 32, 640)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        title: qsTr("Panier")
        standardButtons: Dialog.Close

        ColumnLayout {
            anchors.fill: parent
            spacing: 10

            Label {
                visible: cartModel.count === 0
                text: qsTr("Le panier est vide")
                opacity: 0.6
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
            }

            ListView {
                id: cartList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: cartModel

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 72
                    color: "transparent"

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 4
                        spacing: 8

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2

                            Label {
                                Layout.fillWidth: true
                                text: model.name
                                font.bold: true
                                elide: Text.ElideRight
                            }

                            Label {
                                Layout.fillWidth: true
                                text: model.unitKind === "weight"
                                      ? model.name + " — " + model.quantity + " غ"
                                      : root.money(model.unitPriceCents) + " × " + model.quantity
                                font.pixelSize: 12
                                opacity: 0.7
                            }
                        }

                        Button {
                            text: "-"
                            implicitWidth: 48
                            implicitHeight: 48
                            visible: model.unitKind !== "weight"
                            Material.background: "#e0e0e0"
                            Material.foreground: "#000000"
                            contentItem: Text {
                                text: parent.text
                                font.pixelSize: 22
                                font.bold: true
                                color: "#000000"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: root.changeQuantity(index, -1)
                        }

                        Label {
                            text: model.quantity
                            Layout.preferredWidth: 28
                            horizontalAlignment: Text.AlignHCenter
                            font.bold: true
                        }

                        Button {
                            text: "+"
                            implicitWidth: 48
                            implicitHeight: 48
                            visible: model.unitKind !== "weight"
                            Material.background: "#e0e0e0"
                            Material.foreground: "#000000"
                            contentItem: Text {
                                text: parent.text
                                font.pixelSize: 22
                                font.bold: true
                                color: "#000000"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: root.changeQuantity(index, 1)
                        }

                        Button {
                            text: "×"
                            implicitWidth: 44
                            implicitHeight: 44
                            flat: true
                            onClicked: root.removeItem(index)
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true

                Label {
                    text: qsTr("Total : %1").arg(root.money(root.cartTotalCents))
                    font.bold: true
                    font.pixelSize: 18
                }

                Item {
                    Layout.fillWidth: true
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                visible: text.length > 0
                text: root.checkoutStatus
                color: root.checkoutOk ? "#15803d" : "#b91c1c"
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                visible: root.syncKey.length === 0
                text: qsTr("La vente sera enregistrée localement puis synchronisée après Connexion.")
                color: "#b45309"
            }

            Button {
                text: qsTr("Payer")
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                enabled: cartModel.count > 0
                onClicked: root.checkout()
            }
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
                                      ? root.pendingWeightProduct.salePriceCents : 0))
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

                Button {
                    Layout.fillWidth: true
                    text: qsTr("إلغاء")
                    onClicked: weightDialog.close()
                }

                Button {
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

                Button {
                    Layout.fillWidth: true
                    text: qsTr("إلغاء")
                    onClicked: weightConfirmDialog.close()
                }

                Button {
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
        id: syncDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 32, 420)
        modal: true
        focus: true
        standardButtons: Dialog.Cancel
        title: qsTr("Connexion au PC")

        ColumnLayout {
            anchors.fill: parent
            spacing: 12

            TextField {
                id: serverIpField
                Layout.fillWidth: true
                Layout.minimumHeight: 48
                placeholderText: qsTr("Adresse IP du serveur")
                text: root.serverAddress
                onTextChanged: root.serverAddress = text
            }

            TextField {
                id: serverKeyField
                Layout.fillWidth: true
                Layout.minimumHeight: 48
                placeholderText: qsTr("Clé de synchronisation")
                echoMode: TextInput.Password
                text: root.syncKey
                onTextChanged: root.syncKey = text
            }

            Label {
                id: syncStatusLabel
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: ""
            }

            Button {
                text: qsTr("Synchroniser les produits")
                Layout.fillWidth: true
                implicitHeight: 48
                onClicked: {
                    backend.syncProducts(root.serverUrl, root.syncKey)
                    syncStatusLabel.text = qsTr("Synchronisation en cours...")
                }
            }
        }
    }

    Connections {
        target: backend
        function onSyncStatusChanged(status) {
            root.lastBackendStatus = status
            syncStatusLabel.text = backend.lastError.length > 0
                ? qsTr("Sync failed: ") + backend.lastError
                : status
        }
    }
}
