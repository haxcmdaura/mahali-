import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtMultimedia
import "../theme"

// Full-screen camera overlay that feeds the QML VideoSink to the C++ ZXing
// decoder. The decoder emits backend.barcodeDetected(); this popup stops the
// camera and returns the text without any Java Intent wrapper.
Popup {
    id: root

    signal scanned(string text)

    parent: Overlay.overlay
    x: 0
    y: 0
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    modal: true
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: 0
    background: null

    property bool cameraAllowed: false
    property bool scanning: false
    property string cameraError: ""

    function openScanner() {
        root.cameraError = ""
        root.cameraAllowed = false
        root.scanning = false
        camera.active = false
        // Reattach the capture graph after a previous close detached it.
        captureSession.camera = camera
        captureSession.videoOutput = preview
        root.open()
    }

    function stopScanner() {
        root.scanning = false
        backend.stopBarcodeScan()
        camera.torchMode = Camera.TorchOff
        camera.active = false
        captureSession.camera = null
        captureSession.videoOutput = null
    }

    function startScanning() {
        if (!root.opened || !root.cameraAllowed || root.scanning) {
            return
        }
        if (!preview.videoSink) {
            return
        }
        root.scanning = true
        backend.startBarcodeScan(preview.videoSink)
    }

    onOpened: {
        root.cameraError = ""
        root.cameraAllowed = false
        root.scanning = false
        camera.active = false
        captureSession.camera = camera
        captureSession.videoOutput = preview
        backend.requestCameraPermission()
    }

    onClosed: {
        root.stopScanner()
    }

    contentItem: Item {
        Rectangle {
            anchors.fill: parent
            color: "#000000"
        }

        VideoOutput {
            id: preview
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectCrop
        }

        // Camera and CaptureSession must live inside the same content item as
        // VideoOutput. Declaring them as direct Popup children left the preview
        // surface black on Android even though frames were arriving.
        Camera {
            id: camera
            active: false
            focusMode: Camera.FocusModeAuto
            torchMode: Camera.TorchOff

            onErrorOccurred: function(error, message) {
                root.cameraError = message
                root.scanning = false
                camera.active = false
            }
        }

        CaptureSession {
            id: captureSession
            camera: camera
            videoOutput: preview
        }

        // Dim everything except the framing window; the laser line makes the
        // live scan area obvious even on a bright shop counter.
        Rectangle {
            anchors.fill: parent
            color: "#66000000"
        }

        Item {
            id: scanFrame
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.82, 340)
            height: width * 0.56
            clip: true

            Rectangle {
                anchors.fill: parent
                color: "transparent"
                radius: Theme.radiusLarge
                border.width: 3
                border.color: root.cameraError.length > 0 ? Theme.error : "#22C55E"
            }

            Rectangle {
                id: laser
                width: parent.width
                height: 2
                color: root.cameraError.length > 0 ? Theme.error : "#22C55E"
                property real travel: parent ? Math.max(0, parent.height - height) : 0

                SequentialAnimation on y {
                    running: root.opened
                    loops: Animation.Infinite
                    NumberAnimation {
                        from: 0
                        to: laser.travel
                        duration: 1500
                        easing.type: Easing.InOutQuad
                    }
                    NumberAnimation {
                        from: laser.travel
                        to: 0
                        duration: 1500
                        easing.type: Easing.InOutQuad
                    }
                }
            }
        }

        Label {
            anchors.top: parent.top
            anchors.topMargin: 76
            anchors.horizontalCenter: parent.horizontalCenter
            width: parent.width - Theme.spacingLarge * 2
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: qsTr("Placez le code-barres ou le QR code dans le cadre")
            color: "white"
            font.pixelSize: Theme.fontBody
            font.bold: true
        }

        Label {
            anchors.centerIn: parent
            width: parent.width - Theme.spacingLarge * 2
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: root.cameraError.length > 0
                  ? root.cameraError
                  : (root.cameraAllowed ? qsTr("Recherche du code…")
                                        : qsTr("Autorisation de la caméra requise"))
            color: root.cameraError.length > 0 ? "#FCA5A5" : "white"
            font.pixelSize: Theme.fontSubtitle
            visible: !root.scanning || root.cameraError.length > 0
        }

        AppButton {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.margins: Theme.spacingMedium
            kind: camera.torchMode === Camera.TorchOn ? "primary" : "secondary"
            text: ""
            implicitWidth: 46
            implicitHeight: 46
            pill: true
            Accessible.name: qsTr("Lampe")
            onClicked: camera.torchMode = camera.torchMode === Camera.TorchOn
                                                        ? Camera.TorchOff
                                                        : Camera.TorchOn

            M3Icon {
                anchors.centerIn: parent
                width: 20
                height: 20
                kind: "flash"
                color: camera.torchMode === Camera.TorchOn
                       ? Theme.onPrimary : Theme.primary
            }
        }

        AppButton {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacingMedium
            kind: "secondary"
            text: ""
            implicitWidth: 46
            implicitHeight: 46
            pill: true
            Accessible.name: qsTr("Fermer")
            onClicked: root.close()

            M3Icon {
                anchors.centerIn: parent
                width: 20
                height: 20
                kind: "close"
                color: Theme.onSurfaceVariant
            }
        }
    }

    // VideoOutput.videoSink can become available one frame after the camera
    // opens; retry briefly instead of requiring the user to close and reopen.
    Timer {
        interval: 250
        repeat: true
        running: root.opened && root.cameraAllowed && !root.scanning
        onTriggered: root.startScanning()
    }

    Connections {
        target: backend

        function onCameraPermissionGranted(granted) {
            root.cameraAllowed = granted
            if (!granted) {
                root.cameraError = qsTr("Permission caméra refusée")
                return
            }
            root.cameraError = ""
            if (root.opened && Qt.application.state === Qt.ApplicationActive) {
                camera.torchMode = Camera.TorchOn
                camera.active = true
                root.startScanning()
            }
        }

        function onBarcodeDetected(text) {
            if (!root.opened || !root.scanning || text.length === 0) {
                return
            }
            root.scanning = false
            backend.stopBarcodeScan()
            camera.active = false
            root.close()
            root.scanned(text)
        }
    }

    Connections {
        target: Qt.application

        function onStateChanged(state) {
            if (state === Qt.ApplicationActive && root.opened
                    && root.cameraAllowed && !camera.active) {
                camera.torchMode = Camera.TorchOn
                camera.active = true
                root.startScanning()
            } else if (state !== Qt.ApplicationActive) {
                camera.active = false
            }
        }
    }
}
