import QtQuick
import "../theme"

// Tiny line-icon set drawn with Canvas. Emoji glyphs are not guaranteed to
// exist in the Roboto fallback used by Qt for Android, so the app draws its
// own 24dp icons instead of relying on colour-emoji fonts.
Canvas {
    id: root

    property string kind: "cart"
    property color color: Theme.surfaceOn
    property real strokeWidth: 2

    width: 24
    height: 24

    onColorChanged: requestPaint()
    onKindChanged: requestPaint()
    onStrokeWidthChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()
    Component.onCompleted: requestPaint()

    function line(ctx, x1, y1, x2, y2) {
        ctx.moveTo(x1, y1)
        ctx.lineTo(x2, y2)
    }

    function circle(ctx, x, y, r) {
        ctx.moveTo(x + r, y)
        ctx.arc(x, y, r, 0, Math.PI * 2)
    }

    onPaint: {
        var ctx = getContext("2d")
        ctx.reset()
        ctx.scale(width / 24, height / 24)
        ctx.strokeStyle = root.color
        ctx.fillStyle = root.color
        ctx.lineWidth = root.strokeWidth
        ctx.lineCap = "round"
        ctx.lineJoin = "round"

        if (kind === "cart") {
            ctx.beginPath()
            line(ctx, 2.5, 4, 5.5, 4)
            line(ctx, 5.5, 4, 8.5, 15.5)
            line(ctx, 8.5, 15.5, 18.5, 15.5)
            line(ctx, 18.5, 15.5, 20.5, 7.5)
            line(ctx, 20.5, 7.5, 6.5, 7.5)
            ctx.stroke()
            ctx.beginPath()
            circle(ctx, 9.5, 19.5, 1.4)
            circle(ctx, 17.5, 19.5, 1.4)
            ctx.stroke()
        } else if (kind === "box") {
            ctx.beginPath()
            line(ctx, 4, 8, 20, 8)
            line(ctx, 4, 8, 4, 20)
            line(ctx, 20, 8, 20, 20)
            line(ctx, 4, 20, 20, 20)
            line(ctx, 8, 8, 12, 4)
            line(ctx, 12, 4, 16, 8)
            line(ctx, 12, 8, 12, 20)
            ctx.stroke()
        } else if (kind === "person") {
            ctx.beginPath()
            circle(ctx, 12, 8, 3.2)
            ctx.stroke()
            ctx.beginPath()
            ctx.moveTo(5, 20)
            ctx.bezierCurveTo(5, 15, 8, 13, 12, 13)
            ctx.bezierCurveTo(16, 13, 19, 15, 19, 20)
            ctx.stroke()
        } else if (kind === "receipt") {
            ctx.beginPath()
            ctx.moveTo(6, 3)
            ctx.lineTo(18, 3)
            ctx.lineTo(18, 20)
            ctx.lineTo(15, 18)
            ctx.lineTo(12, 20)
            ctx.lineTo(9, 18)
            ctx.lineTo(6, 20)
            ctx.closePath()
            ctx.stroke()
            ctx.beginPath()
            line(ctx, 9, 8, 15, 8)
            line(ctx, 9, 12, 15, 12)
            ctx.stroke()
        } else if (kind === "plus") {
            ctx.beginPath()
            line(ctx, 12, 5, 12, 19)
            line(ctx, 5, 12, 19, 12)
            ctx.stroke()
        } else if (kind === "camera") {
            ctx.beginPath()
            line(ctx, 8, 7, 9.5, 5)
            line(ctx, 9.5, 5, 14.5, 5)
            line(ctx, 14.5, 5, 16, 7)
            line(ctx, 3, 7, 21, 7)
            line(ctx, 3, 7, 3, 19)
            line(ctx, 21, 7, 21, 19)
            line(ctx, 3, 19, 21, 19)
            circle(ctx, 12, 13, 3.8)
            ctx.stroke()
        } else if (kind === "bag") {
            ctx.beginPath()
            line(ctx, 5, 8, 19, 8)
            line(ctx, 19, 8, 20, 20)
            line(ctx, 20, 20, 4, 20)
            line(ctx, 4, 20, 5, 8)
            ctx.stroke()
            ctx.beginPath()
            ctx.moveTo(9, 8)
            ctx.bezierCurveTo(9, 4, 15, 4, 15, 8)
            ctx.stroke()
        } else if (kind === "sparkle") {
            ctx.beginPath()
            ctx.moveTo(12, 2.5)
            ctx.lineTo(14.2, 9.8)
            ctx.lineTo(21.5, 12)
            ctx.lineTo(14.2, 14.2)
            ctx.lineTo(12, 21.5)
            ctx.lineTo(9.8, 14.2)
            ctx.lineTo(2.5, 12)
            ctx.lineTo(9.8, 9.8)
            ctx.closePath()
            ctx.stroke()
        } else if (kind === "settings") {
            ctx.beginPath()
            circle(ctx, 12, 12, 3.2)
            ctx.stroke()
            ctx.beginPath()
            for (var i = 0; i < 8; ++i) {
                var a = i * Math.PI / 4
                line(ctx, 12 + Math.cos(a) * 5.2, 12 + Math.sin(a) * 5.2,
                     12 + Math.cos(a) * 8, 12 + Math.sin(a) * 8)
            }
            ctx.stroke()
        } else if (kind === "flash") {
            ctx.beginPath()
            ctx.moveTo(13, 2)
            ctx.lineTo(6, 13)
            ctx.lineTo(11, 13)
            ctx.lineTo(9, 22)
            ctx.lineTo(18, 10)
            ctx.lineTo(13, 10)
            ctx.closePath()
            ctx.stroke()
        } else if (kind === "warning") {
            ctx.beginPath()
            ctx.moveTo(12, 3)
            ctx.lineTo(21, 20)
            ctx.lineTo(3, 20)
            ctx.closePath()
            ctx.stroke()
            ctx.beginPath()
            line(ctx, 12, 9, 12, 14)
            circle(ctx, 12, 17, 0.8)
            ctx.stroke()
        } else if (kind === "cloud") {
            ctx.beginPath()
            ctx.moveTo(7, 18)
            ctx.bezierCurveTo(4, 18, 3, 15, 5, 13)
            ctx.bezierCurveTo(4, 9, 8, 7, 11, 9)
            ctx.bezierCurveTo(13, 5, 19, 6, 19, 11)
            ctx.bezierCurveTo(22, 12, 22, 18, 18, 18)
            ctx.closePath()
            ctx.stroke()
        } else if (kind === "edit") {
            ctx.beginPath()
            line(ctx, 5, 19, 5, 15)
            line(ctx, 5, 15, 16, 4)
            line(ctx, 16, 4, 20, 8)
            line(ctx, 20, 8, 9, 19)
            line(ctx, 9, 19, 5, 19)
            ctx.stroke()
        } else if (kind === "close") {
            ctx.beginPath()
            line(ctx, 6, 6, 18, 18)
            line(ctx, 18, 6, 6, 18)
            ctx.stroke()
        } else if (kind === "minus") {
            ctx.beginPath()
            line(ctx, 5, 12, 19, 12)
            ctx.stroke()
        } else if (kind === "search") {
            ctx.beginPath()
            circle(ctx, 10.5, 10.5, 6)
            line(ctx, 15, 15, 20, 20)
            ctx.stroke()
        }
    }
}
