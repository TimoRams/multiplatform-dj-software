import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import DJSoftware

Item {
    id: root

    property var engine: null
    property string deckId: "deckA"
    property color accentColor: UiTheme.deckA
    property int activeTab: 0
    property bool hotCueOnly: false
    property bool singleRow: false
    property bool compact: false
    readonly property var samplerController: typeof sampler !== "undefined" ? sampler : null
    readonly property var sampleEntries: samplerController ? samplerController.slots : []

    property double hotCueHoldPressedIndex: -1
    property double hotCueHoldCuePosition: 0.0
    property bool hotCueHoldWasPlaying: false
    property bool hotCueHoldHadCue: false
    property bool hotCueHoldReturnOnRelease: false

    readonly property int keyShiftTab: 8
    readonly property var tabs: hotCueOnly ? ["HOT CUE"] : ["HOT CUE", "PAD FX", "BEATJUMP", "SAMPLER", "BEAT LOOP", "SLIP LOOP", "STEMS", "GATE CUE", "KEY SHIFT"]
    readonly property real tabBarHeight: 28
    readonly property real padsContentHeight: Math.max(0, root.height - tabBarHeight - 9
        - (stemsNotice.visible ? stemsNotice.Layout.preferredHeight : 0))
    readonly property var beatJumpPads: [-16, -8, -4, -2, 2, 4, 8, 16]
    // CDJ-3000 BEAT LOOP / SLIP LOOP lengths in beats (mirrors the C++ router).
    readonly property var beatLoopPads: [0.25, 0.5, 1, 2, 4, 8, 16, 32]
    readonly property var slipLoopPads: [1 / 32, 1 / 16, 1 / 8, 1 / 4, 1 / 2, 1, 2, 4]
    property var gateCueEngine: null
    property string gateCueTrackPath: ""
    property real gateCuePosition: 0
    property int gateCuePad: -1

    function releaseGateCue() {
        const target = gateCueEngine
        const index = gateCuePad
        gateCueEngine = null
        gateCuePad = -1
        if (!target || (target.trackFilePath || "") !== gateCueTrackPath)
            return
        if (target.releaseGateCuePad) {
            target.releaseGateCuePad(index)
            return
        }
        target.pause()
        const duration = target.getDuration()
        if (duration > 0)
            target.setPosition(gateCuePosition / duration)
    }

    onEngineChanged: releaseGateCue()
    onVisibleChanged: if (!visible) releaseGateCue()
    Component.onDestruction: releaseGateCue()

    property int slipLoopHeld: -1
    // Top row: stem toggles. Bottom row: stem-specific echo outs and brake.
    readonly property var stemNames: ["VOCALS", "MELODY", "BASS", "DRUMS"]
    readonly property var stemShortNames: ["VOC", "MEL", "BASS", "DRUM"]
    readonly property var stemEffects: root.engine && root.engine.stemEffects !== undefined
        ? root.engine.stemEffects : [false, false, false, false]
    readonly property var stemFxNames: ["VOCAL ECHO", "INST ECHO", "INST BRAKER", "DRUMS ECHO"]
    readonly property var stemDescriptions: [
        "Vocal Stem: toggle vocals on/off.",
        "Melody Stem: toggle instruments, synths and melodic elements on/off.",
        "Bass Stem: toggle the bassline on/off.",
        "Drums Stem: toggle percussion and drums on/off.",
        "Vocal Echo: echo out vocals while the instrumental keeps playing. Press again to restore.",
        "Instrumental Echo: echo out melody, bass and drums while vocals continue. Press again to restore.",
        "Instrumental Braker: vinyl stop on melody, bass and drums while vocals continue. Press again to restore.",
        "Drums Echo: echo out drums while vocals, melody and bass continue. Press again to restore."
    ]
    readonly property var stemGains: root.engine && root.engine.stemGains !== undefined
        ? root.engine.stemGains : [1, 1, 1, 1]
    readonly property int stemsState: root.engine && root.engine.stemsState !== undefined ? root.engine.stemsState : 0
    readonly property var stemsController: typeof stems !== "undefined" ? stems : null
    readonly property bool stemsWithoutCache: {
        if (typeof settingsManager === "undefined" || !settingsManager || settingsManager.stemsEnabled !== false
                || !root.engine || !root.engine.hasTrack || !stemsController || !stemsController.supported
                || root.stemsState === 3)
            return false
        stemsController.cacheRevision
        return !root.engine.trackFilePath || !stemsController.hasCachedStems(root.engine.trackFilePath)
    }
    readonly property string stemsWithoutCacheNotice: qsTr("Live stems off · no prepared stems")
    readonly property bool stemsPlayheadReady: root.engine && root.engine.stemsPlayheadReady !== undefined
        && root.engine.stemsPlayheadReady
    readonly property string stemsError: root.engine && root.engine.stemsError !== undefined
        ? root.engine.stemsError : ""
    readonly property bool stemsWaiting: root.stemsState === 1
        || (root.stemsState === 2 && !root.stemsPlayheadReady)
    readonly property bool stemsSelectionEdited: root.stemGains.some(function(gain) { return gain !== 1 })
        || root.stemEffects.some(function(active) { return active })
    readonly property bool stemsSelectionPending: root.stemsWaiting && root.stemsSelectionEdited
    readonly property var compactTabs: ["CUE", "FX", "JUMP", "SMPL", "LOOP", "SLIP", "STEM"]
    function stemsTabLabel(compact) {
        var name = compact ? "STEM" : "STEMS"
        if (!root.stemsController || !root.stemsController.available) return compact ? "OFF" : name + " OFF"
        if (root.stemsWaiting)
            return compact ? "WAIT" : name + " WAIT"
        if (root.stemsState === 2)
            return (compact ? "S " : name + " ") + Math.round(root.engine.stemsProgress * 100) + "%"
        if (root.stemsState === 4) return name + " ERR"
        return name
    }
    function stemsStatusMessage() {
        if (!root.stemsController || !root.stemsController.supported)
            return "Stems are not supported by this build."
        if (root.stemsController.switchingModel)
            return qsTr("Switching separation model…")
        if (!root.stemsController.modelInstalled) {
            if (root.stemsController.error) return root.stemsController.error
            if (root.stemsController.downloading)
                return "Downloading model: " + Math.round(root.stemsController.downloadProgress * 100) + "%"
            if (root.stemsController.modelSelectionLocked)
                return qsTr("The configured stem model file is missing.")
            return qsTr("Download %1 (%2) to enable stems.")
                .arg(root.stemsController.modelName).arg(root.stemsController.modelSizeLabel)
        }
        if (!root.engine || !root.engine.hasTrack)
            return "Load a track to use stems."
        return root.stemsError || "Stem separation failed."
    }
    // Narrow decks get short captions so all seven pages stay readable.
    function tabCaption(index, compact) {
        if (index === root.keyShiftTab) return compact ? "KEY" : "KEY SHIFT"
        if (index === 3 && root.samplerController)
            return (compact ? "SMP " : "SAMPLER ") + "ABCD"[root.samplerController.bank]
        if (index === 6) return root.stemsTabLabel(compact)
        if (index === 7) return compact ? "GATE" : "GATE CUE"
        return compact ? root.compactTabs[index] : root.tabs[index]
    }
    readonly property bool usesSharedPadRouter:
        (deckId === "deckA" || deckId === "deckB")
        && typeof midiManager !== "undefined" && midiManager
    readonly property bool keyShiftMode: !hotCueOnly && activeTab === keyShiftTab
    property int localKeyShiftRange: 1
    readonly property int keyShiftRange: !usesSharedPadRouter ? localKeyShiftRange
        : (deckId === "deckB" ? midiManager.deckBKeyShiftRange : midiManager.deckAKeyShiftRange)
    readonly property var keyShiftValues: [
        [-3, -2, -1,  0, -7, -6, -5, -4],
        [ 0,  1,  2,  3, -4, -3, -2, -1],
        [ 4,  5,  6,  7,  0,  1,  2,  3]
    ]

    property int colorTargetIndex: -1

    property int padFxActiveToggle: -1
    property int padFxMomentaryHeld: -1

    function syncMidiPadMode() {
        if (root.hotCueOnly || typeof midiManager === "undefined" || !midiManager) {
            if (root.hotCueOnly) root.activeTab = 0
            return
        }
        if (root.deckId !== "deckA" && root.deckId !== "deckB")
            return
        var nextMode = root.deckId === "deckB" ? midiManager.deckBPadMode : midiManager.deckAPadMode
        var nextTab = nextMode === 4 ? root.keyShiftTab : nextMode > 4 ? nextMode - 1 : nextMode
        if (nextTab >= 0 && nextTab < root.tabs.length && root.activeTab !== nextTab)
            root.activeTab = nextTab
    }

    function syncSharedPadState() {
        if (!root.usesSharedPadRouter)
            return
        root.padFxMomentaryHeld = midiManager.performancePadFxMomentary(root.deckId)
        root.padFxActiveToggle = midiManager.performancePadFxToggle(root.deckId)
        root.slipLoopHeld = midiManager.performanceSlipLoopPad(root.deckId)
    }

    function selectPadPage(index) {
        if (index < 0 || index >= root.tabs.length)
            return
        root.activeTab = index
        if (index !== 7 && root.usesSharedPadRouter)
            midiManager.selectPerformancePadMode(root.deckId, index === root.keyShiftTab ? 4 : index >= 4 ? index + 1 : index)
    }

    readonly property int currentPadPage: keyShiftMode ? keyShiftRange
        : activeTab === 3 && samplerController ? samplerController.bank : -1
    readonly property int lastPadPage: keyShiftMode ? 2
        : activeTab === 3 && samplerController ? 3 : -1

    function stepPadPage(direction) {
        const next = currentPadPage + direction
        if (currentPadPage < 0 || next < 0 || next > lastPadPage)
            return
        if (keyShiftMode) {
            if (usesSharedPadRouter)
                midiManager.stepPerformanceKeyShiftPage(deckId, direction)
            else
                localKeyShiftRange = next
        } else {
            samplerController.bank = next
        }
    }

    Component.onCompleted: {
        syncMidiPadMode()
        syncSharedPadState()
    }

    Connections {
        target: (typeof midiManager !== "undefined" && midiManager) ? midiManager : null
        function onDeckAPadModeChanged() {
            if (root.deckId === "deckA") root.syncMidiPadMode()
        }
        function onDeckBPadModeChanged() {
            if (root.deckId === "deckB") root.syncMidiPadMode()
        }
        function onPerformancePadStateChanged(changedDeckId) {
            if (changedDeckId === root.deckId) root.syncSharedPadState()
        }
    }

    readonly property var padFxDefs: [
        { name: "ECHO",    effect: "Echo",    amount: 1.0, accent: UiTheme.sync },
        { name: "FLANGE",  effect: "Flanger", amount: 1.0, accent: UiTheme.blue },
        { name: "REVERB",  effect: "Reverb",  amount: 0.6, accent: UiTheme.deckD },
        { name: "REPEAT",  effect: "Roll",    amount: 1.0, accent: UiTheme.deckC },
        { name: "ECHO OUT",effect: "EchoOut",    accent: UiTheme.play },
        { name: "BACKSPIN",effect: "Backspin",   accent: UiTheme.deckC },
        { name: "BRAKE",   effect: "VinylBrake", accent: UiTheme.cue },
        { name: "ROLLOUT", effect: "RollOut",    accent: UiTheme.deckC },
    ]

    function padFxClearAll() {
        if (padFxMomentaryHeld >= 0) {
            padFxRelease(padFxMomentaryHeld)
            padFxMomentaryHeld = -1
        }
        if (padFxActiveToggle >= 0) {
            padFxDeactivate(padFxActiveToggle)
            padFxActiveToggle = -1
        }
    }

    onActiveTabChanged: {
        if (root.activeTab !== 7) releaseGateCue()
        if (!root.usesSharedPadRouter && root.hotCueHoldPressedIndex >= 0
                && root.engine && root.engine.endSlipHotCue)
            root.engine.endSlipHotCue(root.hotCueHoldPressedIndex)
        if (root.usesSharedPadRouter)
            root.syncSharedPadState()
        else {
            root.padFxClearAll()
            if (root.activeTab !== 5)
                root.releaseLocalSlipLoop()
        }
    }
    onHotCueOnlyChanged: {
        if (hotCueOnly)
            activeTab = 0
    }

    function padFxApply(defIndex) {
        if (!root.engine) return
        var def = root.padFxDefs[defIndex]
        if (def.effect === "VinylBrake")       root.engine.startVinylBrake()
        else if (def.effect === "EchoOut")     root.engine.startEchoOut()
        else if (def.effect === "Backspin")    root.engine.startBackspin()
        else if (def.effect === "RollOut")     root.engine.startRollOut()
        else                                   root.engine.setPadFx(def.effect, def.amount !== undefined ? def.amount : 1.0)
    }

    function padFxDeactivate(defIndex) {
        if (!root.engine) return
        var def = root.padFxDefs[defIndex]
        if (def.effect === "VinylBrake")       root.engine.stopVinylBrake()
        else if (def.effect === "EchoOut")     root.engine.stopEchoOut()
        else if (def.effect === "Backspin")    root.engine.stopBackspin()
        else if (def.effect === "RollOut")     root.engine.stopRollOut()
        else                                   root.engine.clearPadFx()
    }

    function padFxRelease(defIndex) {
        if (!root.engine) return
        root.engine.clearPadFx()
    }

    readonly property var palette16: [
        "#e04040", "#e08030", "#e0d030", "#30b050",
        "#30a0d0", "#6060e0", "#c040c0", "#e06080",
        "#ff4d4d", "#ff9f43", "#f6e05e", "#48bb78",
        "#38b2ac", "#4299e1", "#9f7aea", "#ed64a6"
    ]

    function hotCueAt(index) {
        if (!root.engine || !root.engine.hotCues || index < 0 || index >= root.engine.hotCues.length)
            return null
        return root.engine.hotCues[index]
    }

    function savedLoopAt(index) {
        if (!root.engine || !root.engine.savedLoops || index < 0 || index >= root.engine.savedLoops.length)
            return null
        return root.engine.savedLoops[index]
    }

    // "loop" | "hot" | "empty"
    function padKind(index) {
        var loop = root.savedLoopAt(index)
        if (loop && loop.set) return "loop"
        var cue = root.hotCueAt(index)
        if (cue && cue.set) return "hot"
        return "empty"
    }

    function padLabel(index) {
        var kind = root.padKind(index)
        if (kind === "loop") return root.formatLoopLabel(root.savedLoopAt(index))
        if (kind === "hot")  return root.formatCueTime(root.hotCueAt(index).positionSec)
        return "+"
    }

    function padColor(index) {
        var kind = root.padKind(index)
        if (kind === "loop") return root.savedLoopAt(index).color
        if (kind === "hot")  return root.hotCueAt(index).color
        return UiTheme.padEmpty
    }

    function formatLoopLabel(loop) {
        if (!loop || !loop.set) return "+"
        var beats = loop.lengthBeats
        if (beats >= 1.0) return beats.toFixed(0) + "B"
        return root.formatCueTime(loop.inSec)
    }

    function formatCueTime(seconds) {
        var sec = Math.max(0, seconds || 0)
        var mins = Math.floor(sec / 60)
        var s = Math.floor(sec % 60)
        return mins.toString().padStart(2, "0") + ":" + s.toString().padStart(2, "0")
    }

    function consumeHotCueHoldPlayLatch() {
        if (root.gateCueEngine) {
            if (root.gateCueEngine.latchGateCue) root.gateCueEngine.latchGateCue()
            root.gateCueEngine = null
            root.gateCuePad = -1
            return true
        }
        if (root.usesSharedPadRouter)
            return midiManager.consumePerformancePadPlayLatch(root.deckId)
        if (root.hotCueHoldPressedIndex < 0 || !root.hotCueHoldReturnOnRelease)
            return false
        root.hotCueHoldReturnOnRelease = false
        return true
    }

    function clearHotCueHoldState() {
        root.hotCueHoldPressedIndex = -1
        root.hotCueHoldCuePosition = 0.0
        root.hotCueHoldWasPlaying = false
        root.hotCueHoldHadCue = false
        root.hotCueHoldReturnOnRelease = false
    }

    function beatJumpLabel(index) {
        var b = root.beatJumpPads[index]
        return (b > 0 ? "+" : "") + b + "B"
    }

    function keyShiftValue(index) {
        var range = Math.max(0, Math.min(2, root.keyShiftRange))
        return root.keyShiftValues[range][index]
    }

    function keyShiftLabel(index) {
        var semitones = root.keyShiftValue(index)
        return semitones > 0 ? "+" + semitones : semitones.toString()
    }

    function keyShiftPadSelected(index) {
        return root.isKeyShiftSelectionAvailable
            && Math.abs(root.engine.keySemitoneOffset - root.keyShiftValue(index)) < 0.01
    }

    readonly property bool isKeyShiftSelectionAvailable:
        root.keyShiftMode && root.engine && root.engine.keySemitoneOffset !== undefined

    function loopLengthLabel(beats) {
        if (beats >= 1)
            return beats.toString()
        return "1/" + Math.round(1 / beats)
    }

    function beatLoopPadActive(index) {
        if (!root.engine || !root.engine.loopActive)
            return false
        const beats = root.beatLoopPads[index]
        return Math.abs(root.engine.loopLengthBeats - beats) <= Math.max(0.01, beats * 0.03)
    }

    function releaseLocalSlipLoop() {
        if (root.slipLoopHeld < 0)
            return
        root.slipLoopHeld = -1
        if (root.engine) root.engine.endSlipLoop()
    }

    function doBeatJump(beats) {
        if (!root.engine) return
        root.engine.beatJump(beats)
    }

    function beginPadPress(index) {
        if (root.activeTab === 3) {
            if (root.samplerController) root.samplerController.trigger(index)
            return
        }
        if (!root.engine || index < 0 || index >= 8)
            return

        if (root.activeTab === 7) {
            if (gateCuePad === index)
                return
            releaseGateCue()
            const kind = root.padKind(index)
            if (kind === "empty")
                return
            if (!root.engine.isPlaying) {
                gateCueEngine = root.engine
                gateCueTrackPath = root.engine.trackFilePath || ""
                gateCuePosition = kind === "loop" ? root.savedLoopAt(index).inSec
                                                   : root.hotCueAt(index).positionSec
                gateCuePad = index
                if (root.engine.pressGateCuePad) {
                    if (!root.engine.pressGateCuePad(index)) {
                        gateCueEngine = null
                        gateCuePad = -1
                    }
                } else {
                    root.engine.triggerCuePad(index)
                    root.engine.play()
                }
            }
            return
        }

        if (root.usesSharedPadRouter) {
            midiManager.setPerformancePadPressed(root.deckId, index, true)
            root.syncSharedPadState()
            return
        }

        if (root.keyShiftMode) {
            root.engine.setKeySemitoneOffset(root.keyShiftValue(index))
            return
        }

        const isCuePlaybackPage = root.activeTab === 0
        const kind = root.padKind(index)
        const padSet = isCuePlaybackPage && kind !== "empty"
        if (isCuePlaybackPage) {
            root.hotCueHoldPressedIndex = index
            root.hotCueHoldWasPlaying = root.engine.isPlaying
            root.hotCueHoldHadCue = padSet
            if (padSet) {
                root.hotCueHoldCuePosition = kind === "loop"
                    ? root.savedLoopAt(index).inSec
                    : root.hotCueAt(index).positionSec
                root.hotCueHoldReturnOnRelease = false
                if (root.engine.pressHotCuePad) {
                    root.engine.pressHotCuePad(index)
                } else {
                    root.engine.triggerCuePad(index)
                    if (!root.hotCueHoldWasPlaying) root.engine.play()
                }
            } else if (root.activeTab === 0) {
                root.hotCueHoldReturnOnRelease = false
                root.engine.storeCuePad(index)
            } else {
                root.clearHotCueHoldState()
            }
            return
        }

        if (root.activeTab === 1 && index < 4) {
            root.padFxMomentaryHeld = index
            root.padFxApply(index)
            return
        }

        if (root.activeTab === 1) {
            if (root.padFxActiveToggle === index) {
                root.padFxActiveToggle = -1
                root.padFxDeactivate(index)
            } else {
                if (root.padFxActiveToggle >= 0)
                    root.padFxDeactivate(root.padFxActiveToggle)
                root.padFxActiveToggle = index
                root.padFxApply(index)
            }
            return
        }

        if (root.activeTab === 2)
            root.doBeatJump(root.beatJumpPads[index])
        else if (root.activeTab === 4)
            root.engine.setBeatLoop(root.beatLoopPads[index])
        else if (root.activeTab === 5) {
            root.slipLoopHeld = index
            root.engine.beginSlipLoop(root.slipLoopPads[index])
        }
        else if (root.activeTab === 6) {
            if (root.stemsWithoutCache) return
            if (index < 4) root.engine.toggleStemMute(index)
            else root.engine.toggleStemEffect(index - 4)
        }
    }

    function endPadPress(index) {
        if (root.activeTab === 7) {
            if (root.gateCuePad === index)
                root.releaseGateCue()
            return
        }
        if (root.activeTab === 3) return
        if (index < 0 || index >= 8)
            return
        if (root.usesSharedPadRouter) {
            midiManager.setPerformancePadPressed(root.deckId, index, false)
            root.syncSharedPadState()
            return
        }

        if (root.activeTab === 0) {
            if (root.hotCueHoldPressedIndex !== index)
                return
            if (root.engine && root.engine.endSlipHotCue)
                root.engine.endSlipHotCue(index)
            if (root.hotCueHoldReturnOnRelease && root.engine) {
                root.engine.pause()
                const trackLen = root.engine.getDuration()
                if (trackLen && trackLen > 0) {
                    const normalizedPos = root.hotCueHoldCuePosition / trackLen
                    root.engine.setPosition(Math.max(0, Math.min(1.0, normalizedPos)))
                }
            }
            root.clearHotCueHoldState()
            return
        }

        if (root.activeTab === 5) {
            if (root.slipLoopHeld === index)
                root.releaseLocalSlipLoop()
            return
        }

        if (root.padFxMomentaryHeld === index) {
            root.padFxMomentaryHeld = -1
            if (root.engine) root.padFxRelease(index)
        }
    }

    function clearPad(index) {
        if (!root.engine || index < 0 || index >= 8)
            return
        if (root.usesSharedPadRouter)
            midiManager.clearPerformancePad(root.deckId, index)
        else
            root.engine.clearCuePad(index)
    }

    function openPadEditor(index, item, x, y) {
        if (!root.engine || root.activeTab !== 0)
            return
        root.colorTargetIndex = index
        const p = item.mapToItem(root, x, y)
        colorPopup.x = Math.max(0, Math.min(root.width - colorPopup.width,
                                            p.x - colorPopup.width * 0.5))
        colorPopup.y = Math.max(0, Math.min(root.height - colorPopup.height,
                                            p.y - colorPopup.height * 0.5))
        colorPopup.open()
    }

    function applyPadColor(color) {
        if (root.colorTargetIndex >= 0 && root.engine) {
            const cue = root.hotCueAt(root.colorTargetIndex)
            if (!cue || !cue.set) root.engine.storeHotCue(root.colorTargetIndex)
            root.engine.setHotCueColor(root.colorTargetIndex, color)
        }
        colorPopup.close()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            id: modeBar
            objectName: "padModeBar"
            Layout.fillWidth: true
            Layout.preferredHeight: root.tabBarHeight
            Layout.minimumHeight: root.tabBarHeight
            Layout.maximumHeight: root.tabBarHeight
            color: UiTheme.panelInset
            border.width: 1
            border.color: UiTheme.borderStrong
            radius: 0
            readonly property int arrowWidth: root.hotCueOnly ? 0 : Math.min(32, Math.floor(width * 0.06))
            readonly property real modesWidth: width - 2 - 2 * arrowWidth

            Repeater {
                model: root.hotCueOnly ? [] : [-1, 1]
                Rectangle {
                    id: pageButton
                    required property int modelData
                    objectName: modelData < 0 ? "padPagePrevious" : "padPageNext"
                    Accessible.name: modelData < 0 ? qsTr("Previous pad page") : qsTr("Next pad page")
                    x: modelData < 0 ? 1 : modeBar.width - width - 1
                    y: 1
                    width: modeBar.arrowWidth
                    height: modeBar.height - 2
                    enabled: root.currentPadPage >= 0 && root.currentPadPage + modelData >= 0
                             && root.currentPadPage + modelData <= root.lastPadPage
                    activeFocusOnTab: enabled
                    Accessible.role: Accessible.Button
                    Accessible.onPressAction: if (enabled) root.stepPadPage(modelData)
                    color: pageMouse.pressed || pageMouse.containsMouse || activeFocus
                        ? UiTheme.surfaceRaised : UiTheme.panelInset
                    border.color: UiTheme.borderSubtle
                    Text {
                        anchors.centerIn: parent
                        text: pageButton.modelData < 0 ? "◀" : "▶"
                        color: pageButton.enabled ? UiTheme.textPrimary : UiTheme.textMuted
                        font.pixelSize: 11
                    }
                    MouseArea {
                        id: pageMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.stepPadPage(pageButton.modelData)
                    }
                    TapHandler {
                        acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus
                        gesturePolicy: TapHandler.WithinBounds
                        onTapped: root.stepPadPage(pageButton.modelData)
                    }
                    Keys.onReturnPressed: root.stepPadPage(modelData)
                }
            }

            Repeater {
                model: root.tabs

                Rectangle {
                    required property int index
                    required property var modelData
                    objectName: "padTab" + index
                    x: 1 + modeBar.arrowWidth + Math.round(index * modeBar.modesWidth / root.tabs.length)
                    y: 1
                    width: Math.round((index + 1) * modeBar.modesWidth / root.tabs.length)
                           - Math.round(index * modeBar.modesWidth / root.tabs.length)
                    height: modeBar.height - 2
                    radius: 0
                    color: UiTheme.padBackground(root.accentColor, false,
                                                root.activeTab === index, tabMouse.containsMouse)
                    border.width: 0

                    Rectangle {
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        width: 1
                        visible: index > 0
                        color: UiTheme.borderSubtle
                    }

                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left; anchors.right: parent.right
                        height: 2
                        visible: root.activeTab === index
                        color: root.accentColor
                    }

                    Text {
                        objectName: "padTabLabel" + index
                        anchors.fill: parent
                        anchors.margins: 4
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        text: root.hotCueOnly ? modelData : root.tabCaption(index, parent.width < 84)
                        color: root.activeTab === index ? UiTheme.textPrimary : UiTheme.textSecondary
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 10
                        font.weight: Font.Medium
                        renderType: Text.QtRendering
                    }

                    MouseArea {
                        id: tabMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.selectPadPage(index)
                    }

                    ToolTip.visible: index === 6 && tabMouse.containsMouse
                    ToolTip.text: root.stemsSelectionPending
                        ? qsTr("Preparing this section. Output may be reduced or silent to keep muted parts out of the mix.")
                        : root.stemsWaiting ? qsTr("Preparing stems for this section.")
                        : "Toggle vocals, melody, bass and drums. Bottom row: Vocal Echo, Instrumental Echo, Instrumental Braker and Drums Echo."

                    TapHandler {
                        acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus
                        gesturePolicy: TapHandler.WithinBounds
                        onTapped: root.selectPadPage(index)
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            Layout.minimumHeight: 1
            Layout.maximumHeight: 1
        }

        Text {
            id: stemsNotice
            objectName: "stemsWaitingNotice"
            visible: root.activeTab === 6 && (root.stemsSelectionPending || root.stemsWithoutCache)
            Layout.fillWidth: true
            Layout.preferredHeight: root.stemsWithoutCache ? 24 : 18
            Layout.leftMargin: 6
            text: root.stemsWithoutCache ? root.stemsWithoutCacheNotice : qsTr("Waiting for stems · output reduced")
            color: root.stemsWithoutCache ? UiTheme.textSecondary : UiTheme.warning
            font.family: UiTheme.uiFontFamily
            font.pixelSize: 10
            wrapMode: Text.Wrap
            maximumLineCount: root.stemsWithoutCache ? 2 : 1
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }

        RowLayout {
            id: contentRow
            Layout.fillWidth: true
            Layout.margins: 4
            Layout.preferredHeight: root.padsContentHeight
            Layout.maximumHeight: root.padsContentHeight
            spacing: 4

            GridLayout {
                id: padsGrid
                Layout.fillWidth: true
                Layout.fillHeight: true
                columns: root.singleRow ? 8 : 4
                rows: root.singleRow ? 1 : 2
                columnSpacing: 4
                rowSpacing: 4

                Repeater {
                    model: 8

                    Rectangle {
                        id: padRect
                        objectName: "performancePad" + index
                        Layout.fillWidth:  true
                        Layout.fillHeight: true
                        Layout.row:    root.singleRow ? 0 : Math.floor(index / 4)
                        Layout.column: root.singleRow ? index : index % 4

                        readonly property bool isHotCueTab:   root.activeTab === 0 || root.activeTab === 7
                        readonly property bool isPadFxTab:    root.activeTab === 1
                        readonly property bool isBeatJumpTab: root.activeTab === 2
                        readonly property bool isKeyShiftTab: root.keyShiftMode
                        readonly property bool isSamplerTab:  root.activeTab === 3
                        readonly property bool isBeatLoopTab: root.activeTab === 4
                        readonly property bool isSlipLoopTab: root.activeTab === 5
                        readonly property bool isStemsTab:    root.activeTab === 6
                        readonly property bool stemUnavailable: isStemsTab && root.stemsWithoutCache
                        readonly property int stemIndex:      index % 4
                        readonly property bool isCuePlaybackTab: isHotCueTab
                        readonly property var sample: root.sampleEntries[index] || ({})
                        readonly property string kind:        root.padKind(index)
                        readonly property bool padSet:        isCuePlaybackTab && kind !== "empty"

                        readonly property bool isPadFxMomentary: isPadFxTab && index < 4
                        readonly property bool isPadFxToggle:    isPadFxTab && index >= 4
                        readonly property bool padFxToggleOn:    isPadFxToggle && root.padFxActiveToggle === index
                        readonly property bool padFxLit:
                            isPadFxMomentary
                                ? (root.padFxMomentaryHeld === index)
                                : padFxToggleOn

                        readonly property color padAccent: {
                            if (isSamplerTab && sample.color) return sample.color
                            if (padSet)        return root.padColor(index)
                            if (isBeatJumpTab) return UiTheme.cue
                            if (isBeatLoopTab) return UiTheme.play
                            if (isSlipLoopTab) return UiTheme.sync
                            if (isStemsTab)    return index < 4 ? UiTheme.blue : UiTheme.orange
                            if (isPadFxTab)    return root.padFxDefs[index].accent
                            return root.accentColor
                        }
                        readonly property bool padHeld: padMouse.pressed || padTouch.pressed
                            || (isCuePlaybackTab && root.hotCueHoldPressedIndex === index)
                            || (root.activeTab === 7 && root.gateCuePad === index)
                        readonly property bool padActive: padHeld || padFxLit || (isSamplerTab && (sample.state === "PLAYING" || sample.state === "QUEUED"))
                            || (isKeyShiftTab && root.keyShiftPadSelected(index))
                            || (isBeatLoopTab && root.beatLoopPadActive(index))
                            || (isSlipLoopTab && root.slipLoopHeld === index)
                            || (isStemsTab && (index < 4 ? root.stemGains[stemIndex] > 0.5 : root.stemEffects[index - 4]))
                        readonly property bool stemPending: isStemsTab && root.stemsSelectionPending
                            && (index < 4 ? root.stemGains[stemIndex] < 1 : root.stemEffects[index - 4])
                        readonly property bool populated: padSet || isPadFxTab || isBeatJumpTab || isKeyShiftTab
                            || isBeatLoopTab || isSlipLoopTab || isStemsTab || (isSamplerTab && !!sample.loaded)

                        ToolTip.visible: isStemsTab && padMouse.containsMouse
                        ToolTip.text: stemUnavailable ? root.stemsWithoutCacheNotice : stemPending
                            ? qsTr("Output is reduced here. The selected stem mix fades in when this section is ready.")
                            : isStemsTab ? root.stemDescriptions[index] : ""

                        radius: UiTheme.compactRadius
                        opacity: stemUnavailable ? 0.62 : 1
                        color: UiTheme.padBackground(stemPending ? UiTheme.warning : padAccent,
                                                     populated, stemPending || padActive, padMouse.containsMouse)
                        border.width: 1
                        border.color: stemPending ? UiTheme.warning : padActive ? padAccent
                                      : (padMouse.containsMouse ? UiTheme.borderHover : UiTheme.padBorder)

                        Rectangle {
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.margins: 1
                            width: 2
                            radius: 1
                            visible: padRect.populated || padRect.padActive
                            color: padRect.padAccent
                        }

                        Text {
                            id: padIndexText
                            objectName: "padIndex" + index
                            anchors.top: parent.top; anchors.left: parent.left
                            anchors.topMargin: parent.height < 38 ? 0 : 3
                            anchors.leftMargin: 6
                            height: parent.height < 38 ? parent.height : metrics.height
                            FontMetrics { id: metrics; font: padIndexText.font }
                            verticalAlignment: Text.AlignVCenter
                            text: (index + 1).toString()
                            color: padRect.padActive ? UiTheme.textPrimary : UiTheme.textLabel
                            font.pixelSize: 9
                            font.weight: Font.Medium
                            font.family: UiTheme.numericFontFamily
                            renderType: Text.QtRendering
                        }

                        // Loop-cue badge
                        Text {
                            visible: isHotCueTab && kind === "loop"
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.margins: 4
                            text: "L"
                            color: UiTheme.play
                            font.pixelSize: 9
                            font.weight: Font.Medium
                            renderType: Text.QtRendering
                        }

                        Text {
                            id: padLabelText
                            objectName: "padLabel" + index
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.leftMargin: parent.height < 38 ? 18 : 6
                            anchors.rightMargin: kind === "loop" ? 14 : 4
                            height: parent.height < 38 ? parent.height : labelMetrics.height
                            FontMetrics { id: labelMetrics; font: padLabelText.font }
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: parent.height < 38 ? 0 : 6
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            text: {
                                if (isHotCueTab)   return root.padLabel(index)
                                if (isKeyShiftTab) return root.keyShiftLabel(index)
                                if (isSamplerTab)  return sample.name || "EMPTY"
                                if (isBeatJumpTab) return root.beatJumpLabel(index)
                                if (isPadFxTab)    return root.padFxDefs[index].name
                                if (isBeatLoopTab) return root.loopLengthLabel(root.beatLoopPads[index])
                                if (isSlipLoopTab) return root.loopLengthLabel(root.slipLoopPads[index])
                                if (isStemsTab) {
                                    var name = index < 4 ? root.stemNames[stemIndex] : root.stemFxNames[index - 4]
                                    return name + (stemPending ? " WAIT" : "")
                                }
                                return "—"
                            }
                            color: populated || padActive ? UiTheme.textPrimary : UiTheme.textSecondary
                            font.pixelSize: parent.height < 30 ? 10 : 11
                            fontSizeMode: isStemsTab ? Text.HorizontalFit : Text.FixedSize
                            minimumPixelSize: 8
                            font.weight: Font.Medium
                            font.family: UiTheme.numericFontFamily
                            renderType: Text.QtRendering
                        }

                        Text {
                            visible: isPadFxTab && parent.width >= 72 && parent.height >= 38
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.margins: 4
                            text: isPadFxMomentary ? "HOLD" : "LATCH"
                            color: UiTheme.textLabel
                            font.pixelSize: 9
                            font.family: UiTheme.uiFontFamily
                            renderType: Text.QtRendering
                        }

                        MouseArea {
                            id: padMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: padRect.stemUnavailable ? Qt.ArrowCursor : Qt.PointingHandCursor
                            acceptedButtons: padRect.stemUnavailable ? Qt.NoButton : Qt.LeftButton | Qt.RightButton | Qt.MiddleButton

                            onPressed: (mouse) => {
                                if (mouse.button === Qt.LeftButton)
                                    root.beginPadPress(index)
                            }

                            onReleased: (mouse) => {
                                if (mouse.button === Qt.LeftButton)
                                    root.endPadPress(index)
                            }

                            onCanceled: root.endPadPress(index)

                            onClicked: (mouse) => {
                                if (isSamplerTab) {
                                    if (mouse.button === Qt.MiddleButton && root.samplerController) root.samplerController.stop(index)
                                    else if (mouse.button === Qt.RightButton && root.Window.window && root.Window.window.openSamplerEditor) root.Window.window.openSamplerEditor(index)
                                    return
                                }
                                if (!root.engine) return

                                if (!isHotCueTab) return

                                if (mouse.button === Qt.MiddleButton) {
                                    root.clearPad(index)
                                    return
                                }

                                if (mouse.button === Qt.RightButton) {
                                    if (kind === "loop") {
                                        root.clearPad(index)
                                        return
                                    }
                                    root.openPadEditor(index, padMouse, mouse.x, mouse.y)
                                }
                            }
                        }

                        TapHandler {
                            id: padTouch
                            enabled: !padRect.stemUnavailable
                            acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus
                            gesturePolicy: TapHandler.WithinBounds
                            onPressedChanged: {
                                if (pressed)
                                    root.beginPadPress(index)
                                else
                                    root.endPadPress(index)
                            }
                            onLongPressed: {
                                if (padRect.isSamplerTab && root.Window.window && root.Window.window.openSamplerEditor) root.Window.window.openSamplerEditor(index)
                                else root.openPadEditor(index, padRect, point.position.x, point.position.y)
                            }
                        }
                    }
                }
            }

            TurntableIndicator {
                engine: root.engine
                // A hidden pad surface (for example in the development window)
                // must not keep a per-frame QML animation alive.
                animationEnabled: root.visible
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredWidth:  Math.round(Math.min(contentRow.height, Math.max(root.compact ? 38 : 72, root.width * 0.14)))
                Layout.minimumWidth:    Layout.preferredWidth
                Layout.preferredHeight: Layout.preferredWidth
                Layout.maximumWidth:    Layout.preferredWidth
                Layout.maximumHeight:   Layout.preferredHeight
            }
        }

        Item { Layout.fillWidth: true; Layout.fillHeight: true }
    }

    Rectangle {
        id: stemsStatusOverlay
        objectName: "stemsStatusOverlay"
        x: contentRow.x + padsGrid.x
        y: contentRow.y + padsGrid.y
        width: padsGrid.width
        height: padsGrid.height
        z: 2
        color: UiTheme.panelInset
        border.color: UiTheme.borderSubtle
        visible: root.activeTab === 6 && !root.stemsWithoutCache
            && (!root.stemsController || !root.stemsController.available
                || !root.engine || !root.engine.hasTrack || root.stemsState === 4)

        RowLayout {
            anchors.fill: parent
            anchors.margins: 6
            spacing: 6
            Text {
                objectName: "stemsStatusText"
                Layout.fillWidth: true
                color: UiTheme.textPrimary
                font.family: UiTheme.uiFontFamily
                font.pixelSize: 10
                wrapMode: Text.WordWrap
                maximumLineCount: 2
                elide: Text.ElideRight
                text: root.stemsStatusMessage()
            }
            Button {
                objectName: "stemsRestoreMixAction"
                visible: root.stemsState === 4 && root.stemsSelectionEdited
                text: qsTr("Reset mix")
                onClicked: root.engine.resetStemGains()
            }
            Button {
                objectName: "stemsStatusAction"
                visible: root.stemsController && root.stemsController.supported
                    && !root.stemsController.switchingModel
                    && ((!root.stemsController.modelInstalled && !root.stemsController.modelSelectionLocked)
                        || root.stemsState === 4)
                text: root.stemsController && root.stemsController.downloading ? "Cancel"
                    : root.stemsController && !root.stemsController.modelInstalled ? "Download" : "Retry"
                onClicked: {
                    if (!root.stemsController.modelInstalled) {
                        if (root.stemsController.downloading) root.stemsController.cancelDownload()
                        else root.stemsController.downloadModel()
                    } else if (root.engine) {
                        root.engine.separateStems()
                    }
                }
            }
        }
    }

    Popup {
        id: colorPopup
        width: 132; height: 164
        modal: false; focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: UiTheme.space3
        background: PopupFrame {}

        ColumnLayout {
            anchors.fill: parent
            spacing: 5

            GridLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                columns: 4
                rowSpacing: 4
                columnSpacing: 4

                Repeater {
                    model: root.palette16
                    Rectangle {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: UiTheme.compactRadius
                        color: modelData

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.applyPadColor(modelData)
                        }
                        TapHandler {
                            acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus
                            onTapped: root.applyPadColor(modelData)
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 26
                color: UiTheme.padBackground(UiTheme.error, true, false, false)
                border.color: UiTheme.error
                border.width: 1

                Text {
                    anchors.centerIn: parent
                    text: "CLEAR"
                    color: UiTheme.textPrimary
                    font.family: UiTheme.uiFontFamily
                    font.pixelSize: 9
                    font.bold: true
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.clearPad(root.colorTargetIndex)
                        colorPopup.close()
                    }
                }
                TapHandler {
                    acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus
                    onTapped: {
                        root.clearPad(root.colorTargetIndex)
                        colorPopup.close()
                    }
                }
            }
        }
    }

    component TurntableIndicator: Item {
        id: root

        property var   engine: null
        property color ringColor: UiTheme.borderStrong
        property real  ringThickness: 3
        property real  cutoutAngleDeg: 16
        property real  baseRpm: 33.0 + 1.0/3.0   // 33⅓ RPM = 200 °/s
        property real  scratchDeadzoneDeg: 0.05
        property bool  animationEnabled: true
        readonly property bool motionActive:
            root.animationEnabled && root.visible && root.engine !== null
            && (root.engine.isPlaying || root.engine.scratchVisualActive
                || root.dragActive)
        readonly property int motionIntervalMs:
            (typeof renderPressurePolicy !== "undefined" && renderPressurePolicy)
            ? renderPressurePolicy.interactiveWaveformUpdateIntervalMs : 16

        readonly property real degreesPerSecond: 200.0

        property bool dragActive: false
        property bool _scratchEngaged: false
        property real _accumDragAngle: 0.0
        property real _totalScratchedAngle: 0.0
        property real _pressPlayheadSec: 0.0
        property real _lastCursorAngle: 0.0
        property bool _lastAngleValid: true

        function updateRotation() {
            if (!root.engine) { ringRotator.rotation = 0; return }
            var playheadSec = root.engine.scratchVisualActive
                            ? root.engine.getPlayheadPositionAtomic()
                            : root.engine.getVisualPositionQml()
            var angle = (playheadSec * root.degreesPerSecond) % 360.0
            if (angle < 0) angle += 360.0
            ringRotator.rotation = angle
        }

        function angleForPoint(xPos, yPos) {
            var dx = xPos - root.width  * 0.5
            var dy = yPos - root.height * 0.5
            var a = Math.atan2(dy, dx) * 180.0 / Math.PI
            if (a < 0) a += 360.0
            return a
        }

        // atan2-based angle tracking is numerically unstable close to the
        // platter's center: a one-pixel touch/mouse jitter there can swing the
        // angle by dozens of degrees. That instability is exactly what produces
        // the "wrong direction at the end" feeling — a scratch naturally slows
        // down and the finger can drift toward the center right as it lifts off,
        // and touchscreens commonly report a bit of contact-point jitter during
        // liftoff. Below this radius we keep reporting the last stable angle
        // instead of trusting a new, unreliable one.
        readonly property real minRadiusPx: Math.max(10, Math.min(root.width, root.height) * 0.12)

        function radiusForPoint(xPos, yPos) {
            var dx = xPos - root.width  * 0.5
            var dy = yPos - root.height * 0.5
            return Math.sqrt(dx * dx + dy * dy)
        }

        function shortestAngleDelta(from, to) {
            var d = to - from
            if (d >  180) d -= 360
            if (d < -180) d += 360
            return d
        }

        implicitWidth: 120
        implicitHeight: 120

        Item {
            id: ringRotator
            x: 0; y: 0
            width: parent.width; height: parent.height
            transformOrigin: Item.Center

            Canvas {
                id: ringCanvas
                anchors.fill: parent
                antialiasing: true

                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)

                    var cx  = width  * 0.5
                    var cy  = height * 0.5
                    var lw  = Math.max(2, root.ringThickness)
                    var rad = Math.min(width, height) * 0.5 - lw * 0.5 - 1
                    var gap = root.cutoutAngleDeg * Math.PI / 180.0
                    var s   = -Math.PI * 0.5 + gap * 0.5
                    var e   = s + (Math.PI * 2.0 - gap)

                    // The platter as a disc: soft face, a groove ring and a hub, so it reads as a jog wheel.
                    var face = ctx.createRadialGradient(cx, cy, rad * 0.1, cx, cy, rad)
                    face.addColorStop(0, "#202228")
                    face.addColorStop(1, "#14151a")
                    ctx.beginPath()
                    ctx.arc(cx, cy, rad - lw * 0.5, 0, Math.PI * 2, false)
                    ctx.fillStyle = face
                    ctx.fill()
                    ctx.lineWidth = 1
                    ctx.strokeStyle = "#2a2c33"
                    ctx.beginPath(); ctx.arc(cx, cy, rad * 0.66, 0, Math.PI * 2, false); ctx.stroke()
                    ctx.beginPath(); ctx.arc(cx, cy, rad * 0.34, 0, Math.PI * 2, false); ctx.stroke()
                    ctx.beginPath()
                    ctx.arc(cx, cy, Math.max(2, rad * 0.06), 0, Math.PI * 2, false)
                    ctx.fillStyle = "#3a3d46"
                    ctx.fill()

                    ctx.beginPath()
                    ctx.arc(cx, cy, rad, s, e, false)
                    ctx.lineWidth   = lw
                    ctx.lineCap     = "butt"
                    ctx.strokeStyle = root.ringColor
                    ctx.stroke()
                }
            }
        }

        onWidthChanged:  ringCanvas.requestPaint()
        onHeightChanged: ringCanvas.requestPaint()
        onRingColorChanged: ringCanvas.requestPaint()
        onRingThicknessChanged: ringCanvas.requestPaint()

        MouseArea {
            id: platterMouse
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            preventStealing: true
            cursorShape: root.dragActive ? Qt.ClosedHandCursor : Qt.OpenHandCursor

            function inPlatter(mouse) {
                var r  = root.width * 0.5
                var dx = mouse.x - r
                var dy = mouse.y - r
                return dx * dx + dy * dy <= r * r
            }

            property var grabbedDeck: null
            property bool vinylDrag: false

            function beginDrag(point) {
                if (!root.engine || root.engine.scrubbing || root.dragActive || !inPlatter(point))
                    return false

                grabbedDeck = root.engine
                vinylDrag = grabbedDeck.vinylJogEnabled !== false
                root.dragActive           = true
                root._scratchEngaged      = false
                root._accumDragAngle      = 0.0
                root._totalScratchedAngle = 0.0
                root._pressPlayheadSec    = grabbedDeck.getVisualPositionQml()
                // A press right near the center has no reliable angle either; the
                // first accepted onPositionChanged sample (outside the deadzone)
                // will resync the reference angle without producing a spurious
                // delta, see the "_lastAngleValid" handling below.
                root._lastAngleValid      = root.radiusForPoint(point.x, point.y) >= root.minRadiusPx
                root._lastCursorAngle     = root.angleForPoint(point.x, point.y)
                if (vinylDrag)
                    grabbedDeck.pauseForScrub(root._pressPlayheadSec)
                return true
            }

            function moveDrag(point) {
                if (!grabbedDeck) return

                // Ignore samples too close to the platter center — atan2 there is
                // noise-amplifying, and using it would risk injecting a spurious,
                // wrongly-signed angle delta into the scratch velocity (most
                // noticeable as a release "flick" in the wrong direction).
                if (root.radiusForPoint(point.x, point.y) < root.minRadiusPx) {
                    root._lastAngleValid = false
                    return
                }

                var cur = root.angleForPoint(point.x, point.y)
                if (!root._lastAngleValid) {
                    // Re-entering the reliable radius after a center dropout:
                    // resync the reference angle instead of computing a delta
                    // against a stale (possibly noisy) previous angle.
                    root._lastCursorAngle = cur
                    root._lastAngleValid = true
                    return
                }
                var delta = root.shortestAngleDelta(root._lastCursorAngle, cur)
                root._lastCursorAngle = cur
                if (delta === 0)
                    return

                if (!root._scratchEngaged) {
                    // Keep the signed travel while filtering pointer jitter.
                    // Once the drag is intentional, send all motion since press.
                    root._accumDragAngle += delta
                    if (Math.abs(root._accumDragAngle) < root.scratchDeadzoneDeg) return
                    root._scratchEngaged = true
                    delta = root._accumDragAngle
                    root._accumDragAngle = 0.0
                }

                root._totalScratchedAngle += delta
                var deltaSec = delta / root.degreesPerSecond
                if (vinylDrag)
                    grabbedDeck.scratchBySeconds(deltaSec)
                else if (grabbedDeck.isPlaying)
                    grabbedDeck.applyJogNudge(deltaSec * 12750 / 1.8)
                else
                    grabbedDeck.jogFrameBySeconds(deltaSec)
            }

            function finishDrag() {
                if (!root.dragActive) return
                root.dragActive = false
                root._scratchEngaged      = false
                root._accumDragAngle      = 0.0
                root._totalScratchedAngle = 0.0
                if (grabbedDeck && vinylDrag)
                    grabbedDeck.resumeAfterScrub()
                grabbedDeck = null
            }

            onPressed: mouse => { mouse.accepted = beginDrag(mouse) }
            onPositionChanged: mouse => { if (pressed) moveDrag(mouse) }
            onReleased: finishDrag()
            onCanceled: finishDrag()
            Component.onDestruction: finishDrag()
        }

        MultiPointTouchArea {
            anchors.fill: platterMouse
            mouseEnabled: false
            enabled: !!root.engine && !platterMouse.pressed
            property int fingerId: -1

            function finishTouch() {
                if (fingerId === -1)
                    return
                fingerId = -1
                platterMouse.finishDrag()
            }

            onPressed: points => {
                if (fingerId === -1 && platterMouse.beginDrag(points[0]))
                    fingerId = points[0].pointId
            }
            onUpdated: points => {
                for (const point of points) {
                    if (point.pointId === fingerId)
                        platterMouse.moveDrag(point)
                }
            }
            onReleased: points => {
                for (const point of points) {
                    if (point.pointId === fingerId)
                        finishTouch()
                }
            }
            onCanceled: finishTouch()
            onVisibleChanged: if (!visible) finishTouch()
            onEnabledChanged: if (!enabled) finishTouch()
        }

        // Share Qt Quick's VSync animation clock with both waveform views. The
        // platter is a position indicator, so sampling it from a drifting wall
        // timer makes an otherwise smooth waveform look as if it briefly slips.
        FrameAnimation {
            running: root.motionActive && root.motionIntervalMs <= 17
            onTriggered: root.updateRotation()
        }

        Timer {
            interval: root.motionIntervalMs
            repeat: true
            running: root.motionActive && root.motionIntervalMs > 17
            onTriggered: root.updateRotation()
        }

        Connections {
            target: root.engine
            function onPlayingChanged()  { root.updateRotation() }
            function onProgressChanged() {
                if (!root.engine || (!root.engine.isPlaying && !root.engine.scratchVisualActive))
                    root.updateRotation()
            }
            function onTempoChanged()    { root.updateRotation() }
            function onReverseChanged()  { root.updateRotation() }
            function onTrackLoaded()     { root.updateRotation() }
        }

        onEngineChanged:       updateRotation()
        Component.onCompleted: updateRotation()
    }
}
