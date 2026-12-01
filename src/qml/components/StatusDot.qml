import QtQuick
import DJSoftware

Rectangle {
    id: root
    property string description: ""
    property color ink: UiTheme.textMuted
    implicitWidth: UiTheme.px(7)
    implicitHeight: implicitWidth
    width: implicitWidth
    height: implicitHeight
    radius: width / 2
    color: ink
    Accessible.role: Accessible.StaticText
    Accessible.name: description
}
