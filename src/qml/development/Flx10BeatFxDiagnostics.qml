import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window
import DJSoftware

ColumnLayout {
    id: root
    readonly property var manager: typeof midiManager !== "undefined" ? midiManager : null
    readonly property var hid: typeof controllerManager !== "undefined" ? controllerManager : null
    property var status: ({})
    property var jogStatus: ({})
    property int overrideDeck: 0
    readonly property bool windowVisible: !!Window.window && Window.window.visible

    function resetCueTest() {
        if (hid && overrideDeck > 0)
            hid.setFlx10JogCueTest(overrideDeck, 0x80, -1, 0)
        overrideDeck = 0
    }
    onVisibleChanged: if (!visible) resetCueTest()
    onWindowVisibleChanged: if (!windowVisible) resetCueTest()
    property string result: ""
    spacing: UiTheme.space2

    function refresh() {
        if (manager)
            status = manager.flx10BeatFxDiagnostics()
        if (hid && showJog.checked)
            jogStatus = hid.flx10JogDiagnostics(jogDeck.currentIndex + 1)
    }

    Component.onCompleted: refresh()
    Component.onDestruction: {
        resetCueTest()
        if (manager)
            manager.setFlx10BeatFxTrace(false)
    }

    Timer {
        interval: 200
        running: root.visible && root.windowVisible && !!root.manager
        repeat: true
        onTriggered: root.refresh()
    }

    component DiagnosticLabel: Label {
        color: UiTheme.textSecondary
        font.family: UiTheme.uiFontFamily
        font.pixelSize: UiTheme.fontBody
    }

    DiagnosticLabel {
        text: qsTr("DDJ-FLX10 Beat FX")
        color: UiTheme.textPrimary
        font.pixelSize: 15
        font.weight: Font.DemiBold
    }

    GridLayout {
        Layout.fillWidth: true
        columns: 4
        columnSpacing: UiTheme.space4
        rowSpacing: UiTheme.space1

        DiagnosticLabel { text: qsTr("MIDI output") }
        DiagnosticLabel { text: root.status.connected ? root.status.output : qsTr("Disconnected"); Layout.fillWidth: true; Layout.preferredWidth: 0 }
        DiagnosticLabel { text: qsTr("MIDI input") }
        DiagnosticLabel {
            text: root.status.inputs && root.status.inputs.length ? root.status.inputs.join(", ") : "—"
            elide: Text.ElideRight
            Layout.fillWidth: true
            Layout.preferredWidth: 0
        }

        DiagnosticLabel { text: qsTr("Jog HID") }
        DiagnosticLabel { text: root.hid ? root.hid.flx10Status : "—"; elide: Text.ElideRight; Layout.fillWidth: true; Layout.preferredWidth: 0 }
        DiagnosticLabel { text: qsTr("Keepalive") }
        DiagnosticLabel { text: root.status.keepAlive || "—"; Layout.fillWidth: true; Layout.preferredWidth: 0 }

        DiagnosticLabel { text: qsTr("Effect") }
        DiagnosticLabel {
            text: "%1 · %2".arg(root.status.effect || "—").arg(root.status.active ? qsTr("On") : qsTr("Off"))
            Layout.fillWidth: true
            Layout.preferredWidth: 0
        }
        DiagnosticLabel { text: qsTr("Target") }
        DiagnosticLabel {
            text: (root.status.channel || "—") + (root.status.routeSupported || !root.status.effect
                ? "" : qsTr(" · no software FX route"))
            Layout.fillWidth: true
            Layout.preferredWidth: 0
        }

        DiagnosticLabel { text: qsTr("Tempo source / sent") }
        DiagnosticLabel {
            text: "%1 · %2 / %3 BPM".arg(root.status.manualBpm ? qsTr("Tap") : qsTr("Auto"))
                .arg(root.status.bpm || "—").arg(root.status.transmittedBpm || "—")
            Layout.fillWidth: true
            Layout.preferredWidth: 0
        }
        DiagnosticLabel { text: qsTr("Beats / parameter") }
        DiagnosticLabel {
            text: "%1 / %2".arg(root.status.beatDivision ?? "—").arg(root.status.parameter || "—")
            Layout.fillWidth: true
            Layout.preferredWidth: 0
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space2
        DiagnosticLabel { text: qsTr("Message spacing") }
        TextInputField {
            id: spacingField
            Layout.preferredWidth: 70
            text: String(root.status.spacing || 8)
            selectByMouse: true
            validator: IntValidator { bottom: 4; top: 100 }
            onEditingFinished: {
                if (root.manager && acceptableInput)
                    root.manager.setFlx10BeatFxSpacing(Number(text))
                root.refresh()
                text = String(root.status.spacing || 8)
            }
        }
        DiagnosticLabel { text: qsTr("ms") }
        UiCheckBox {
            id: experiments
            objectName: "flx10EnableExperimental"
            text: qsTr("Enable experimental sends")
        }
        UiCheckBox {
            text: qsTr("Capture Beat FX MIDI")
            onToggled: if (root.manager) root.manager.setFlx10BeatFxTrace(checked)
        }
        Item { Layout.fillWidth: true }
        Button {
            text: qsTr("Export log")
            enabled: !!root.manager && !!root.status.log && root.status.log.length > 0
            onClicked: logFile.open()
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space2
        ComboBox {
            id: command
            objectName: "flx10BeatFxCommand"
            Layout.preferredWidth: 248
            model: [qsTr("Mixer BPM"), qsTr("Parameter"), qsTr("Channel BPM · experimental"),
                    qsTr("Effect name · experimental"), qsTr("BPM flag 00 01 · experimental")]
        }
        ComboBox {
            id: channel
            visible: command.currentIndex === 2
            model: ["CH 1", "CH 2", "CH 3", "CH 4"]
        }
        TextInputField {
            id: testValue
            objectName: "flx10BeatFxValue"
            Layout.fillWidth: true
            placeholderText: command.currentIndex === 1 ? "1/4" : command.currentIndex === 3 ? "ECHO" : "128.00"
            selectByMouse: true
        }
        Button {
            objectName: "flx10EncodeBeatFx"
            text: qsTr("Encode")
            enabled: !!root.manager
            onClicked: root.result = root.manager.flx10BeatFxTest(command.currentIndex, testValue.text,
                                                                  channel.currentIndex + 1, false, false)
        }
        Button {
            objectName: "flx10SendBeatFx"
            text: qsTr("Send test")
            enabled: !!root.status.connected && (command.currentIndex < 2 || experiments.checked)
            onClicked: root.result = root.manager.flx10BeatFxTest(command.currentIndex, testValue.text,
                                                                  channel.currentIndex + 1, true, experiments.checked)
        }
        Button {
            text: qsTr("Restore live display")
            enabled: !!root.status.connected
            onClicked: root.manager.resyncFlx10BeatFx()
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space2
        TextInputField {
            id: hexInput
            Layout.fillWidth: true
            placeholderText: qsTr("Paste Beat FX SysEx hex")
            selectByMouse: true
        }
        Button {
            text: qsTr("Decode")
            enabled: !!root.manager && hexInput.text.length > 0
            onClicked: root.result = root.manager.flx10BeatFxDecode(hexInput.text)
        }
    }

    TextInputField {
        Layout.fillWidth: true
        visible: root.result.length > 0
        text: root.result
        readOnly: true
        selectByMouse: true
    }

    DiagnosticLabel {
        Layout.fillWidth: true
        visible: !!root.status.log && root.status.log.length > 0
        text: visible ? root.status.log.slice(-5).join("\n") : ""
        wrapMode: Text.WrapAnywhere
        font.pixelSize: 11
        color: UiTheme.textSecondary
    }

    DiagnosticLabel {
        Layout.fillWidth: true
        visible: root.status.colorRouting !== undefined
        text: visible ? qsTr("%1 · COLOR A–D %2 · Mask %3 → %4\nLED requested %5 · Sent %6\nRouting A–D %7\nPlayback A–D %8")
            .arg(root.status.colorEffect).arg(root.status.colorKnobs.join(" / "))
            .arg(Number(root.status.colorPreviousMask).toString(16).toUpperCase())
            .arg(Number(root.status.colorMask).toString(16).toUpperCase())
            .arg(root.status.colorLedsRequested.join(" / "))
            .arg(root.status.colorLeds.join(" / ")).arg(root.status.colorRouting.join(" / "))
            .arg(root.status.renderPaths.join(" · ")) : ""
        wrapMode: Text.Wrap
    }

    RowLayout {
        Repeater {
            model: [0x00, 0x01, 0x08, 0x06, 0x0f]
            Button {
                required property int modelData
                text: ["Dry", "VOCAL", "DRUMS", "INST", "All"][index]
                required property int index
                enabled: !!root.manager
                onClicked: {
                    root.manager.setFlx10ColorMask(modelData)
                    root.refresh()
                }
            }
        }
    }

    RowLayout {
        visible: !!root.hid
        UiCheckBox {
            id: showJog
            text: qsTr("Jog display diagnostics")
            onToggled: { if (!checked) root.resetCueTest(); root.refresh() }
        }
        ComboBox {
            id: jogDeck
            visible: showJog.checked
            model: [qsTr("Deck 1"), qsTr("Deck 2"), qsTr("Deck 3"), qsTr("Deck 4")]
            onCurrentIndexChanged: {
                root.resetCueTest()
                if (showJog.checked) root.refresh()
            }
        }
        DiagnosticLabel {
            visible: showJog.checked
            text: qsTr("Cue %1 · 0x27 flags %2 · cue bytes %3 %4")
                .arg(root.jogStatus.cueSlot || "—")
                .arg(Number(root.jogStatus.displayFlags || 0).toString(16).toUpperCase())
                .arg(Number(root.jogStatus.cueState || 0).toString(16).toUpperCase())
                .arg(Number(root.jogStatus.cueCode || 0).toString(16).toUpperCase())
        }
    }

    DiagnosticLabel {
        Layout.fillWidth: true
        visible: showJog.checked
        wrapMode: Text.Wrap
        text: qsTr("Native grid beats queued %1 · Delivered %2 · Cue at %3 s · Distance %4 s (≈ %5 beats)")
            .arg(root.jogStatus.gridEntriesQueued ?? "—")
            .arg(root.jogStatus.gridEntriesDelivered ?? "—")
            .arg(Number(root.jogStatus.cueSeconds || 0).toFixed(3))
            .arg(Number(root.jogStatus.cueDistanceSec || 0).toFixed(3))
            .arg(Number(root.jogStatus.cueDistanceBeats || 0).toFixed(2))
    }

    DiagnosticLabel {
        Layout.fillWidth: true
        visible: showJog.checked
        wrapMode: Text.Wrap
        text: (root.jogStatus.pads || []).map(function(pad, index) {
            return (index > 0 ? index + " " : "") + (pad.text || "—")
                + " [" + Number(pad.style).toString(16).toUpperCase() + "/" + pad.flag + "]"
        }).join(" · ")
    }
    DiagnosticLabel {
        Layout.fillWidth: true
        visible: showJog.checked
        wrapMode: Text.Wrap
        text: (root.jogStatus.cues || []).filter(function(cue) { return cue.present }).map(function(cue) {
            return cue.slot + " · " + cue.seconds.toFixed(3) + " s · " + Number(cue.code).toString(16).toUpperCase()
        }).join("     ")
    }

    RowLayout {
        Layout.fillWidth: true
        visible: showJog.checked
        TextInputField {
            id: jogFixture
            Layout.fillWidth: true
            placeholderText: qsTr("Paste an xx27 or xx30 report, or three xx39 fragments")
        }
        Button {
            text: qsTr("Replay HID")
            enabled: !!root.jogStatus.connected && jogFixture.length > 0
            onClicked: {
                const deck = jogDeck.currentIndex + 1
                const valid = root.hid.replayFlx10JogReports(deck, jogFixture.text)
                if (valid) root.overrideDeck = deck
                root.result = valid ? qsTr("HID fixture queued.") : qsTr("Check the fixture command, size and fragment order.")
            }
        }
        Button {
            text: qsTr("Restore live jog")
            enabled: !!root.jogStatus.connected
            onClicked: { root.hid.setFlx10JogCueTest(jogDeck.currentIndex + 1, 0x80, -1, 0); root.overrideDeck = 0 }
        }
    }

    ColumnLayout {
        visible: showJog.checked && jogDeck.currentIndex < 2
        Layout.fillWidth: true
        DiagnosticLabel { text: qsTr("Hot Cue Indicator Test") }
        RowLayout {
            ComboBox { id: displayPreference; model: [qsTr("Setting Utility unknown"), qsTr("Serato Classic"), qsTr("FLX10 native")] }
            ComboBox { id: cueMotion; model: [qsTr("Fixed / live phase"), qsTr("Sweep phase"), qsTr("Approach and depart")] }
        }
        RowLayout {
            ComboBox { id: jogCueState; model: [qsTr("Live level"), "0", "1", "2", "3", "4", "5"] }
            TextInputField {
                id: jogCueCode
                Layout.preferredWidth: 105
                placeholderText: qsTr("Cue code hex")
                validator: RegularExpressionValidator { regularExpression: /[0-9a-fA-F]{0,2}/ }
            }
            TextInputField {
                id: jogPhase
                Layout.preferredWidth: 120
                placeholderText: qsTr("Phase 0–3599")
                validator: IntValidator { bottom: 0; top: 3599 }
            }
        }
        RowLayout {
            ComboBox { id: jogFlags; model: [qsTr("Flags 80"), qsTr("Flags 88")] }
            ComboBox { id: jogByte15; model: [qsTr("Byte 15 · 01"), qsTr("Byte 15 · 04")] }
            TextInputField {
                id: jogBytes32
                Layout.preferredWidth: 145
                placeholderText: qsTr("Bytes 32–34 hex")
                validator: RegularExpressionValidator { regularExpression: /[0-9a-fA-F]{6}/ }
            }
            Button {
                text: qsTr("Apply temporary test")
                enabled: !!root.jogStatus.connected && (!jogBytes32.text || jogBytes32.acceptableInput)
                    && (!jogPhase.text || jogPhase.acceptableInput)
                onClicked: {
                    if (root.hid.configureFlx10JogCueTest(jogDeck.currentIndex + 1,
                        jogFlags.currentIndex === 0 ? 0x80 : 0x88, jogCueState.currentIndex - 1,
                        parseInt(jogCueCode.text, 16) || 0,
                        { phase: jogPhase.text ? Number(jogPhase.text) : -1,
                          motion: cueMotion.currentIndex, byte15: jogByte15.currentIndex === 0 ? 1 : 4,
                          bytes32: jogBytes32.text || "FFFFFF" }))
                        root.overrideDeck = jogDeck.currentIndex + 1
                }
            }
        }
        DiagnosticLabel {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: qsTr("%1 s · |Δ| %2 s · Phase %3 ticks (%4°) · Byte 15 %5 · Bytes 32–34 %6 · Sent %7")
                .arg(Number(root.jogStatus.sourceSeconds || 0).toFixed(3))
                .arg(Math.abs(Number(root.jogStatus.cueDistanceSec || 0)).toFixed(3))
                .arg(root.jogStatus.phaseTicks ?? "—").arg(root.jogStatus.angle ?? "—")
                .arg(Number(root.jogStatus.byte15 || 0).toString(16))
                .arg(root.jogStatus.bytes32 || "—").arg(root.jogStatus.lastSent || "—")
        }
        DiagnosticLabel {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: qsTr("Deck tempo %1% · Deck range ±%2% · Sent tempo %3%")
                .arg(root.jogStatus.tempoPercent?.toFixed(2) ?? "—")
                .arg(root.jogStatus.tempoRangePercent ?? "—")
                .arg(root.jogStatus.sentTempoPercent?.toFixed(2) ?? "—")
        }
        Button { text: qsTr("Export cue snapshot"); enabled: !!root.jogStatus.xx27; onClicked: cueSnapshotDialog.open() }
    }
    FileDialog {
        id: cueSnapshotDialog
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: [qsTr("JSON files (*.json)")]
        onAccepted: root.result = root.hid.exportFlx10JogSnapshot(jogDeck.currentIndex + 1, selectedFile,
            displayPreference.currentText) ? qsTr("Cue snapshot saved.") : qsTr("Could not save the cue snapshot.")
    }
    UiCheckBox {
        id: showJogReports
        visible: showJog.checked
        text: qsTr("Show HID bytes")
    }
    TextEdit {
        Layout.fillWidth: true
        visible: showJog.checked && showJogReports.checked
        text: visible ? [root.jogStatus.xx27 || "", root.jogStatus.xx30 || "", ...(root.jogStatus.xx39 || [])].join("\n") : ""
        color: UiTheme.textSecondary
        font.family: UiTheme.numericFontFamily
        font.pixelSize: UiTheme.fontBody
        wrapMode: TextEdit.WrapAnywhere
        readOnly: true
        selectByMouse: true
    }

    FileDialog {
        id: logFile
        title: qsTr("Export FLX10 Beat FX log")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "txt"
        nameFilters: [qsTr("Text files (*.txt)")]
        onAccepted: root.result = root.manager.exportFlx10BeatFxLog(selectedFile)
            ? qsTr("Log saved.") : qsTr("Could not save the log.")
    }
}
