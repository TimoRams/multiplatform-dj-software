import QtQuick
import QtQuick.Controls as Controls
import DJSoftware
import "." as Kit

Controls.Dialog {
    id: dialog
    padding: UiTheme.space6
    topPadding: 0
    spacing: UiTheme.space4
    palette: Kit.ControlPalette {}
    enter: null
    exit: null

    background: Kit.PopupFrame { radius: UiTheme.dialogRadius }

    header: Text {
        visible: dialog.title.length > 0
        text: dialog.title
        textFormat: Text.PlainText
        color: UiTheme.textPrimary
        font.family: UiTheme.uiFontFamily
        font.pixelSize: UiTheme.fontHeading
        font.weight: Font.DemiBold
        leftPadding: UiTheme.space6
        rightPadding: UiTheme.space6
        topPadding: UiTheme.space6
        wrapMode: Text.Wrap
    }

    footer: Controls.DialogButtonBox {
        visible: count > 0
        alignment: Qt.AlignRight
        standardButtons: dialog.standardButtons
        spacing: UiTheme.space4
        leftPadding: UiTheme.space6
        rightPadding: UiTheme.space6
        bottomPadding: UiTheme.space6
        background: null
        delegate: Kit.Button {
            variant: Controls.DialogButtonBox.buttonRole === Controls.DialogButtonBox.AcceptRole
                  || Controls.DialogButtonBox.buttonRole === Controls.DialogButtonBox.YesRole
                  ? "primary" : "outline"
        }
    }
}
