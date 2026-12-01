import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

Controls.ScrollBar {
    id: bar
    padding: 2
    implicitWidth: UiTheme.px(10)
    implicitHeight: UiTheme.px(10)
    minimumSize: Math.min(1, 16 / Math.max(1, orientation === Qt.Vertical ? height : width))
    hoverEnabled: true

    contentItem: Rectangle {
        radius: Math.min(width, height) / 2
        color: bar.pressed ? UiTheme.textMuted : bar.hovered ? UiTheme.borderHover : UiTheme.borderStrong
        visible: bar.size < 1
    }
    background: null
}
