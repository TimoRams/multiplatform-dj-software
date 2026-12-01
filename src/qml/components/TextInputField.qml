import QtQuick
import QtQuick.Controls as Controls
import DJSoftware
import "." as Kit

Controls.TextField {
    id: field
    property bool invalid: false
    property bool touchTarget: false
    property string density: "standard"
    implicitHeight: touchTarget ? UiTheme.touchTarget : UiTheme.fieldHeight(density)
    leftPadding: UiTheme.controlPadding
    rightPadding: UiTheme.controlPadding
    selectByMouse: true
    color: enabled ? UiTheme.textPrimary : UiTheme.textMuted
    placeholderTextColor: UiTheme.textMuted
    selectionColor: UiTheme.blueDim
    selectedTextColor: UiTheme.textPrimary
    font.family: UiTheme.uiFontFamily
    font.pixelSize: UiTheme.fontBody
    background: Kit.ControlFrame {
        focused: field.activeFocus
        invalid: field.invalid
        border.width: 1
        color: field.enabled ? UiTheme.surfaceInset : UiTheme.controlDisabled
        border.color: field.invalid ? UiTheme.error : focused ? UiTheme.focus
                      : field.hovered ? UiTheme.borderHover : UiTheme.borderSubtle
    }
}
