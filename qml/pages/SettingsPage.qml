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

            ComboBox {
                id: modeBox
                label: qsTr("Touch mode")
                currentIndex: storage.value("touchMode", "touchpad") === "direct" ? 1 : 0
                menu: ContextMenu {
                    MenuItem { text: qsTr("Touchpad") }
                    MenuItem { text: qsTr("Direct touch") }
                }
                onCurrentIndexChanged: storage.setValue("touchMode", currentIndex === 1 ? "direct" : "touchpad")
            }

            SectionHeader { text: qsTr("Using the remote screen") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.highlightColor
                textFormat: Text.StyledText
                text: qsTr("<b>Touchpad</b> (default): drag one finger to move the mouse pointer, "
                           + "tap to click, tap twice to double-click. <b>Long press</b> and release to right-click, "
                           + "or long press and then drag to hold the button down (select text, move windows). "
                           + "Use <b>two fingers</b> to zoom and move the view.<br><br>"
                           + "<b>Direct touch</b>: tap where you want to click, long press to right-click, "
                           + "drag to move the view, pinch to zoom.<br><br>"
                           + "The mouse button in the toolbar switches between the two. "
                           + "Use the arrow buttons to scroll, and the keyboard button to type.")
            }
        }
    }
}
