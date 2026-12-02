import QtQuick 2.0
import Sailfish.Silica 1.0
import Nemo.KeepAlive 1.2
import harbour.vncfish 1.0
import "../components"

Page {
    id: page
    allowedOrientations: Orientation.All

    property var server
    property string password: server.password || ""
    property bool askPassword: !password
    property bool everConnected: false

    readonly property bool connected: vnc.state === RfbClient.Connected
    readonly property int fbW: Math.max(1, vnc.framebufferWidth)
    readonly property int fbH: Math.max(1, vnc.framebufferHeight)
    readonly property real fitZoom: Math.min(flick.width / fbW, flick.height / fbH)
    property real zoom: 1
    property bool mouseMode: false     // drag with the left button held
    property bool showKeys: false
    property int lastX: 0
    property int lastY: 0

    // latched modifiers (keysyms), applied to the next key, text or click
    property bool ctrl: false
    property bool alt: false
    property bool shift: false
    property bool win: false

    readonly property int kCtrl: 0xffe3
    readonly property int kAlt: 0xffe9
    readonly property int kShift: 0xffe1
    readonly property int kWin: 0xffeb

    // the remote screen needs horizontal swipes; leave via the close button while connected
    backNavigation: !connected
    showNavigationIndicator: !connected

    function start() {
        askPassword = false
        app.current = server
        vnc.connectToServer(server.host, server.port, password)
    }

    function takeMods() {
        var m = []
        if (ctrl) m.push(kCtrl)
        if (alt) m.push(kAlt)
        if (shift) m.push(kShift)
        if (win) m.push(kWin)
        ctrl = alt = shift = win = false
        return m
    }

    function key(sym) { vnc.tapKey(sym, takeMods()) }

    function click(x, y, button) {
        var m = takeMods()
        var i
        for (i = 0; i < m.length; ++i) vnc.keyEvent(m[i], true)
        vnc.click(x, y, button)
        for (i = m.length - 1; i >= 0; --i) vnc.keyEvent(m[i], false)
    }

    function fit() {
        zoom = fitZoom
        flick.contentX = 0
        flick.contentY = 0
    }

    // zoom keeping the screen point under (cx, cy) (content coordinates) in place
    function zoomAround(newZoom, cx, cy) {
        newZoom = Math.max(fitZoom * 0.5, Math.min(newZoom, 4))
        var fx = (cx - view.x) / zoom, fy = (cy - view.y) / zoom
        var vx = cx - flick.contentX, vy = cy - flick.contentY
        zoom = newZoom
        flick.contentX = Math.max(0, Math.min(view.x + fx * zoom - vx, flick.contentWidth - flick.width))
        flick.contentY = Math.max(0, Math.min(view.y + fy * zoom - vy, flick.contentHeight - flick.height))
    }

    Component.onCompleted: if (!askPassword) start()
    Component.onDestruction: {
        vnc.disconnectFromServer()
        app.current = null
    }

    Connections {
        target: vnc
        onStateChanged: {
            if (vnc.state === RfbClient.Connected) {
                everConnected = true
            } else if (vnc.state === RfbClient.Error && vnc.authFailed) {
                password = ""
                askPassword = true
            }
        }
        onFramebufferSizeChanged: fit()
    }
    onFitZoomChanged: if (zoom < fitZoom || Math.abs(zoom - fitZoom) < 0.02) zoom = fitZoom

    DisplayBlanking { preventBlanking: page.connected && Qt.application.active }

    // ---- remote screen ----
    SilicaFlickable {
        id: flick
        anchors { top: parent.top; left: parent.left; right: parent.right; bottom: toolbar.top }
        visible: connected
        clip: true
        interactive: !mouseMode
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: Math.max(width, fbW * zoom)
        contentHeight: Math.max(height, fbH * zoom)

        PinchArea {
            id: pinch
            width: flick.contentWidth
            height: flick.contentHeight
            property real startZoom: 1
            onPinchStarted: startZoom = page.zoom
            onPinchUpdated: page.zoomAround(startZoom * pinch.scale, pinch.center.x, pinch.center.y)
            onPinchFinished: flick.returnToBounds()

            VncView {
                id: view
                client: vnc
                x: Math.max(0, (flick.width - width) / 2)
                y: Math.max(0, (flick.height - height) / 2)
                width: fbW * zoom
                height: fbH * zoom

                MouseArea {
                    anchors.fill: parent
                    preventStealing: mouseMode
                    function fx(m) { return Math.floor(m.x / zoom) }
                    function fy(m) { return Math.floor(m.y / zoom) }

                    onClicked: if (!mouseMode) { lastX = fx(mouse); lastY = fy(mouse); page.click(lastX, lastY, 1) }
                    onDoubleClicked: if (!mouseMode) page.click(fx(mouse), fy(mouse), 1)
                    onPressAndHold: if (!mouseMode) { lastX = fx(mouse); lastY = fy(mouse); page.click(lastX, lastY, 4) }

                    onPressed: if (mouseMode) { lastX = fx(mouse); lastY = fy(mouse); vnc.pointerEvent(lastX, lastY, 1) }
                    onPositionChanged: if (mouseMode && pressed) { lastX = fx(mouse); lastY = fy(mouse); vnc.pointerEvent(lastX, lastY, 1) }
                    onReleased: if (mouseMode) vnc.pointerEvent(fx(mouse), fy(mouse), 0)
                    onCanceled: if (mouseMode) vnc.pointerEvent(lastX, lastY, 0)
                }
            }
        }
        HorizontalScrollDecorator {}
        VerticalScrollDecorator {}
    }

    // ---- keyboard: an invisible text input whose changes are forwarded as key presses ----
    TextInput {
        id: keyInput
        readonly property string sentinel: "  "
        property bool resetting: false
        x: 0; y: 0; width: 1; height: 1
        opacity: 0
        text: sentinel
        inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase | Qt.ImhSensitiveData
        EnterKey.iconSource: "image://theme/icon-m-enter"

        function reset() {
            resetting = true
            text = sentinel
            cursorPosition = sentinel.length
            resetting = false
        }
        onTextChanged: {
            if (resetting)
                return
            if (text.length < sentinel.length) {
                for (var i = text.length; i < sentinel.length; ++i)
                    page.key(0xff08) // BackSpace
            } else if (text.indexOf(sentinel) === 0) {
                vnc.sendText(text.substring(sentinel.length), page.takeMods())
            } else {
                vnc.sendText(text.replace(sentinel, ""), page.takeMods())
            }
            reset()
        }
        Keys.onReturnPressed: page.key(0xff0d)
        Keys.onEnterPressed: page.key(0xff0d)
        Keys.onPressed: {
            if (event.key === Qt.Key_Backspace && text === sentinel && cursorPosition === 0) {
                page.key(0xff08)
                event.accepted = true
            }
        }
    }

    // ---- toolbar ----
    Rectangle {
        id: toolbar
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: connected ? toolCol.height : 0
        visible: connected
        color: Theme.rgba(Theme.overlayBackgroundColor || "black", 0.85)

        Column {
            id: toolCol
            width: parent.width

            Flow {
                width: parent.width
                visible: showKeys
                KeyButton { text: "Esc"; onClicked: page.key(0xff1b) }
                KeyButton { text: "Tab"; onClicked: page.key(0xff09) }
                KeyButton { text: "Ctrl"; checked: page.ctrl; onClicked: page.ctrl = !page.ctrl }
                KeyButton { text: "Alt"; checked: page.alt; onClicked: page.alt = !page.alt }
                KeyButton { text: "Shift"; checked: page.shift; onClicked: page.shift = !page.shift }
                KeyButton { text: "Win"; checked: page.win; onClicked: page.win = !page.win; onPressAndHold: { page.win = false; vnc.tapKey(kWin) } }
                KeyButton { icon: "image://theme/icon-m-left"; onClicked: page.key(0xff51) }
                KeyButton { icon: "image://theme/icon-m-up"; onClicked: page.key(0xff52) }
                KeyButton { icon: "image://theme/icon-m-down"; onClicked: page.key(0xff54) }
                KeyButton { icon: "image://theme/icon-m-right"; onClicked: page.key(0xff53) }
                KeyButton { text: "Del"; onClicked: page.key(0xffff) }
                KeyButton { text: "Home"; onClicked: page.key(0xff50) }
                KeyButton { text: "End"; onClicked: page.key(0xff57) }
                KeyButton { text: "PgUp"; onClicked: page.key(0xff55) }
                KeyButton { text: "PgDn"; onClicked: page.key(0xff56) }
                Repeater {
                    model: 12
                    KeyButton { text: "F" + (index + 1); onClicked: page.key(0xffbe + index) }
                }
                KeyButton { text: "Ctrl+Alt+Del"; onClicked: vnc.tapKey(0xffff, [kCtrl, kAlt]) }
                KeyButton {
                    icon: "image://theme/icon-m-clipboard"
                    enabled: Clipboard.hasText
                    // put the phone's clipboard on the PC and paste it there
                    onClicked: { vnc.sendClipboard(Clipboard.text); vnc.tapKey(0x76, [kCtrl]) }
                }
            }

            Row {
                id: mainRow
                anchors.horizontalCenter: parent.horizontalCenter
                readonly property real bw: Math.min(Theme.itemSizeLarge, page.width / 7)
                KeyButton {
                    width: mainRow.bw; icon: "image://theme/icon-m-keyboard"
                    checked: keyInput.activeFocus
                    onClicked: {
                        if (keyInput.activeFocus) {
                            keyInput.focus = false
                            Qt.inputMethod.hide()
                        } else {
                            keyInput.forceActiveFocus()
                            Qt.inputMethod.show()
                        }
                    }
                }
                KeyButton {
                    width: mainRow.bw; text: showKeys ? "▾" : "Fn"
                    checked: showKeys || page.ctrl || page.alt || page.shift || page.win
                    onClicked: showKeys = !showKeys
                }
                KeyButton {
                    width: mainRow.bw; icon: "image://theme/icon-m-mouse"
                    checked: mouseMode
                    onClicked: mouseMode = !mouseMode
                }
                KeyButton {
                    id: scrollUp
                    width: mainRow.bw; icon: "image://theme/icon-m-up"
                    onClicked: vnc.scroll(lastX, lastY, -1)
                }
                KeyButton {
                    id: scrollDown
                    width: mainRow.bw; icon: "image://theme/icon-m-down"
                    onClicked: vnc.scroll(lastX, lastY, 1)
                }
                KeyButton {
                    width: mainRow.bw; text: Math.abs(zoom - fitZoom) < 0.02 ? "1:1" : qsTr("Fit")
                    onClicked: {
                        if (Math.abs(zoom - fitZoom) < 0.02)
                            zoomAround(1, flick.contentX + flick.width / 2, flick.contentY + flick.height / 2)
                        else
                            fit()
                    }
                }
                KeyButton {
                    width: mainRow.bw; icon: "image://theme/icon-m-close"
                    onClicked: pageStack.pop()
                }
            }
        }
    }

    // keep scrolling while an arrow is held
    Timer {
        interval: 120
        repeat: true
        running: scrollUp.down || scrollDown.down
        onTriggered: vnc.scroll(lastX, lastY, scrollUp.down ? -1 : 1)
    }

    // ---- status, errors, password ----
    SilicaFlickable {
        anchors.fill: parent
        visible: !connected
        contentHeight: statusCol.height

        Column {
            id: statusCol
            width: parent.width
            spacing: Theme.paddingLarge

            PageHeader {
                title: server.name || server.host
                description: app.displayAddress(server)
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Large
                running: !askPassword && (vnc.state === RfbClient.Connecting || vnc.state === RfbClient.Authenticating)
                visible: running
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: vnc.state === RfbClient.Error ? Theme.errorColor : Theme.highlightColor
                text: {
                    if (vnc.state === RfbClient.Error)
                        return vnc.errorString
                    if (askPassword)
                        return qsTr("Enter the VNC password")
                    if (vnc.state === RfbClient.Connecting)
                        return qsTr("Connecting…")
                    if (vnc.state === RfbClient.Authenticating)
                        return qsTr("Logging in…")
                    if (everConnected)
                        return qsTr("Disconnected")
                    return ""
                }
            }

            PasswordField {
                id: passwordField
                visible: askPassword
                width: parent.width
                label: qsTr("VNC password")
                placeholderText: qsTr("VNC password")
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: connectButton.clicked(null)
                Component.onCompleted: if (askPassword) forceActiveFocus()
                onVisibleChanged: if (visible) forceActiveFocus()
            }

            TextSwitch {
                id: rememberSwitch
                visible: askPassword
                text: qsTr("Save password")
                description: qsTr("Stored unencrypted in the app's settings on this phone")
            }

            Button {
                id: connectButton
                anchors.horizontalCenter: parent.horizontalCenter
                visible: askPassword || vnc.state === RfbClient.Error || vnc.state === RfbClient.Disconnected
                text: askPassword ? qsTr("Connect") : qsTr("Try again")
                onClicked: {
                    if (askPassword) {
                        password = passwordField.text
                        if (rememberSwitch.checked && password !== "") {
                            var s = JSON.parse(JSON.stringify(server))
                            s.password = password
                            server = app.saveServer(s)
                        }
                        passwordField.text = ""
                    }
                    start()
                }
            }
        }
    }
}
