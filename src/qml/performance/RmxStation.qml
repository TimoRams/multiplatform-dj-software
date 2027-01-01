import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import DJSoftware

// The remix station: a stereo effect with a built-in drum sampler on the master mix. Layout after the
// hardware it follows (docs/rmx.md): tempo on top, ISOLATE FX and the FX source in the middle left,
// X-PAD FX at the bottom left, SCENE FX as the big ring on the right, RELEASE FX in the last column.
Item {
    id: root
    objectName: "stationRoot"
    property var station: typeof rmx !== "undefined" ? rmx : null
    property real availableHeight: 600

    readonly property real aspect: 2.13
    readonly property real deckRow: UiTheme.px(44)
    readonly property real w: Math.min(width, Math.max(1, availableHeight - deckRow) * aspect)
    readonly property real h: w / aspect
    implicitHeight: h + deckRow

    // Scene effects of the ring: effect number, label, angle from 12 o'clock in degrees, kind
    readonly property var sceneButtons: [
        { id: 1, label: "BPF ECHO",   angle: -49,    up: true },  { id: 2, label: "ECHO",       angle: -24.5, up: true },
        { id: 3, label: "NOISE",      angle: 0,      up: true },  { id: 4, label: "SPIRAL ↑",   angle: 24.5,  up: true },
        { id: 5, label: "REVERB ↑",   angle: 49,     up: true },
        { id: 6, label: "HPF ECHO",   angle: -131,   up: false }, { id: 7, label: "LPF ECHO",   angle: -155.5, up: false },
        { id: 8, label: "CRUSH ECHO", angle: 180,    up: false }, { id: 9, label: "SPIRAL ↓",   angle: 155.5, up: false },
        { id: 10, label: "REVERB ↓",  angle: 131,    up: false }]
    readonly property var sceneColors: [UiTheme.sync, UiTheme.sync, UiTheme.cue, "#b48cff", "#ff7ab8",
                                        UiTheme.sync, UiTheme.sync, UiTheme.play, "#b48cff", "#ff7ab8"]
    readonly property color orange: "#ff9a2a"
    readonly property color yellow: "#f2d21b"
    readonly property color green: "#5be36a"
    readonly property color red: "#ff3b3b"
    readonly property int activeScene: station ? station.scene : 0
    readonly property color sceneTone: activeScene > 0 ? sceneColors[activeScene - 1] : UiTheme.blue

    function px(fraction) { return fraction * w }
    function py(fraction) { return fraction * h }

    // A knob with a name; the value comes from the station and is written back when the user turns it.
    component RmxKnob: Item {
        id: cell
        property string label
        property string propertyName
        property real from: 0
        property real to: 1
        property real neutral: 0
        property real diameter: 50
        property color tone: root.sceneTone
        property color labelColor: "#cfd3da"
        readonly property real shown: root.station ? root.station[propertyName] : neutral
        property bool syncing: false
        width: diameter; height: diameter + UiTheme.px(14)
        onShownChanged: if (!dial.pressed && Math.abs(dial.value - shown) > 1e-4) { syncing = true; dial.value = shown; syncing = false }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter; anchors.top: parent.top
            text: cell.label; color: cell.labelColor; font.pixelSize: Math.max(8, cell.diameter * 0.2); font.letterSpacing: 0.5
        }
        Knob {
            id: dial
            objectName: "stationKnob_" + cell.propertyName
            anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom
            width: cell.diameter; height: cell.diameter
            from: cell.from; to: cell.to; value: cell.neutral; defaultValue: cell.neutral
            accentColor: cell.tone
            enabled: !!root.station
            onValueChanged: if (!cell.syncing && root.station) root.station[cell.propertyName] = value
        }
    }

    // A small button with a lamp on top.
    component LampButton: Item {
        id: lamp
        property string text
        property bool lit: false
        property bool blinking: false
        property color tone: root.green
        property bool round: false
        signal pressed2()
        signal released2()
        property alias mouse: area
        width: root.px(0.046); height: root.py(0.085)
        Rectangle {
            anchors.fill: parent
            radius: lamp.round ? width / 2 : UiTheme.px(5)
            color: area.pressed ? "#34373e" : "#1a1c21"
            border.width: 1; border.color: lamp.lit ? lamp.tone : "#42454d"
            Rectangle {
                anchors.top: parent.top; anchors.topMargin: UiTheme.px(4); anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width * 0.55; height: Math.max(4, parent.height * 0.14); radius: height / 2
                color: lamp.lit ? lamp.tone : Qt.darker(lamp.tone, 4.5)
                opacity: lamp.blinking && !blink.on ? 0.25 : 1
            }
            Text {
                anchors.bottom: parent.bottom; anchors.bottomMargin: UiTheme.px(3); anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width; horizontalAlignment: Text.AlignHCenter
                text: lamp.text; color: "#d6d9df"; font.pixelSize: Math.max(8, parent.height * 0.2); font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
        }
        MouseArea { id: area; anchors.fill: parent; onPressed: lamp.pressed2(); onReleased: lamp.released2() }
    }
    QtObject { id: blink; property bool on: true }
    Timer { interval: 450; running: root.visible; repeat: true; onTriggered: blink.on = !blink.on }

    Rectangle {   // the housing
        id: housing
        x: (root.width - root.w) / 2; y: 0
        width: root.w; height: root.h
        radius: UiTheme.px(14); clip: true
        color: "#141518"; border.width: 2; border.color: "#2b2d33"

        LampButton {
            objectName: "stationPower"; x: root.px(0.012); y: root.py(0.07); text: root.station && root.station.active ? "ON" : "OFF"; round: true; tone: root.green
            lit: !!root.station && root.station.active
            onPressed2: if (root.station) root.station.active = !root.station.active
        }
        Text { x: root.px(0.012); y: root.py(0.17); text: qsTr("RMX-1000"); color: "#cfd3da"; font.pixelSize: Math.max(9, root.px(0.0095)); font.weight: Font.Bold; font.letterSpacing: 1.5 }
        Text { x: root.px(0.012); y: root.py(0.215); width: root.px(0.1); wrapMode: Text.WordWrap; visible: !!root.station && !root.station.active
               text: qsTr("Off: the normal effect system runs. Use a button to switch on."); color: "#7d818a"; font.pixelSize: Math.max(8, root.px(0.0075)) }
        // ── top left: level, meter, tempo ──────────────────────────────
        RmxKnob { x: root.px(0.312); y: root.py(0.07); label: "OUTPUT"; propertyName: "outputLevel"; from: 0; to: 1.5; neutral: 1
                  diameter: root.px(0.04); tone: "#cfd3da" }
        Row {
            x: root.px(0.119); y: root.py(0.14); spacing: root.px(0.003)
            Repeater {
                model: 11
                Rectangle {
                    required property int index
                    objectName: "stationMeter" + index
                    width: root.px(0.0145); height: root.py(0.04); radius: 2
                    color: (root.station ? Math.min(1, root.station.outputPeak) : 0) * 11 > index
                        ? (index >= 9 ? root.red : index >= 7 ? root.yellow : root.green) : "#1d2a20"
                }
            }
        }
        Text { x: root.px(0.119); y: root.py(0.07); text: "OUTPUT"; color: "#cfd3da"; font.pixelSize: Math.max(9, root.px(0.009)) }
        LampButton {
            objectName: "stationQuantize"; x: root.px(0.377); y: root.py(0.07); text: "QUANTIZE"; tone: root.red
            lit: !!root.station && root.station.quantize
            onPressed2: if (root.station) root.station.quantize = !root.station.quantize
        }
        Row {
            x: root.px(0.37); y: root.py(0.19); spacing: root.px(0.004)
            LampButton { objectName: "stationNudgeMinus"; text: "−"; width: root.px(0.03); height: root.py(0.07); tone: "#cfd3da"
                         onPressed2: if (root.station) root.station.nudge(-1) }
            LampButton { objectName: "stationNudgePlus"; text: "+"; width: root.px(0.03); height: root.py(0.07); tone: "#cfd3da"
                         onPressed2: if (root.station) root.station.nudge(1) }
        }
        Text { x: root.px(0.372); y: root.py(0.275); text: "NUDGE"; color: "#9da1a9"; font.pixelSize: Math.max(8, root.px(0.008)) }
        Rectangle {
            objectName: "stationBpm"
            x: root.px(0.436); y: root.py(0.07); width: root.px(0.082); height: root.py(0.2)
            radius: 4; color: "#0b0405"; border.width: 2; border.color: "#2b2d33"
            // Click and type a tempo, Enter takes it. AUTO goes back to the master deck.
            TextInput {
                id: bpmInput
                objectName: "stationBpmInput"
                anchors.centerIn: parent; width: parent.width - 8
                horizontalAlignment: TextInput.AlignHCenter
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                validator: DoubleValidator { bottom: 40; top: 250; decimals: 1; notation: DoubleValidator.StandardNotation }
                selectByMouse: true
                color: "#ff2d2d"
                font.pixelSize: Math.min(parent.height * 0.55, (parent.width - 14) / Math.max(3, text.length) / 0.62); font.family: UiTheme.numericFontFamily
                readonly property string shown: root.station && root.station.bpm > 0
                    ? (Math.abs(root.station.bpm - Math.round(root.station.bpm)) < 0.05 ? Math.round(root.station.bpm).toString() : root.station.bpm.toFixed(1)) : "120"
                onShownChanged: if (!activeFocus) text = shown
                Component.onCompleted: text = shown
                onActiveFocusChanged: if (activeFocus) selectAll(); else text = shown
                onAccepted: { if (root.station && acceptableInput) root.station.setBpm(parseFloat(text)); focus = false }
            }
        }
        LampButton {
            objectName: "stationAuto"; x: root.px(0.535); y: root.py(0.07); text: "AUTO"; tone: root.red
            lit: !!root.station && root.station.autoBpm
            onPressed2: if (root.station) root.station.useAuto()
        }
        LampButton {
            objectName: "stationTap"; x: root.px(0.535); y: root.py(0.19); text: "TAP"; round: true; tone: "#cfd3da"
            onPressed2: if (root.station) root.station.tap()
        }
        Row {   // beat lamps of the master deck
            x: root.px(0.436); y: root.py(0.285); spacing: root.px(0.006)
            Repeater {
                model: 4
                Rectangle {
                    required property int index
                    objectName: "stationBeatLed" + index
                    width: root.px(0.018); height: root.py(0.025); radius: 3
                    color: root.station && root.station.beatLed === index + 1 ? "#4cff6a" : "#1c3a22"
                }
            }
        }

        // ── middle left: FX SOURCE and ISOLATE FX on the silver arrow ───
        Item {
            x: 0; y: root.py(0.3); width: root.px(0.585); height: root.py(0.37)
            readonly property real side: height * 0.7071
            readonly property real headCenter: width - height / 2
            Rectangle {
                x: 0; width: parent.headCenter; height: parent.height
                gradient: Gradient { GradientStop { position: 0; color: "#dcdee3" } GradientStop { position: 1; color: "#9ea1a8" } }
            }
            Rectangle {
                x: parent.headCenter - parent.side / 2; width: parent.side; height: width; rotation: 45
                y: (parent.height - height) / 2
                gradient: Gradient { GradientStop { position: 0; color: "#cdd0d6" } GradientStop { position: 1; color: "#a2a5ac" } }
            }
        }
        Text { x: root.px(0.012); y: root.py(0.305); text: "FX SOURCE"; color: "#1a1c21"; font.pixelSize: Math.max(8, root.px(0.008)); font.weight: Font.DemiBold }
        LampButton {
            objectName: "stationSourceInput"; x: root.px(0.012); y: root.py(0.34); text: "INPUT"; tone: root.yellow
            lit: !!root.station && root.station.sourceInput
            onPressed2: if (root.station) root.station.sourceInput = !root.station.sourceInput
        }
        LampButton {
            objectName: "stationSourcePad"; x: root.px(0.012); y: root.py(0.51); text: "X-PAD"; tone: root.yellow
            lit: !!root.station && root.station.sourcePad
            onPressed2: if (root.station) root.station.sourcePad = !root.station.sourcePad
        }
        Text { x: root.px(0.30) - width / 2 + root.px(0.0); y: root.py(0.31); text: "ISOLATE FX"; color: "#1a1c21"
               font.pixelSize: Math.max(9, root.px(0.0095)); font.weight: Font.Bold; font.letterSpacing: 1.5 }
        Repeater {
            model: [{ n: 1, t: "ISOLATOR", x: 0.183 }, { n: 2, t: "CUT/ADD", x: 0.241 }, { n: 3, t: "TRANS/ROLL", x: 0.36 }, { n: 4, t: "GATE/DRIVE", x: 0.417 }]
            LampButton {
                required property var modelData
                objectName: "stationIsolate" + modelData.n
                x: root.px(modelData.x); y: root.py(0.34); width: root.px(0.052); text: modelData.t; tone: root.orange
                lit: !!root.station && root.station.isolate === modelData.n
                blinking: lit
                onPressed2: if (root.station) root.station.pressIsolate(modelData.n)
            }
        }
        RmxKnob { x: root.px(0.150) - width / 2; y: root.py(0.45); label: "LOW"; propertyName: "low"; from: -1; to: 1; neutral: 0
                  diameter: root.px(0.07); labelColor: "#1a1c21"; tone: root.orange }
        RmxKnob { x: root.px(0.323) - width / 2; y: root.py(0.45); label: "MID"; propertyName: "mid"; from: -1; to: 1; neutral: 0
                  diameter: root.px(0.07); labelColor: "#1a1c21"; tone: root.orange }
        RmxKnob { x: root.px(0.497) - width / 2; y: root.py(0.45); label: "HI"; propertyName: "hi"; from: -1; to: 1; neutral: 0
                  diameter: root.px(0.07); labelColor: "#1a1c21"; tone: root.orange }

        // ── bottom left: X-PAD FX ──────────────────────────────────────
        Text { x: root.px(0.012); y: root.py(0.73); text: "X-PAD FX"; color: "#9da1a8"; font.pixelSize: Math.max(9, root.px(0.0095)); font.weight: Font.Bold; font.letterSpacing: 1.5 }
        LampButton {
            objectName: "stationRoll"; x: root.px(0.157); y: root.py(0.675); text: "ROLL"; tone: root.green
            lit: !!root.station && root.station.pad === 0
            onPressed2: if (root.station) root.station.selectRoll()
        }
        Repeater {
            model: [{ n: 1, t: "KICK" }, { n: 2, t: "SNARE" }, { n: 3, t: "CLAP" }, { n: 4, t: "HI HAT" }]
            LampButton {
                required property var modelData
                objectName: "stationDrum" + modelData.n
                x: root.px(0.214 + (modelData.n - 1) * 0.058); y: root.py(0.675); text: modelData.t; tone: root.green
                lit: !!root.station && root.station.pad === modelData.n
                onPressed2: if (root.station) root.station.drumHit(modelData.n)
            }
        }
        LampButton {
            objectName: "stationOverdub"; x: root.px(0.474); y: root.py(0.675); text: "OVERDUB"; tone: root.green
            lit: !!root.station && root.station.overdub !== 0
            blinking: !!root.station && root.station.overdub === 1
            onPressed2: if (root.station) root.station.overdubDown()
            onReleased2: if (root.station) root.station.overdubUp()
        }
        RmxKnob { x: root.px(0.012); y: root.py(0.80); label: "LEVEL"; propertyName: "padLevel"; from: 0; to: 1; neutral: 0.75
                  diameter: root.px(0.04); tone: root.green }
        RmxKnob { x: root.px(0.125); y: root.py(0.79); label: "PITCH"; propertyName: "padPitch"; from: -1; to: 1; neutral: 0
                  diameter: root.px(0.048); tone: root.green }
        Rectangle {   // the touch strip: five fields next to each other
            id: strip
            objectName: "stationStrip"
            x: root.px(0.208); y: root.py(0.782); width: root.px(0.232); height: root.py(0.162)
            radius: 6; color: "#0c0d0f"; border.width: 1; border.color: "#3a3d45"
            readonly property bool touching: !!root.station && (root.station.padTouched || root.station.padHold)
            Row {
                anchors.fill: parent; anchors.margins: 3; spacing: 3
                Repeater {
                    model: 5
                    Rectangle {
                        required property int index
                        objectName: "stationStripField" + index
                        width: (strip.width - 6 - 12) / 5; height: strip.height - 6; radius: 4
                        readonly property bool lit: strip.touching && !!root.station && Math.min(4, Math.floor(root.station.padPosition * 5)) === index
                        color: lit ? Qt.rgba(0.36, 0.89, 0.42, 0.85) : "#16301b"
                    }
                }
            }
            MouseArea {
                anchors.fill: parent
                preventStealing: true
                onPressed: mouse => { if (root.station) root.station.padDown(mouse.x / width) }
                onPositionChanged: mouse => { if (pressed && root.station) root.station.padMove(mouse.x / width) }
                onReleased: if (root.station) root.station.padUp()
                onCanceled: if (root.station) root.station.padUp()
            }
        }
        LampButton {
            objectName: "stationHold"; x: root.px(0.474); y: root.py(0.80); text: "HOLD"; round: true; tone: root.green
            lit: !!root.station && root.station.padHold
            onPressed2: if (root.station) root.station.holdDown()
            onReleased2: if (root.station) root.station.holdUp()
        }

        // ── right: SCENE FX ────────────────────────────────────────────
        Rectangle {   // dish of the scene ring
            id: ring
            x: root.px(0.739) - width / 2; y: root.py(0.502) - height / 2
            width: root.px(0.336); height: width; radius: width / 2
            gradient: Gradient { GradientStop { position: 0; color: "#22242a" } GradientStop { position: 1; color: "#15161a" } }
            border.width: 2; border.color: "#33363d"
        }
        Canvas {   // the ten pie segments: BUILD UP red on top, BREAK DOWN blue below
            id: sceneRing
            objectName: "stationSceneRing"
            x: ring.x; y: ring.y; width: ring.width; height: ring.height
            property int hovered: 0
            property int pressedScene: 0
            property bool blinkOn: blink.on
            readonly property real inner: width * 0.215
            readonly property real outer: width * 0.455
            onHoveredChanged: requestPaint()
            onPressedSceneChanged: requestPaint()
            onBlinkOnChanged: if (root.activeScene > 0) requestPaint()
            Connections { target: root; function onActiveSceneChanged() { sceneRing.requestPaint() } }
            onWidthChanged: requestPaint()
            function sceneAt(mx, my) {
                const dx = mx - width / 2, dy = my - height / 2
                const r = Math.sqrt(dx * dx + dy * dy)
                if (r < inner || r > outer) return 0
                const deg = Math.atan2(dx, -dy) * 180 / Math.PI
                for (let i = 0; i < root.sceneButtons.length; ++i) {
                    let d = deg - root.sceneButtons[i].angle
                    while (d > 180) d -= 360
                    while (d < -180) d += 360
                    if (Math.abs(d) <= 11.6) return root.sceneButtons[i].id
                }
                return 0
            }
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const cx = width / 2, cy = height / 2
                const half = 11.4 * Math.PI / 180
                for (let i = 0; i < root.sceneButtons.length; ++i) {
                    const b = root.sceneButtons[i]
                    const c = root.sceneColors[i]
                    const on = root.activeScene === b.id
                    const a0 = (b.angle * Math.PI / 180) - Math.PI / 2 - half
                    const a1 = (b.angle * Math.PI / 180) - Math.PI / 2 + half
                    ctx.beginPath()
                    ctx.arc(cx, cy, outer, a0, a1, false)
                    ctx.arc(cx, cy, inner, a1, a0, true)
                    ctx.closePath()
                    const base = b.up ? "#2a1a1d" : "#171f2c"
                    ctx.fillStyle = on ? Qt.rgba(c.r, c.g, c.b, blinkOn ? 0.85 : 0.5)
                                       : (pressedScene === b.id ? "#3a3d46" : hovered === b.id ? (b.up ? "#3a2227" : "#202b3d") : base)
                    ctx.fill()
                    ctx.lineWidth = on ? 2 : 1
                    ctx.strokeStyle = on ? c : (b.up ? "#5a2b33" : "#2b3f5e")
                    ctx.stroke()
                }
            }
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onPositionChanged: mouse => sceneRing.hovered = sceneRing.sceneAt(mouse.x, mouse.y)
                onExited: sceneRing.hovered = 0
                onPressed: mouse => sceneRing.pressedScene = sceneRing.sceneAt(mouse.x, mouse.y)
                onReleased: mouse => {
                    const hit = sceneRing.sceneAt(mouse.x, mouse.y)
                    if (hit > 0 && hit === sceneRing.pressedScene && root.station) root.station.pressScene(hit)
                    sceneRing.pressedScene = 0
                }
                onCanceled: sceneRing.pressedScene = 0
            }
        }
        Repeater {   // labels on the segments
            model: root.sceneButtons
            Text {
                required property var modelData
                required property int index
                readonly property real mid: (sceneRing.inner + sceneRing.outer) / 2
                readonly property real radians: modelData.angle * Math.PI / 180
                objectName: "stationScene" + modelData.id
                x: ring.x + ring.width / 2 + mid * Math.sin(radians) - width / 2
                y: ring.y + ring.height / 2 - mid * Math.cos(radians) - height / 2
                width: root.px(0.05)
                text: modelData.label.replace(" ", "\n")
                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                color: root.activeScene === modelData.id ? "#ffffff" : (modelData.up ? "#ffb4b4" : "#aecdff")
                font.pixelSize: Math.max(7, root.px(0.0072)); font.weight: Font.DemiBold; lineHeight: 0.9
            }
        }
        Text { x: root.px(0.739) - width / 2; y: root.py(0.502) - root.px(0.153); text: "BUILD UP"; color: "#ff6b6b"
               font.pixelSize: Math.max(8, root.px(0.0078)); font.letterSpacing: 3; font.weight: Font.Bold }
        Text { x: root.px(0.739) - width / 2; y: root.py(0.502) + root.px(0.153) - height; text: "BREAK DOWN"; color: "#6fa8ff"
               font.pixelSize: Math.max(8, root.px(0.0078)); font.letterSpacing: 3; font.weight: Font.Bold }
        RmxKnob {   // the big scene knob
            x: root.px(0.739) - width / 2; y: root.py(0.502) - root.px(0.044)
            label: ""; propertyName: "sceneAmount"; from: 0; to: 1; neutral: 0
            diameter: root.px(0.084); tone: root.sceneTone
        }
        Text { x: root.px(0.739) - width / 2; y: root.py(0.502) + root.px(0.047); text: "SCENE FX"; color: "#cfd3da"; font.pixelSize: Math.max(8, root.px(0.0075)) }
        RmxKnob { x: root.px(0.586) - width / 2; y: root.py(0.80); label: "SUB 1"; propertyName: "sub1"; from: 0; to: 1; neutral: 0.5
                  diameter: root.px(0.052); tone: root.sceneTone }
        RmxKnob { x: root.px(0.889) - width / 2; y: root.py(0.80); label: "SUB 2"; propertyName: "sub2"; from: 0; to: 1; neutral: 0.5
                  diameter: root.px(0.052); tone: root.sceneTone }

        // ── far right: RELEASE FX ──────────────────────────────────────
        Text { x: root.px(0.956) - width / 2; y: root.py(0.07); text: "RELEASE FX"; color: "#cfd3da"; font.pixelSize: Math.max(8, root.px(0.008)); font.letterSpacing: 1 }
        Column {
            x: root.px(0.915); y: root.py(0.2); spacing: root.py(0.01)
            Repeater {
                model: [{ n: 0, t: "VINYL BRAKE" }, { n: 1, t: "ECHO" }, { n: 2, t: "BACK SPIN" }]
                LampButton {
                    required property var modelData
                    objectName: "stationRelease" + modelData.n
                    width: root.px(0.075); height: root.py(0.07); text: modelData.t; tone: root.red
                    lit: !!root.station && root.station.release === modelData.n
                    onPressed2: if (root.station) root.station.release = modelData.n
                }
            }
        }
        Column {   // LED bar along the lever: fills from the top as the lever is pulled down
            x: root.px(0.925); y: root.py(0.45); spacing: root.py(0.008)
            Repeater {
                model: 8
                Rectangle {
                    required property int index
                    readonly property bool lit: !!root.station && root.station.lever * 8 > index + 0.2
                    width: root.px(0.007); height: (root.py(0.45) - 7 * root.py(0.008)) / 8; radius: 2
                    color: lit ? (index < 3 ? "#ff8a3a" : root.red) : "#2a1517"
                }
            }
        }
        Rectangle {   // the lever: pull it down, it springs back when you let go
            id: leverTrack
            objectName: "stationLeverTrack"
            x: root.px(0.956) - width / 2; y: root.py(0.45); width: root.px(0.03); height: root.py(0.45)
            radius: width / 2; color: "#0c0d0f"; border.width: 1; border.color: "#3a3d45"
            Rectangle {
                id: leverHandle
                objectName: "stationLever"
                width: parent.width * 1.5; height: root.py(0.07); radius: 6
                x: (parent.width - width) / 2
                y: (root.station ? root.station.lever : 0) * (parent.height - height)
                gradient: Gradient {
                    GradientStop { position: 0; color: leverMouse.pressed ? "#ff6a6a" : "#e6e8ec" }
                    GradientStop { position: 1; color: leverMouse.pressed ? "#c63434" : "#9fa3ab" }
                }
                border.width: 1; border.color: "#2b2d33"
                Repeater {   // grip lines
                    model: 3
                    Rectangle {
                        required property int index
                        x: parent.width * 0.18; width: parent.width * 0.64; height: 1
                        y: parent.height * (0.3 + index * 0.2); color: "#5d6068"
                    }
                }
            }
            MouseArea {
                id: leverMouse
                anchors.fill: parent; anchors.margins: -UiTheme.px(10)
                preventStealing: true
                function move(mouse) { if (root.station) root.station.lever = Math.max(0, Math.min(1, (mouse.y - leverHandle.height / 2 - (-anchors.margins)) / (leverTrack.height - leverHandle.height))) }
                onPressed: mouse => move(mouse)
                onPositionChanged: mouse => { if (pressed) move(mouse) }
                onReleased: if (root.station) root.station.lever = 0
                onCanceled: if (root.station) root.station.lever = 0
            }
        }
    }

    // Which decks go through the station: the others stay out of it.
    Row {
        x: housing.x + root.px(0.012); y: root.h + root.px(0.008); spacing: root.px(0.008)
        Text { anchors.verticalCenter: parent.verticalCenter; text: qsTr("DECKS THROUGH RMX"); color: "#9da1a8"
               font.pixelSize: Math.max(9, root.px(0.0095)); font.letterSpacing: 1.5; font.weight: Font.Bold; rightPadding: root.px(0.006) }
        Repeater {
            model: 4
            Rectangle {
                required property int index
                objectName: "stationDeck" + index
                width: root.px(0.07); height: root.px(0.03); radius: UiTheme.px(5)
                readonly property bool routed: !!root.station && ((root.station.deckMask >> index) & 1) === 1
                color: routed ? Qt.rgba(0.36, 0.89, 0.42, 0.22) : "#1a1c21"
                border.width: 1; border.color: routed ? root.green : "#42454d"
                Text { anchors.centerIn: parent; text: qsTr("DECK ") + String.fromCharCode(65 + index); color: parent.routed ? "#e8ffe9" : "#9da1a8"
                       font.pixelSize: Math.max(9, root.px(0.009)); font.weight: Font.DemiBold }
                MouseArea { anchors.fill: parent; onClicked: if (root.station) root.station.toggleDeck(index) }
            }
        }
    }
}
