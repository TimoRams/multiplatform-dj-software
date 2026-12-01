import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Window
import DJSoftware
import "." as Kit

Controls.ComboBox {
    id: control

    readonly property var hostWindow: control.Window.window

    // Set true inside a `scale: window.uiScale` context
    property bool useViewportScaling: false
    property string placeholderText: qsTr("Select…")
    property string density: "standard"

    function sp(px) {
        if (!hostWindow) return px
        if (useViewportScaling && typeof hostWindow.spViewport === "function")
            return hostWindow.spViewport(px)
        return (typeof hostWindow.sp === "function") ? hostWindow.sp(px) : px
    }

    implicitHeight: hostWindow && hostWindow.allInOneMode === true ? UiTheme.touchTarget : UiTheme.fieldHeight(density)
    implicitWidth:  Math.max(120, sp(140))
    padding: 0
    leftPadding: mirrored ? UiTheme.px(32) : UiTheme.controlPadding
    rightPadding: mirrored ? UiTheme.controlPadding : UiTheme.px(32)
    font.family: UiTheme.uiFontFamily
    font.pixelSize: sp(13)

    background: Kit.ControlFrame {
        focused: control.visualFocus || (control.editable && control.contentItem.activeFocus)
        color: UiTheme.controlFill("outline", control.enabled, false, control.hovered, control.pressed, UiTheme.blue)
        border.width: 1
        border.color: focused ? UiTheme.focus : control.hovered ? UiTheme.borderHover : UiTheme.borderSubtle
    }

    contentItem: Controls.TextField {
        text: control.editable ? control.editText : ""
        placeholderText: control.editable ? control.placeholderText : ""
        placeholderTextColor: UiTheme.textMuted
        color: control.enabled ? UiTheme.textPrimary : UiTheme.textMuted
        selectionColor: UiTheme.blueDim
        selectedTextColor: UiTheme.textPrimary
        font: control.font
        enabled: control.editable
        readOnly: !control.editable || control.down
        validator: control.validator
        inputMethodHints: control.inputMethodHints
        selectByMouse: control.selectTextByMouse
        autoScroll: control.editable
        padding: 0
        verticalAlignment: Text.AlignVCenter
        background: null
        Text {
            anchors.fill: parent
            visible: !control.editable
            text: control.displayText.length > 0 ? control.displayText : control.placeholderText
            textFormat: Text.PlainText
            color: control.enabled && control.displayText ? UiTheme.textPrimary : UiTheme.textMuted
            font: control.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    delegate: Controls.ItemDelegate {
        id: option
        required property int index
        required property var model
        width: ListView.view.width
        implicitHeight: control.hostWindow && control.hostWindow.allInOneMode === true
                        ? UiTheme.touchTarget : UiTheme.menuRowHeight
        text: (control.textRole ? model[control.textRole] : model.modelData) ?? control.textAt(index)
        highlighted: control.highlightedIndex === index
        hoverEnabled: true
        leftPadding: UiTheme.space4
        rightPadding: UiTheme.space7
        font: control.font
        contentItem: Text {
            text: option.text
            textFormat: Text.PlainText
            color: option.enabled ? UiTheme.textPrimary : UiTheme.textMuted
            font: option.font
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: UiTheme.px(4)
            color: option.down ? UiTheme.controlPressed
                 : option.highlighted || option.hovered ? UiTheme.controlHover : "transparent"
        }
        Loader {
            active: control.currentIndex === option.index
            anchors.right: parent.right
            anchors.rightMargin: UiTheme.space4
            anchors.verticalCenter: parent.verticalCenter
            width: UiTheme.iconSmall
            height: width
            sourceComponent: UiIcon { kind: "check"; ink: UiTheme.textPrimary }
        }
    }

    indicator: UiIcon {
        kind: "chevronDown"
        ink: control.enabled ? UiTheme.textSecondary : UiTheme.textMuted
        width: UiTheme.iconSmall
        height: width
        x: control.mirrored ? UiTheme.space4 : control.width - width - UiTheme.space4
        y: (control.height - height) / 2
    }

    palette.base: UiTheme.surfaceInset
    palette.text: UiTheme.textPrimary
    palette.buttonText: UiTheme.textPrimary
    palette.highlight: UiTheme.controlSelected
    palette.highlightedText: UiTheme.textPrimary

    popup: Controls.Popup {
        y: control.height + UiTheme.menuInset
        width: control.width
        topMargin: 6
        bottomMargin: 6
        padding: UiTheme.menuInset + 1
        implicitHeight: Math.min(contentItem.implicitHeight + topPadding + bottomPadding,
                                 Math.max(0, (control.hostWindow ? control.hostWindow.height : 480) - 12))
        enter: null
        exit: null
        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.delegateModel
            currentIndex: control.highlightedIndex
            highlightMoveDuration: 0
            boundsBehavior: Flickable.StopAtBounds
            Controls.ScrollIndicator.vertical: Controls.ScrollIndicator {}
        }
        background: Kit.PopupFrame {}
    }
}
