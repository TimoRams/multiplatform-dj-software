import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

Controls.Switch {
    id: control
    property bool indicatorTrailing: false
    readonly property bool indicatorOnRight: mirrored !== indicatorTrailing
    spacing: UiTheme.space3
    padding: UiTheme.space2
    implicitHeight: Math.max(UiTheme.controlHeightNormal, contentItem.implicitHeight + 2 * padding)

    indicator: Rectangle {
        implicitWidth: UiTheme.px(32)
        implicitHeight: UiTheme.controlIcon
        radius: height / 2
        x: control.indicatorOnRight ? control.width - width - control.rightPadding : control.leftPadding
        y: Math.round((control.height - height) / 2)
        color: !control.enabled ? UiTheme.controlDisabled : control.checked ? UiTheme.blue
             : control.hovered ? UiTheme.borderStrong : UiTheme.controlHover
        border.color: control.visualFocus ? UiTheme.focus
                      : control.checked ? UiTheme.blue : UiTheme.borderStrong
        Rectangle {
            y: 2
            radius: height / 2
            width: height
            height: parent.height - 4
            x: Math.round(2 + control.visualPosition * (parent.width - width - 4))
            color: !control.enabled ? UiTheme.textMuted
                : control.checked ? UiTheme.background : UiTheme.textSecondary
        }
    }

    contentItem: Text {
        text: control.text
        font.family: UiTheme.uiFontFamily
        font.pixelSize: UiTheme.fontBody
        color: control.enabled ? UiTheme.textPrimary : UiTheme.textMuted
        leftPadding: control.indicatorOnRight ? 0 : control.indicator.width + control.spacing
        rightPadding: control.indicatorOnRight ? control.indicator.width + control.spacing : 0
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
