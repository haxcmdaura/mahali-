import QtQml
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Sales are offline-first now: backend.sendSale() commits the sale and its
// outbox row locally before returning. The network flush is asynchronous, so a
// true return means "saved on this phone", not "the PC already has it".
Page {
    id: root

    // Server pairing. Entered here (or on the Products page) before a sale can
    // reach the desktop.
    property string serverAddress: "192.168.1.100"
    property string syncKey: ""
    readonly property string serverUrl: "http://" + serverAddress + ":8080"

    property int cartItemCount: 0
    property int cartTotalCents: 0
    property string lastBackendStatus: ""
    property string checkoutStatus: ""
    property bool checkoutOk: false

    function money(cents) {
        return (cents / 100).toFixed(2)
    }

    function recalculateCart() {
        var units = 0
        var cents = 0
        for (var i = 0; i < cartModel.count; ++i) {
            var row = cartModel.get(i)
            units += row.quantity
            cents += row.quantity * row.unitPriceCents
        }
        root.cartItemCount = units
        root.cartTotalCents = cents
    }

    function addProduct(product) {
        if (!product || product.id === undefined)
            return

        root.checkoutStatus = ""
        for (var i = 0; i < cartModel.count; ++i) {
            if (cartModel.get(i).productId === product.id) {
                cartModel.setProperty(i, "quantity", cartModel.get(i).quantity + 1)
                recalculateCart()
                return
            }
        }

        cartModel.append({
            productId: product.id,
            name: product.name,
            unitPriceCents: product.salePriceCents,
            quantity: 1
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
                unitKind: "piece",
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
            searchField.forceActiveFocus()
        } else {
            root.checkoutStatus = root.lastBackendStatus.length > 0
                    ? root.lastBackendStatus
                    : qsTr("Échec de l'envoi de la vente")
        }
    }

    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            spacing: 8

            Label {
                Layout.fillWidth: true
                text: qsTr("Vente")
                font.bold: true
                font.pixelSize: 20
            }

            Button {
                text: qsTr("Connexion")
                implicitHeight: 44
                onClicked: syncDialog.open()
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Label {
            id: syncIndicator
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.topMargin: 8
            font.pixelSize: 12
            wrapMode: Text.WordWrap
            text: backend.syncing
                  ? qsTr("جاري المزامنة...")
                  : backend.pendingCount > 0
                    ? qsTr("غير متصل — %1 بيع في الانتظار").arg(backend.pendingCount)
                    : qsTr("متزامن ✓")
            color: backend.syncing
                   ? Material.accent
                   : backend.pendingCount > 0 ? "#b45309" : "#15803d"
        }

        TextField {
            id: searchField
            Layout.fillWidth: true
            Layout.margins: 12
            Layout.minimumHeight: 52
            placeholderText: qsTr("Scanner ou chercher un produit…")
            inputMethodHints: Qt.ImhNoPredictiveText
            onAccepted: root.addFirstMatch()
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: searchField.text.trim().length > 0
                                    && root.visibleProducts.length > 0
                                    ? Math.min(root.visibleProducts.length * 60, 220)
                                    : 0
            visible: searchField.text.trim().length > 0 && root.visibleProducts.length > 0
            clip: true

            Rectangle {
                anchors.fill: parent
                color: Material.background
                border.color: "#e0e0e0"

                ListView {
                    id: resultsList
                    anchors.fill: parent
                    clip: true
                    model: root.visibleProducts

                    delegate: Rectangle {
                        width: ListView.view.width
                        height: 60
                        color: resultMouse.pressed ? "#eef2ff" : "transparent"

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
                                    elide: Text.ElideRight
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: (modelData.barcode || "")
                                          + "  ·  " + root.money(modelData.salePriceCents)
                                    font.pixelSize: 12
                                    opacity: 0.6
                                    elide: Text.ElideRight
                                }
                            }

                            Label {
                                text: "+"
                                font.pixelSize: 26
                                color: Material.accent
                            }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: "#ececec"
                        }

                        MouseArea {
                            id: resultMouse
                            anchors.fill: parent
                            onClicked: {
                                root.addProduct(modelData)
                                searchField.text = ""
                                searchField.forceActiveFocus()
                            }
                        }
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: cartList
                anchors.fill: parent
                clip: true
                model: ListModel { id: cartModel }

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 84
                    color: "transparent"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 8
                        spacing: 6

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
                                text: root.money(model.unitPriceCents) + " × " + model.quantity
                                font.pixelSize: 12
                                opacity: 0.7
                            }
                        }

                        Button {
                            text: "−"
                            implicitWidth: 44
                            implicitHeight: 44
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
                            implicitWidth: 44
                            implicitHeight: 44
                            onClicked: root.changeQuantity(index, 1)
                        }

                        Label {
                            text: root.money(model.unitPriceCents * model.quantity)
                            Layout.preferredWidth: 76
                            horizontalAlignment: Text.AlignRight
                            font.bold: true
                        }

                        Button {
                            text: "×"
                            implicitWidth: 44
                            implicitHeight: 44
                            flat: true
                            onClicked: root.removeItem(index)
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: "#ececec"
                    }
                }
            }

            Label {
                anchors.centerIn: parent
                visible: cartModel.count === 0
                text: qsTr("Le panier est vide")
                opacity: 0.5
                font.pixelSize: 18
            }
        }

        Pane {
            Layout.fillWidth: true
            padding: 12

            ColumnLayout {
                anchors.fill: parent
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true

                    Label {
                        text: qsTr("Total")
                        font.pixelSize: 16
                        opacity: 0.7
                    }

                    Item {
                        Layout.fillWidth: true
                    }

                    Label {
                        text: root.money(root.cartTotalCents)
                        font.pixelSize: 26
                        font.bold: true
                        color: Material.accent
                    }
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    visible: text.length > 0
                    text: root.checkoutStatus
                    color: root.checkoutOk ? "#15803d" : "#b91c1c"
                }

                Button {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 58
                    text: qsTr("Payer")
                    font.pixelSize: 18
                    font.bold: true
                    enabled: cartModel.count > 0
                    onClicked: root.checkout()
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
            if (syncDialog.opened) {
                syncStatusLabel.text = backend.lastError.length > 0
                        ? qsTr("Sync failed: ") + backend.lastError
                        : status
            }
        }
    }
}
