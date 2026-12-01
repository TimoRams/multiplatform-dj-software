import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

Controls.RadioButton {
    id: control
    spacing: UiTheme.space3
    padding: UiTheme.space2
    implicitHeight: Math.max(UiTheme.controlHeightNormal, contentItem.implicitHeight + 2 * padding)

    indicator: Rectangle {
        implicitWidth: UiTheme.iconNormal
        implicitHeight: width
        radius: width / 2
        x: control.mirrored ? control.width - width - control.rightPadding : control.leftPadding
        y: Math.round((control.height - height) / 2)
        color: UiTheme.controlFill("outline", control.enabled, control.checked,
                                    control.hovered, control.down, UiTheme.blue)
        border.color: control.visualFocus ? UiTheme.focus
                      : control.checked ? UiTheme.blue : UiTheme.borderStrong
        Rectangle {
            visible: control.checked
            anchors.centerIn: parent
            width: Math.round(parent.width / 2)
            height: width
            radius: width / 2
            color: control.enabled ? UiTheme.blue : UiTheme.textMuted
        }
    }

    contentItem: Text {
        text: control.text
        font.family: UiTheme.uiFontFamily
        font.pixelSize: UiTheme.fontBody
        color: control.enabled ? UiTheme.textPrimary : UiTheme.textMuted
        leftPadding: control.mirrored ? 0 : control.indicator.width + control.spacing
        rightPadding: control.mirrored ? control.indicator.width + control.spacing : 0
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
