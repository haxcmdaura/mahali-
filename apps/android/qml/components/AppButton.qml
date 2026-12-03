import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import "../theme"

// Material 3 action button. kind is primary, secondary, tonal, danger or ghost.
// Set pill: true for the fully rounded checkout actions.
Button {
    id: root

    property string kind: "primary"
    property bool pill: false

    implicitHeight: Math.max(Theme.touchTarget, contentItem.implicitHeight + 20)
    implicitWidth: Math.max(88, contentItem.implicitWidth + Theme.spacingLarge)
    leftPadding: Theme.spacingMedium
    rightPadding: Theme.spacingMedium
    topPadding: Theme.spacingSmall
    bottomPadding: Theme.spacingSmall
    font.pixelSize: Theme.fontLabelLarge
    font.weight: Theme.weightMedium
    font.letterSpacing: 0.1
    scale: pressed ? 0.965 : 1.0

    Behavior on scale {
        NumberAnimation {
            duration: 90
            easing.type: Easing.OutQuad
        }
    }

    background: Rectangle {
        radius: root.pill ? height / 2 : Theme.radiusMedium
        color: {
            if (!root.enabled)
                return Theme.dark ? "#263244" : "#E7ECF4"
            if (root.kind === "secondary")
                return "transparent"
            if (root.kind === "tonal")
                return Theme.secondaryContainer
            if (root.kind === "danger")
                return Theme.error
            if (root.kind === "ghost")
                return "transparent"
            return Theme.primary
        }
        border.width: root.kind === "secondary" || root.kind === "ghost" ? 1 : 0
        border.color: root.kind === "secondary"
                      ? Theme.outline
                      : (root.kind === "ghost" ? "transparent" : "transparent")
        Behavior on color { ColorAnimation { duration: Theme.animationFast } }
    }

    contentItem: Text {
        text: root.text
        font: root.font
        color: {
            if (!root.enabled)
                return Theme.textMuted
            if (root.kind === "secondary" || root.kind === "ghost")
                return Theme.primary
            if (root.kind === "tonal")
                return Theme.onSecondaryContainer
            return Theme.onPrimary
        }
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
