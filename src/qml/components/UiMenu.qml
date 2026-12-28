import QtQuick
import QtQuick.Controls as Controls
import DJSoftware
import "." as Kit

Controls.Menu {
    // A press anywhere else closes the menu (the Qt default only counts presses outside the menu's parent,
    // which for most menus is the whole page).
    closePolicy: Controls.Popup.CloseOnEscape | Controls.Popup.CloseOnPressOutside
    padding: UiTheme.menuInset + 1
    spacing: 1
    background: Kit.PopupFrame { implicitWidth: UiTheme.px(224) }
    delegate: Kit.MenuEntry {}
    enter: null
    exit: null
}
