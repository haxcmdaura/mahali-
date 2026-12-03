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

    property int currentPage: 0
    readonly property int settingsPage: 7
    readonly property var pageNames: [
        qsTr("Vente"), qsTr("Produits"), qsTr("Clients"), qsTr("Factures"),
        qsTr("Achats"), qsTr("Occasions"), qsTr("Réceptions"), qsTr("Réglages")
    ]

    Material.theme: Theme.dark ? Material.Dark : Material.Light
    Material.accent: Theme.primary
    Material.primary: Theme.primary
    Material.background: Theme.background
    Material.foreground: Theme.surfaceOn
    color: Theme.background

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        M3TopBar {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingSmall
            Layout.rightMargin: Theme.spacingSmall
            Layout.topMargin: Theme.spacingSmall
            Layout.bottomMargin: Theme.spacingSmall
            subtitle: window.pageNames[window.currentPage] || backend.deviceName
        }

        StackLayout {
            id: pages
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: window.currentPage

            PosPage {}

            ProductListPage {}

            CustomerListPage {}

            InvoicesPage {}

            PurchasesPage {}

            OccasionsPage {}

            SupplierInvoicePage {}

            SettingsPage {}
        }
    }

    // Page change: a short fade keeps the switch feeling intentional without
    // the cost (or jank) of a full page-slide animation on a busy till.
    SequentialAnimation {
        id: pageFade
        NumberAnimation {
            target: pages
            property: "opacity"
            from: 0.35
            to: 1.0
            duration: Theme.animationMedium
            easing.type: Easing.OutCubic
        }
    }

    Connections {
        target: pages
        function onCurrentIndexChanged() { pageFade.restart() }
    }

    footer: M3NavigationBar {
        id: navigation
        currentIndex: window.currentPage

        onSelected: function(index) {
            window.currentPage = index
        }

        onPlusClicked: plusMenu.open()
    }

    Popup {
        id: plusMenu
        parent: Overlay.overlay
        width: Math.min(window.width - Theme.spacingLarge, 420)
        height: 4 * 62 + Theme.spacingMedium * 2 + 36
        x: Math.round((window.width - width) / 2)
        y: window.height - height - 88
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
            spacing: Theme.spacingTiny

            Text {
                Layout.fillWidth: true
                Layout.bottomMargin: Theme.spacingSmall
                text: qsTr("Plus d'outils")
                color: Theme.textMuted
                font.pixelSize: Theme.fontLabelLarge
                font.weight: Theme.weightBold
            }

            Repeater {
                model: [
                    { glyph: "bag", label: qsTr("Achats"), page: 4 },
                    { glyph: "sparkle", label: qsTr("Occasions"), page: 5 },
                    { glyph: "camera", label: qsTr("Réceptions"), page: 6 },
                    { glyph: "settings", label: qsTr("Réglages"), page: 7 }
                ]

                ItemDelegate {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 54
                    padding: Theme.spacingSmall

                    onClicked: {
                        window.currentPage = modelData.page
                        plusMenu.close()
                    }

                    contentItem: RowLayout {
                        spacing: Theme.spacingMedium

                        Rectangle {
                            Layout.preferredWidth: 40
                            Layout.preferredHeight: 40
                            radius: Theme.radiusMedium
                            color: Theme.surfaceContainerHigh

                            M3Icon {
                                anchors.centerIn: parent
                                width: 20
                                height: 20
                                kind: modelData.glyph
                                color: Theme.surfaceVariantOn
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: modelData.label
                            color: Theme.surfaceOn
                            font.pixelSize: Theme.fontBodyLarge
                            font.weight: Theme.weightMedium
                        }

                        Text {
                            text: "›"
                            color: Theme.textMuted
                            font.pixelSize: 22
                        }
                    }
                }
            }
        }
    }

    // First-run gate. It sits in the window overlay, not in the StackLayout, so
    // the navigation bar is covered until the owner chooses PC sync or standalone.
    WelcomePage {
        id: welcomePage
        parent: Overlay.overlay
        anchors.fill: parent
        visible: !backend.isSetupCompleted
        z: 1000

        onChoosePc: {
            window.currentPage = window.settingsPage
            backend.completeSetup(false)
        }

        onChooseStandalone: backend.completeSetup(true)
    }
}
