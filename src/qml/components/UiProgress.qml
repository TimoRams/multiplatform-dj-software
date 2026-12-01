import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

Controls.ProgressBar {
    id: progress
    property color accent: UiTheme.blue
    implicitWidth: UiTheme.px(120)
    implicitHeight: UiTheme.px(7)
    background: Rectangle {
        radius: height / 2
        color: UiTheme.controlHover
    }
    contentItem: Item {
        Rectangle {
            width: parent.width * progress.visualPosition
            height: parent.height
            radius: Math.min(width, height) / 2
            color: progress.enabled ? progress.accent : UiTheme.textMuted
        }
    }
}
