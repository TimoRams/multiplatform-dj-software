import QtQuick
import DJSoftware

Rectangle {
    id: badge
    property alias text: caption.text
    property color ink: UiTheme.textSecondary
    property color fill: UiTheme.surfaceRaised
    implicitWidth: caption.implicitWidth + 2 * UiTheme.space4
    implicitHeight: Math.max(UiTheme.px(20), caption.implicitHeight + UiTheme.space1)
    radius: height / 2
    color: fill
    border.color: UiTheme.borderSubtle
    Accessible.role: Accessible.StaticText
    Accessible.name: text

    Text {
        id: caption
        anchors.fill: parent
        anchors.leftMargin: UiTheme.space4
        anchors.rightMargin: UiTheme.space4
        color: badge.ink
        font.family: UiTheme.uiFontFamily
        font.pixelSize: UiTheme.fontMetadata
        font.weight: Font.Medium
        textFormat: Text.PlainText
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
