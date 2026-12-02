import QtQuick 2.0
import Sailfish.Silica 1.0

// compact text or icon button for the key toolbar; `checked` shows a latched modifier
BackgroundItem {
    id: button
    property alias text: label.text
    property string icon: ""
    property bool checked: false

    width: Math.max(Theme.itemSizeSmall, (icon ? Theme.iconSizeMedium : label.implicitWidth) + 2 * Theme.paddingMedium)
    height: Theme.itemSizeSmall
    highlighted: down || checked

    Rectangle {
        anchors { fill: parent; margins: Theme.paddingSmall / 2 }
        radius: Theme.paddingSmall
        color: Theme.rgba(button.checked ? Theme.highlightBackgroundColor : Theme.primaryColor,
                          button.checked ? 0.4 : 0.08)
    }
    Label {
        id: label
        anchors.centerIn: parent
        visible: !button.icon
        font.pixelSize: Theme.fontSizeSmall
        color: button.highlighted ? Theme.highlightColor : Theme.primaryColor
    }
    Icon {
        anchors.centerIn: parent
        visible: !!button.icon
        source: button.icon
        highlighted: button.highlighted
    }
}
