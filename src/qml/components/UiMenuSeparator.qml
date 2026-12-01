import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

Controls.MenuSeparator {
    topPadding: UiTheme.space2
    bottomPadding: UiTheme.space2
    leftPadding: UiTheme.space2
    rightPadding: UiTheme.space2
    contentItem: Rectangle {
        implicitHeight: UiTheme.dividerWidth
        color: UiTheme.borderSubtle
    }
    background: null
}
