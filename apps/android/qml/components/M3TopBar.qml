import QtQuick
import QtQuick.Layouts
import "../theme"

// Floating app bar: brand mark, shop/device identity and the live sync state.
// It sits above the page stack rather than inside each page so the header is
// always in the same place, the way Square/Shopify POS keep identity fixed.
Rectangle {
    id: root

    property string title: qsTr("Mahali")
    property string subtitle: backend.deviceName || qsTr("Caisse mobile")

    implicitHeight: 56
    radius: Theme.radiusExtraLarge
    color: Theme.surface
    border.width: 1
    border.color: Theme.cardBorder

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.spacingSmall
        anchors.rightMargin: Theme.spacingMedium
        spacing: Theme.spacingSmall

        Rectangle {
            Layout.preferredWidth: 40
            Layout.preferredHeight: 40
            radius: Theme.radiusLarge
            color: Theme.primaryContainer

            Image {
                anchors.fill: parent
                anchors.margins: 5
                source: "../logo.jpg"
                fillMode: Image.PreserveAspectFit
                asynchronous: true
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 0

            Text {
                Layout.fillWidth: true
                text: root.title
                color: Theme.surfaceOn
                font.pixelSize: Theme.fontTitleSmall
                font.weight: Theme.weightBold
                elide: Text.ElideRight
            }

            Text {
                Layout.fillWidth: true
                text: root.subtitle
                color: Theme.textMuted
                font.pixelSize: Theme.fontLabelSmall
                elide: Text.ElideRight
            }
        }

        Rectangle {
            id: syncPill
            Layout.alignment: Qt.AlignVCenter
            implicitHeight: 26
            implicitWidth: syncRow.implicitWidth + Theme.spacingMedium
            radius: Theme.radiusPill
            color: {
                if (backend.serverUrl.length === 0)
                    return Theme.surfaceVariant
                if (backend.syncing)
                    return Theme.primaryContainer
                if (backend.pendingCount > 0)
                    return Theme.warningContainer
                return Theme.successContainer
            }

            RowLayout {
                id: syncRow
                anchors.centerIn: parent
                spacing: 6

                Rectangle {
                    id: syncDot
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    radius: 4
                    color: {
                        if (backend.serverUrl.length === 0)
                            return Theme.textMuted
                        if (backend.syncing)
                            return Theme.primary
                        if (backend.pendingCount > 0)
                            return Theme.warning
                        return Theme.success
                    }

                    SequentialAnimation on opacity {
                        running: backend.syncing
                        loops: Animation.Infinite
                        NumberAnimation { from: 1.0; to: 0.35; duration: 550 }
                        NumberAnimation { from: 0.35; to: 1.0; duration: 550 }
                        onStopped: syncDot.opacity = 1.0
                    }
                }

                Text {
                    text: {
                        if (backend.serverUrl.length === 0)
                            return qsTr("Local")
                        if (backend.syncing)
                            return qsTr("Sync…")
                        if (backend.pendingCount > 0)
                            return qsTr("%1 en attente").arg(backend.pendingCount)
                        return qsTr("En ligne")
                    }
                    color: {
                        if (backend.serverUrl.length === 0)
                            return Theme.textMuted
                        if (backend.syncing)
                            return Theme.primaryContainerOn
                        if (backend.pendingCount > 0)
                            return Theme.warningContainerOn
                        return Theme.successContainerOn
                    }
                    font.pixelSize: Theme.fontLabelSmall
                    font.weight: Theme.weightMedium
                }
            }
        }
    }
}
