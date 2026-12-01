import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Window
import DJSoftware
import "." as Kit

Controls.Button {
    id: control

    readonly property var hostWindow: control.Window.window
    property bool useViewportScaling: false
    property bool touchTarget: !!hostWindow && hostWindow.allInOneMode === true
    property bool emphasized: checked
    property int labelSize: 13
    property bool showActiveMarker: variant === "tab" || variant === "accent" || (emphasized && variant === "secondary")
    property int frameRadius: Math.min(UiTheme.controlRadius, Math.round(height / 5))
    Accessible.name: text
    focusPolicy: Qt.StrongFocus
    property string variant: "secondary"
    property string density: "standard"
    property color accentColor: UiTheme.blue

    function sp(px) {
        if (!hostWindow) return px
        if (useViewportScaling && typeof hostWindow.spViewport === "function")
            return hostWindow.spViewport(px)
        return (typeof hostWindow.sp === "function") ? hostWindow.sp(px) : px
    }

    implicitHeight: touchTarget ? UiTheme.touchTarget : UiTheme.fieldHeight(density)
    implicitWidth:  Math.max(48, contentItem ? contentItem.implicitWidth + leftPadding + rightPadding : 64)
    padding:        0
    leftPadding:    density === "compact" ? UiTheme.space4 : UiTheme.controlPadding
    rightPadding:   leftPadding
    topPadding:     0
    bottomPadding:  0

    background: Kit.ControlFrame {
        radius: control.frameRadius
        focused: control.visualFocus
        color: UiTheme.controlFill(control.variant, control.enabled, control.emphasized,
                                    control.hovered, control.down, control.accentColor)
        border.width: focused || control.variant === "outline" ? 1 : 0

        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 2
            width: parent.width - Math.min(12, parent.width / 2)
            height: 2
            radius: 1
            visible: control.enabled && control.emphasized && control.showActiveMarker
            color: control.accentColor
        }
    }

    readonly property color labelColor: !enabled ? UiTheme.textMuted
        : variant === "primary" ? UiTheme.background
        : variant === "destructive" ? UiTheme.textPrimary
        : emphasized || down ? UiTheme.textPrimary : UiTheme.textSecondary

    contentItem: Text {
        text: control.text
        color: control.labelColor
        font.pixelSize: control.sp(control.labelSize)
        font.family: UiTheme.uiFontFamily
        font.weight: control.emphasized ? Font.DemiBold : Font.Medium
        renderType: Text.QtRendering
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
