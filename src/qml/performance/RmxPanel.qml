import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import DJSoftware

// RMX-style performance effects: tap an effect, play the X/Y pad, HOLD to latch it.
// It drives one FxManager unit, so every existing routing (decks, master) keeps working.
Item {
    id: root
    objectName: "rmxPanel"
    property var manager: null
    property int unit: 1
    property real availableHeight: 600
    property bool hold: false
    property bool saveMode: false
    // The first view is only effects, the pad and the two big switches. Everything else is behind MORE.
    property bool more: false
    // Built-in drums play through the sampler: its pads, sequencer, locks and motion all apply to them.
    property var drums: typeof sampler !== "undefined" ? sampler : null
    property int drumKit: 0
    property bool drumBeat: true
    property bool replaceArmed: false
    readonly property var drumEntries: drums && drums.slots ? drums.slots : []
    readonly property bool bankHasDrums: drumEntries.length >= 8 && drumEntries[0].loaded === true
    Timer { id: replaceTimer; interval: 3000; onTriggered: root.replaceArmed = false }
    function loadKit() {
        if (!drums) return
        if (drums.bankHasSamples() && !bankHasDrums && !replaceArmed) {
            replaceArmed = true; replaceTimer.restart(); return
        }
        replaceArmed = false
        drums.loadDrumKit(drumKit, drumBeat)
    }
    property var scenes: [null, null, null, null]

    // The X-pad plays either the effect or a roll of one of the drum samples.
    property string padMode: "fx"
    property int rollSample: 0
    property bool rollLatched: false
    readonly property var rollDivisions: [
        { label: "1/4", value: 2 }, { label: "1/8", value: 1 }, { label: "1/16", value: 0.5 },
        { label: "1/32", value: 0.25 }, { label: "1/64", value: 0.125 }]
    readonly property bool rollReady: !!drums && bankHasDrums && (drumEntries[rollSample] || ({})).loaded === true
    // SCENE FX: five build-ups and five break-downs. The lever sets how much of the scene you hear
    // and, for the timed ones, how short the beat length gets.
    property int scene: -1
    property real sceneLevel: 0
    readonly property var sceneFx: [
        { name: qsTr("Roll up"), effect: "Roll", shrink: true }, { name: qsTr("Spiral up"), effect: "Spiral", shrink: true },
        { name: qsTr("Saw up"), effect: "Mobius Saw", shrink: true }, { name: qsTr("Flanger up"), effect: "Flanger", shrink: false },
        { name: qsTr("Echo up"), effect: "Echo", shrink: true },
        { name: qsTr("Reverb"), effect: "Reverb", shrink: false }, { name: qsTr("Low cut echo"), effect: "Low Cut Echo", shrink: false },
        { name: qsTr("Multi-tap"), effect: "Multi-Tap Delay", shrink: false }, { name: qsTr("Phaser"), effect: "Phaser", shrink: false },
        { name: qsTr("Slip roll"), effect: "Slip Roll", shrink: false }]
    property var releaseState: null
    Timer {
        id: echoRelease
        onTriggered: root.finishEchoRelease()
    }
    function applyScene() {
        if (!manager || scene < 0) return
        const def = sceneFx[scene]
        manager.setWetDry(unit, sceneLevel)
        if (def.shrink && typeof manager.beatDivisionOptions === "function") {
            const options = manager.beatDivisionOptions(def.effect).filter(o => o.value > 0 && o.value <= 2)
            if (options.length > 0) {
                const index = Math.max(0, Math.min(options.length - 1, Math.round((1 - sceneLevel) * (options.length - 1))))
                manager.setSyncEnabled(unit, true)
                manager.setBeatDivision(unit, options[index].value)
            }
        }
        manager.setUnitEnabled(unit, sceneLevel > 0.02)
    }
    function setSceneLevel(value) { sceneLevel = Math.max(0, Math.min(1, value)); applyScene() }
    function selectScene(index) {
        if (!manager) return
        endTouch(true)
        if (scene === index) {           // pressing the active scene again switches it off
            scene = -1; sceneLevel = 0
            manager.setUnitEnabled(unit, false)
            return
        }
        scene = index
        manager.setEffectType(unit, sceneFx[index].effect)
        route()
        applyScene()
    }
    // RELEASE FX: brake and backspin act on the decks that are playing, echo throws the mix into a long echo.
    function playingDecks() { return decks.filter(d => d && d.playing === true) }
    function releaseBrake() { for (const d of playingDecks()) d.startVinylBrake() }
    function releaseBackspin() { for (const d of playingDecks()) d.startBackspin() }
    function releaseEcho() {
        if (!manager || echoRelease.running) return
        endTouch(true)
        releaseState = { state: remember(), effect: effect, scene: scene }
        scene = -1; sceneLevel = 0
        manager.setEffectType(unit, "Echo")
        route()
        manager.setWetDry(unit, 1)
        manager.setSyncEnabled(unit, true)
        manager.setBeatDivision(unit, 0.5)
        manager.setUnitEnabled(unit, true)
        echoRelease.interval = Math.max(900, Math.min(5000, bpm > 0 ? 4 * 60000 / bpm : 2000))
        echoRelease.restart()
    }
    function finishEchoRelease() {
        const previous = releaseState
        releaseState = null
        if (!previous || !manager) return
        if (previous.effect && previous.effect !== "---") manager.setEffectType(unit, previous.effect)
        restore(previous.state)
    }

    // The effects, grouped by character. `name` is what FxManager.setEffectType understands.
    readonly property var groups: [
        { title: qsTr("DELAY"),  color: UiTheme.sync,  effects: ["Echo", "Low Cut Echo", "Multi-Tap Delay"] },
        { title: qsTr("ROLL"),   color: UiTheme.cue,   effects: ["Roll", "Roll Out", "Slip Roll"] },
        { title: qsTr("SWEEP"),  color: "#b48cff",     effects: ["Mobius Saw", "Mobius Tri", "Spiral", "Enigma Jet"] },
        { title: qsTr("MOD"),    color: UiTheme.play,  effects: ["Flanger", "Phaser", "Tremolo"] },
        { title: qsTr("SPACE · LO-FI"), color: "#ff7ab8", effects: ["Reverb", "Bitcrusher", "Stretch"] }
    ]
    readonly property var effect: manager ? manager["effectType" + unit] : "---"
    readonly property bool engaged: manager ? manager["enabled" + unit] === true : false
    readonly property real mix: manager ? manager["wetDry" + unit] : 0
    readonly property real parameter: manager ? manager["primaryParam" + unit] : 0.5
    readonly property real division: manager ? manager["beatDiv" + unit] : 0.25
    readonly property real bpm: manager ? manager["displayBpm" + unit] : 0
    readonly property int bandMask: manager ? (manager["bandMask" + unit] ?? 7) : 7
    readonly property bool manualBpm: manager ? (manager["manualBpm" + unit] ?? false) : false
    readonly property bool reverb: canonical(effect) === "Reverb"
    readonly property bool timed: ["Echo", "Low Cut Echo", "Multi-Tap Delay", "Roll", "Roll Out", "Slip Roll", "Mobius Saw",
        "Mobius Tri", "Tremolo", "Flanger", "Phaser", "Spiral", "Enigma Jet"].indexOf(canonical(effect)) >= 0
    readonly property bool hasEffect: effect !== "---" && effect !== "" && effect !== undefined
    readonly property bool routed: !!manager && (manager.masterFxUnit === unit
        || manager["deck" + unit + "A"] === true || manager["deck" + unit + "B"] === true
        || manager["deck" + unit + "C"] === true || manager["deck" + unit + "D"] === true)
    // Timed effects need a tempo to be played; the others are played on their primary parameter.
    readonly property bool fxPadReady: hasEffect && routed && (!timed || bpm > 0)
    readonly property bool padReady: padMode === "roll" ? rollReady : fxPadReady
    readonly property var divisions: manager && typeof manager.beatDivisionOptions === "function" && hasEffect
        ? manager.beatDivisionOptions(effect) : [
            { label: "1/16", value: 0.0625 }, { label: "1/8", value: 0.125 }, { label: "1/4", value: 0.25 },
            { label: "1/2", value: 0.5 }, { label: "1", value: 1 }, { label: "2", value: 2 }, { label: "4", value: 4 }]
    readonly property bool padUsesDivision: timed
    property bool touching: false
    property real touchX: 0
    property real touchY: 0.5
    property var snapshot: null      // what the unit looked like before the pad took over
    property var latched: null       // the same, kept while HOLD keeps the effect running
    readonly property color accent: groupColor(canonical(effect))
    readonly property bool quantized: manager ? manager["quantizeEnabled" + unit] === true : false

    // The beat LEDs and the BPM follow the deck that is the sync master (else the first one playing).
    property int beatLed: 0
    readonly property var decks: [typeof deckA !== "undefined" ? deckA : null, typeof deckB !== "undefined" ? deckB : null,
                                  typeof deckC !== "undefined" ? deckC : null, typeof deckD !== "undefined" ? deckD : null]
    function masterDeck() {
        for (const d of decks) if (d && d.syncMaster === true) return d
        for (const d of decks) if (d && d.playing === true) return d
        return decks[0]
    }
    function refreshBeat() {
        if (!visible) return
        const deck = masterDeck()
        const info = deck && typeof deck.beatDisplayInfo === "function" ? deck.beatDisplayInfo() : null
        const value = info && info.valid === true && deck.playing === true ? info.beatInBar : 0
        if (value !== beatLed) beatLed = value
    }
    Connections {
        target: typeof controlClock !== "undefined" ? controlClock : null
        function onLinkTick() { root.refreshBeat() }
    }
    Repeater {
        model: root.decks
        Item {
            required property var modelData
            Connections { target: modelData; function onProgressChanged() { root.refreshBeat() } }
        }
    }

    function canonical(name) { return name === "MT Delay" ? "Multi-Tap Delay" : name === "Trans" ? "Tremolo" : name }
    function groupColor(name) {
        for (let i = 0; i < groups.length; ++i)
            if (groups[i].effects.indexOf(name) >= 0) return groups[i].color
        return UiTheme.sync
    }
    function nearestDivision(value) {
        let nearest = 0
        for (let i = 1; i < divisions.length; ++i)
            if (Math.abs(divisions[i].value - value) < Math.abs(divisions[nearest].value - value)) nearest = i
        return nearest
    }
    readonly property var padBands: padMode === "roll" ? rollDivisions : divisions
    readonly property bool padBandsShown: padMode === "roll" || padUsesDivision
    function divisionIndexAt(y) { return Math.min(padBands.length - 1, Math.floor(y * padBands.length)) }
    function route() {
        // Out of the box the RMX works on the whole mix.
        if (manager && !routed && typeof manager.setMasterAssignment === "function") manager.setMasterAssignment(unit, true)
    }
    function pick(name) {
        if (!manager) return
        endTouch(true)
        scene = -1; sceneLevel = 0
        if (manager.setEffectType) manager.setEffectType(unit, name)
        route()
    }
    function remember() {
        return { enabled: engaged, mix: mix, parameter: parameter, division: division,
                 sync: manager ? manager["syncEnabled" + unit] === true : false,
                 quantize: manager ? manager["quantizeEnabled" + unit] === true : false }
    }
    function restore(state) {
        if (!manager || !state) return
        manager.setWetDry(unit, state.mix)
        manager.setPrimaryParam(unit, state.parameter)
        manager.setBeatDivision(unit, state.division)
        manager.setSyncEnabled(unit, state.sync)
        if (manager.setQuantizeEnabled) manager.setQuantizeEnabled(unit, state.quantize)
        manager.setUnitEnabled(unit, state.enabled)
    }
    function moveTouch(x, y) {
        if (!touching || !manager) return
        touchX = Math.max(0, Math.min(1, x))
        touchY = Math.max(0, Math.min(1, y))
        if (padMode === "roll") {
            drums.startRoll(rollSample, rollDivisions[divisionIndexAt(touchY)].value, quantized)
            return
        }
        manager.setWetDry(unit, touchX)
        if (padUsesDivision) {
            manager.setSyncEnabled(unit, true)
            manager.setBeatDivision(unit, divisions[divisionIndexAt(touchY)].value)
        } else {
            manager.setPrimaryParam(unit, Math.max(0.01, touchY))
        }
    }
    function beginTouch(x, y) {
        if (touching || !padReady) return
        if (padMode === "roll") {
            rollLatched = false
            touching = true
            moveTouch(x, y)
            return
        }
        // While HOLD keeps an effect running the original state stays the one to go back to.
        snapshot = latched ? latched : remember()
        touching = true
        moveTouch(x, y)
        manager.setUnitEnabled(unit, true)
    }
    function stopRoll() { rollLatched = false; if (drums) drums.stopRoll() }
    function endTouch(force) {
        if (padMode === "roll") {
            if (touching) {
                touching = false
                if (hold && !force) { rollLatched = true; return }
            }
            if (force || !rollLatched) stopRoll()
            return
        }
        if (!touching) return
        touching = false
        const previous = snapshot
        snapshot = null
        if (hold && !force) { latched = previous; return }
        latched = null
        restore(previous)
    }
    function setHold(value) {
        if (hold === value) return
        hold = value
        if (!hold && rollLatched) stopRoll()
        if (!hold && latched) { const previous = latched; latched = null; restore(previous) }
    }
    function saveScene(index) {
        const copy = scenes.slice()
        copy[index] = { effect: effect, mix: touching ? touchX : mix, parameter: parameter, division: division, bands: bandMask }
        scenes = copy
        saveMode = false
    }
    function recallScene(index) {
        const scene = scenes[index]
        if (!scene || !manager) return
        endTouch(true)
        manager.setEffectType(unit, scene.effect)
        route()
        manager.setWetDry(unit, scene.mix)
        manager.setPrimaryParam(unit, scene.parameter)
        manager.setBeatDivision(unit, scene.division)
        manager.setSyncEnabled(unit, true)
        if (manager.setBandMask) manager.setBandMask(unit, scene.bands)
        manager.setUnitEnabled(unit, true)
    }

    onVisibleChanged: { if (!visible) { endTouch(true); setHold(false) } else route() }
    onUnitChanged: { endTouch(true); setHold(false); route() }
    onManagerChanged: { endTouch(true); route() }
    Component.onDestruction: { endTouch(true) }
    Connections {
        target: root.Window.window
        function onActiveChanged() { if (root.Window.window && !root.Window.window.active) root.endTouch(false) }
    }
    Connections {
        target: root.manager
        function onEffectType1Changed() { if (root.unit === 1) root.endTouch(true) }
        function onEffectType2Changed() { if (root.unit === 2) root.endTouch(true) }
    }

    // The ring around the pad and the controls are sized from the height the page gives us.
    readonly property real padSize: Math.max(UiTheme.px(470), Math.min(UiTheme.px(620), availableHeight - UiTheme.px(290), width * 0.42))
    implicitHeight: layout.implicitHeight

    // A small hardware-style button: dark key with a lit bar on top.
    component KeyButton: Item {
        id: key
        property string text
        property bool lit: false
        property color tone: UiTheme.play
        property bool enabledKey: true
        signal clicked()
        implicitWidth: UiTheme.px(86); implicitHeight: UiTheme.px(52)
        opacity: enabledKey ? 1 : 0.45
        Rectangle {
            anchors.fill: parent
            radius: UiTheme.px(8)
            color: keyMouse.pressed ? "#2c2f35" : "#1b1d22"
            border.width: 1; border.color: key.lit ? key.tone : "#3a3d45"
            Rectangle {
                anchors.top: parent.top; anchors.topMargin: UiTheme.px(8)
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width - UiTheme.px(24); height: UiTheme.px(8); radius: height / 2
                color: key.lit ? key.tone : "#2a3a2a"
            }
            Text {
                anchors.bottom: parent.bottom; anchors.bottomMargin: UiTheme.px(6)
                anchors.horizontalCenter: parent.horizontalCenter
                text: key.text; color: "#d6d9df"
                font.pixelSize: 13; font.weight: Font.DemiBold; font.family: UiTheme.numericFontFamily
            }
        }
        MouseArea { id: keyMouse; anchors.fill: parent; enabled: key.enabledKey; onClicked: key.clicked() }
    }

    // One knob on the metal strip, bound to a manager value of the unit.
    component StripKnob: ColumnLayout {
        id: cell
        property string label
        property real value: 0
        property real neutral: 0.5
        property string shown
        signal moved(real value)
        property bool syncing: false
        spacing: UiTheme.px(2)
        onValueChanged: if (Math.abs(knob.value - value) > 1e-4 && !knob.pressed) { syncing = true; knob.value = value; syncing = false }
        Text { Layout.alignment: Qt.AlignHCenter; text: cell.label; color: "#2a2d33"; font.pixelSize: 13; font.weight: Font.DemiBold; font.letterSpacing: 1 }
        Knob {
            id: knob
            objectName: "rmxKnob_" + cell.label
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: UiTheme.px(58); Layout.preferredHeight: UiTheme.px(58)
            from: 0; to: 1; value: 0; defaultValue: cell.neutral
            Component.onCompleted: { cell.syncing = true; value = cell.value; cell.syncing = false }
            accentColor: root.accent
            enabled: !!root.manager && root.hasEffect
            onValueChanged: if (!cell.syncing) cell.moved(value)
        }
        Text { Layout.alignment: Qt.AlignHCenter; text: cell.shown; color: "#3a4a6a"; font.pixelSize: 11; font.family: UiTheme.numericFontFamily }
    }

    RowLayout {
        id: layout
        anchors.fill: parent
        spacing: UiTheme.px(18)

        // ── The panel: tempo, strip with knobs, roll buttons, effects ─────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            spacing: UiTheme.px(8)

            // Top row: QUANTIZE, BPM display, beat LEDs and sync/tap.
            RowLayout {
                Layout.fillWidth: true
                spacing: UiTheme.px(14)
                KeyButton {
                    objectName: "rmxQuantize"
                    text: qsTr("QUANTIZE"); tone: "#ff3b3b"
                    lit: root.quantized
                    enabledKey: !!root.manager && typeof root.manager.setQuantizeEnabled === "function"
                    onClicked: root.manager.setQuantizeEnabled(root.unit, !root.quantized)
                    implicitWidth: UiTheme.px(110)
                }
                Rectangle {
                    objectName: "rmxBpmDisplay"
                    implicitWidth: UiTheme.px(150); implicitHeight: UiTheme.px(56)
                    radius: UiTheme.px(4); color: "#0b0405"; border.width: 2; border.color: "#2b2d33"
                    Text {
                        anchors.centerIn: parent; anchors.horizontalCenterOffset: -UiTheme.px(8)
                        text: root.bpm > 0 ? Math.round(root.bpm).toString() : "---"
                        color: "#ff2d2d"; font.pixelSize: UiTheme.px(46); font.family: UiTheme.numericFontFamily
                    }
                    Text {
                        anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: UiTheme.px(6)
                        text: "BPM"; color: "#ff2d2d"; font.pixelSize: 10
                    }
                }
                ColumnLayout {
                    spacing: UiTheme.px(4)
                    RowLayout {
                        spacing: UiTheme.px(6)
                        Repeater {
                            model: 4
                            Rectangle {
                                required property int index
                                objectName: "rmxBeatLed" + index
                                readonly property bool on: root.beatLed === index + 1
                                width: UiTheme.px(30); height: UiTheme.px(14); radius: UiTheme.px(3)
                                color: on ? "#4cff6a" : "#1c3a22"
                                border.width: 1; border.color: "#0d1a10"
                            }
                        }
                        Rectangle {
                            width: UiTheme.px(18); height: width; radius: width / 2
                            Layout.leftMargin: UiTheme.px(10)
                            color: root.bpm > 0 ? "#38e060" : "#1c3a22"; border.width: 2; border.color: "#2b2d33"
                        }
                    }
                    RowLayout {
                        spacing: UiTheme.px(6)
                        Text { text: qsTr("BEAT"); color: UiTheme.textSecondary; font.pixelSize: 10; Layout.preferredWidth: UiTheme.px(4 * 30 + 3 * 6) ; horizontalAlignment: Text.AlignHCenter }
                        Text { text: root.manualBpm ? qsTr("TAP") : qsTr("MASTER"); color: UiTheme.textSecondary; font.pixelSize: 10; Layout.leftMargin: UiTheme.px(10) }
                    }
                }
                Item { Layout.fillWidth: true }
                Button {
                    text: root.manualBpm ? qsTr("TAP ✓") : qsTr("TAP")
                    variant: "outline"; checked: root.manualBpm
                    enabled: !!root.manager && root.timed && !root.touching
                    onClicked: root.manager.tapBpm(root.unit)
                }
                Button {
                    text: qsTr("AUTO")
                    variant: "outline"
                    enabled: root.manualBpm && !root.touching
                    onClicked: root.manager.useAutoBpm(root.unit)
                    ToolTip.visible: hovered; ToolTip.text: qsTr("Follow the tempo of the master deck again")
                }
            }

            // The silver strip with the effect source and the knobs.
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: UiTheme.px(124)
                Rectangle {
                    id: strip
                    anchors.fill: parent
                    anchors.rightMargin: UiTheme.px(42)
                    radius: UiTheme.px(4)
                    gradient: Gradient {
                        GradientStop { position: 0; color: "#d8dadf" }
                        GradientStop { position: 1; color: "#9ea1a8" }
                    }
                }
                Rectangle {   // the pointed end of the strip
                    width: parent.height * 0.707; height: width; rotation: 45
                    x: parent.width - UiTheme.px(42) - width / 2 - UiTheme.px(2); anchors.verticalCenter: parent.verticalCenter
                    gradient: Gradient {
                        GradientStop { position: 0; color: "#c9ccd2" }
                        GradientStop { position: 1; color: "#a2a5ac" }
                    }
                }
                Rectangle {
                    objectName: "rmxFxSource"
                    x: 0; width: UiTheme.px(150); height: parent.height - UiTheme.px(28); y: UiTheme.px(14)
                    radius: UiTheme.px(6); color: "#15171b"
                    border.width: 2; border.color: root.engaged ? root.accent : "#33363d"
                    Text {
                        anchors.fill: parent; anchors.margins: UiTheme.px(8)
                        text: root.hasEffect ? root.canonical(root.effect).toUpperCase() : qsTr("FX\nSRC")
                        horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                        wrapMode: Text.WordWrap
                        color: root.hasEffect ? root.accent : "#d6d9df"
                        font.pixelSize: 16; font.weight: Font.DemiBold; font.letterSpacing: 1
                    }
                }
                RowLayout {
                    anchors.left: parent.left; anchors.leftMargin: UiTheme.px(170)
                    anchors.right: parent.right; anchors.rightMargin: UiTheme.px(84)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: UiTheme.px(10)
                    Item { Layout.fillWidth: true }
                    StripKnob {
                        label: qsTr("MASTER"); neutral: 0.5
                        value: root.mix; shown: Math.round(root.mix * 100) + "%"
                        onMoved: v => { if (!root.touching) root.manager.setWetDry(root.unit, v) }
                    }
                    Item { Layout.fillWidth: true }
                    StripKnob {
                        label: root.padUsesDivision ? qsTr("FEEDBACK") : qsTr("AMOUNT"); neutral: 0.5
                        value: root.parameter; shown: Math.round(root.parameter * 100) + "%"
                        onMoved: v => { if (!root.touching) root.manager.setPrimaryParam(root.unit, Math.max(0.01, v)) }
                    }
                    Item { Layout.fillWidth: true }
                    // The three bands play the part of the filter of the hardware: low, mid and high.
                    ColumnLayout {
                        spacing: UiTheme.px(4)
                        Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("FX BANDS"); color: "#2a2d33"; font.pixelSize: 13; font.weight: Font.DemiBold; font.letterSpacing: 1 }
                        RowLayout {
                            spacing: UiTheme.px(4)
                            Repeater {
                                model: ["L", "M", "H"]
                                Button {
                                    required property string modelData
                                    required property int index
                                    objectName: "rmxBand" + index
                                    Layout.preferredWidth: UiTheme.px(40)
                                    Layout.minimumWidth: 0
                                    text: modelData
                                    variant: "outline"
                                    checked: (root.bandMask & (1 << index)) !== 0
                                    enabled: !!root.manager && !root.touching
                                    onClicked: root.manager.toggleBand(root.unit, index)
                                }
                            }
                        }
                    }
                    Item { Layout.fillWidth: true }
                }
            }

            // ROLL FX: the beat lengths as big keys with a lit bar.
            Text {
                visible: root.padUsesDivision
                text: qsTr("ROLL FX"); color: UiTheme.textSecondary; font.pixelSize: 12; font.weight: Font.DemiBold; font.letterSpacing: 1
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: UiTheme.px(8)
                visible: root.padUsesDivision
                Repeater {
                    model: root.divisions
                    KeyButton {
                        required property var modelData
                        required property int index
                        objectName: "rmxBeat" + index
                        Layout.fillWidth: true
                        Layout.preferredWidth: UiTheme.px(60)
                        Layout.minimumWidth: UiTheme.px(28)
                        Layout.preferredHeight: UiTheme.px(56)
                        implicitWidth: UiTheme.px(60)
                        text: modelData.label
                        tone: "#7dff4a"
                        lit: root.nearestDivision(root.division) === index
                        enabledKey: !!root.manager && root.hasEffect && !root.touching
                        onClicked: {
                            root.manager.setBeatDivision(root.unit, modelData.value)
                            root.manager.setSyncEnabled(root.unit, true)
                        }
                    }
                }
            }

            // Effect pads, by group, two groups side by side.
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: UiTheme.px(14); rowSpacing: UiTheme.px(6)
            Repeater {
                model: root.groups
                ColumnLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    spacing: UiTheme.px(3)
                    Text { text: modelData.title; color: modelData.color; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 1 }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: UiTheme.px(6)
                        Repeater {
                            model: modelData.effects
                            Rectangle {
                                id: effectPad
                                required property string modelData
                                readonly property color tone: root.groupColor(modelData)
                                readonly property bool selected: root.canonical(root.effect) === modelData
                                objectName: "rmxEffect_" + modelData.replace(/ /g, "")
                                Layout.fillWidth: true
                                Layout.preferredWidth: UiTheme.px(60)
                                Layout.minimumWidth: UiTheme.px(30)
                                Layout.preferredHeight: UiTheme.px(32)
                                radius: UiTheme.px(8)
                                color: selected ? Qt.rgba(tone.r, tone.g, tone.b, root.engaged ? 0.55 : 0.30)
                                    : (padMouse.pressed ? UiTheme.controlPressed : "#1b1d22")
                                border.width: selected ? 2 : 1
                                border.color: selected ? tone : "#3a3d45"
                                Text {
                                    anchors.fill: parent; anchors.margins: UiTheme.px(3)
                                    text: modelData
                                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                    wrapMode: Text.WordWrap; elide: Text.ElideRight
                                    color: effectPad.selected ? UiTheme.textPrimary : UiTheme.textSecondary
                                    font.pixelSize: 11; font.weight: effectPad.selected ? Font.DemiBold : Font.Normal
                                }
                                MouseArea { id: padMouse; anchors.fill: parent; onClicked: root.pick(modelData) }
                            }
                        }
                    }
                }
            }
            }

            // SCENE FX: build-ups and break-downs, played with one lever.
            GridLayout {
                Layout.fillWidth: true
                columns: 7
                columnSpacing: UiTheme.px(5); rowSpacing: UiTheme.px(4)
                Text { text: qsTr("BUILD UP"); color: UiTheme.textSecondary; font.pixelSize: 10; font.letterSpacing: 1; Layout.preferredWidth: UiTheme.px(78) }
                Repeater {
                    model: 5
                    Button {
                        required property int index
                        objectName: "rmxScene" + "Fx" + index
                        Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredHeight: UiTheme.px(32)
                        text: String(index + 1)
                        variant: root.scene === index ? "accent" : "outline"
                        accentColor: UiTheme.cue
                        checked: root.scene === index
                        enabled: !!root.manager
                        onClicked: root.selectScene(index)
                        ToolTip.visible: hovered; ToolTip.text: root.sceneFx[index].name
                    }
                }
                Item { Layout.fillWidth: true; Layout.preferredWidth: 1 }
                Text { text: qsTr("BREAK DOWN"); color: UiTheme.textSecondary; font.pixelSize: 10; font.letterSpacing: 1; Layout.preferredWidth: UiTheme.px(78) }
                Repeater {
                    model: 5
                    Button {
                        required property int index
                        objectName: "rmxSceneFx" + (index + 5)
                        Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredHeight: UiTheme.px(32)
                        text: String(index + 1)
                        variant: root.scene === index + 5 ? "accent" : "outline"
                        accentColor: UiTheme.sync
                        checked: root.scene === index + 5
                        enabled: !!root.manager
                        onClicked: root.selectScene(index + 5)
                        ToolTip.visible: hovered; ToolTip.text: root.sceneFx[index + 5].name
                    }
                }
                Item { Layout.fillWidth: true; Layout.preferredWidth: 1 }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: UiTheme.px(8)
                Text {
                    Layout.preferredWidth: UiTheme.px(78)
                    text: qsTr("SCENE FX"); color: UiTheme.textSecondary; font.pixelSize: 10; font.letterSpacing: 1
                }
                Slider {
                    id: sceneSlider
                    objectName: "rmxSceneLevel"
                    Layout.fillWidth: true
                    from: 0; to: 1; defaultValue: 0
                    enabled: root.scene >= 0
                    onValueChanged: if (dragActive && root.scene >= 0) root.setSceneLevel(value)
                    Binding { target: sceneSlider; property: "value"; value: root.sceneLevel; when: !sceneSlider.dragActive; restoreMode: Binding.RestoreNone }
                }
                Text {
                    Layout.preferredWidth: UiTheme.px(96)
                    text: root.scene >= 0 ? root.sceneFx[root.scene].name : qsTr("choose a scene")
                    color: root.scene >= 0 ? root.accent : UiTheme.textSubtle; font.pixelSize: 11; elide: Text.ElideRight
                }
            }

            // FX ON / HOLD / MORE.
            RowLayout {
                Layout.fillWidth: true
                spacing: UiTheme.px(8)
                Button {
                    objectName: "rmxOn"
                    Layout.fillWidth: true
                    Layout.preferredHeight: UiTheme.px(46)
                    text: root.engaged ? qsTr("FX ON") : qsTr("FX OFF")
                    variant: root.engaged ? "accent" : "outline"
                    accentColor: root.accent
                    checked: root.engaged
                    enabled: !!root.manager && root.hasEffect && root.routed && !root.touching
                    onClicked: {
                        root.latched = null
                        root.manager.setUnitEnabled(root.unit, !root.engaged)
                    }
                }
                Button {
                    objectName: "rmxHold"
                    Layout.fillWidth: true
                    Layout.preferredHeight: UiTheme.px(46)
                    text: qsTr("HOLD")
                    variant: root.hold ? "accent" : "outline"
                    accentColor: UiTheme.cue
                    checked: root.hold
                    onClicked: root.setHold(!root.hold)
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Keeps the effect running when you let go of the pad")
                }
                Button {
                    objectName: "rmxMore"
                    Layout.preferredHeight: UiTheme.px(46)
                    text: root.more ? qsTr("LESS") : qsTr("MORE")
                    variant: "outline"
                    checked: root.more
                    onClicked: root.more = !root.more
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Scenes and drums")
                }
            }

            // MORE: scenes and drums.
            RowLayout {
                visible: root.more
                Layout.fillWidth: true
                spacing: UiTheme.px(8)
                Text { text: qsTr("SCENES"); color: UiTheme.textSecondary; font.pixelSize: 11 }
                Button {
                    objectName: "rmxSceneSave"
                    text: qsTr("SAVE")
                    variant: root.saveMode ? "accent" : "outline"
                    checked: root.saveMode
                    enabled: root.hasEffect
                    onClicked: root.saveMode = !root.saveMode
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Press SAVE, then a slot, to store the current effect, mix and beat length")
                }
                Repeater {
                    model: 4
                    Button {
                        required property int index
                        objectName: "rmxScene" + index
                        Layout.fillWidth: true; Layout.minimumWidth: 0
                        readonly property var scene: root.scenes[index]
                        text: scene ? String(index + 1) + " · " + root.canonical(scene.effect).split(" ")[0] : String(index + 1)
                        variant: "outline"
                        accentColor: scene ? root.groupColor(root.canonical(scene.effect)) : UiTheme.sync
                        enabled: root.saveMode ? root.hasEffect : !!scene
                        onClicked: root.saveMode ? root.saveScene(index) : root.recallScene(index)
                    }
                }
            }
            // ── Drums: built-in synth voices played through the sampler ──
            ColumnLayout {
                id: drumSection
                objectName: "rmxDrums"
                visible: root.more
                Layout.fillWidth: true
                spacing: UiTheme.px(6)
                Flow {
                    Layout.fillWidth: true
                    spacing: UiTheme.px(6)
                    Text { text: qsTr("DRUMS"); height: UiTheme.px(28); verticalAlignment: Text.AlignVCenter; color: UiTheme.textSecondary; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 1 }
                    Repeater {
                        model: 4
                        Rectangle {
                            required property int index
                            objectName: "rmxBank" + index
                            readonly property bool selected: !!root.drums && root.drums.bank === index
                            width: UiTheme.px(34); height: UiTheme.px(28)
                            radius: UiTheme.controlRadius
                            color: selected ? UiTheme.controlSelected : UiTheme.panelDeep
                            border.width: 1; border.color: selected ? UiTheme.focus : UiTheme.borderSubtle
                            Text { anchors.centerIn: parent; text: "ABCD"[index]; color: parent.selected ? UiTheme.textPrimary : UiTheme.textSecondary; font.pixelSize: 12 }
                            MouseArea { anchors.fill: parent; onClicked: if (root.drums) root.drums.bank = index }
                        }
                    }
                    Repeater {
                        model: ["808", "909"]
                        Rectangle {
                            required property string modelData
                            required property int index
                            objectName: "rmxKit" + modelData
                            readonly property bool selected: root.drumKit === index
                            width: UiTheme.px(48); height: UiTheme.px(28)
                            radius: UiTheme.controlRadius
                            color: selected ? UiTheme.controlSelected : UiTheme.panelDeep
                            border.width: 1; border.color: selected ? UiTheme.focus : UiTheme.borderSubtle
                            Text { anchors.centerIn: parent; text: modelData; color: parent.selected ? UiTheme.textPrimary : UiTheme.textSecondary; font.pixelSize: 12 }
                            MouseArea { anchors.fill: parent; onClicked: root.drumKit = index }
                        }
                    }
                    Rectangle {
                        objectName: "rmxKitBeat"
                        width: UiTheme.px(76); height: UiTheme.px(28)
                        radius: UiTheme.controlRadius
                        color: root.drumBeat ? UiTheme.controlSelected : UiTheme.panelDeep
                        border.width: 1; border.color: root.drumBeat ? UiTheme.focus : UiTheme.borderSubtle
                        Text { anchors.centerIn: parent; text: qsTr("+ BEAT"); color: root.drumBeat ? UiTheme.textPrimary : UiTheme.textSecondary; font.pixelSize: 12 }
                        MouseArea { anchors.fill: parent; onClicked: root.drumBeat = !root.drumBeat }
                    }
                    Rectangle {
                        objectName: "rmxLoadKit"
                        width: UiTheme.px(150); height: UiTheme.px(28)
                        radius: UiTheme.controlRadius
                        color: root.replaceArmed ? UiTheme.dangerFill : UiTheme.panelRaised
                        border.width: 1; border.color: root.replaceArmed ? UiTheme.error : UiTheme.borderStrong
                        Text {
                            anchors.centerIn: parent
                            text: root.replaceArmed ? qsTr("TAP AGAIN: REPLACE") : (root.bankHasDrums ? qsTr("RELOAD KIT") : qsTr("LOAD KIT"))
                            color: UiTheme.textPrimary; font.pixelSize: 12; font.weight: Font.DemiBold
                        }
                        MouseArea { anchors.fill: parent; enabled: !!root.drums; onClicked: root.loadKit() }
                    }
                    Rectangle {
                        objectName: "rmxSeq"
                        readonly property bool running: !!root.drums && root.drums.sequencerEnabled
                        width: UiTheme.px(70); height: UiTheme.px(28)
                        radius: UiTheme.controlRadius
                        color: running ? UiTheme.dangerFill : UiTheme.panelRaised
                        border.width: 1; border.color: running ? UiTheme.error : UiTheme.borderStrong
                        Text { anchors.centerIn: parent; text: parent.running ? qsTr("■ STOP") : qsTr("▶ PLAY"); color: UiTheme.textPrimary; font.pixelSize: 12; font.weight: Font.DemiBold }
                        MouseArea { anchors.fill: parent; enabled: !!root.drums; onClicked: root.drums.sequencerEnabled = !root.drums.sequencerEnabled }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: UiTheme.px(6)
                    Repeater {
                        model: 8
                        Rectangle {
                            id: drumPad
                            required property int index
                            readonly property var entry: root.drumEntries[index] || ({})
                            readonly property bool loaded: entry.loaded === true
                            readonly property bool playing: entry.transportState === "PLAYING"
                            readonly property color tone: entry.color ? entry.color : UiTheme.borderStrong
                            objectName: "rmxDrum" + index
                            Layout.fillWidth: true
                            Layout.preferredWidth: UiTheme.px(60)
                            Layout.minimumWidth: UiTheme.px(40)
                            Layout.preferredHeight: UiTheme.px(64)
                            radius: UiTheme.controlRadius
                            color: playing ? Qt.rgba(tone.r, tone.g, tone.b, 0.65)
                                : (drumMouse.pressed ? Qt.rgba(tone.r, tone.g, tone.b, 0.40) : (loaded ? Qt.rgba(tone.r, tone.g, tone.b, 0.16) : UiTheme.panelDeep))
                            border.width: playing ? 2 : 1
                            border.color: loaded ? tone : UiTheme.borderSubtle
                            Text {
                                anchors.fill: parent; anchors.margins: UiTheme.px(3)
                                text: drumPad.loaded ? drumPad.entry.name : qsTr("empty")
                                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                wrapMode: Text.WordWrap; elide: Text.ElideRight
                                color: drumPad.loaded ? UiTheme.textPrimary : UiTheme.textSubtle
                                font.pixelSize: 12; font.weight: Font.DemiBold
                            }
                            MouseArea {
                                id: drumMouse
                                anchors.fill: parent
                                enabled: drumPad.loaded
                                onPressed: root.drums.trigger(drumPad.index)
                            }
                        }
                    }
                }
            }
        }

        // ── The X-pad with its beat ring, the samples and RELEASE FX ──────
        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            spacing: UiTheme.px(10)
        Item {
            Layout.preferredWidth: root.padSize
            Layout.preferredHeight: root.padSize
            Layout.alignment: Qt.AlignHCenter
            Rectangle {   // dark disc under everything
                anchors.fill: parent; radius: width / 2
                color: "#17191d"; border.width: 2; border.color: "#2b2d33"
            }
            // 16 segments: they fill with the beats of the bar, the rest stays dim.
            Repeater {
                model: 16
                Item {
                    required property int index
                    anchors.centerIn: parent
                    width: parent.width; height: parent.height
                    rotation: -90 + 11.25 + index * 22.5
                    readonly property bool lit: root.beatLed > 0 && index < root.beatLed * 4 && index >= (root.beatLed - 1) * 4
                    readonly property bool past: root.beatLed > 0 && index < (root.beatLed - 1) * 4
                    Rectangle {
                        x: parent.width - root.padSize * 0.055
                        y: parent.height / 2 - height / 2
                        width: root.padSize * 0.045; height: root.padSize * 0.11
                        radius: UiTheme.px(3)
                        color: parent.lit ? "#ff4a3a" : parent.past ? "#7c2220" : (index < 8 ? "#4a1a1c" : "#1a2a4a")
                    }
                }
            }
            Rectangle {
                id: xyPad
                objectName: "rmxPad"
                anchors.centerIn: parent
                width: parent.width * 0.6; height: width; radius: UiTheme.px(16)
                color: UiTheme.displayBackground
                border.width: root.engaged || root.touching ? 3 : 1
                border.color: root.engaged || root.touching ? root.accent : UiTheme.borderSubtle
                clip: true
                // Beat length bands (timed effects) or an amount scale (the others).
                Repeater {
                    model: root.padBandsShown ? root.padBands.length : 4
                    Item {
                        required property int index
                        readonly property int count: root.padBandsShown ? root.padBands.length : 4
                        readonly property bool active: root.padBandsShown
                            && root.divisionIndexAt(root.touching ? root.touchY : 0) === index && root.touching
                            || (!root.touching && root.padMode === "fx" && root.padUsesDivision && root.nearestDivision(root.division) === index && root.engaged)
                        y: xyPad.height - (index + 1) * xyPad.height / count
                        width: xyPad.width; height: xyPad.height / count
                        Rectangle { anchors.fill: parent; color: root.accent; opacity: parent.active ? 0.20 : (index % 2 ? 0.05 : 0) }
                        Rectangle { width: parent.width; height: 1; color: UiTheme.borderSubtle; opacity: 0.6 }
                        Text {
                            visible: root.padBandsShown
                            anchors.horizontalCenter: parent.horizontalCenter; anchors.verticalCenter: parent.verticalCenter
                            text: root.padBandsShown ? root.padBands[index].label : ""
                            color: parent.active ? root.accent : UiTheme.textSubtle
                            font.pixelSize: 13; font.family: UiTheme.numericFontFamily
                        }
                    }
                }
                // Wet level fills from the left.
                Rectangle {
                    height: parent.height
                    width: (root.touching ? root.touchX : (root.engaged ? root.mix : 0)) * parent.width
                    color: root.accent; opacity: 0.12
                }
                Rectangle { visible: root.touching; x: root.touchX * (parent.width - 1); width: 1; height: parent.height; color: root.accent }
                Rectangle { visible: root.touching; y: (1 - root.touchY) * (parent.height - 1); height: 1; width: parent.width; color: root.accent }
                Rectangle {
                    visible: root.touching || (root.engaged && root.hold)
                    readonly property real px: root.touching ? root.touchX : root.mix
                    readonly property real py: root.touching ? root.touchY : 0.5
                    width: UiTheme.px(34); height: width; radius: width / 2
                    x: px * (parent.width - 1) - width / 2; y: (1 - py) * (parent.height - 1) - height / 2
                    color: "transparent"; border.width: 3; border.color: root.accent
                    Rectangle { anchors.centerIn: parent; width: parent.width * 0.4; height: width; radius: width / 2; color: root.accent }
                }
                Rectangle {
                    visible: !root.touching
                    anchors.horizontalCenter: parent.horizontalCenter; y: parent.height * 0.12 - UiTheme.px(4)
                    width: statusText.contentWidth + UiTheme.px(20); height: statusText.contentHeight + UiTheme.px(8)
                    radius: UiTheme.px(6); color: UiTheme.displayBackground; opacity: 0.92
                }
                Text {
                    id: statusText
                    anchors.horizontalCenter: parent.horizontalCenter; anchors.top: parent.top; anchors.topMargin: parent.height * 0.12
                    visible: !root.touching
                    width: parent.width * 0.7
                    horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                    text: root.padMode === "roll" ? (root.rollReady ? qsTr("HOLD TO ROLL") : qsTr("LOAD THE DRUM KIT"))
                        : !root.hasEffect ? qsTr("PICK AN EFFECT")
                        : root.timed && root.bpm <= 0 ? qsTr("PLAY A TRACK OR TAP THE TEMPO")
                        : root.engaged ? root.canonical(root.effect).toUpperCase() + qsTr("  ·  ON") : qsTr("TOUCH AND DRAG")
                    color: root.hasEffect || root.padMode === "roll" ? UiTheme.textSecondary : UiTheme.textSubtle
                    font.pixelSize: 15; font.letterSpacing: 2
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: parent.height * 0.1
                    text: qsTr("DRY  →  WET"); color: UiTheme.textSubtle; font.pixelSize: 11
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: parent.height * 0.2
                    visible: root.touching
                    text: root.padMode === "roll" ? root.padBands[root.divisionIndexAt(root.touchY)].label
                        : Math.round(root.touchX * 100) + "%  ·  " + (root.padUsesDivision
                        ? root.divisions[root.divisionIndexAt(root.touchY)].label : Math.round(root.touchY * 100) + "%")
                    color: root.accent; font.pixelSize: 18; font.family: UiTheme.numericFontFamily
                }
                MouseArea {
                    anchors.fill: parent
                    enabled: root.padReady
                    preventStealing: true
                    onPressed: mouse => root.beginTouch(mouse.x / width, 1 - mouse.y / height)
                    onPositionChanged: mouse => { if (pressed) root.moveTouch(mouse.x / width, 1 - mouse.y / height) }
                    onReleased: root.endTouch(false)
                    onCanceled: root.endTouch(false)
                }
            }
        }

        // What the pad plays: the effect, or a roll of one of the drum samples.
        RowLayout {
            Layout.fillWidth: true
            spacing: UiTheme.px(6)
            Button {
                objectName: "rmxPadFx"
                Layout.fillWidth: true; Layout.minimumWidth: 0
                text: qsTr("X-PAD FX")
                variant: root.padMode === "fx" ? "accent" : "outline"
                accentColor: root.accent
                checked: root.padMode === "fx"
                onClicked: { root.endTouch(true); root.padMode = "fx" }
            }
            Button {
                objectName: "rmxPadRoll"
                Layout.fillWidth: true; Layout.minimumWidth: 0
                text: qsTr("SAMPLE ROLL")
                variant: root.padMode === "roll" ? "accent" : "outline"
                accentColor: UiTheme.cue
                checked: root.padMode === "roll"
                onClicked: { root.endTouch(true); root.padMode = "roll" }
                ToolTip.visible: hovered; ToolTip.text: qsTr("Hold the pad to roll the chosen sample; up is a faster roll")
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: UiTheme.px(6)
            Repeater {
                model: 4
                Button {
                    required property int index
                    objectName: "rmxSample" + index
                    readonly property var entry: root.drumEntries[index] || ({})
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    Layout.preferredHeight: UiTheme.px(44)
                    text: entry.loaded === true ? String(entry.name).toUpperCase() : qsTr("—")
                    variant: root.rollSample === index ? "accent" : "outline"
                    accentColor: UiTheme.cue
                    checked: root.rollSample === index
                    enabled: !!root.drums
                    onPressed: { root.rollSample = index; if (entry.loaded === true && !root.touching) root.drums.trigger(index) }
                }
            }
            Button {
                objectName: "rmxKitLoad"
                Layout.preferredHeight: UiTheme.px(44)
                visible: !root.bankHasDrums
                text: qsTr("LOAD KIT")
                variant: "outline"
                enabled: !!root.drums
                onClicked: root.loadKit()
            }
        }
        Text { text: qsTr("RELEASE FX"); color: UiTheme.textSecondary; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 1 }
        RowLayout {
            Layout.fillWidth: true
            spacing: UiTheme.px(6)
            Button {
                objectName: "rmxReleaseBrake"
                Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredHeight: UiTheme.px(44)
                text: qsTr("VINYL BRAKE"); variant: "outline"
                enabled: root.playingDecks().length > 0
                onClicked: root.releaseBrake()
                ToolTip.visible: hovered; ToolTip.text: qsTr("Slows down the decks that are playing, like stopping a turntable")
            }
            Button {
                objectName: "rmxReleaseEcho"
                Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredHeight: UiTheme.px(44)
                text: qsTr("ECHO"); variant: echoRelease.running ? "accent" : "outline"
                accentColor: UiTheme.sync
                enabled: !!root.manager
                onClicked: root.releaseEcho()
                ToolTip.visible: hovered; ToolTip.text: qsTr("Throws the mix into a long echo for four beats")
            }
            Button {
                objectName: "rmxReleaseBackspin"
                Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredHeight: UiTheme.px(44)
                text: qsTr("BACK SPIN"); variant: "outline"
                enabled: root.playingDecks().length > 0
                onClicked: root.releaseBackspin()
                ToolTip.visible: hovered; ToolTip.text: qsTr("Spins the decks that are playing backwards")
            }
        }
        }
    }
}
