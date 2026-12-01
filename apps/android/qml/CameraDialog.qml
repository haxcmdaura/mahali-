import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtMultimedia

Dialog {
    id: root

    signal photoSaved(string uuid)

    property bool cameraAllowed: false
    property string cameraError: ""

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: Math.round((parent.height - height) / 2)
    width: Math.min(parent.width - 16, 560)
    height: Math.min(parent.height - 24, 760)
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    title: qsTr("Facture fournisseur")
    padding: 8

    function takePhoto() {
        if (!camera.active || !imageCapture.readyForCapture) {
            root.cameraError = qsTr("Caméra non prête")
            return
        }
        root.cameraError = ""
        var target = backend.supplierInvoiceCapturePath()
        if (!target) {
            root.cameraError = backend.lastError
            return
        }
        imageCapture.captureToFile(target)
    }

    onOpened: {
        root.cameraError = ""
        camera.active = false
        backend.requestCameraPermission()
    }

    onClosed: camera.active = false

    // Qt 6 captures through a CaptureSession that wires the camera, the still
    // capture and the preview together; Camera no longer owns imageCapture.
    CaptureSession {
        camera: Camera {
            id: camera
            active: false
            focusMode: Camera.FocusModeAuto

            onErrorOccurred: function(error, message) {
                root.cameraError = message
            }
        }

        imageCapture: ImageCapture {
            id: imageCapture
            // Do not assign fileFormat/quality here: Qt 6.5 exposes only
            // preview and readyForCapture on the QML type, and writing a
            // read-only property aborts at component creation. JPEG is the
            // default capture format.

            onImageSaved: function(requestId, path) {
                var uuid = backend.saveSupplierInvoicePhoto(path)
                if (uuid) {
                    root.photoSaved(uuid)
                    root.close()
                } else {
                    root.cameraError = backend.lastError
                }
            }

            onErrorOccurred: function(requestId, error, message) {
                root.cameraError = message
            }
        }

        videoOutput: preview
    }

    Connections {
        target: backend

        function onCameraPermissionGranted(granted) {
            root.cameraAllowed = granted
            if (granted) {
                root.cameraError = ""
                camera.active = root.visible
            } else {
                camera.active = false
                root.cameraError = qsTr("Permission caméra refusée")
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 8

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: "#111111"
            radius: 8
            clip: true

            VideoOutput {
                id: preview
                anchors.fill: parent
                fillMode: VideoOutput.PreserveAspectCrop
            }

            Label {
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: "white"
                text: root.cameraAllowed ? qsTr("Initialisation de la caméra…")
                                         : qsTr("Autorisation de la caméra requise")
                visible: !camera.active && root.cameraError.length === 0
            }

            Label {
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: "#ffb4b4"
                text: root.cameraError
                visible: root.cameraError.length > 0
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Button {
                Layout.fillWidth: true
                text: qsTr("Annuler")
                onClicked: root.close()
            }

            Button {
                Layout.fillWidth: true
                text: qsTr("Prendre une photo")
                highlighted: true
                enabled: camera.active && imageCapture.readyForCapture
                onClicked: root.takePhoto()
            }
        }
    }
}
