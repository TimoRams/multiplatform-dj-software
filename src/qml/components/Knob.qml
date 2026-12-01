import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

// Shared rotary knob.
// – accentColor: the fill arc color (pass deck accent or unit accent)
// – defaultValue: double-tap resets here (defaults to midpoint)
// – Bipolar mode: automatic when from < 0 && to > 0 – arc draws from center
Controls.Dial {
    id: knob

    property real  defaultValue: (from + to) / 2
    property color accentColor: UiTheme.blue

    background: Rectangle {
        x: knob.width  / 2 - width  / 2
        y: knob.height / 2 - height / 2
        width:  knob.width
        height: knob.height
        radius: width / 2
        color:  "transparent"
        border.color: "transparent"

        Canvas {
            id: arc
            anchors.fill: parent
            antialiasing: true

            onPaint: {
                var ctx = getContext("2d")
                ctx.reset()
                var cx   = width  / 2
                var cy   = height / 2
                var r    = Math.min(width, height) * 0.44
                var lw   = Math.max(2, Math.round(Math.min(width, height) * UiTheme.knobArcW))
                var sDeg = 120
                var span = 300
                function c01(v) { return Math.max(0, Math.min(1, v)) }
                var norm = c01((knob.value - knob.from) / (knob.to - knob.from))

                ctx.lineWidth = lw
                ctx.lineCap   = "round"

                ctx.strokeStyle = UiTheme.knobTrack
                ctx.beginPath()
                ctx.arc(cx, cy, r, sDeg * Math.PI / 180, (sDeg + span) * Math.PI / 180, false)
                ctx.stroke()

                ctx.strokeStyle = knob.accentColor
                if (knob.from < 0 && knob.to > 0) {
                    var mid = c01((0 - knob.from) / (knob.to - knob.from))
                    var a0  = (sDeg + mid  * span) * Math.PI / 180
                    var a1  = (sDeg + norm * span) * Math.PI / 180
                    ctx.beginPath()
                    ctx.arc(cx, cy, r, a0, a1, norm < mid)
                    ctx.stroke()
                } else {
                    ctx.beginPath()
                    ctx.arc(cx, cy, r, sDeg * Math.PI / 180, (sDeg + norm * span) * Math.PI / 180, false)
                    ctx.stroke()
                }
            }

            Connections {
                target: knob
                function onValueChanged() { arc.requestPaint() }
                function onFromChanged()  { arc.requestPaint() }
                function onToChanged()    { arc.requestPaint() }
                function onAccentColorChanged() { arc.requestPaint() }
            }
        }

        Rectangle {
            anchors.centerIn: parent
            width:  parent.width  * 0.78
            height: parent.height * 0.78
            radius: width / 2
            color: !knob.enabled ? UiTheme.controlDisabled : knob.pressed || knob.hovered ? UiTheme.controlHover : UiTheme.knobFace
            border.color: knob.visualFocus ? UiTheme.focus : UiTheme.borderSubtle
        }
    }

    handle: Rectangle {
        id: h
        x: knob.background.x + knob.background.width  / 2 - width  / 2
        y: knob.background.y + knob.background.height / 2 - height / 2
        width:  knob.width  * 0.78
        height: knob.height * 0.78
        color:  "transparent"

        Rectangle {
            color: UiTheme.knobHandle
            width:  1.5
            height: parent.height * 0.42
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top:       parent.top
            anchors.topMargin: -1
        }

        transform: Rotation {
            angle:    knob.angle
            origin.x: h.width  / 2
            origin.y: h.height / 2
        }
    }

    MouseArea {
        id: knobDrag
        anchors.fill: parent
        z: 100
        acceptedButtons: Qt.LeftButton
        preventStealing: true

        property real _pressGX:  0
        property real _pressGY:  0
        property real _pressVal: 0
        property bool _active:   false

        onPressed: (mouse) => {
            var g    = knobDrag.mapToGlobal(mouse.x, mouse.y)
            _pressGX  = g.x
            _pressGY  = g.y
            _pressVal = knob.value
            _active   = false
            mouse.accepted = true
        }

        onPositionChanged: (mouse) => {
            var g  = knobDrag.mapToGlobal(mouse.x, mouse.y)
            var dy = _pressGY - g.y
            if (!_active) {
                if (Math.abs(dy) < 2) return
                _active = true
                if (typeof cursorControl !== "undefined" && cursorControl)
                    cursorControl.hideCursor()
            }
            var newVal = _pressVal + dy * (knob.to - knob.from) / 150.0
            knob.value = Math.min(knob.to, Math.max(knob.from, newVal))
        }

        onReleased: {
            if (_active) {
                _active = false
                if (typeof cursorControl !== "undefined" && cursorControl) {
                    cursorControl.restoreCursor()
                    cursorControl.moveCursor(_pressGX, _pressGY)
                }
            }
        }

        onDoubleClicked: {
            knob.enabled = false
            knob.value   = knob.defaultValue
            knob.enabled = true
        }
    }
}
