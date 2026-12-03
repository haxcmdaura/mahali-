import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

// Full-screen form so the Android keyboard does not squeeze the fields. The
// opening balance is the debt carried in when the account was opened, not the
// live balance (which also includes every credit sale and payment).
Dialog {
    id: root

    signal saved()

    property var initialCustomer: ({})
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

    function money(cents) {
        return (Number(cents || 0) / 100).toFixed(2)
    }

    function centsFrom(text) {
        var cleaned = text.trim().replace(/\s/g, "").replace(",", ".")
        if (cleaned.length === 0) {
            return 0
        }
        var value = Number(cleaned)
        if (!isFinite(value)) {
            return null
        }
        return Math.round(value * 100)
    }

    function populate(customer) {
        nameField.text = customer.name || ""
        phoneField.text = customer.phone || ""
        balanceField.text = customer.openingBalanceCents !== undefined
                             ? money(customer.openingBalanceCents) : "0.00"
        errorLabel.text = ""
    }

    function openNew() {
        initialCustomer = ({})
        editing = false
        populate({})
        open()
    }

    function openFor(customer) {
        initialCustomer = customer || ({})
        editing = customer !== undefined && customer !== null
                  && customer.id !== undefined
        populate(initialCustomer)
        open()
    }

    function saveCustomer() {
        var name = nameField.text.trim()
        if (name.length === 0) {
            errorLabel.text = qsTr("Le nom du client est obligatoire.")
            return
        }
        var opening = centsFrom(balanceField.text)
        if (opening === null) {
            errorLabel.text = qsTr("Solde initial invalide.")
            return
        }

        var payload = {
            id: root.editing ? (root.initialCustomer.id || 0) : 0,
            name: name,
            phone: phoneField.text.trim(),
            openingBalanceCents: opening,
            active: root.editing && root.initialCustomer.active === false
                    ? false : true
        }
        if (!backend.saveCustomer(payload)) {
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
                text: root.editing ? qsTr("Modifier le client")
                                   : qsTr("Nouveau client")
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
                spacing: Theme.spacingMedium

                AppTextField {
                    id: nameField
                    Layout.fillWidth: true
                    label: qsTr("Nom du client")
                }

                AppTextField {
                    id: phoneField
                    Layout.fillWidth: true
                    label: qsTr("Téléphone (optionnel)")
                    inputMethodHints: Qt.ImhDialableCharactersOnly
                }

                AppTextField {
                    id: balanceField
                    Layout.fillWidth: true
                    label: qsTr("Solde initial (optionnel)")
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Le solde initial est ce que le client devait déjà. Les ventes à crédit et les paiements s'ajoutent ensuite.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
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
                    onClicked: root.saveCustomer()
                }
            }
        }
    }
}
