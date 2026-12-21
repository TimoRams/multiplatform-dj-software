import QtQuick
import QtQuick.Layouts
import DJSoftware

Rectangle {
    default property alias buttons: segments.data
    property bool bordered: true
    implicitWidth: segments.implicitWidth + 2 * UiTheme.space2
    implicitHeight: segments.implicitHeight + 2 * UiTheme.space2
    radius: UiTheme.controlRadius + 1
    color: UiTheme.surfaceInset
    border.color: UiTheme.borderSubtle
    border.width: bordered ? 1 : 0

    RowLayout {
        id: segments
        anchors.fill: parent
        anchors.margins: UiTheme.space2
        spacing: UiTheme.space1
    }
}
