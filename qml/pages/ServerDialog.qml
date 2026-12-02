import QtQuick 2.0
import Sailfish.Silica 1.0

Dialog {
    id: dialog
    allowedOrientations: Orientation.All

    property var server: null   // null = new computer
    readonly property var parsed: vnc.parseAddress(addressField.text)

    canAccept: !!parsed.host

    onAccepted: {
        var s = {
            id: server ? server.id : "",
            name: nameField.text.trim(),
            host: parsed.host,
            port: parsed.port
        }
        if (rememberSwitch.checked && passwordField.text !== "")
            s.password = passwordField.text
        app.saveServer(s)
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: col.height + Theme.paddingLarge

        Column {
            id: col
            width: parent.width

            DialogHeader {
                title: server ? qsTr("Edit computer") : qsTr("Add computer")
                acceptText: qsTr("Save")
            }

            TextField {
                id: addressField
                width: parent.width
                label: qsTr("Address")
                placeholderText: qsTr("Address, e.g. 192.168.1.10 or vnc://pc:5901")
                text: server ? app.displayAddress(server) : ""
                inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                errorHighlight: text !== "" && !parsed.host
                description: parsed.host ? qsTr("Host %1, port %2").arg(parsed.host).arg(parsed.port)
                                         : qsTr("The default port is 5900")
                EnterKey.iconSource: "image://theme/icon-m-enter-next"
                EnterKey.onClicked: nameField.focus = true
                Component.onCompleted: if (!server) forceActiveFocus()
            }

            TextField {
                id: nameField
                width: parent.width
                label: qsTr("Name")
                placeholderText: qsTr("Name (optional)")
                text: server ? server.name : ""
                EnterKey.iconSource: "image://theme/icon-m-enter-next"
                EnterKey.onClicked: passwordField.focus = true
            }

            PasswordField {
                id: passwordField
                width: parent.width
                label: qsTr("VNC password")
                placeholderText: rememberSwitch.checked ? qsTr("VNC password") : qsTr("Asked when connecting")
                enabled: rememberSwitch.checked
                text: server && server.password ? server.password : ""
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: if (dialog.canAccept) dialog.accept()
            }

            TextSwitch {
                id: rememberSwitch
                text: qsTr("Save password")
                description: qsTr("Stored unencrypted in the app's settings on this phone. "
                                  + "If off, the password is asked every time.")
                checked: !server || !!server.password
            }
        }
        VerticalScrollDecorator {}
    }
}
