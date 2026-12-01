import QtQuick
import DJSoftware

Rectangle {
    id: frame
    property bool focused: false
    property bool invalid: false
    radius: UiTheme.controlRadius
    border.color: focused ? UiTheme.focus : UiTheme.borderSubtle

    Rectangle {
        anchors.fill: parent
        anchors.margins: -UiTheme.focusHaloWidth
        visible: frame.focused
        radius: frame.radius + UiTheme.focusHaloWidth
        color: "transparent"
        border.width: UiTheme.focusHaloWidth
        border.color: frame.invalid
            ? Qt.rgba(UiTheme.error.r, UiTheme.error.g, UiTheme.error.b, 0.32) : UiTheme.focusHalo
    }
}
