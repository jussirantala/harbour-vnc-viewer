import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.vncviewer 1.0

CoverBackground {
    readonly property bool connected: vnc.state === RfbClient.Connected

    // last frame of the remote screen (updates stop while the app is in the background)
    VncView {
        id: shot
        client: vnc
        visible: connected
        readonly property real s: Math.min(parent.width / Math.max(1, vnc.framebufferWidth),
                                           parent.height * 0.6 / Math.max(1, vnc.framebufferHeight))
        width: vnc.framebufferWidth * s
        height: vnc.framebufferHeight * s
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: Theme.paddingLarge }
    }

    Image {
        visible: !connected
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: Theme.paddingLarge * 2 }
        source: "/usr/share/icons/hicolor/128x128/apps/harbour-vnc-viewer.png"
        width: Theme.iconSizeLarge; height: width
    }

    Column {
        anchors {
            left: parent.left; right: parent.right; margins: Theme.paddingMedium
            bottom: parent.bottom; bottomMargin: Theme.itemSizeLarge
        }
        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            truncationMode: TruncationMode.Fade
            text: app.current ? (app.current.name || app.current.host) : qsTr("VNC Viewer")
        }
        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: Theme.fontSizeExtraSmall
            color: Theme.secondaryColor
            visible: !!app.current
            text: connected ? qsTr("Connected")
                : vnc.state === RfbClient.Error ? qsTr("Error")
                : vnc.state === RfbClient.Connecting || vnc.state === RfbClient.Authenticating ? qsTr("Connecting")
                : qsTr("Disconnected")
        }
    }

    CoverActionList {
        enabled: connected
        CoverAction {
            iconSource: "image://theme/icon-cover-refresh"
            onTriggered: vnc.refresh()
        }
    }
}
