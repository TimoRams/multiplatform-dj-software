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
        if (manager)
            manager.setFlx10BeatFxTrace(false)
    }

    Timer {
        interval: 200
        running: root.visible && root.Window.window && root.Window.window.visible && !!root.manager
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
        text: visible ? qsTr("Color FX mask %1 · VOCAL / DRUMS / INST LED %2 · A–D %3")
            .arg(Number(root.status.colorMask).toString(16).toUpperCase())
            .arg(root.status.colorLeds.join(" / ")).arg(root.status.colorRouting.join(" / ")) : ""
        wrapMode: Text.Wrap
    }

    RowLayout {
        visible: !!root.hid
        UiCheckBox {
            id: showJog
            text: qsTr("Jog display diagnostics")
            onToggled: root.refresh()
        }
        ComboBox {
            id: jogDeck
            visible: showJog.checked
            model: [qsTr("Deck 1"), qsTr("Deck 2"), qsTr("Deck 3"), qsTr("Deck 4")]
            onCurrentIndexChanged: if (showJog.checked) root.refresh()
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
            placeholderText: qsTr("Paste one xx30 report or three complete xx39 fragments")
        }
        Button {
            text: qsTr("Replay HID")
            enabled: !!root.jogStatus.connected && jogFixture.length > 0
            onClicked: root.result = root.hid.replayFlx10JogReports(jogDeck.currentIndex + 1, jogFixture.text)
                ? qsTr("HID fixture queued.") : qsTr("Check the fixture command, size and fragment order.")
        }
        Button {
            text: qsTr("Restore live jog")
            enabled: !!root.jogStatus.connected
            onClicked: root.hid.setFlx10JogCueTest(jogDeck.currentIndex + 1, 0x80, -1, 0)
        }
    }

    RowLayout {
        visible: showJog.checked && jogDeck.currentIndex < 2
        ComboBox { id: jogFlags; model: ["0x80", "0x88"] }
        ComboBox { id: jogCueState; model: [qsTr("Automatic"), "00", "04", "05"] }
        TextInputField {
            id: jogCueCode
            Layout.preferredWidth: 105
            placeholderText: qsTr("Cue code hex")
            validator: RegularExpressionValidator { regularExpression: /[0-9a-fA-F]{0,2}/ }
        }
        Button {
            text: qsTr("Test 0x27 fields")
            enabled: !!root.jogStatus.connected
            onClicked: root.hid.setFlx10JogCueTest(jogDeck.currentIndex + 1, jogFlags.currentIndex === 0 ? 0x80 : 0x88,
                [-1, 0, 4, 5][jogCueState.currentIndex], parseInt(jogCueCode.text, 16) || 0)
        }
    }
    UiCheckBox {
        id: showJogReports
        visible: showJog.checked
        text: qsTr("Show HID bytes")
    }
    TextEdit {
        Layout.fillWidth: true
        visible: showJog.checked && showJogReports.checked
        text: visible ? [root.jogStatus.xx30 || "", ...(root.jogStatus.xx39 || [])].join("\n") : ""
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
