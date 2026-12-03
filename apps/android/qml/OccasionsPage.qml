import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// Occasions live on the phone as a first-class node: create/edit/delete them
// here, attach offers, and choose auto/manual/disabled. Every change is written
// locally first and then pushed to the PC when a connection exists.
Page {
    id: root

    property int editingOccasionId: 0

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

    function plusDaysIso(days) {
        var d = new Date()
        d.setDate(d.getDate() + days)
        return d.getFullYear() + "-" + two(d.getMonth() + 1) + "-" + two(d.getDate())
    }

    function displayDate(iso) {
        if (!iso || iso.length === 0)
            return "—"
        return iso.substring(0, 10)
    }

    function themeLabel(key) {
        if (key === "ramadan")
            return qsTr("رمضان")
        if (key === "adha")
            return qsTr("الأضحى")
        if (key === "fitr")
            return qsTr("الفطر")
        return qsTr("بدون")
    }

    function modeLabel(mode) {
        if (mode === "manual")
            return qsTr("يدوي")
        if (mode === "disabled")
            return qsTr("موقوف")
        return qsTr("تلقائي")
    }

    function offerValue(offer) {
        if (offer.offerPriceCents !== null && offer.offerPriceCents !== undefined
                && offer.offerPriceCents >= 0)
            return qsTr("سعر: %1").arg(root.money(offer.offerPriceCents))
        if (offer.discountPercent !== null && offer.discountPercent !== undefined
                && offer.discountPercent >= 0)
            return qsTr("خصم: %1%").arg(offer.discountPercent)
        return "—"
    }

    header: ToolBar {
        background: Rectangle { color: Theme.background }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingMedium
            anchors.rightMargin: Theme.spacingMedium
            spacing: Theme.spacingSmall

            Label {
                Layout.fillWidth: true
                verticalAlignment: Text.AlignVCenter
                text: qsTr("المناسبات")
                font.bold: true
                font.pixelSize: Theme.fontTitle
                color: Theme.text
                elide: Text.ElideRight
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
        spacing: 8

        // ── Mode ──
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: 12
            spacing: 6

            Label {
                Layout.fillWidth: true
                text: qsTr("الوضع: %1").arg(root.modeLabel(backend.occasionMode))
                font.bold: true
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                AppButton {
                    Layout.fillWidth: true
                    kind: backend.occasionMode === "auto" ? "primary" : "secondary"
                    text: qsTr("تلقائي")
                    onClicked: backend.setOccasionMode("auto", 0)
                }

                AppButton {
                    Layout.fillWidth: true
                    kind: backend.occasionMode === "disabled" ? "primary" : "secondary"
                    text: qsTr("موقوف")
                    onClicked: backend.setOccasionMode("disabled", 0)
                }

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("وضع الحاسوب")
                    onClicked: backend.followPcOccasionMode()
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: backend.currentOccasion.name !== undefined
                      && backend.currentOccasion.name.length > 0
                      ? qsTr("المناسبة الحالية: %1").arg(backend.currentOccasion.name)
                      : qsTr("لا توجد مناسبة نشطة الآن")
                opacity: 0.7
            }
        }

        // ── Actions ──
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            spacing: 8

            AppButton {
                Layout.fillWidth: true
                text: qsTr("مناسبة جديدة")
                onClicked: occasionDialog.openFor(0)
            }

            AppButton {
                Layout.fillWidth: true
                kind: "secondary"
                text: qsTr("مزامنة مع الحاسوب")
                onClicked: backend.syncOccasions()
            }
        }

        // ── List ──
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                anchors.fill: parent
                clip: true
                model: backend.occasions

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 104
                    color: root.currentOccasion.id === modelData.id ? "#eef2ff" : "transparent"

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        anchors.topMargin: 6
                        anchors.bottomMargin: 6
                        spacing: 4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Label {
                                Layout.fillWidth: true
                                text: (modelData.icon || "") + " " + modelData.name
                                font.bold: true
                                elide: Text.ElideRight
                            }

                            Label {
                                text: modelData.active ? qsTr("نشطة") : qsTr("معطّلة")
                                font.pixelSize: 12
                                color: modelData.active ? Theme.success : Theme.error
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: root.displayDate(modelData.startsAt) + " → "
                                  + root.displayDate(modelData.endsAt)
                                  + "  ·  " + root.themeLabel(modelData.themeKey)
                            font.pixelSize: 12
                            opacity: 0.7
                            elide: Text.ElideRight
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4

                            Button {
                                text: qsTr("تفعيل")
                                onClicked: backend.setOccasionMode("manual", modelData.id)
                            }

                            Button {
                                text: qsTr("العروض")
                                onClicked: {
                                    offersDialog.occasionId = modelData.id
                                    offersDialog.occasionName = modelData.name
                                    offersDialog.open()
                                }
                            }

                            Button {
                                text: qsTr("تعديل")
                                onClicked: occasionDialog.openFor(modelData.id)
                            }

                            Button {
                                text: qsTr("حذف")
                                flat: true
                                onClicked: {
                                    confirmDeleteDialog.occasionId = modelData.id
                                    confirmDeleteDialog.occasionName = modelData.name
                                    confirmDeleteDialog.open()
                                }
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
                }
            }

            Label {
                anchors.centerIn: parent
                width: parent.width - 48
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                visible: backend.occasions.length === 0
                text: qsTr("لا مناسبات بعد — أنشئ واحدة أو زامن مع الحاسوب")
                opacity: 0.6
                font.pixelSize: 16
            }
        }
    }

    // ── Create / edit occasion ──
    Dialog {
        id: occasionDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 24, 460)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        title: root.editingOccasionId > 0 ? qsTr("تعديل مناسبة") : qsTr("مناسبة جديدة")
        standardButtons: Dialog.Cancel

        property bool editing: false

        function openFor(id) {
            root.editingOccasionId = id
            editing = id > 0
            if (editing) {
                var rows = backend.occasions
                var found = null
                for (var i = 0; i < rows.length; ++i) {
                    if (rows[i].id === id) {
                        found = rows[i]
                        break
                    }
                }
                if (found !== null) {
                    occName.text = found.name || ""
                    occStart.text = root.displayDate(found.startsAt)
                    occEnd.text = root.displayDate(found.endsAt)
                    occIcon.text = found.icon || ""
                    occActive.checked = found.active
                    var themeIndex = occTheme.indexFor(found.themeKey || "")
                    occTheme.currentIndex = themeIndex
                }
            } else {
                occName.text = ""
                occStart.text = root.todayIso()
                occEnd.text = root.plusDaysIso(30)
                occIcon.text = ""
                occActive.checked = true
                occTheme.currentIndex = 0
            }
            open()
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 8

            TextField {
                id: occName
                Layout.fillWidth: true
                Layout.minimumHeight: 48
                placeholderText: qsTr("اسم المناسبة")
            }

            TextField {
                id: occStart
                Layout.fillWidth: true
                Layout.minimumHeight: 44
                placeholderText: qsTr("تاريخ البداية YYYY-MM-DD")
                inputMethodHints: Qt.ImhDate | Qt.ImhNoPredictiveText
            }

            TextField {
                id: occEnd
                Layout.fillWidth: true
                Layout.minimumHeight: 44
                placeholderText: qsTr("تاريخ النهاية YYYY-MM-DD")
                inputMethodHints: Qt.ImhDate | Qt.ImhNoPredictiveText
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                TextField {
                    id: occIcon
                    Layout.preferredWidth: 90
                    Layout.minimumHeight: 44
                    placeholderText: qsTr("أيقونة")
                }

                ComboBox {
                    id: occTheme
                    Layout.fillWidth: true
                    model: ListModel {
                        id: themeModel
                        ListElement { key: "ramadan"; label: "رمضان" }
                        ListElement { key: "adha"; label: "الأضحى" }
                        ListElement { key: "fitr"; label: "الفطر" }
                        ListElement { key: ""; label: "بدون" }
                    }
                    textRole: "label"

                    function indexFor(value) {
                        for (var i = 0; i < themeModel.count; ++i) {
                            if (themeModel.get(i).key === value)
                                return i
                        }
                        return themeModel.count - 1
                    }
                }
            }

            Switch {
                id: occActive
                text: qsTr("نشطة (متاحة للتفعيل)")
                checked: true
            }

            AppButton {
                Layout.fillWidth: true
                Layout.minimumHeight: 50
                text: qsTr("حفظ")
                onClicked: {
                    var name = occName.text.trim()
                    if (name.length === 0)
                        return
                    var theme = themeModel.get(occTheme.currentIndex).key
                    var ok = false
                    if (root.editingOccasionId > 0) {
                        ok = backend.updateOccasion(root.editingOccasionId, name,
                                                    occStart.text.trim(), occEnd.text.trim(),
                                                    occIcon.text.trim(), theme,
                                                    occActive.checked)
                    } else {
                        ok = backend.createOccasion(name, occStart.text.trim(),
                                                    occEnd.text.trim(), occIcon.text.trim(),
                                                    theme) !== 0
                    }
                    if (ok)
                        occasionDialog.close()
                }
            }
        }
    }

    // ── Offers for one occasion ──
    Dialog {
        id: offersDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 24, 540)
        height: Math.min(parent.height - 32, 660)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        title: qsTr("عروض: %1").arg(offersDialog.occasionName)
        standardButtons: Dialog.Close

        property int occasionId: 0
        property string occasionName: ""
        property string formStatus: ""

        readonly property var targetOffers: {
            var out = []
            var all = backend.occasionOffers
            for (var i = 0; i < all.length; ++i) {
                if (all[i].occasionId === occasionId)
                    out.push(all[i])
            }
            return out
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                ComboBox {
                    id: offerProduct
                    Layout.fillWidth: true
                    model: backend.products
                    textRole: "name"
                }

                TextField {
                    id: offerPrice
                    Layout.preferredWidth: 110
                    Layout.minimumHeight: 44
                    placeholderText: qsTr("سعر ثابت")
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                }

                TextField {
                    id: offerDiscount
                    Layout.preferredWidth: 90
                    Layout.minimumHeight: 44
                    placeholderText: qsTr("خصم %")
                    inputMethodHints: Qt.ImhDigitsOnly
                }

                Button {
                    text: qsTr("إضافة")
                    onClicked: {
                        offersDialog.formStatus = ""
                        var index = offerProduct.currentIndex
                        if (index < 0 || index >= backend.products.length) {
                            offersDialog.formStatus = qsTr("لا يوجد منتج")
                            return
                        }
                        var productId = backend.products[index].id
                        var price = -1
                        if (offerPrice.text.trim().length > 0) {
                            var parsed = parseFloat(offerPrice.text)
                            if (isNaN(parsed) || parsed < 0) {
                                offersDialog.formStatus = qsTr("سعر غير صالح")
                                return
                            }
                            price = Math.round(parsed * 100)
                        }
                        var discount = -1
                        if (offerDiscount.text.trim().length > 0) {
                            var pct = parseInt(offerDiscount.text)
                            if (isNaN(pct) || pct <= 0 || pct > 100) {
                                offersDialog.formStatus = qsTr("خصم غير صالح (1-100)")
                                return
                            }
                            discount = pct
                        }
                        if (price < 0 && discount < 0) {
                            offersDialog.formStatus = qsTr("أدخل سعراً أو نسبة خصم")
                            return
                        }
                        backend.addOffer(offersDialog.occasionId, productId, price, discount)
                        offerPrice.text = ""
                        offerDiscount.text = ""
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                visible: text.length > 0
                text: offersDialog.formStatus
                color: Theme.error
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ListView {
                    anchors.fill: parent
                    clip: true
                    model: offersDialog.targetOffers

                    delegate: Rectangle {
                        width: ListView.view.width
                        height: 60
                        color: "transparent"

                        RowLayout {
                            anchors.fill: parent
                            spacing: 8

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 0

                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.productName
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: root.offerValue(modelData)
                                    font.pixelSize: 12
                                    opacity: 0.7
                                }
                            }

                            Button {
                                text: qsTr("حذف")
                                flat: true
                                onClicked: backend.removeOffer(modelData.id)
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
                    width: parent.width - 48
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    visible: offersDialog.targetOffers.length === 0
                    text: qsTr("لا عروض لهذه المناسبة")
                    opacity: 0.6
                }
            }
        }
    }

    // ── Delete confirmation ──
    Dialog {
        id: confirmDeleteDialog
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 24, 400)
        modal: true
        focus: true
        property int occasionId: 0
        property string occasionName: ""
        title: qsTr("حذف المناسبة")

        ColumnLayout {
            anchors.fill: parent
            spacing: 12

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: qsTr("حذف «%1» وعروضها؟ لا يمكن التراجع.").arg(confirmDeleteDialog.occasionName)
            }

            RowLayout {
                Layout.fillWidth: true

                AppButton {
                    Layout.fillWidth: true
                    kind: "secondary"
                    text: qsTr("إلغاء")
                    onClicked: confirmDeleteDialog.close()
                }

                AppButton {
                    Layout.fillWidth: true
                    kind: "danger"
                    text: qsTr("حذف")
                    onClicked: {
                        backend.deleteOccasion(confirmDeleteDialog.occasionId)
                        confirmDeleteDialog.close()
                    }
                }
            }
        }
    }
}
