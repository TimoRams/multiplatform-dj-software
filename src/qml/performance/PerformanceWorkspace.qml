import QtQuick
import QtQuick.Layouts
import DJSoftware

Item {
    id: root
    required property var appWindow
    readonly property var window: appWindow
    property alias librarySection: librarySection
    readonly property var autoPlayController: typeof automix !== "undefined" ? automix : null
    readonly property var mixerContext: typeof mixerControl !== "undefined" ? mixerControl : null

    function toggleAutoPlay() {
        const ctl = autoPlayController
        if (!ctl)
            return
        if (ctl.enabled) {
            ctl.enabled = false
        } else if (ctl.startVisibleList(librarySection.autoPlayRows(), librarySection.autoPlaySelectedRow())
                   && appWindow.libraryPreparationRoute) {
            // The preparation workspace has a single-deck audio route.
            appWindow.selectWorkspace("performance")
            appWindow.showLibrary = true
        }
    }
    function openSamplerEditor(pad, path) { samplerPage.openEditor(pad, path) }

    component AioActionButton: Button {
        required property var owner
        property string actionText: ""

        text: actionText
        leftPadding: 4
        rightPadding: 4
        labelSize: 11
        accentColor: owner.accent
        enabled: owner.engine && owner.engine.hasTrack
        Layout.fillWidth: true
        Layout.minimumWidth: 40
        Layout.preferredWidth: 1
        Layout.minimumHeight: 32
        Layout.preferredHeight: 32
        Layout.maximumHeight: 32
    }

    component AioDeckControls: RowLayout {
        id: controls
        required property var engine
        required property string deckLabel
        required property color accent
        property var heldCueEngine: null
        readonly property bool inputExternal: engine ? engine.inputExternal : false
        enabled: !inputExternal
        opacity: inputExternal ? 0.35 : 1.0
        spacing: 4

        function releaseCue() {
            if (!heldCueEngine)
                return
            var target = heldCueEngine
            heldCueEngine = null
            target.cueButtonRelease()
        }

        onVisibleChanged: if (!visible) releaseCue()
        onInputExternalChanged: if (inputExternal) releaseCue()
        onEngineChanged: releaseCue()
        Component.onDestruction: releaseCue()

        Text {
            text: controls.deckLabel
            color: controls.accent
            font.pixelSize: 11
            font.bold: true
            Layout.leftMargin: 4
            Layout.rightMargin: 4
        }
        AioActionButton {
            owner: controls
            objectName: "aioPlay"
            variant: "accent"
            accentColor: UiTheme.play
            emphasized: !!controls.engine && controls.engine.isPlaying
            actionText: controls.engine && controls.engine.isPlaying ? "PAUSE" : "PLAY"
            onClicked: controls.engine.togglePlay()
        }
        AioActionButton {
            owner: controls
            objectName: "aioCue"
            actionText: "CUE"
            onPressed: {
                controls.heldCueEngine = controls.engine
                controls.heldCueEngine.cueButtonPress()
            }
            onReleased: controls.releaseCue()
            onCanceled: controls.releaseCue()
            onEnabledChanged: if (!enabled) controls.releaseCue()
        }
        AioActionButton {
            owner: controls
            objectName: "aioMaster"
            actionText: qsTr("MASTER")
            Layout.minimumWidth: 52
            accentColor: UiTheme.cue
            checked: !!controls.engine && controls.engine.syncMaster === true
            emphasized: checked
            onClicked: controls.engine.makeSyncMaster()
        }
        AioActionButton {
            owner: controls
            objectName: "aioSync"
            // One tap turns sync on, the next turns it off. Tempo and phase then
            // follow the network's tempo master (on this or another computer).
            actionText: "SYNC"
            Accessible.name: "Sync"
            Layout.minimumWidth: 44
            accentColor: UiTheme.sync
            checked: !!controls.engine && controls.engine.syncEnabled
            emphasized: checked
            onClicked: controls.engine.setSyncEnabled(!controls.engine.syncEnabled)
        }
        AioActionButton {
            owner: controls
            objectName: "aioJumpBack"
            actionText: "-" + (controls.engine ? controls.engine.beatJumpBeats : 4)
            onClicked: controls.engine.beatJump(-controls.engine.beatJumpBeats)
        }
        AioActionButton {
            owner: controls
            objectName: "aioJumpForward"
            actionText: "+" + (controls.engine ? controls.engine.beatJumpBeats : 4)
            onClicked: controls.engine.beatJump(controls.engine.beatJumpBeats)
        }
        AioActionButton {
            owner: controls
            objectName: "aioKeylock"
            actionText: "KEY"
            Accessible.name: "Key Lock"
            checked: controls.engine ? controls.engine.keylock : false
            onClicked: controls.engine.keylock = !controls.engine.keylock
        }
        AioActionButton {
            owner: controls
            objectName: "aioSlip"
            actionText: "SLIP"
            Accessible.name: "Slip Mode"
            checked: controls.engine ? controls.engine.slipActive : false
            onClicked: controls.engine.setSlip(!controls.engine.slipActive)
        }
        AioActionButton {
            owner: controls
            objectName: "aioQuantize"
            actionText: "QNT"
            Accessible.name: "Quantize"
            checked: controls.engine ? controls.engine.quantizeEnabled : false
            onClicked: controls.engine.quantizeEnabled = !controls.engine.quantizeEnabled
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            visible: !window.libraryPanelActive || window.libraryWorkspaceActive
            Layout.fillWidth: true
            Layout.minimumHeight: 1
            Layout.preferredHeight: 1
            Layout.maximumHeight: 1
            color: UiTheme.divider
        }

        Item {
            id: waveformViewport
            Layout.fillWidth: true
            Layout.minimumHeight: window.waveformsShown && !window.allInOnePanelActive && !window.sourcePageActive ? window.waveformMinimumHeight : 0
            Layout.preferredHeight: window.waveformsShown && !window.allInOnePanelActive && !window.sourcePageActive ? window.adaptiveWaveformHeight : 0
            Layout.maximumHeight: window.waveformsShown && !window.allInOnePanelActive && !window.sourcePageActive ? window.adaptiveWaveformHeight : 0
            visible: window.waveformsShown && !window.allInOnePanelActive && !window.sourcePageActive
            clip: true

            Item {
                id: waveformCanvas
                anchors.fill: parent

        Item {
            id: beatStripArea
            objectName: "beatStripArea"
            visible: window.beatStripsVisible
            Layout.fillWidth: true
            Layout.minimumHeight: window.beatStripsHeight
            Layout.preferredHeight: window.beatStripsHeight
            Layout.maximumHeight: window.beatStripsHeight
            clip: true

            Column {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width, window.beatStripWidth + window.beatStripLabelWidth)
                height: parent.height
                Repeater {
                    id: stripRepeater
                    model: window.beatStripModel
                    Row {
                        required property var modelData
                        width: parent.width
                        height: window.beatStripRowActual
                        opacity: modelData.placeholder ? 0.45 : 1.0
                        function requestUpdate() { strip.requestUpdate() }

                        Rectangle {
                            id: stripLabel
                            // The tempo master deck is filled with its colour.
                            // One tempo master for the whole link network (local or on another computer).
                            readonly property bool isMaster: modelData.engine ? modelData.engine.syncMaster === true
                                : (modelData.remote ? modelData.remote.isMaster === true : false)
                            width: window.beatStripLabelWidth
                            height: parent.height
                            color: isMaster ? UiTheme.deckColor(modelData.name) : UiTheme.displayBackground
                            Text {
                                anchors.centerIn: parent
                                text: modelData.name
                                color: stripLabel.isMaster ? UiTheme.displayBackground : UiTheme.deckColor(modelData.name)
                                font.pixelSize: Math.round(Math.max(parent.height, 24) * 0.5)
                                font.bold: true
                            }
                        }
                        BeatStripItem {
                            id: strip
                            width: parent.width - window.beatStripLabelWidth
                            height: parent.height
                            engine: modelData.engine
                            remote: modelData.remote
                            accentColor: UiTheme.deckColor(modelData.name)
                            backgroundColor: UiTheme.displayBackground
                        }
                    }
                }
            }

            // Same per-frame cadence as the waveforms below.
            FrameAnimation {
                running: beatStripArea.visible
                onTriggered: {
                    for (var i = 0; i < stripRepeater.count; ++i)
                        stripRepeater.itemAt(i).requestUpdate()
                }
            }
        }

                Item {
                    id: waveformSection
                    anchors.fill: parent
                    readonly property real renderDpr: window._dpr()
                    readonly property real physicalRowHeight:
                        Math.floor(height * renderDpr * 0.25) / renderDpr

                    Loader {
                        id: twoDeckWaveformLoader
                        anchors.fill: parent
                        active: !window.fourDeckMode
                        sourceComponent: Component {
                            PerformanceWaveformScreen {
                                deckAEngine: deckA
                                deckBEngine: deckB
                                fx: fxManager
                                waveformZoom: window.waveformZoom
                            }
                        }
                    }

                    Loader {
                        id: fourDeckWaveformLoader
                        anchors.fill: parent
                        active: window.fourDeckMode
                        sourceComponent: Component {
                                // Engines stay A and B; the letters shown are the player slots.
                            Item {
                                EnlargedWaveform {
                                    x: 0
                                    y: 0
                                singleDeck: window.singlePlayerActive ? "A" : ""
                                letterA: window.localLetters[0]
                                letterB: window.localLetters[1]
                                    width: parent.width
                                    height: waveformSection.physicalRowHeight
                                    deckName: "C"
                                    engine: deckC
                                    sameTrackDoubleHint: window.isDuplicatePlayingTrack(deckC)
                                    backgroundColor: UiTheme.bgDisplay
                                    waveformZoom: window.waveformZoom
                                }

                                EnlargedWaveform {
                                    x: 0
                                    y: waveformSection.physicalRowHeight
                                    width: parent.width
                                    height: waveformSection.physicalRowHeight
                                    deckName: "A"
                                    engine: deckA
                                    sameTrackDoubleHint: window.isDuplicatePlayingTrack(deckA)
                                    backgroundColor: UiTheme.bgDisplay
                                    waveformZoom: window.waveformZoom
                                }

                                EnlargedWaveform {
                                    x: 0
                                    y: waveformSection.physicalRowHeight * 2
                                    width: parent.width
                                    height: waveformSection.physicalRowHeight
                                    deckName: "B"
                                    engine: deckB
                                    sameTrackDoubleHint: window.isDuplicatePlayingTrack(deckB)
                                    backgroundColor: UiTheme.bgDisplay
                                    waveformZoom: window.waveformZoom
                                }

                                EnlargedWaveform {
                                    x: 0
                                    y: waveformSection.physicalRowHeight * 3
                                    width: parent.width
                                    height: Math.max(0, parent.height - y)
                                    deckName: "D"
                                    engine: deckD
                                    sameTrackDoubleHint: window.isDuplicatePlayingTrack(deckD)
                                    backgroundColor: UiTheme.bgDisplay
                                    waveformZoom: window.waveformZoom
                                }
                            }
                        }
                    }

                }
            }
        }

        Rectangle {
            visible: window.waveformsShown && !window.allInOnePanelActive && !window.sourcePageActive && (window.primaryDeckRowVisible || window.secondaryDeckRowVisible || window.crossfaderVisible || window.fxVisible || window.effectiveLibraryVisible)
            Layout.fillWidth: true
            Layout.minimumHeight: visible ? 1 : 0
            Layout.preferredHeight: visible ? 1 : 0
            Layout.maximumHeight: visible ? 1 : 0
            color: UiTheme.divider
        }

        Item {
            id: deckMixerViewport
            Layout.fillWidth: true
            Layout.minimumHeight: window.primaryDeckRowVisible ? window.scaledDeckMixerHeight : 0
            Layout.preferredHeight: window.primaryDeckRowVisible ? window.scaledDeckMixerHeight : 0
            Layout.maximumHeight: window.primaryDeckRowVisible ? window.scaledDeckMixerHeight : 0
            visible: window.primaryDeckRowVisible
            clip: true

            readonly property real designWidth: window.baseUiWidth
            readonly property real designHeight: window.baseDeckMixerHeight
            readonly property real uniformScaleRaw: height / Math.max(1, designHeight)
            readonly property real uniformScale: window._snapScaleToPhysicalPixels(Math.max(0.1, uniformScaleRaw))

            Item {
                id: deckMixerCanvas
                width: deckMixerViewport.width / deckMixerViewport.uniformScale
                height: deckMixerViewport.designHeight
                anchors.centerIn: parent
                scale: deckMixerViewport.uniformScale
                transformOrigin: Item.Center

                RowLayout {
                    id: deckRow
                    anchors.fill: parent
                    anchors.left:   parent.left
                    anchors.right:  parent.right
                    spacing: 0

                    DeckControl {
                        deckName: window.localLetters[0]
                        visible: window.showDeckA || window.singlePlayerActive
                        singleRowPads: window.singlePlayerActive
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        engine: deckA
                        beatmatchPeer: window.showDeckB && !window.singlePlayerActive ? deckB : null
                        hostWindow: window
                        mixerControl: root.mixerContext
                        channelId: "deckA"
                    }

                    DeckControl {
                        deckName: window.localLetters[1]
                        visible: window.showDeckB && !window.singlePlayerActive
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        engine: deckB
                        beatmatchPeer: window.showDeckA ? deckA : null
                        hostWindow: window
                        mixerControl: root.mixerContext
                        channelId: "deckB"
                    }
                }
            }
        }

        // ── Second deck row (4-deck mode) ─────────────────────────────────
        Item {
            id: deckMixerViewport2
            property bool _vis: window.secondaryDeckRowVisible
            Layout.fillWidth: true
            Layout.minimumHeight: _vis ? window.scaledDeckMixerHeight : 0
            Layout.preferredHeight: _vis ? window.scaledDeckMixerHeight : 0
            Layout.maximumHeight: _vis ? window.scaledDeckMixerHeight : 0
            visible: _vis
            clip: true

            readonly property real designWidth: window.baseUiWidth
            readonly property real designHeight: window.baseDeckMixerHeight
            readonly property real uniformScaleRaw: height / Math.max(1, designHeight)
            readonly property real uniformScale: window._snapScaleToPhysicalPixels(Math.max(0.1, uniformScaleRaw))

            Loader {
                active: window.fourDeckMode
                width: deckMixerViewport2.width / deckMixerViewport2.uniformScale
                height: deckMixerViewport2.designHeight
                anchors.centerIn: parent
                scale: deckMixerViewport2.uniformScale
                transformOrigin: Item.Center
                sourceComponent: Component {
                    Item {
                        RowLayout {
                            anchors.fill: parent
                            spacing: 0

                            DeckControl {
                                deckName: "C"
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                engine: deckC
                                beatmatchPeer: deckD
                                hostWindow: window
                                mixerControl: root.mixerContext
                                channelId: "deckC"
                            }

                            DeckControl {
                                deckName: "D"
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                engine: deckD
                                beatmatchPeer: deckC
                                hostWindow: window
                                mixerControl: root.mixerContext
                                channelId: "deckD"
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            visible: window.fourDeckMode && !window.libraryExpanded && !window.allInOnePanelActive
            Layout.fillWidth: true
            Layout.minimumHeight: visible ? 1 : 0
            Layout.preferredHeight: visible ? 1 : 0
            Layout.maximumHeight: visible ? 1 : 0
            color: UiTheme.divider
        }

        SamplerPanel {
            id: samplerPage
            pageMode: true
            visible: window.samplerPageActive === true
            Layout.fillWidth: true
            Layout.fillHeight: visible
            Layout.minimumHeight: visible ? 1 : 0
            Layout.preferredHeight: 0
            Layout.maximumHeight: visible ? window.height : 0
            onCloseRequested: window.openMainPage("performance")
        }

        EffectsPage {
            visible: window.fxPageActive === true
            Layout.fillWidth: true
            Layout.fillHeight: visible
            Layout.minimumHeight: visible ? 1 : 0
            Layout.preferredHeight: 0
            Layout.maximumHeight: visible ? window.height : 0
        }

        Loader {
            id: settingsSectionLoader
            Layout.fillWidth: true
            Layout.fillHeight: window.settingsPanelActive
            Layout.minimumHeight: window.settingsPanelActive ? 1 : 0
            Layout.preferredHeight: 0
            Layout.maximumHeight: window.settingsPanelActive ? window.height : 0
            visible: window.settingsPanelActive
            active: window.settingsPanelActive
            asynchronous: true
            sourceComponent: Component {
                SettingsPanel { active: settingsSectionLoader.active }
            }
        }

        Loader {
            id: sourcePageLoader
            property bool keepLoaded: false
            onLoaded: keepLoaded = true
            Layout.fillWidth: true
            Layout.fillHeight: window.sourcePageActive
            Layout.minimumHeight: window.sourcePageActive ? 1 : 0
            Layout.preferredHeight: 0
            Layout.maximumHeight: window.sourcePageActive ? window.height : 0
            visible: window.sourcePageActive
            active: window.sourcePageActive || keepLoaded
            asynchronous: true
            sourceComponent: Component {
                SourcePage {
                    appWindow: window
                    managedSelection: window.libraryWorkspaceActive
                    activeDeviceId: managedSelection ? librarySection.workspacePhysicalSourceId
                        : deviceLibraryManager ? deviceLibraryManager.selectedDeviceId : ""
                    activeSourceType: activeDeviceId && activeDeviceId !== "local-rb"
                        && librarySection.activeTab === "usb" ? "usb" : "local"
                    onLibraryRequested: {
                        if (managedSelection)
                            librarySection.openWorkspaceCollection()
                        else
                            librarySection.activeTab = "library"
                        window.activeMainTab = "library"
                        window.showLibrary = true
                    }
                    onProviderRequested: deviceId => {
                        if (!librarySection.openWorkspaceProvider(deviceId))
                            return
                        window.activeMainTab = "library"
                        window.showLibrary = true
                    }
                    onUsbLibraryRequested: {
                        librarySection.resetUsbNavigation()
                        librarySection.activeTab = "usb"
                        window.activeMainTab = "library"
                        window.showLibrary = true
                    }
                    onSourceBackRequested: window.toggleLibrarySourceView()
                }
            }
        }

        Library {
            id: librarySection
            Layout.fillWidth: true
            Layout.fillHeight: window.effectiveLibraryVisible && !window.sourcePageActive
            Layout.minimumHeight: window.effectiveLibraryVisible && !window.sourcePageActive ? 1 : 0
            Layout.preferredHeight: 0
            Layout.maximumHeight: window.effectiveLibraryVisible && !window.sourcePageActive ? window.height : 0
            visible: window.effectiveLibraryVisible && !window.sourcePageActive
        }

        Rectangle {
            id: libraryStatus
            objectName: "libraryWorkspaceStatus"
            visible: window.libraryWorkspaceActive === true
            Layout.fillWidth: true
            Layout.preferredHeight: 25
            color: UiTheme.surfaceInset
            border.color: UiTheme.borderSubtle
            readonly property var analyzer: typeof libraryAnalyzer !== "undefined" ? libraryAnalyzer : null
            readonly property var stemsJob: librarySection.stemsController

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 12

                Text {
                    Layout.maximumWidth: parent.width * 0.3
                    text: librarySection.workspaceSourceLabel
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: UiTheme.textPrimary
                    font.family: UiTheme.uiFontFamily
                    font.pixelSize: 11
                }
                Text {
                    visible: librarySection.workspaceVisibleTrackCount >= 0
                    text: visible ? qsTr("%n Track(s)", "", librarySection.workspaceVisibleTrackCount) : ""
                    color: UiTheme.textSecondary
                    font.pixelSize: 11
                }
                Text {
                    Layout.fillWidth: true
                    visible: !!libraryStatus.analyzer && libraryStatus.analyzer.running
                    text: visible ? qsTr("Analyse %1/%2 · %3% · %4")
                        .arg(libraryStatus.analyzer.completed)
                        .arg(libraryStatus.analyzer.total)
                        .arg(Math.round(100 * libraryStatus.analyzer.progress))
                        .arg(libraryStatus.analyzer.currentTitle) : ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: UiTheme.textPrimary
                    font.pixelSize: 11
                }
                Item { Layout.fillWidth: true; visible: !libraryStatus.analyzer || !libraryStatus.analyzer.running }
                Text {
                    visible: !!libraryStatus.stemsJob && libraryStatus.stemsJob.preanalysisRunning
                    text: visible ? qsTr("Stems %1%").arg(Math.round(100 * libraryStatus.stemsJob.preanalysisProgress)) : ""
                    color: UiTheme.textSecondary
                    font.pixelSize: 11
                }
            }
        }

        Rectangle {
            objectName: "aioDeckControlBar"
            readonly property bool shown: window.aioDeckControlsHeight > 0
            visible: shown
            Layout.fillWidth: true
            Layout.minimumHeight: window.aioDeckControlsHeight
            Layout.preferredHeight: window.aioDeckControlsHeight
            Layout.maximumHeight: window.aioDeckControlsHeight
            color: UiTheme.panel
            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: UiTheme.divider
            }
            RowLayout {
                anchors.fill: parent
                anchors.margins: 5
                spacing: 8
                AioDeckControls {
                    objectName: "aioDeck1Controls"
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    engine: deckA
                    deckLabel: window.localLetters[0]
                    accent: UiTheme.deckColor(window.localLetters[0])
                }
                Rectangle {
                    Layout.fillHeight: true
                    Layout.preferredWidth: 1
                    color: UiTheme.divider
                }
                AioDeckControls {
                    objectName: "aioDeck2Controls"
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    engine: deckB
                    deckLabel: window.localLetters[1]
                    accent: UiTheme.deckColor(window.localLetters[1])
                }
            }
                    visible: !window.singlePlayerActive
        }
    }
}
                    visible: !window.singlePlayerActive
