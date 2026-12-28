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
    readonly property bool padReady: hasEffect && routed && (!timed || bpm > 0)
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
    function divisionIndexAt(y) { return Math.min(divisions.length - 1, Math.floor(y * divisions.length)) }
    function route() {
        // Out of the box the RMX works on the whole mix.
        if (manager && !routed && typeof manager.setMasterAssignment === "function") manager.setMasterAssignment(unit, true)
    }
    function pick(name) {
        if (!manager) return
        endTouch(true)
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
        // While HOLD keeps an effect running the original state stays the one to go back to.
        snapshot = latched ? latched : remember()
        touching = true
        moveTouch(x, y)
        manager.setUnitEnabled(unit, true)
    }
    function endTouch(force) {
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

    implicitHeight: layout.implicitHeight

    RowLayout {
        id: layout
        anchors.fill: parent
        spacing: UiTheme.px(14)

        // ── Effect pads ────────────────────────────────────────────────
        ColumnLayout {
            Layout.preferredWidth: UiTheme.px(330)
            Layout.minimumWidth: UiTheme.px(240)
            Layout.maximumWidth: UiTheme.px(380)
            Layout.alignment: Qt.AlignTop
            spacing: UiTheme.px(8)
            Repeater {
                model: root.groups
                ColumnLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: UiTheme.px(4)
                    Text { text: modelData.title; color: modelData.color; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 1 }
                    GridLayout {
                        Layout.fillWidth: true
                        columns: 3
                        columnSpacing: UiTheme.px(6); rowSpacing: UiTheme.px(6)
                        Repeater {
                            model: modelData.effects
                            Rectangle {
                                id: effectPad
                                required property string modelData
                                readonly property color tone: root.groupColor(modelData)
                                readonly property bool selected: root.canonical(root.effect) === modelData
                                objectName: "rmxEffect_" + modelData.replace(/ /g, "")
                                Layout.fillWidth: true
                                Layout.preferredHeight: Math.max(UiTheme.touchTarget, UiTheme.px(46))
                                radius: UiTheme.controlRadius
                                color: selected ? Qt.rgba(tone.r, tone.g, tone.b, root.engaged ? 0.55 : 0.30)
                                    : (padMouse.pressed ? UiTheme.controlPressed : UiTheme.panelDeep)
                                border.width: selected ? 2 : 1
                                border.color: selected ? tone : UiTheme.borderSubtle
                                Text {
                                    anchors.fill: parent; anchors.margins: UiTheme.px(3)
                                    text: modelData
                                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                    wrapMode: Text.WordWrap; elide: Text.ElideRight
                                    color: effectPad.selected ? UiTheme.textPrimary : UiTheme.textSecondary
                                    font.pixelSize: 12; font.weight: effectPad.selected ? Font.DemiBold : Font.Normal
                                }
                                MouseArea { id: padMouse; anchors.fill: parent; onClicked: root.pick(modelData) }
                            }
                        }
                    }
                }
            }
        }

        // ── X/Y pad and beat lengths ───────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            spacing: UiTheme.px(8)
            Rectangle {
                id: xyPad
                objectName: "rmxPad"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(UiTheme.px(200), Math.min(UiTheme.px(760), root.availableHeight - UiTheme.px(440)))
                color: UiTheme.displayBackground
                radius: UiTheme.controlRadius
                border.width: root.engaged || root.touching ? 2 : 1
                border.color: root.engaged || root.touching ? root.accent : UiTheme.borderSubtle
                clip: true
                // Beat length bands (timed effects) or an amount scale (the others).
                Repeater {
                    model: root.padUsesDivision ? root.divisions.length : 4
                    Item {
                        required property int index
                        readonly property int count: root.padUsesDivision ? root.divisions.length : 4
                        readonly property bool active: root.padUsesDivision
                            && root.divisionIndexAt(root.touching ? root.touchY : 0) === index && root.touching
                            || (!root.touching && root.padUsesDivision && root.nearestDivision(root.division) === index && root.engaged)
                        y: xyPad.height - (index + 1) * xyPad.height / count
                        width: xyPad.width; height: xyPad.height / count
                        Rectangle { anchors.fill: parent; color: root.accent; opacity: parent.active ? 0.20 : (index % 2 ? 0.05 : 0) }
                        Rectangle { width: parent.width; height: 1; color: UiTheme.borderSubtle; opacity: 0.6 }
                        Text {
                            visible: root.padUsesDivision
                            anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; anchors.leftMargin: UiTheme.px(10)
                            text: root.padUsesDivision ? root.divisions[index].label : ""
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
                Text {
                    anchors.centerIn: parent
                    visible: !root.touching
                    horizontalAlignment: Text.AlignHCenter
                    text: !root.hasEffect ? qsTr("PICK AN EFFECT")
                        : root.timed && root.bpm <= 0 ? qsTr("PLAY A TRACK OR TAP THE TEMPO")
                        : root.engaged ? root.canonical(root.effect).toUpperCase() + qsTr("  ·  ON") : qsTr("TOUCH AND DRAG")
                    color: root.hasEffect ? UiTheme.textSecondary : UiTheme.textSubtle
                    font.pixelSize: 20; font.letterSpacing: 2
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.margins: UiTheme.px(10)
                    text: qsTr("DRY  →  WET"); color: UiTheme.textSubtle; font.pixelSize: 11
                }
                Text {
                    anchors.right: parent.right; anchors.top: parent.top; anchors.margins: UiTheme.px(10)
                    text: root.padUsesDivision ? qsTr("BEAT LENGTH ↑") : qsTr("AMOUNT ↑")
                    color: UiTheme.textSubtle; font.pixelSize: 11
                }
                Text {
                    anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: UiTheme.px(10)
                    visible: root.touching
                    text: Math.round(root.touchX * 100) + "%  ·  " + (root.padUsesDivision
                        ? root.divisions[root.divisionIndexAt(root.touchY)].label : Math.round(root.touchY * 100) + "%")
                    color: root.accent; font.pixelSize: 16; font.family: UiTheme.numericFontFamily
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
            // Beat length buttons: pick the length without touching the pad.
            RowLayout {
                Layout.fillWidth: true
                spacing: UiTheme.px(6)
                visible: root.padUsesDivision
                Text { text: qsTr("BEAT"); color: UiTheme.textSecondary; font.pixelSize: 11 }
                Repeater {
                    model: root.divisions
                    Rectangle {
                        required property var modelData
                        required property int index
                        objectName: "rmxBeat" + index
                        readonly property bool selected: root.nearestDivision(root.division) === index
                        readonly property bool usable: !!root.manager && root.hasEffect && !root.touching
                        Layout.fillWidth: true
                        Layout.preferredWidth: UiTheme.px(48)
                        Layout.minimumWidth: UiTheme.px(28)
                        Layout.preferredHeight: UiTheme.touchTarget
                        radius: UiTheme.controlRadius
                        color: selected ? Qt.rgba(root.accent.r, root.accent.g, root.accent.b, 0.30)
                            : (beatMouse.pressed ? UiTheme.controlPressed : UiTheme.panelDeep)
                        border.width: selected ? 2 : 1
                        border.color: selected ? root.accent : UiTheme.borderSubtle
                        opacity: usable ? 1 : 0.5
                        Text {
                            anchors.centerIn: parent
                            text: modelData.label
                            color: parent.selected ? UiTheme.textPrimary : UiTheme.textSecondary
                            font.pixelSize: 12; font.family: UiTheme.numericFontFamily
                        }
                        MouseArea {
                            id: beatMouse
                            anchors.fill: parent
                            enabled: parent.usable
                            onClicked: {
                                root.manager.setBeatDivision(root.unit, modelData.value)
                                root.manager.setSyncEnabled(root.unit, true)
                            }
                        }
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

        // ── Big switches ───────────────────────────────────────────────
        ColumnLayout {
            Layout.preferredWidth: UiTheme.px(130)
            Layout.minimumWidth: UiTheme.px(96)
            Layout.alignment: Qt.AlignTop
            spacing: UiTheme.px(8)
            Button {
                objectName: "rmxOn"
                Layout.fillWidth: true
                Layout.preferredHeight: UiTheme.px(72)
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
                Layout.preferredHeight: UiTheme.px(56)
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
                Layout.fillWidth: true
                text: root.more ? qsTr("LESS") : qsTr("MORE")
                variant: "outline"
                checked: root.more
                onClicked: root.more = !root.more
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Bands, tempo, scenes and drums")
            }
            Text { visible: root.more; text: qsTr("BANDS"); color: UiTheme.textSecondary; font.pixelSize: 11 }
            RowLayout {
                visible: root.more
                Layout.fillWidth: true
                spacing: UiTheme.px(4)
                Repeater {
                    model: ["L", "M", "H"]
                    Button {
                        required property string modelData
                        required property int index
                        objectName: "rmxBand" + index
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: modelData
                        variant: "outline"
                        checked: (root.bandMask & (1 << index)) !== 0
                        enabled: !!root.manager && !root.touching
                        onClicked: root.manager.toggleBand(root.unit, index)
                    }
                }
            }
            Text {
                visible: root.more
                text: root.bpm > 0 ? root.bpm.toFixed(1) + " BPM" : "— BPM"
                color: UiTheme.textSecondary; font.pixelSize: 12; font.family: UiTheme.numericFontFamily
            }
            RowLayout {
                visible: root.more
                Layout.fillWidth: true
                spacing: UiTheme.px(4)
                Button {
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    text: root.manualBpm ? qsTr("TAP ✓") : qsTr("TAP")
                    variant: "outline"; checked: root.manualBpm
                    enabled: !!root.manager && root.timed && !root.touching
                    onClicked: root.manager.tapBpm(root.unit)
                }
                Button {
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    text: qsTr("AUTO")
                    variant: "outline"
                    enabled: root.manualBpm && !root.touching
                    onClicked: root.manager.useAutoBpm(root.unit)
                }
            }
            Rectangle { visible: root.more; Layout.fillWidth: true; implicitHeight: 1; color: UiTheme.borderSubtle }
            RowLayout {
                visible: root.more
                Layout.fillWidth: true
                Text { text: qsTr("SCENES"); color: UiTheme.textSecondary; font.pixelSize: 11; Layout.fillWidth: true }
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
            }
            GridLayout {
                visible: root.more
                Layout.fillWidth: true
                columns: 2
                columnSpacing: UiTheme.px(4); rowSpacing: UiTheme.px(4)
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
        }
    }
}
