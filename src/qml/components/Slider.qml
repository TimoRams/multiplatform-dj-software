import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

Controls.Slider {
    id: control

    property bool centerFill: false
    property real defaultValue: 0.0
    property bool dragActive: false

    implicitWidth:  orientation === Qt.Vertical ? 22 : 150
    implicitHeight: orientation === Qt.Vertical ? 150 : 22

    background: Rectangle {
        x: control.orientation === Qt.Horizontal ? control.leftPadding  : control.width  / 2 - 2
        y: control.orientation === Qt.Horizontal ? control.height / 2 - 2 : control.topPadding
        width:  control.orientation === Qt.Horizontal ? control.availableWidth  : 4
        height: control.orientation === Qt.Horizontal ? 4 : control.availableHeight
        radius: 2
        color:  UiTheme.faderTrack

        Rectangle {
            visible: control.orientation === Qt.Horizontal && !control.centerFill
            x: 1; y: 1
            width:  Math.max(0, control.visualPosition * (parent.width - 2))
            height: parent.height - 2
            radius: 0
            color:  control.pressed ? UiTheme.borderHover : UiTheme.faderFill
        }

        Rectangle {
            visible: control.orientation === Qt.Horizontal && control.centerFill
            y: 1; height: parent.height - 2; radius: 0
            color:  control.pressed ? UiTheme.borderHover : UiTheme.faderFill
            readonly property real midPx: parent.width / 2
            readonly property real posPx: 1 + control.visualPosition * (parent.width - 2)
            x:     Math.min(midPx, posPx)
            width: Math.max(0, Math.abs(posPx - midPx))
        }

        Rectangle {
            visible: control.orientation === Qt.Vertical && !control.centerFill
            x: 1
            y: parent.height - 1 - Math.max(0, (1.0 - control.visualPosition) * (parent.height - 2))
            width:  parent.width  - 2
            height: Math.max(0, (1.0 - control.visualPosition) * (parent.height - 2))
            radius: 0
            color:  control.pressed ? UiTheme.borderHover : UiTheme.faderFill
        }

        Rectangle {
            visible: control.orientation === Qt.Vertical && control.centerFill
            x: 1; width: parent.width - 2; radius: 0
            color:  control.pressed ? UiTheme.borderHover : UiTheme.faderFill
            readonly property real midPy: parent.height / 2
            readonly property real posPy: 1 + control.visualPosition * (parent.height - 2)
            y:      Math.min(midPy, posPy)
            height: Math.max(0, Math.abs(posPy - midPy))
        }
    }

    handle: Rectangle {
        implicitWidth:  control.orientation === Qt.Vertical ? 26 : 18
        implicitHeight: control.orientation === Qt.Vertical ? 12 : 22
        x: control.orientation === Qt.Horizontal
           ? control.leftPadding + control.visualPosition * (control.availableWidth - width)
           : control.width / 2 - width / 2
        y: control.orientation === Qt.Horizontal
           ? control.height / 2 - height / 2
           : control.topPadding + control.visualPosition * (control.availableHeight - height)
        radius: 3
        color: !control.enabled ? UiTheme.borderStrong
              : control.pressed || control.dragActive ? UiTheme.textPrimary : UiTheme.faderCap
        border.width: 1
        border.color: control.visualFocus ? UiTheme.focus : UiTheme.borderStrong

        Rectangle {
            anchors.centerIn: parent
            width:  control.orientation === Qt.Vertical ? parent.width * 0.48 : 2
            height: control.orientation === Qt.Vertical ? 1 : parent.height * 0.48
            color:  UiTheme.textLabel
        }
    }

    Component.onDestruction: sliderDrag.finishDrag(false)

    MouseArea {
        id: sliderDrag
        anchors.fill: parent
        z: 100
        acceptedButtons: Qt.LeftButton
        preventStealing: true

        PointHandler {
            id: sliderTouch
            acceptedDevices: PointerDevice.TouchScreen
        }

        property real _pressGX:  0
        property real _pressGY:  0
        property real _pressVal: 0
        property bool _active:   false
        property bool _touchDrag: false
        property bool _cursorHidden: false
        property var _cursorService: null

        function finishDrag(restorePosition) {
            _active = false
            _touchDrag = false
            control.dragActive = false
            if (_cursorHidden) {
                var cursor = _cursorService
                _cursorHidden = false
                _cursorService = null
                cursor.restoreCursor()
                if (restorePosition)
                    cursor.moveCursor(_pressGX, _pressGY)
            }
        }

        onPressed: (mouse) => {
            var g    = sliderDrag.mapToGlobal(mouse.x, mouse.y)
            _pressGX  = g.x
            _pressGY  = g.y
            _pressVal = control.value
            _active   = false
            _touchDrag = sliderTouch.active
            mouse.accepted = true
        }

        onPositionChanged: (mouse) => {
            if (!pressed)
                return
            var g     = sliderDrag.mapToGlobal(mouse.x, mouse.y)
            var isV   = control.orientation === Qt.Vertical
            var delta = isV ? (_pressGY - g.y) : (g.x - _pressGX)
            if (!_active) {
                if (Math.abs(delta) < 4) return
                _active = true
                control.dragActive = true
                if (!_touchDrag && typeof cursorControl !== "undefined" && cursorControl) {
                    // Context properties can be cleared before QML teardown.
                    _cursorService = cursorControl
                    _cursorHidden = true
                    _cursorService.hideCursor()
                }
            }
            var newVal = _pressVal + delta * (control.to - control.from) / 150.0
            var lo = Math.min(control.from, control.to)
            var hi = Math.max(control.from, control.to)
            control.value = Math.max(lo, Math.min(hi, newVal))
        }

        onReleased: finishDrag(true)
        onCanceled: finishDrag(false)

        onDoubleClicked: {
            control.enabled = false
            control.value   = control.defaultValue
            control.enabled = true
        }
    }
}
