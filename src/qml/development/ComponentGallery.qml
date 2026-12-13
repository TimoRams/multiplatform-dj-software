import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Layouts
import DJSoftware
import "../components" as Kit

Rectangle {
    id: root
    objectName: "componentGallery"
    color: UiTheme.surface
    palette: Kit.ControlPalette {}
    readonly property var swatches: [
        [qsTr("Background"), UiTheme.background], [qsTr("Surface"), UiTheme.surface],
        [qsTr("Elevated"), UiTheme.surfaceRaised], [qsTr("Hover"), UiTheme.controlHover],
        [qsTr("Focus"), UiTheme.focus], [qsTr("Warning"), UiTheme.warning],
        [qsTr("Error"), UiTheme.error], [qsTr("Success"), UiTheme.play]
    ]

    component SectionTitle: Text {
        Layout.fillWidth: true
        font.family: UiTheme.uiFontFamily
        font.pixelSize: UiTheme.fontValue
        font.weight: Font.DemiBold
        color: UiTheme.textPrimary
    }

    component Metadata: Text {
        font.family: UiTheme.uiFontFamily
        font.pixelSize: UiTheme.fontMetadata
        color: UiTheme.textSecondary
    }

    component Rule: Rectangle {
        Layout.fillWidth: true
        implicitHeight: UiTheme.dividerWidth
        color: UiTheme.borderSubtle
    }

    Controls.ScrollView {
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        Controls.ScrollBar.vertical: Kit.UiScrollBar {}
        Controls.ScrollBar.horizontal.policy: Controls.ScrollBar.AlwaysOff

        ColumnLayout {
            width: parent.width
            spacing: UiTheme.space5

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: UiTheme.space6
                spacing: UiTheme.space5

                SectionTitle { text: qsTr("Component gallery"); font.pixelSize: UiTheme.fontHeading }
                Metadata { text: qsTr("Inter · Desktop and touch · Keyboard focus with Tab") }

                SectionTitle { text: qsTr("Waveform comparison") }
                Metadata {
                    visible: !waveformComparison.showDeck
                    text: qsTr("Load a track into Deck A to compare waveform styles.")
                }
                ColumnLayout {
                    id: waveformComparison
                    Layout.fillWidth: true
                    readonly property var sourceDeck: typeof deckA !== "undefined" ? deckA : null
                    readonly property bool showDeck: !!sourceDeck && sourceDeck.hasTrack
                    visible: showDeck

                    RowLayout {
                        Metadata { text: qsTr("Zoom") }
                        Controls.Slider {
                            id: comparisonZoom
                            Layout.fillWidth: true
                            from: Math.log(0.0056)
                            to: Math.log(80)
                            value: Math.log(0.22)
                            readonly property real scaleValue: Math.exp(value)
                        }
                        Metadata { text: (comparisonZoom.scaleValue / 0.22).toFixed(2) + "×" }
                        Controls.CheckBox {
                            id: comparisonRectified
                            text: qsTr("Rectified overview")
                            checked: true
                        }
                    }

                    Repeater {
                        model: [qsTr("RGB"), qsTr("EQ Color"), qsTr("Three-Band")]
                        delegate: ColumnLayout {
                            required property int index
                            required property string modelData
                            Layout.fillWidth: true
                            property var diagnostics: ({})
                            Timer {
                                interval: 500
                                running: waveformComparison.visible && root.visible
                                repeat: true
                                triggeredOnStart: true
                                onTriggered: if (typeof inspectWave.renderStats === "function")
                                                 parent.diagnostics = inspectWave.renderStats()
                            }
                            Metadata {
                                text: {
                                    const d = parent.diagnostics
                                    if (!d || d.samplesPerPixel === undefined)
                                        return modelData
                                    return modelData + "   " + d.samplesPerPixel.toFixed(2) + " samples/px   "
                                        + d.pcmTiles + " PCM tiles   " + Math.round(100 * d.densityMix) + "% density   "
                                        + d.readyVisibleTiles + "/" + d.visibleTiles + " ready   "
                                        + (d.estimatedGpuTextureBytes / 1048576).toFixed(1) + " MiB GPU   "
                                        + d.textureUploads + " uploads   " + d.worstTileRasterUsec + " µs max   " + d.backend
                                }
                            }
                            ScrollingWaveformItem {
                                id: inspectWave
                                Layout.fillWidth: true
                                Layout.preferredHeight: 78
                                engine: waveformComparison.showDeck ? waveformComparison.sourceDeck : null
                                backgroundColor: UiTheme.bgDisplay
                                pixelsPerPoint: comparisonZoom.scaleValue
                                renderStyle: index
                            }
                            OverviewWaveformItem {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 38
                                engine: waveformComparison.showDeck ? waveformComparison.sourceDeck : null
                                renderStyle: index
                                rectified: comparisonRectified.checked
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: UiTheme.space6
                    SectionTitle { text: qsTr("Track title"); font.pixelSize: UiTheme.fontDeckTitle }
                    Metadata {
                        id: tempoExample
                        text: "128.00"
                        font.pixelSize: UiTheme.fontBpm
                        color: UiTheme.textPrimary
                        Component.onCompleted: UiTheme.applyNumericFontMetrics(tempoExample)
                    }
                    Metadata { text: "BPM" }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: UiTheme.space3
                    Repeater {
                        model: root.swatches
                        delegate: ColumnLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: UiTheme.space2
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: UiTheme.controlHeightSmall
                                color: modelData[1]
                                border.color: UiTheme.borderStrong
                            }
                            Metadata { text: modelData[0]; Layout.fillWidth: true; elide: Text.ElideRight }
                        }
                    }
                }
                Rule {}
                SectionTitle { text: qsTr("Buttons and navigation") }
                Flow {
                    Layout.fillWidth: true
                    spacing: UiTheme.space3
                    Kit.Button { text: qsTr("Primary"); variant: "primary" }
                    Kit.Button { text: qsTr("Secondary") }
                    Kit.IconButton { text: qsTr("Browse"); variant: "outline"; glyph: "folder" }
                    Kit.Button { objectName: "galleryDialogTrigger"; text: qsTr("Remove"); variant: "destructive"; onClicked: confirmDialog.open() }
                    Kit.Button { text: qsTr("Compact"); density: "compact" }
                    Kit.Button { text: qsTr("Large"); density: "large" }
                    Kit.Button { text: qsTr("Sync on"); variant: "accent"; accentColor: UiTheme.sync; checkable: true; checked: true }
                    Kit.Button { text: qsTr("Touch"); touchTarget: true }
                    Kit.Button { text: qsTr("Disabled"); enabled: false }
                    Kit.IconButton {
                        id: galleryMenuTrigger
                        objectName: "galleryMenuTrigger"
                        glyph: "settings"
                        variant: "ghost"
                        Accessible.name: qsTr("Open example menu")
                        Controls.ToolTip.visible: hovered
                        Controls.ToolTip.text: Accessible.name
                        onClicked: exampleMenu.popup(galleryMenuTrigger, 0, galleryMenuTrigger.height + UiTheme.menuInset)
                        Kit.UiMenu {
                            id: exampleMenu
                            objectName: "galleryMenu"
                            palette: Kit.ControlPalette {}
                            Kit.MenuEntry { text: qsTr("Track actions"); sectionLabel: true }
                            Kit.MenuEntry { text: qsTr("Open track"); glyph: "folder"; shortcutLabel: "Ctrl+O" }
                            Kit.MenuEntry { text: qsTr("Show example dialog"); glyph: "settings"; onTriggered: confirmDialog.open() }
                            Kit.UiMenuSeparator {}
                            Kit.MenuEntry { text: qsTr("Quantize"); checkable: true; checked: true }
                            Kit.MenuEntry { text: qsTr("Export"); enabled: false }
                            Kit.UiMenu {
                                title: qsTr("More")
                                Kit.MenuEntry { text: qsTr("Track details"); glyph: "list" }
                            }
                            Kit.MenuEntry { text: qsTr("Remove"); glyph: "close"; destructive: true; onTriggered: confirmDialog.open() }
                        }
                    }
                }
                Kit.SegmentedGroup {
                    Layout.alignment: Qt.AlignLeft
                    Controls.ButtonGroup { id: tabs }
                    Kit.Button { text: qsTr("Performance"); variant: "segment"; density: "compact"; checkable: true; checked: true; Controls.ButtonGroup.group: tabs }
                    Kit.Button { text: qsTr("Library"); variant: "segment"; density: "compact"; checkable: true; Controls.ButtonGroup.group: tabs }
                    Kit.Button { text: qsTr("Settings"); variant: "segment"; density: "compact"; checkable: true; Controls.ButtonGroup.group: tabs }
                }

                Rule {}
                SectionTitle { text: qsTr("Inputs") }
                Flow {
                    Layout.fillWidth: true
                    spacing: UiTheme.space3
                    Kit.TextInputField {
                        width: 180
                        placeholderText: qsTr("Search tracks")
                        Accessible.name: placeholderText
                        leftPadding: UiTheme.space7 + UiTheme.space3
                        Kit.UiIcon {
                            anchors.left: parent.left
                            anchors.leftMargin: UiTheme.space4
                            anchors.verticalCenter: parent.verticalCenter
                            kind: "search"
                            width: UiTheme.iconSmall
                            height: width
                        }
                    }
                    Kit.TextInputField { width: 160; text: qsTr("Invalid value"); invalid: true }
                    Kit.ComboBox { model: [qsTr("Stereo"), qsTr("Mono")]; Accessible.name: qsTr("Channel mode") }
                    Kit.UiCheckBox { text: qsTr("Quantize"); checked: true }
                    Kit.UiSwitch { text: qsTr("Sync") }
                    Kit.UiRadioButton { text: qsTr("Internal clock"); checked: true }
                    Kit.UiSpinBox { from: 20; to: 300; value: 128; editable: true; Accessible.name: "BPM" }
                    Kit.Button {
                        width: 160
                        text: qsTr("A long track name with an extended mix")
                        variant: "outline"
                        Controls.ToolTip.visible: hovered && contentItem.truncated
                        Controls.ToolTip.text: text
                    }
                }

                Rule {}
                RowLayout {
                    Layout.fillWidth: true
                    SectionTitle { text: qsTr("Library table and status") }
                    Kit.UiBadge { text: qsTr("Ready"); ink: UiTheme.play; fill: UiTheme.greenDim }
                    Kit.UiBadge { text: qsTr("Analyzing"); ink: UiTheme.warning }
                    Kit.UiProgress { value: 0.62; Layout.preferredWidth: 100; Accessible.name: qsTr("Analysis progress") }
                }
                GridLayout {
                    columns: 3
                    Layout.fillWidth: true
                    columnSpacing: UiTheme.space6
                    rowSpacing: UiTheme.space3
                    Metadata { text: qsTr("Status") }
                    Metadata { text: qsTr("Title"); Layout.fillWidth: true }
                    Metadata { text: "BPM" }
                    Kit.StatusDot { ink: UiTheme.play; description: qsTr("Analysis current") }
                    Metadata { text: qsTr("Night Drive"); Layout.fillWidth: true }
                    Metadata { id: firstBpm; text: "124.00"; Component.onCompleted: UiTheme.applyNumericFontMetrics(firstBpm) }
                    Kit.StatusDot { ink: UiTheme.warning; description: qsTr("Analysis stale") }
                    Metadata { text: qsTr("After Hours"); Layout.fillWidth: true }
                    Metadata { id: secondBpm; text: "130.00"; Component.onCompleted: UiTheme.applyNumericFontMetrics(secondBpm) }
                }

                Rule {}
                SectionTitle { text: qsTr("Deck controls and pads") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: UiTheme.space4
                    Kit.IconButton { text: qsTr("Play"); glyph: "play"; checkable: true; accentColor: UiTheme.play }
                    Kit.Button { text: qsTr("Cue"); accentColor: UiTheme.cue }
                    Kit.Knob { from: -1; to: 1; value: 0.31; Layout.preferredWidth: 42; Layout.preferredHeight: 42; Accessible.name: qsTr("EQ") }
                    Kit.Slider { from: 0; to: 1; value: 0.56; Layout.preferredWidth: 110; Accessible.name: qsTr("Level") }
                    Row {
                        spacing: 2
                        Repeater {
                            model: 12
                            delegate: Rectangle {
                                required property int index
                                width: 5; height: 12
                                color: index < 6 ? UiTheme.vuLow : index < 8 ? UiTheme.vuMid
                                     : index === 8 ? UiTheme.vuHigh : UiTheme.vuOff
                            }
                        }
                    }
                    Item { Layout.fillWidth: true }
                    Repeater {
                        model: [qsTr("Empty"), qsTr("Cue 2"), qsTr("Playing")]
                        delegate: Rectangle {
                            required property int index
                            required property string modelData
                            Layout.preferredWidth: 72
                            Layout.preferredHeight: UiTheme.performancePadSize
                            color: UiTheme.padBackground(UiTheme.deckC, index > 0, index === 2, false)
                            border.color: index === 2 ? UiTheme.deckC : UiTheme.padBorder
                            Metadata { anchors.centerIn: parent; text: modelData }
                        }
                    }
                }
            }
        }
    }

    Kit.UiDialog {
        id: confirmDialog
        objectName: "galleryDialog"
        palette: Kit.ControlPalette {}
        anchors.centerIn: parent
        modal: true
        title: qsTr("Example confirmation")
        standardButtons: Controls.Dialog.Ok | Controls.Dialog.Cancel
        Metadata { text: qsTr("Remove the example track from this selection?") }
    }
}
