import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: window

    width: 400
    height: 720
    visible: true
    title: qsTr("Mahali")

    Material.theme: Material.Light
    Material.accent: Material.Blue

    StackLayout {
        anchors.fill: parent
        currentIndex: navigation.currentIndex

        PosPage {}

        ProductListPage {}

        InvoicesPage {}

        OccasionsPage {}

        SupplierInvoicePage {}

        SettingsPage {}
    }

    footer: TabBar {
        id: navigation
        currentIndex: 0

        TabButton {
            text: qsTr("Vente")
        }

        TabButton {
            text: qsTr("Produits")
        }

        TabButton {
            text: qsTr("Factures")
        }

        TabButton {
            text: qsTr("Occasions")
        }

        TabButton {
            text: qsTr("Achats")
        }

        TabButton {
            text: qsTr("Réglages")
        }
    }
}
