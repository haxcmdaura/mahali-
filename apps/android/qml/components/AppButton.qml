import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import "../theme"

// Standard action button. kind is primary, secondary, danger or ghost.
Button {
    id: root

    property string kind: "primary"

    implicitHeight: Math.max(Theme.touchTarget, contentItem.implicitHeight + 16)
    implicitWidth: Math.max(96, contentItem.implicitWidth + Theme.spacingLarge)
    leftPadding: Theme.spacingMedium
    rightPadding: Theme.spacingMedium
    topPadding: Theme.spacingSmall
    bottomPadding: Theme.spacingSmall
    font.pixelSize: Theme.fontBody
    font.weight: Theme.weightMedium

    background: Rectangle {
        radius: Theme.radiusMedium
        color: {
            if (!root.enabled)
                return Theme.dark ? "#263244" : "#E5E7EB"
            if (root.kind === "secondary")
                return Theme.surface
            if (root.kind === "danger")
                return Theme.error
            if (root.kind === "ghost")
                return "transparent"
            return Theme.primary
        }
        border.width: root.kind === "secondary" ? 1 : 0
        border.color: root.kind === "secondary" ? Theme.border : "transparent"
    }

    contentItem: Text {
        text: root.text
        font: root.font
        color: {
            if (!root.enabled)
                return Theme.textMuted
            if (root.kind === "secondary" || root.kind === "ghost")
                return Theme.primary
            return Theme.onPrimary
        }
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
