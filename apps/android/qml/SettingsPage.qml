import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtCore
import "components"
import "theme"

// The single place the phone learns where the PC is and who it is. Every value
// is written through to SQLite by the backend as it is edited, so coming back
// to this page (or restarting the app) shows exactly what was entered.
Page {
    id: root

    property bool showKey: false
    property bool lastTestOk: false

    Settings {
        id: themeSettings
        property bool darkMode: false
    }

    Component.onCompleted: Theme.dark = themeSettings.darkMode

    readonly property string deviceIdText: backend.deviceId.length > 0
                                            ? backend.deviceId : "—"
    readonly property string lastErrorText: backend.lastError.length > 0
                                            ? backend.lastError : "—"

    background: Rectangle { color: Theme.background }

    header: ToolBar {
        background: Rectangle { color: Theme.surface }

        Label {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingMedium
            anchors.rightMargin: Theme.spacingMedium
            verticalAlignment: Text.AlignVCenter
            text: qsTr("Réglages")
            font.bold: true
            font.pixelSize: Theme.fontTitle
            color: Theme.text
            elide: Text.ElideRight
        }
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        clip: true

        Item {
            width: scroll.availableWidth
            implicitHeight: content.implicitHeight + Theme.spacingLarge

            ColumnLayout {
                id: content
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.spacingMedium
                spacing: Theme.spacingMedium

                Label {
                    Layout.fillWidth: true
                    text: qsTr("الاتصال")
                    font.bold: true
                    font.pixelSize: Theme.fontSubtitle
                    color: Theme.primary
                }

                AppCard {
                    Layout.fillWidth: true

                    AppTextField {
                        id: urlField
                        objectName: "urlField"
                        Layout.fillWidth: true
                        label: qsTr("URL du serveur")
                        text: backend.serverUrl
                        inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText
                        onEditingFinished: backend.serverUrl = text
                        onAccepted: backend.serverUrl = text
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingSmall

                        AppTextField {
                            id: keyField
                            objectName: "keyField"
                            Layout.fillWidth: true
                            label: qsTr("Clé de synchronisation")
                            echoMode: root.showKey ? TextInput.Normal : TextInput.Password
                            text: backend.syncKey
                            inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                            onTextEdited: backend.syncKey = text
                            onEditingFinished: backend.syncKey = text
                        }

                        AppButton {
                            kind: "secondary"
                            implicitWidth: 88
                            checkable: true
                            text: checked ? qsTr("إخفاء") : qsTr("إظهار")
                            onClicked: root.showKey = checked
                        }
                    }

                    AppTextField {
                        id: deviceNameField
                        objectName: "deviceNameField"
                        Layout.fillWidth: true
                        label: qsTr("Nom de l'appareil")
                        text: backend.deviceName
                        onEditingFinished: backend.deviceName = text
                        onAccepted: backend.deviceName = text
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: Theme.spacingSmall
                        spacing: Theme.spacingSmall
                        // Standalone mode leaves serverUrl empty, so the PC-only
                        // connection/sync actions disappear from Settings.
                        visible: backend.serverUrl.length > 0

                        AppButton {
                            Layout.fillWidth: true
                            kind: "secondary"
                            text: backend.connectionTesting
                                  ? qsTr("جارٍ الاختبار…")
                                  : qsTr("اختبار الاتصال")
                            enabled: !backend.connectionTesting
                                     && backend.serverUrl.length > 0
                            onClicked: backend.testConnection()
                        }

                        AppButton {
                            Layout.fillWidth: true
                            text: backend.syncing
                                  ? qsTr("جارٍ المزامنة…")
                                  : qsTr("مزامنة الآن")
                            enabled: !backend.syncing && !backend.connectionTesting
                            onClicked: backend.syncNow()
                        }
                    }

                    BusyIndicator {
                        Layout.alignment: Qt.AlignHCenter
                        running: backend.connectionTesting
                        visible: running
                    }

                    Label {
                        id: connectionStatus
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        visible: text.length > 0
                        text: backend.lastConnectionTest
                        color: root.lastTestOk ? Theme.success : Theme.error
                        font.pixelSize: Theme.fontBody

                        onTextChanged: statusFade.restart()

                        SequentialAnimation {
                            id: statusFade
                            NumberAnimation {
                                target: connectionStatus
                                property: "opacity"
                                from: 0.2
                                to: 1
                                duration: Theme.animationMedium
                            }
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.spacingSmall
                    text: qsTr("Apparence")
                    font.bold: true
                    font.pixelSize: Theme.fontSubtitle
                    color: Theme.primary
                }

                AppCard {
                    Layout.fillWidth: true

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingSmall

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Mode sombre")
                            font.pixelSize: Theme.fontBody
                            color: Theme.text
                        }

                        Switch {
                            checked: Theme.dark
                            onToggled: {
                                Theme.dark = checked
                                themeSettings.darkMode = checked
                            }
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.spacingSmall
                    text: qsTr("Imprimante Bluetooth")
                    font.bold: true
                    font.pixelSize: Theme.fontSubtitle
                    color: Theme.primary
                }

                AppCard {
                    Layout.fillWidth: true

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: backend.currentPrinterName.length > 0
                              ? qsTr("Imprimante : %1").arg(backend.currentPrinterName)
                              : qsTr("Aucune imprimante sélectionnée")
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                    }

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        visible: backend.printerStatus.length > 0
                        text: backend.printerStatus
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingSmall

                        AppButton {
                            Layout.fillWidth: true
                            kind: "secondary"
                            text: qsTr("Rechercher")
                            onClicked: backend.scanPrinters()
                        }

                        AppButton {
                            Layout.fillWidth: true
                            kind: "secondary"
                            text: qsTr("Déconnecter")
                            enabled: backend.printerConnected
                            onClicked: backend.disconnectPrinter()
                        }
                    }

                    ListView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(
                                                    backend.foundPrinters.length * 64,
                                                    240)
                        visible: backend.foundPrinters.length > 0
                        clip: true
                        model: backend.foundPrinters

                        delegate: Item {
                            width: ListView.view.width
                            height: 60

                            RowLayout {
                                anchors.fill: parent
                                spacing: Theme.spacingSmall

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2

                                    Label {
                                        Layout.fillWidth: true
                                        text: modelData.name || modelData.address
                                        font.bold: true
                                        font.pixelSize: Theme.fontBody
                                        color: Theme.text
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: modelData.address
                                        font.pixelSize: Theme.fontCaption
                                        color: Theme.textMuted
                                        elide: Text.ElideRight
                                    }
                                }

                                Label {
                                    text: qsTr("Connecter")
                                    color: Theme.primary
                                    font.bold: true
                                    font.pixelSize: Theme.fontCaption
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
                                onClicked: backend.connectToPrinter(modelData.address)
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: backend.foundPrinters.length === 0
                        wrapMode: Text.WordWrap
                        text: qsTr("Appuyez sur « Rechercher » pour trouver une imprimante.")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }
                }

                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.spacingSmall
                    text: qsTr("المعلومات")
                    font.bold: true
                    font.pixelSize: Theme.fontSubtitle
                    color: Theme.primary
                }

                AppCard {
                    Layout.fillWidth: true

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("الإصدار: %1").arg(backend.appVersion)
                        elide: Text.ElideRight
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                    }

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("الجهاز: %1").arg(root.deviceIdText)
                        elide: Text.ElideRight
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                    }

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("في الانتظار: %1 بيع").arg(backend.pendingCount)
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                    }

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("آخر خطأ: %1").arg(root.lastErrorText)
                        color: backend.lastError.length > 0 ? Theme.error : Theme.textMuted
                        font.pixelSize: Theme.fontBody
                    }
                }
            }
        }
    }

    Connections {
        target: backend

        function onConnectionTested(ok, message) {
            root.lastTestOk = ok
        }
    }
}
