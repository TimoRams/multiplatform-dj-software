import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import DJSoftware

// The sound of the selected pad, laid out like the panel of a groovebox: SAMPLE, FILTER, AMP and INSERT FX.
// Pick a pad, turn a knob. Double-click a knob to set it back to neutral.
Rectangle {
    id: root
    objectName: "samplerPartKnobs"
    property var controller: null
    // The pad of the shown bank (0-7) and a name for the header.
    property int pad: controller ? controller.selectedSlot : 0
    property string padName: ""
    signal editSampleRequested(int pad)

    readonly property var part: controller && controller.selectedPart ? controller.selectedPart : ({})
    readonly property int filterType: part.ftype === undefined ? 0 : part.ftype
    readonly property int effect: part.fx === undefined ? 0 : part.fx
    readonly property var effects: [qsTr("OFF"), qsTr("DRIVE"), qsTr("CRUSH"), qsTr("RING"), qsTr("ECHO")]
    readonly property var filterTypes: [qsTr("LPF"), qsTr("HPF"), qsTr("BPF")]
    // Where each filter type lets everything through: the cutoff knob rests there.
    readonly property var openCutoff: [1, 0, 0.5]

    function hertz(cutoff) {
        const hz = 20 * Math.pow(1000, cutoff)
        return hz >= 1000 ? (hz / 1000).toFixed(hz >= 10000 ? 0 : 1) + " kHz" : Math.round(hz) + " Hz"
    }
    function format(key, value) {
        if (value === undefined) return ""
        switch (key) {
        case "level": return Math.round(value * 100) + "%"
        case "pitch": return (value > 0.05 ? "+" : "") + value.toFixed(1) + " st"
        case "pan":   return Math.abs(value) < 0.03 ? "C" : (value < 0 ? "L" : "R") + Math.round(Math.abs(value) * 100)
        case "filter": return (filterType === 0 && value > 0.985) || (filterType === 1 && value < 0.015) ? qsTr("OPEN") : hertz(value)
        case "reso": return Math.round(value * 100) + "%"
        case "attack": return value < 0.02 ? qsTr("FAST") : (0.005 * Math.pow(200, value)).toFixed(2) + " s"
        case "decay": return value >= 0.995 ? qsTr("FULL") : Math.round(value * 100) + "%"
        case "fxAmount": return Math.round(value * 100) + "%"
        }
        return ""
    }

    // A knob with its name above and its value below, bound to one sound parameter of the selected pad.
    component PartKnob: ColumnLayout {
        id: cell
        required property string key
        required property string label
        required property real from
        required property real to
        property real neutral: 0
        property int size: 50
        property bool active: true
        property string tip: ""
        property bool syncing: false
        spacing: UiTheme.px(2)
        function pull() {
            const v = root.part[key]
            if (v === undefined || knob.pressed || Math.abs(knob.value - v) < 1e-6) return
            syncing = true
            knob.value = v
            syncing = false
        }
        Connections { target: root; function onPartChanged() { cell.pull() } }
        Component.onCompleted: pull()
        Text {
            Layout.alignment: Qt.AlignHCenter
            text: cell.label
            color: cell.active ? UiTheme.textSecondary : UiTheme.textMuted
            font.pixelSize: 10; font.letterSpacing: 1
        }
        Knob {
            id: knob
            objectName: "samplerPart_" + cell.key
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: UiTheme.px(cell.size)
            Layout.preferredHeight: UiTheme.px(cell.size)
            from: cell.from
            to: cell.to
            value: cell.neutral
            defaultValue: cell.neutral
            accentColor: UiTheme.orange
            enabled: !!root.controller && cell.active
            Accessible.name: cell.label
            ToolTip.visible: hovered && cell.tip !== ""; ToolTip.text: cell.tip
            onValueChanged: {
                if (!cell.syncing && root.controller)
                    root.controller.setPartParam(root.pad, cell.key, value)
            }
        }
        Text {
            Layout.alignment: Qt.AlignHCenter
            text: root.format(cell.key, knob.value)
            color: cell.active ? UiTheme.textPrimary : UiTheme.textMuted
            font.family: UiTheme.numericFontFamily
            font.pixelSize: 11
        }
    }

    // One framed group of the panel with its title.
    component Section: Rectangle {
        id: section
        property string title
        default property alias content: body.data
        implicitWidth: body.implicitWidth + UiTheme.px(20)
        implicitHeight: body.implicitHeight + titleText.implicitHeight + UiTheme.px(22)
        color: UiTheme.panel
        radius: UiTheme.compactRadius
        border.width: 1
        border.color: UiTheme.borderSubtle
        Text {
            id: titleText
            anchors.horizontalCenter: parent.horizontalCenter
            y: UiTheme.px(6)
            text: section.title
            color: UiTheme.orange
            font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 1.5
        }
        RowLayout {
            id: body
            anchors.top: titleText.bottom
            anchors.topMargin: UiTheme.px(6)
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: UiTheme.px(10)
        }
    }

    // A small mode button of the panel (LPF, HPF, BPF, effect names).
    component ModeButton: Button {
        variant: "segment"
        density: "compact"
        Layout.minimumWidth: 0
        Layout.fillWidth: true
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
                font.pixelSize: 12; font.weight: Font.DemiBold; font.letterSpacing: 1
            }
            Text {
                Layout.fillWidth: true
                text: root.padName !== "" ? root.padName : qsTr("empty")
                color: root.padName !== "" ? UiTheme.textPrimary : UiTheme.textMuted
                elide: Text.ElideRight
                font.pixelSize: 14; font.weight: Font.DemiBold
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

        Flow {
            Layout.fillWidth: true
            spacing: UiTheme.px(8)

            Section {
                title: qsTr("SAMPLE")
                PartKnob { key: "pitch"; label: qsTr("PITCH"); from: -12; to: 12; neutral: 0
                           tip: qsTr("Pitch of this pad in semitones (one-shots)") }
            }
            Section {
                title: qsTr("FILTER")
                ColumnLayout {
                    spacing: UiTheme.px(6)
                    RowLayout {
                        spacing: UiTheme.px(10)
                        PartKnob { key: "filter"; label: qsTr("CUTOFF"); from: 0; to: 1; size: 62
                                   neutral: root.openCutoff[root.filterType]
                                   tip: qsTr("Cutoff frequency of the filter") }
                        PartKnob { key: "reso"; label: qsTr("RESONANCE"); from: 0; to: 1; neutral: 0
                                   tip: qsTr("Resonance of the filter") }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: UiTheme.px(4)
                        Repeater {
                            model: root.filterTypes
                            ModeButton {
                                required property int index
                                required property string modelData
                                objectName: "samplerPartFilter" + index
                                text: modelData
                                checked: root.filterType === index
                                enabled: !!root.controller
                                onClicked: if (root.controller) root.controller.setPartParam(root.pad, "ftype", index)
                            }
                        }
                    }
                }
            }
            Section {
                title: qsTr("AMP")
                PartKnob { key: "level"; label: qsTr("LEVEL"); from: 0; to: 1.25; neutral: 1; tip: qsTr("Volume of this pad") }
                PartKnob { key: "pan"; label: qsTr("PAN"); from: -1; to: 1; neutral: 0; tip: qsTr("Position in the stereo picture") }
                PartKnob { key: "attack"; label: qsTr("ATTACK"); from: 0; to: 1; neutral: 0; tip: qsTr("Fade-in time of the sound") }
                PartKnob { key: "decay"; label: qsTr("DECAY"); from: 0; to: 1; neutral: 1
                           tip: qsTr("Shortens the sound; full right plays the whole sample") }
            }
            Section {
                title: qsTr("INSERT FX")
                ColumnLayout {
                    spacing: UiTheme.px(6)
                    Layout.alignment: Qt.AlignVCenter
                    Text { text: qsTr("TYPE"); Layout.alignment: Qt.AlignHCenter; color: UiTheme.textSecondary; font.pixelSize: 10; font.letterSpacing: 1 }
                    RowLayout {
                        spacing: UiTheme.px(4)
                        Repeater {
                            model: root.effects
                            ModeButton {
                                required property int index
                                required property string modelData
                                objectName: "samplerPartFx" + index
                                text: modelData
                                checked: root.effect === index
                                enabled: !!root.controller
                                onClicked: if (root.controller) root.controller.setPartParam(root.pad, "fx", index)
                            }
                        }
                    }
                }
                PartKnob { key: "fxAmount"; label: qsTr("AMOUNT"); from: 0; to: 1; neutral: 0; active: root.effect !== 0
                           tip: qsTr("How much of the effect of this pad you hear") }
            }
        }
    }
}
