import QtQuick 2.0
import Sailfish.Silica 1.0

Page {
    allowedOrientations: Orientation.All

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: col.height

        Column {
            id: col
            width: parent.width

            PageHeader { title: qsTr("Settings") }

            Slider {
                width: parent.width
                label: qsTr("Picture quality")
                minimumValue: 0
                maximumValue: 9
                stepSize: 1
                value: vnc.quality
                valueText: value <= 2 ? qsTr("Low (fast)") : value <= 6 ? qsTr("Medium") : qsTr("High")
                onDownChanged: {
                    if (down)
                        return
                    vnc.quality = value
                    storage.setValue("quality", value)
                }
            }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeExtraSmall
                color: Theme.secondaryHighlightColor
                text: qsTr("JPEG quality for servers that use Tight encoding, such as TightVNC. "
                           + "Lower is faster on slow networks.")
            }

            SectionHeader { text: qsTr("Using the remote screen") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.highlightColor
                textFormat: Text.StyledText
                text: qsTr("<b>Tap</b> to click, tap twice to double-click.<br>"
                           + "<b>Long press</b> to right-click.<br>"
                           + "<b>Drag</b> to move around, <b>pinch</b> to zoom.<br>"
                           + "Turn on <b>mouse mode</b> in the toolbar to drag with the mouse button held, "
                           + "for example to select text or move windows.<br>"
                           + "Use the arrow buttons to scroll, and the keyboard button to type.")
            }
        }
    }
}
