import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtMultimedia
import "components"
import "theme"

// Full-screen camera surface for supplier invoices.
//
// This used to be a Dialog. On Android, a Dialog's transient window lifecycle
// left the native camera holding a resource that was not released reliably.
// A full-window Popup whose Camera is explicitly stopped on close keeps the
// camera tied to one visible surface and releases it predictably. Suspension
// is owned by the multimedia backend, which already stops/restarts the camera
// on Qt::ApplicationInactive/Active; QML only re-arms it after the permission
// prompt if the backend has not already done so.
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

    function finishCapture(uuid) {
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

    function takePhoto() {
        if (root.capturing) {
            return
        }
        if (!camera.active) {
            root.cameraError = qsTr("Caméra non prête")
            return
        }

        root.cameraError = ""
        root.capturing = true

        if (!backend.stillCaptureSafe) {
            // Qt 6.5.3 on Android aborts inside the still-capture AF callback
            // when the HAL omits CONTROL_AF_STATE. Grab the live preview frame
            // instead; this path writes the same JPEG and DB row.
            if (!preview.videoSink) {
                root.capturing = false
                root.cameraError = qsTr("Caméra non prête")
                return
            }
            finishCapture(backend.saveSupplierInvoiceFrame(preview.videoSink))
            return
        }

        if (!imageCapture.readyForCapture) {
            root.capturing = false
            root.cameraError = qsTr("Caméra non prête")
            return
        }

        var target = backend.supplierInvoiceCapturePath()
        if (!target) {
            root.capturing = false
            root.cameraError = backend.lastError
            return
        }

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
        // Reattach the objects detached by onClosed before starting the camera
        // again, so every open owns a fresh CaptureSession graph.
        captureSession.camera = camera
        captureSession.imageCapture = imageCapture
        backend.requestCameraPermission()
        // When permission is already granted the request answers synchronously;
        // otherwise the grant handler starts the camera when it is safe.
        camera.active = root.cameraAllowed
                        && Qt.application.state === Qt.ApplicationActive
    }

    // Critical on Android: never leave the native camera open behind a hidden
    // popup or a paused application. Stopping the Camera is not always enough
    // for Qt 6.5.3: its preview ImageReader can keep acquired images and abort
    // the process once maxImages is reached. Detaching the Camera and
    // ImageCapture from the CaptureSession drops those buffers too.
    onClosed: {
        root.capturing = false
        camera.active = false
        captureSession.camera = null
        captureSession.imageCapture = null
    }

    Component.onDestruction: {
        if (camera) {
            camera.active = false
        }
        if (captureSession) {
            captureSession.camera = null
            captureSession.imageCapture = null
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
                finishCapture(backend.saveSupplierInvoicePhoto(path))
            }

            onErrorOccurred: function(requestId, error, message) {
                root.capturing = false
                root.cameraError = message
            }
        }

        CaptureSession {
            id: captureSession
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
            visible: (!camera.active
                      || (backend.stillCaptureSafe && !imageCapture.readyForCapture))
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

            AppButton {
                Layout.fillWidth: true
                kind: "secondary"
                text: qsTr("Annuler")
                onClicked: root.close()
            }

            AppButton {
                Layout.fillWidth: true
                text: root.capturing ? qsTr("Enregistrement…")
                                     : qsTr("Prendre une photo")
                enabled: camera.active && !root.capturing
                         && (!backend.stillCaptureSafe
                             || imageCapture.readyForCapture)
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

    // The backend owns suspend/resume and already stops/restarts the camera.
    // This handler only covers the one gap it cannot know about: the first
    // camera permission prompt makes the app inactive, so the grant callback
    // cannot start the camera until the activity comes back. It never stops a
    // running camera here, which avoids the duplicate open/close cycles that
    // frustrated the camera HAL.
    Connections {
        target: Qt.application

        function onStateChanged(state) {
            if (state === Qt.ApplicationActive && root.opened
                    && root.cameraAllowed && !camera.active
                    && root.cameraError.length === 0) {
                camera.active = true
            }
        }
    }
}
