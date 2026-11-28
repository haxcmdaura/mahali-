import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The single place the phone learns where the PC is and who it is. Every value
// is written through to SQLite by the backend as it is edited, so coming back
// to this page (or restarting the app) shows exactly what was entered.
Page {
    id: root

    property bool showKey: false
    property bool lastTestOk: false

    readonly property string deviceIdText: backend.deviceId.length > 0
                                            ? backend.deviceId : "—"
    readonly property string lastErrorText: backend.lastError.length > 0
                                            ? backend.lastError : "—"

    header: ToolBar {
        Label {
            anchors.fill: parent
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            verticalAlignment: Text.AlignVCenter
            text: qsTr("Réglages")
            font.bold: true
            font.pixelSize: 20
            elide: Text.ElideRight
        }
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        Item {
            width: scroll.availableWidth
            implicitHeight: content.implicitHeight + 32

            ColumnLayout {
                id: content
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 16
                spacing: 10

                Label {
                    Layout.fillWidth: true
                    text: qsTr("الاتصال")
                    font.bold: true
                    font.pixelSize: 16
                    color: Material.accent
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("URL الخادم")
                }

                TextField {
                    id: urlField
                    objectName: "urlField"
                    Layout.fillWidth: true
                    Layout.minimumHeight: 48
                    placeholderText: "http://192.168.1.5:8080"
                    text: backend.serverUrl
                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText
                    onEditingFinished: backend.serverUrl = text
                    onAccepted: backend.serverUrl = text
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("مفتاح المزامنة")
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    TextField {
                        id: keyField
                        objectName: "keyField"
                        Layout.fillWidth: true
                        Layout.minimumHeight: 48
                        placeholderText: qsTr("Clé de synchronisation")
                        echoMode: root.showKey ? TextInput.Normal : TextInput.Password
                        text: backend.syncKey
                        inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                        onTextEdited: backend.syncKey = text
                        onEditingFinished: backend.syncKey = text
                    }

                    Button {
                        implicitWidth: 84
                        implicitHeight: 48
                        checkable: true
                        text: checked ? qsTr("إخفاء") : qsTr("إظهار")
                        onClicked: root.showKey = checked
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("اسم الجهاز")
                }

                TextField {
                    id: deviceNameField
                    objectName: "deviceNameField"
                    Layout.fillWidth: true
                    Layout.minimumHeight: 48
                    placeholderText: qsTr("Android")
                    text: backend.deviceName
                    onEditingFinished: backend.deviceName = text
                    onAccepted: backend.deviceName = text
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 4
                    spacing: 12

                    Button {
                        Layout.fillWidth: true
                        Layout.minimumHeight: 52
                        text: backend.connectionTesting
                              ? qsTr("جارٍ الاختبار…")
                              : qsTr("اختبار الاتصال")
                        enabled: !backend.connectionTesting
                                 && backend.serverUrl.length > 0
                        onClicked: backend.testConnection()
                    }

                    Button {
                        Layout.fillWidth: true
                        Layout.minimumHeight: 52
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
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    visible: text.length > 0
                    text: backend.lastConnectionTest
                    color: root.lastTestOk ? "#15803d" : "#b91c1c"
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.topMargin: 8
                    Layout.bottomMargin: 8
                    height: 1
                    color: "#e0e0e0"
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("المعلومات")
                    font.bold: true
                    font.pixelSize: 16
                    color: Material.accent
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("الإصدار: %1").arg(backend.appVersion)
                    elide: Text.ElideRight
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("الجهاز: %1").arg(root.deviceIdText)
                    elide: Text.ElideRight
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("في الانتظار: %1 بيع").arg(backend.pendingCount)
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("آخر خطأ: %1").arg(root.lastErrorText)
                    color: backend.lastError.length > 0 ? "#b91c1c" : "#555555"
                }

                Item {
                    Layout.fillWidth: true
                    height: 8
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
