import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "components"
import "theme"

ApplicationWindow {
    id: window

    width: 400
    height: 720
    visible: true
    title: qsTr("Mahali")

    Material.theme: Theme.dark ? Material.Dark : Material.Light
    Material.accent: Theme.primary
    Material.primary: Theme.primary
    color: Theme.background

    StackLayout {
        anchors.fill: parent
        currentIndex: navigation.currentIndex

        PosPage {}

        ProductListPage {}

        CustomerListPage {}

        InvoicesPage {}

        PurchasesPage {}

        OccasionsPage {}

        SupplierInvoicePage {}

        SettingsPage {}
    }

    footer: TabBar {
        id: navigation
        currentIndex: 0
        Material.background: Theme.surface
        Material.foreground: Theme.text

        background: Rectangle {
            color: Theme.surface

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: Theme.divider
            }
        }

        TabButton {
            text: qsTr("Vente")
            font.pixelSize: Theme.fontCaption
            font.weight: checked ? Theme.weightBold : Theme.weightRegular
            Material.foreground: checked ? Theme.primary : Theme.textMuted
            leftPadding: 4
            rightPadding: 4
        }

        TabButton {
            text: qsTr("Produits")
            font.pixelSize: Theme.fontCaption
            font.weight: checked ? Theme.weightBold : Theme.weightRegular
            Material.foreground: checked ? Theme.primary : Theme.textMuted
            leftPadding: 4
            rightPadding: 4
        }

        TabButton {
            text: qsTr("Clients")
            font.pixelSize: Theme.fontCaption
            font.weight: checked ? Theme.weightBold : Theme.weightRegular
            Material.foreground: checked ? Theme.primary : Theme.textMuted
            leftPadding: 4
            rightPadding: 4
        }

        TabButton {
            text: qsTr("Factures")
            font.pixelSize: Theme.fontCaption
            font.weight: checked ? Theme.weightBold : Theme.weightRegular
            Material.foreground: checked ? Theme.primary : Theme.textMuted
            leftPadding: 4
            rightPadding: 4
        }

        TabButton {
            text: qsTr("Achats")
            font.pixelSize: Theme.fontCaption
            font.weight: checked ? Theme.weightBold : Theme.weightRegular
            Material.foreground: checked ? Theme.primary : Theme.textMuted
            leftPadding: 4
            rightPadding: 4
        }

        TabButton {
            text: qsTr("Occasions")
            font.pixelSize: Theme.fontCaption
            font.weight: checked ? Theme.weightBold : Theme.weightRegular
            Material.foreground: checked ? Theme.primary : Theme.textMuted
            leftPadding: 4
            rightPadding: 4
        }

        TabButton {
            text: qsTr("Réceptions")
            font.pixelSize: Theme.fontCaption
            font.weight: checked ? Theme.weightBold : Theme.weightRegular
            Material.foreground: checked ? Theme.primary : Theme.textMuted
            leftPadding: 4
            rightPadding: 4
        }

        TabButton {
            text: qsTr("Réglages")
            font.pixelSize: Theme.fontCaption
            font.weight: checked ? Theme.weightBold : Theme.weightRegular
            Material.foreground: checked ? Theme.primary : Theme.textMuted
            leftPadding: 4
            rightPadding: 4
        }
    }

    // First-run gate. It sits in the window overlay, not in the StackLayout, so
    // the tab bar is covered until the owner chooses PC sync or standalone.
    WelcomePage {
        id: welcomePage
        parent: Overlay.overlay
        anchors.fill: parent
        visible: !backend.isSetupCompleted
        z: 1000

        onChoosePc: {
            navigation.currentIndex = navigation.count - 1 // Réglages is last
            backend.completeSetup(false)
        }

        onChooseStandalone: backend.completeSetup(true)
    }
}
