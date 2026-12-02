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
    property string result: ""
    spacing: UiTheme.space2

    function refresh() {
        if (manager)
            status = manager.flx10BeatFxDiagnostics()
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
