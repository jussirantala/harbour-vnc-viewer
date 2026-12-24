import QtQuick 2.0
import Sailfish.Silica 1.0
import Nemo.KeepAlive 1.2
import QtFeedback 5.0
import harbour.vncviewer 1.0
import "../components"

Page {
    id: page
    allowedOrientations: Orientation.All

    property var server
    property string password: server.password || ""
    property bool askPassword: !password
    // false until this page has started a connection; vnc may still hold the previous page's error
    property bool attempted: false
    property bool everConnected: false

    readonly property bool connected: vnc.state === RfbClient.Connected
    readonly property int fbW: Math.max(1, vnc.framebufferWidth)
    readonly property int fbH: Math.max(1, vnc.framebufferHeight)
    readonly property real fitZoom: Math.min(flick.width / fbW, flick.height / fbH)
    property real zoom: 1
    // touchpad: one finger moves the cursor like a laptop touchpad, two fingers zoom and pan.
    // direct: tap where you touch, one finger pans.
    property bool touchpad: storage.value("touchMode", "touchpad") !== "direct"
    property real curX: 0   // cursor position in remote pixels (fractional while moving)
    property real curY: 0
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
        attempted = true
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

    function setTouchpad(on) {
        touchpad = on
        storage.setValue("touchMode", on ? "touchpad" : "direct")
    }

    // move the cursor by a finger movement (viewport pixels), with a little acceleration
    function moveCursor(dx, dy, buttons) {
        var d = Math.sqrt(dx * dx + dy * dy)
        var k = (d < 3 ? 0.6 : d > 20 ? 1.6 : 1) / zoom
        curX = Math.max(0, Math.min(fbW - 1, curX + dx * k))
        curY = Math.max(0, Math.min(fbH - 1, curY + dy * k))
        lastX = Math.floor(curX)
        lastY = Math.floor(curY)
        vnc.pointerEvent(lastX, lastY, buttons)
        followCursor()
    }

    // scroll the view so that the cursor stays visible when zoomed in
    function followCursor() {
        var m = Theme.itemSizeSmall
        var cx = view.x + curX * zoom, cy = view.y + curY * zoom
        var x = flick.contentX, y = flick.contentY
        if (cx < x + m) x = cx - m
        else if (cx > x + flick.width - m) x = cx - flick.width + m
        if (cy < y + m) y = cy - m
        else if (cy > y + flick.height - m) y = cy - flick.height + m
        flick.contentX = Math.max(0, Math.min(x, flick.contentWidth - flick.width))
        flick.contentY = Math.max(0, Math.min(y, flick.contentHeight - flick.height))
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
        onFramebufferSizeChanged: {
            fit()
            curX = fbW / 2; curY = fbH / 2
            lastX = Math.floor(curX); lastY = Math.floor(curY)
        }
    }
    onFitZoomChanged: if (zoom < fitZoom || Math.abs(zoom - fitZoom) < 0.02) zoom = fitZoom

    DisplayBlanking { preventBlanking: page.connected && Qt.application.active }

    // ---- remote screen ----
    SilicaFlickable {
        id: flick
        anchors { top: parent.top; left: parent.left; right: parent.right; bottom: toolbar.top }
        visible: connected
        clip: true
        interactive: !touchpad
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: Math.max(width, fbW * zoom)
        contentHeight: Math.max(height, fbH * zoom)

        PinchArea {
            id: pinch
            enabled: !touchpad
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

                // direct touch: tap where you touch
                MouseArea {
                    anchors.fill: parent
                    enabled: !touchpad
                    function fx(m) { return Math.floor(m.x / zoom) }
                    function fy(m) { return Math.floor(m.y / zoom) }
                    function at(m) { lastX = fx(m); lastY = fy(m); curX = lastX; curY = lastY }

                    onClicked: { at(mouse); page.click(lastX, lastY, 1) }
                    onDoubleClicked: page.click(fx(mouse), fy(mouse), 1)
                    onPressAndHold: { at(mouse); page.click(lastX, lastY, 4) }
                }

                // local cursor so movement shows at once (tip at curX, curY)
                Canvas {
                    id: cursor
                    visible: touchpad
                    width: Theme.iconSizeSmall * 0.8
                    height: width * 1.4
                    x: curX * zoom
                    y: curY * zoom
                    onPaint: {
                        var c = getContext("2d"), w = width, h = height
                        c.reset()
                        c.beginPath()
                        c.moveTo(1, 1); c.lineTo(1, h * 0.8); c.lineTo(w * 0.3, h * 0.6)
                        c.lineTo(w * 0.5, h - 1); c.lineTo(w * 0.65, h * 0.93); c.lineTo(w * 0.47, h * 0.56)
                        c.lineTo(w - 1, h * 0.55); c.closePath()
                        c.fillStyle = "white"; c.fill()
                        c.lineWidth = 1.5; c.strokeStyle = "black"; c.stroke()
                    }
                }
            }
        }
        HorizontalScrollDecorator {}
        VerticalScrollDecorator {}
    }

    // touchpad: covers the visible area; one finger moves the cursor, two fingers zoom and pan
    PinchArea {
        id: pad
        anchors.fill: flick
        enabled: touchpad && connected
        visible: enabled
        property real startZoom: 1
        property point prev

        onPinchStarted: { startZoom = page.zoom; prev = pinch.center }
        onPinchUpdated: {
            page.zoomAround(startZoom * pinch.scale, flick.contentX + pinch.center.x, flick.contentY + pinch.center.y)
            // pan with the fingers
            flick.contentX = Math.max(0, Math.min(flick.contentX - (pinch.center.x - prev.x), flick.contentWidth - flick.width))
            flick.contentY = Math.max(0, Math.min(flick.contentY - (pinch.center.y - prev.y), flick.contentHeight - flick.height))
            prev = pinch.center
        }

        MouseArea {
            id: padMouse
            anchors.fill: parent
            preventStealing: true
            property real px
            property real py
            property real travel
            property real holdTravel
            property bool held: false      // long press happened
            property bool dragging: false  // left button held down on the computer

            Timer {
                id: holdTimer
                interval: 450
                onTriggered: { padMouse.held = true; padMouse.holdTravel = padMouse.travel; buzz.play() }
            }

            onPressed: {
                px = mouse.x; py = mouse.y; travel = 0
                held = false; dragging = false
                holdTimer.restart()
            }
            onPositionChanged: {
                var dx = mouse.x - px, dy = mouse.y - py
                px = mouse.x; py = mouse.y
                travel += Math.abs(dx) + Math.abs(dy)
                if (!held && travel > Theme.startDragDistance / 2)
                    holdTimer.stop()
                if (held && !dragging && travel - holdTravel > Theme.startDragDistance / 2) {
                    dragging = true
                    vnc.pointerEvent(lastX, lastY, 1)
                }
                if (travel > Theme.startDragDistance / 2 || dragging)
                    page.moveCursor(dx, dy, dragging ? 1 : 0)
            }
            onReleased: {
                holdTimer.stop()
                if (dragging)
                    vnc.pointerEvent(lastX, lastY, 0)
                else if (held)
                    page.click(lastX, lastY, 4)           // long press: right click
                else if (travel <= Theme.startDragDistance / 2)
                    page.click(lastX, lastY, 1)           // tap: left click
                held = dragging = false
            }
            onCanceled: {
                holdTimer.stop()
                if (dragging)
                    vnc.pointerEvent(lastX, lastY, 0)
                held = dragging = false
            }
        }
    }

    ThemeEffect { id: buzz; effect: ThemeEffect.PressWeak }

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
                    checked: touchpad
                    onClicked: page.setTouchpad(!touchpad)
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
                color: attempted && vnc.state === RfbClient.Error ? Theme.errorColor : Theme.highlightColor
                text: {
                    if (attempted && vnc.state === RfbClient.Error)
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
                // a saved password that failed stays saved unless the user replaces it
                checked: !!server.password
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
