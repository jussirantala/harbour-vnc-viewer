import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.vncviewer 1.0
import "pages"

ApplicationWindow {
    id: app

    // saved computers: [{ id, name, host, port, password? }]
    property var servers: []
    property var current: null   // the computer of the open session

    function loadServers() {
        try {
            servers = JSON.parse(storage.value("servers", "[]"))
        } catch (e) {
            servers = []
        }
    }

    function saveServer(server) {
        var list = servers.slice()
        if (!server.id)
            server.id = String(Date.now())
        var i = indexOf(server.id)
        if (i >= 0)
            list[i] = server
        else
            list.push(server)
        servers = list
        storage.setValue("servers", JSON.stringify(list))
        return server
    }

    function removeServer(id) {
        servers = servers.filter(function(s) { return s.id !== id })
        storage.setValue("servers", JSON.stringify(servers))
    }

    function indexOf(id) {
        for (var i = 0; i < servers.length; ++i)
            if (servers[i].id === id)
                return i
        return -1
    }

    function displayAddress(s) {
        // IPv6 hosts need brackets so the address parses back to the same host and port
        var h = s.host.indexOf(":") >= 0 ? "[" + s.host + "]" : s.host
        if (s.port === 5900)
            return h
        // "host:N" with N below 100 means display N, so a real low port needs "::"
        return h + (s.port < 100 && h === s.host ? "::" : ":") + s.port
    }

    RfbClient {
        id: vnc
        quality: parseInt(storage.value("quality", 6))
        // stop asking for screen updates in the background; the cover keeps the last frame
        paused: Qt.application.state !== Qt.ApplicationActive
        onServerClipboard: Clipboard.text = text
    }

    Component.onCompleted: loadServers()

    initialPage: Component { ServersPage {} }
    cover: Qt.resolvedUrl("cover/CoverPage.qml")
    allowedOrientations: defaultAllowedOrientations
}
