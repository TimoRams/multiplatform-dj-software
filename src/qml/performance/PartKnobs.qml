import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import DJSoftware

// The sound knobs of the selected pad, like the part knobs of a groovebox: pick a pad, turn a knob.
// Level, pitch, pan, a resonant filter (low-pass to the left, high-pass to the right), decay, and one
// effect per pad (drive, bit crusher, ring modulator, echo) with its amount.
// Double-click a knob to set it back to neutral.
Rectangle {
    id: root
    objectName: "samplerPartKnobs"
    property var controller: null
    // The pad of the shown bank (0-7) and a name for the header.
    property int pad: controller ? controller.selectedSlot : 0
    property string padName: ""
    signal editSampleRequested(int pad)

    readonly property var part: controller && controller.selectedPart ? controller.selectedPart : ({})
    readonly property var knobs: [
        { key: "level",  label: qsTr("LEVEL"),  from: 0,  to: 1.25, neutral: 1, tip: qsTr("Volume of this pad") },
        { key: "pitch",  label: qsTr("PITCH"),  from: -12, to: 12,  neutral: 0, tip: qsTr("Pitch of this pad in semitones (one-shots)") },
        { key: "pan",    label: qsTr("PAN"),    from: -1, to: 1,    neutral: 0, tip: qsTr("Position in the stereo picture") },
        { key: "filter", label: qsTr("FILTER"), from: -1, to: 1,    neutral: 0, tip: qsTr("Left = low-pass, right = high-pass, middle = off") },
        { key: "reso",   label: qsTr("RESO"),   from: 0,  to: 1,    neutral: 0, tip: qsTr("Resonance of the filter") },
        { key: "decay",  label: qsTr("DECAY"),  from: 0,  to: 1,    neutral: 1, tip: qsTr("Shortens the sound; full right plays the whole sample") },
        { key: "fxAmount", label: qsTr("AMOUNT"), from: 0, to: 1,   neutral: 0, tip: qsTr("How much of the effect of this pad you hear") }
    ]
    // The amount belongs to the effect choice on the right; the others sit in a row.
    readonly property var mainKnobs: knobs.filter(knob => knob.key !== "fxAmount")
    readonly property var effects: [qsTr("OFF"), qsTr("DRIVE"), qsTr("CRUSH"), qsTr("RING"), qsTr("ECHO")]
    readonly property int effect: part.fx === undefined ? 0 : part.fx

    function format(key, value) {
        if (value === undefined) return ""
        switch (key) {
        case "level": return Math.round(value * 100) + "%"
        case "pitch": return (value > 0.05 ? "+" : "") + value.toFixed(1) + " st"
        case "pan":   return Math.abs(value) < 0.03 ? "C" : (value < 0 ? "L" : "R") + Math.round(Math.abs(value) * 100)
        case "filter": return value < -0.02 ? "LP " + Math.round(-value * 100)
                         : value > 0.02 ? "HP " + Math.round(value * 100) : "OFF"
        case "reso": return Math.round(value * 100) + "%"
        case "decay": return value >= 0.995 ? "FULL" : Math.round(value * 100) + "%"
        case "fxAmount": return Math.round(value * 100) + "%"
        }
        return ""
    }

    implicitHeight: column.implicitHeight + UiTheme.px(16)
    color: UiTheme.panelDeep
    radius: UiTheme.compactRadius
    border.width: 1
    border.color: UiTheme.borderSubtle

    ColumnLayout {
        id: column
        anchors.fill: parent
        anchors.margins: UiTheme.px(8)
        spacing: UiTheme.px(8)

        RowLayout {
            Layout.fillWidth: true
            spacing: UiTheme.px(10)
            Text {
                text: qsTr("PART %1").arg(root.pad + 1)
                color: UiTheme.orange
                font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 1
            }
            Text {
                Layout.fillWidth: true
                text: root.padName !== "" ? root.padName : qsTr("empty")
                color: root.padName !== "" ? UiTheme.textPrimary : UiTheme.textMuted
                elide: Text.ElideRight
                font.pixelSize: 13; font.weight: Font.DemiBold
            }
            Button {
                objectName: "samplerPartSample"
                text: qsTr("SAMPLE…")
                variant: "outline"
                density: "compact"
                onClicked: root.editSampleRequested(root.pad)
                ToolTip.visible: hovered; ToolTip.text: qsTr("Load, trim or record the sample of this pad")
            }
            Button {
                objectName: "samplerPartReset"
                text: qsTr("RESET")
                variant: "outline"
                density: "compact"
                enabled: !!root.controller && root.part.isDefault === false
                onClicked: if (root.controller) root.controller.resetPart(root.pad)
                ToolTip.visible: hovered; ToolTip.text: qsTr("Set all knobs of this pad back to neutral")
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: UiTheme.px(10)

            Repeater {
                model: root.mainKnobs
                ColumnLayout {
                    id: cell
                    required property var modelData
                    required property int index
                    Layout.alignment: Qt.AlignVCenter
                    spacing: UiTheme.px(2)
                    property bool syncing: false
                    function pull() {
                        const v = root.part[modelData.key]
                        if (v === undefined || knob.pressed || Math.abs(knob.value - v) < 1e-6) return
                        syncing = true
                        knob.value = v
                        syncing = false
                    }
                    Connections { target: root; function onPartChanged() { cell.pull() } }
                    Component.onCompleted: pull()
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: cell.modelData.label
                        color: UiTheme.textSecondary
                        font.pixelSize: 10; font.letterSpacing: 1
                    }
                    Knob {
                        id: knob
                        objectName: "samplerPart_" + cell.modelData.key
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: UiTheme.px(50)
                        Layout.preferredHeight: UiTheme.px(50)
                        from: cell.modelData.from
                        to: cell.modelData.to
                        value: cell.modelData.neutral
                        defaultValue: cell.modelData.neutral
                        accentColor: UiTheme.orange
                        enabled: !!root.controller
                        Accessible.name: cell.modelData.label
                        ToolTip.visible: hovered; ToolTip.text: cell.modelData.tip
                        onValueChanged: {
                            if (!cell.syncing && root.controller)
                                root.controller.setPartParam(root.pad, cell.modelData.key, value)
                        }
                    }
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: root.format(cell.modelData.key, knob.value)
                        color: UiTheme.textPrimary
                        font.family: UiTheme.numericFontFamily
                        font.pixelSize: 11
                    }
                }
            }

            Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: UiTheme.borderSubtle }

            // The effect of this pad: pick one, then set how much of it you hear.
            ColumnLayout {
                Layout.alignment: Qt.AlignVCenter
                Layout.fillWidth: true
                spacing: UiTheme.px(4)
                Text { text: qsTr("EFFECT"); color: UiTheme.textSecondary; font.pixelSize: 10; font.letterSpacing: 1 }
                RowLayout {
                    spacing: UiTheme.px(4)
                    Repeater {
                        model: root.effects
                        Button {
                            required property int index
                            required property string modelData
                            objectName: "samplerPartFx" + index
                            text: modelData
                            variant: "segment"
                            density: "compact"
                            Layout.minimumWidth: 0
                            checked: root.effect === index
                            enabled: !!root.controller
                            onClicked: if (root.controller) root.controller.setPartParam(root.pad, "fx", index)
                        }
                    }
                }
            }

            ColumnLayout {
                id: amountCell
                Layout.alignment: Qt.AlignVCenter
                spacing: UiTheme.px(2)
                property bool syncing: false
                function pull() {
                    const v = root.part.fxAmount
                    if (v === undefined || amountKnob.pressed || Math.abs(amountKnob.value - v) < 1e-6) return
                    syncing = true
                    amountKnob.value = v
                    syncing = false
                }
                Connections { target: root; function onPartChanged() { amountCell.pull() } }
                Component.onCompleted: pull()
                Text {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("AMOUNT")
                    color: root.effect === 0 ? UiTheme.textMuted : UiTheme.textSecondary
                    font.pixelSize: 10; font.letterSpacing: 1
                }
                Knob {
                    id: amountKnob
                    objectName: "samplerPart_fxAmount"
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: UiTheme.px(50)
                    Layout.preferredHeight: UiTheme.px(50)
                    from: 0; to: 1; value: 0; defaultValue: 0
                    accentColor: UiTheme.orange
                    enabled: !!root.controller && root.effect !== 0
                    Accessible.name: qsTr("Effect amount")
                    ToolTip.visible: hovered; ToolTip.text: qsTr("How much of the effect of this pad you hear")
                    onValueChanged: {
                        if (!amountCell.syncing && root.controller)
                            root.controller.setPartParam(root.pad, "fxAmount", value)
                    }
                }
                Text {
                    Layout.alignment: Qt.AlignHCenter
                    text: root.format("fxAmount", amountKnob.value)
                    color: root.effect === 0 ? UiTheme.textMuted : UiTheme.textPrimary
                    font.family: UiTheme.numericFontFamily
                    font.pixelSize: 11
                }
            }
        }
    }
}
