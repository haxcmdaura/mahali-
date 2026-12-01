import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtMultimedia

// Full-screen camera surface for supplier invoices.
//
// This used to be a Dialog. On Android, a Dialog's transient window lifecycle
// left the native camera holding a resource that was not released reliably,
// which surfaced as "CameraDevice-JV-0: Device error received, code 3".
// A full-window Popup whose Camera is explicitly stopped on close/suspend keeps
// the camera tied to one visible surface and releases it predictably.
Popup {
    id: root

    signal photoSaved(string uuid)

    property bool cameraAllowed: false
    property bool capturing: false
    property string cameraError: ""

    parent: Overlay.overlay
    x: 0
    y: 0
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    padding: 0
    background: null

    function takePhoto() {
        if (root.capturing) {
            return
        }
        if (!camera.active || !imageCapture.readyForCapture) {
            root.cameraError = qsTr("Caméra non prête")
            return
        }

        var target = backend.supplierInvoiceCapturePath()
        if (!target) {
            root.cameraError = backend.lastError
            return
        }

        root.cameraError = ""
        root.capturing = true
        var requestId = imageCapture.captureToFile(target)
        if (requestId < 0) {
            root.capturing = false
            root.cameraError = qsTr("Échec de la capture")
        }
    }

    onOpened: {
        root.cameraError = ""
        root.capturing = false
        // Start from a known released state; permission decides whether the
        // camera may be activated.
        root.cameraAllowed = false
        camera.active = false
        backend.requestCameraPermission()
        // When permission is already granted the request answers synchronously;
        // otherwise the grant handler starts the camera when it is safe.
        camera.active = root.cameraAllowed
                        && Qt.application.state === Qt.ApplicationActive
    }

    // Critical on Android: never leave the native camera open behind a hidden
    // popup or a paused application.
    onClosed: {
        root.capturing = false
        camera.active = false
    }

    Component.onDestruction: {
        if (camera) {
            camera.active = false
        }
    }

    contentItem: Item {
        Rectangle {
            anchors.fill: parent
            color: "#111111"
        }

        VideoOutput {
            id: preview
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectCrop
        }

        // Camera, ImageCapture, CaptureSession and the preview are all children
        // of this popup's content item, so they share its lifetime.
        Camera {
            id: camera
            active: false
            focusMode: Camera.FocusModeAuto

            onErrorOccurred: function(error, message) {
                root.cameraError = message
                root.capturing = false
                // Release the device so a failed open is not retried while the
                // backend is in an error state.
                if (camera.active) {
                    camera.active = false
                }
            }
        }

        ImageCapture {
            id: imageCapture
            // Do not assign fileFormat/quality: Qt 6.5 exposes only preview
            // and readyForCapture on the QML type. JPEG is the default format.

            onImageSaved: function(requestId, path) {
                // A cancel can arrive while the camera is still writing.
                if (!root.capturing) {
                    return
                }

                var uuid = backend.saveSupplierInvoicePhoto(path)
                if (!uuid) {
                    root.capturing = false
                    root.cameraError = backend.lastError
                    return
                }

                root.capturing = false
                root.close()
                camera.active = false
                root.photoSaved(uuid)
            }

            onErrorOccurred: function(requestId, error, message) {
                root.capturing = false
                root.cameraError = message
            }
        }

        CaptureSession {
            camera: camera
            imageCapture: imageCapture
            videoOutput: preview
        }

        Label {
            anchors.top: parent.top
            anchors.topMargin: 24
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Facture fournisseur")
            color: "white"
            font.pixelSize: 18
            font.bold: true
        }

        Label {
            anchors.centerIn: parent
            width: parent.width - 48
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: "white"
            text: root.cameraAllowed ? qsTr("Initialisation de la caméra…")
                                     : qsTr("Autorisation de la caméra requise")
            visible: (!camera.active || !imageCapture.readyForCapture)
                     && root.cameraError.length === 0
        }

        Label {
            anchors.centerIn: parent
            width: parent.width - 48
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: "#ffb4b4"
            text: root.cameraError
            visible: root.cameraError.length > 0
        }

        RowLayout {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 16
            spacing: 8

            Button {
                Layout.fillWidth: true
                text: qsTr("Annuler")
                onClicked: root.close()
            }

            Button {
                Layout.fillWidth: true
                text: root.capturing ? qsTr("Enregistrement…")
                                     : qsTr("Prendre une photo")
                highlighted: true
                enabled: camera.active && imageCapture.readyForCapture
                         && !root.capturing
                onClicked: root.takePhoto()
            }
        }
    }

    Connections {
        target: backend

        function onCameraPermissionGranted(granted) {
            root.cameraAllowed = granted
            if (granted) {
                root.cameraError = ""
                if (root.opened && Qt.application.state === Qt.ApplicationActive) {
                    camera.active = true
                }
            } else {
                camera.active = false
                root.cameraError = qsTr("Permission caméra refusée")
            }
        }
    }

    // Android suspends the app for the permission prompt and whenever the
    // operator leaves the app. Stop the camera while inactive and bring it back
    // only if this popup is still open and permitted.
    Connections {
        target: Qt.application

        function onStateChanged(state) {
            if (state !== Qt.ApplicationActive) {
                camera.active = false
            } else if (root.opened && root.cameraAllowed
                       && root.cameraError.length === 0) {
                camera.active = true
            }
        }
    }
}
