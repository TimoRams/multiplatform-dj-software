import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

Controls.MenuItem {
    id: entry
    property string glyph: ""
    property string shortcutLabel: ""
    property bool destructive: false
    property bool sectionLabel: false
    property bool reserveGlyph: false
    enabled: !sectionLabel
    hoverEnabled: true
    implicitHeight: sectionLabel ? UiTheme.px(24) : UiTheme.menuRowHeight
    implicitWidth: Math.max(UiTheme.px(156), contentItem.implicitWidth + leftPadding + rightPadding)
    padding: UiTheme.space2
    leftPadding: UiTheme.space4
    rightPadding: UiTheme.space4
    spacing: UiTheme.space4
    font.family: UiTheme.uiFontFamily
    font.pixelSize: UiTheme.fontBody

    background: Rectangle {
        radius: UiTheme.px(4)
        color: entry.down ? UiTheme.controlPressed
             : entry.enabled && (entry.highlighted || entry.hovered) ? UiTheme.controlHover : "transparent"
    }

    // Controls.MenuItem continues to own submenu and keyboard behavior.
    indicator: null
    arrow: UiIcon {
        visible: !!entry.subMenu
        kind: "chevronDown"
        rotation: entry.mirrored ? 90 : -90
        width: UiTheme.iconSmall
        height: width
        x: entry.mirrored ? entry.leftPadding : entry.width - entry.rightPadding - width
        y: Math.round((entry.height - height) / 2)
        ink: entry.enabled ? UiTheme.textSecondary : UiTheme.textMuted
    }
    contentItem: Item {
        LayoutMirroring.enabled: entry.mirrored
        LayoutMirroring.childrenInherit: true
        implicitWidth: label.implicitWidth + (entry.glyph || entry.checkable || entry.reserveGlyph ? 24 : 0)
                    + shortcut.implicitWidth + (entry.shortcutLabel ? 14 : 0) + (entry.subMenu ? 14 : 0)
        implicitHeight: label.implicitHeight
        Loader {
            id: mark
            active: entry.glyph.length > 0 || entry.checkable || entry.reserveGlyph
            width: active ? UiTheme.iconSmall : 0
            height: width
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            sourceComponent: UiIcon {
                kind: entry.checkable ? "check" : entry.glyph
                visible: entry.checkable ? entry.checked : entry.glyph.length > 0
                ink: entry.destructive || !entry.enabled ? label.color : UiTheme.textLabel
            }
        }
        Text {
            id: label
            anchors.left: mark.right
            anchors.leftMargin: mark.active ? entry.spacing : 0
            anchors.right: shortcut.left
            anchors.rightMargin: entry.shortcutLabel.length > 0 ? entry.spacing : 0
            anchors.verticalCenter: parent.verticalCenter
            text: entry.text
            textFormat: Text.PlainText
            font.family: entry.font.family
            font.pixelSize: entry.sectionLabel ? UiTheme.fontMetadata : entry.font.pixelSize
            font.weight: entry.sectionLabel ? Font.DemiBold : Font.Normal
            color: !entry.enabled ? UiTheme.textMuted : entry.destructive ? UiTheme.errorText : UiTheme.textPrimary
            elide: Text.ElideRight
        }
        Text {
            id: shortcut
            anchors.right: parent.right
            anchors.rightMargin: entry.subMenu ? UiTheme.iconSmall : 0
            anchors.verticalCenter: parent.verticalCenter
            text: entry.shortcutLabel
            color: UiTheme.textMuted
            font.pixelSize: UiTheme.fontMetadata
            font.family: UiTheme.uiFontFamily
        }
    }
}
