import QtQuick
import QtQuick.Controls as Controls
import DJSoftware
import "." as Kit

Controls.SpinBox {
    id: spin
    property string density: "standard"
    implicitWidth: UiTheme.px(104)
    implicitHeight: UiTheme.fieldHeight(density)
    leftPadding: UiTheme.px(28)
    rightPadding: leftPadding
    font.family: UiTheme.uiFontFamily
    font.pixelSize: UiTheme.fontBody

    component Step: Rectangle {
        required property string glyph
        required property bool held
        implicitWidth: UiTheme.px(27)
        height: spin.height
        radius: UiTheme.controlRadius
        color: held ? UiTheme.controlPressed : "transparent"
        UiIcon {
            anchors.centerIn: parent
            width: UiTheme.iconSmall
            height: width
            kind: parent.glyph
            ink: parent.enabled ? UiTheme.textPrimary : UiTheme.textMuted
        }
    }

    down.indicator: Step {
        glyph: "minus"
        held: spin.down.pressed
        x: spin.mirrored ? spin.width - width : 0
        enabled: spin.enabled && spin.value !== spin.from
    }
    up.indicator: Step {
        glyph: "plus"
        held: spin.up.pressed
        x: spin.mirrored ? 0 : spin.width - width
        enabled: spin.enabled && spin.value !== spin.to
    }

    contentItem: TextInput {
        text: spin.displayText
        font: spin.font
        color: spin.enabled ? UiTheme.textPrimary : UiTheme.textMuted
        selectionColor: UiTheme.blueDim
        selectedTextColor: UiTheme.textPrimary
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        readOnly: !spin.editable
        validator: spin.validator
        inputMethodHints: spin.inputMethodHints
        selectByMouse: spin.editable
        clip: true
    }

    background: Kit.ControlFrame {
        focused: spin.visualFocus || (spin.editable && spin.contentItem.activeFocus)
        border.width: 1
        color: spin.enabled ? UiTheme.surfaceInset : UiTheme.controlDisabled
    }
}
