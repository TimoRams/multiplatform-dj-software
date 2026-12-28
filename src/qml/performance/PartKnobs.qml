import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import DJSoftware

// The sound knobs of the selected pad, like the part knobs of a groovebox: pick a pad, turn a knob.
// Level, pitch, pan, filter (low-pass to the left, high-pass to the right) and decay.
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
        { key: "decay",  label: qsTr("DECAY"),  from: 0,  to: 1,    neutral: 1, tip: qsTr("Shortens the sound; full right plays the whole sample") }
    ]

    function format(key, value) {
        if (value === undefined) return ""
        switch (key) {
        case "level": return Math.round(value * 100) + "%"
        case "pitch": return (value > 0.05 ? "+" : "") + value.toFixed(1) + " st"
        case "pan":   return Math.abs(value) < 0.03 ? "C" : (value < 0 ? "L" : "R") + Math.round(Math.abs(value) * 100)
        case "filter": return value < -0.02 ? "LP " + Math.round(-value * 100)
                         : value > 0.02 ? "HP " + Math.round(value * 100) : "OFF"
        case "decay": return value >= 0.995 ? "FULL" : Math.round(value * 100) + "%"
        }
        return ""
    }

    implicitHeight: row.implicitHeight + UiTheme.px(16)
    color: UiTheme.panelDeep
    radius: UiTheme.compactRadius
    border.width: 1
    border.color: UiTheme.borderSubtle

    RowLayout {
        id: row
        anchors.fill: parent
        anchors.margins: UiTheme.px(8)
        spacing: UiTheme.px(14)

        ColumnLayout {
            Layout.preferredWidth: UiTheme.px(120)
            Layout.alignment: Qt.AlignVCenter
            spacing: UiTheme.px(4)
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
        }

        Repeater {
            model: root.knobs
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
                    Layout.preferredWidth: UiTheme.px(54)
                    Layout.preferredHeight: UiTheme.px(54)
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

        Item { Layout.fillWidth: true }

        ColumnLayout {
            Layout.alignment: Qt.AlignVCenter
            spacing: UiTheme.px(4)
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
    }
}
