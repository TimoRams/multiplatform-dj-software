import QtQuick
import QtQuick.Controls as Controls
import DJSoftware
import "." as Kit

Controls.Menu {
    padding: UiTheme.menuInset + 1
    spacing: 1
    background: Kit.PopupFrame { implicitWidth: UiTheme.px(224) }
    delegate: Kit.MenuEntry {}
    enter: null
    exit: null
}
