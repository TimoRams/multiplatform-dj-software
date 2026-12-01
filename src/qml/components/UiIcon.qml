import QtQuick
import QtQuick.Shapes
import DJSoftware

Item {
    id: icon
    property string kind: "unknown"
    property color ink: UiTheme.textSecondary
    implicitWidth: UiTheme.iconNormal
    implicitHeight: implicitWidth

    Shape {
        width: 24
        height: 24
        x: (icon.width - 24 * scale) / 2
        y: (icon.height - 24 * scale) / 2
        transformOrigin: Item.TopLeft
        scale: Math.min(icon.width, icon.height) / 24
        ShapePath {
            fillColor: "transparent"
            strokeColor: icon.ink
            strokeWidth: 1.75
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: UiTheme.iconPaths[icon.kind] || UiTheme.iconPaths.unknown }
        }
    }
}
