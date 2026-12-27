import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Layouts
import DJSoftware

Item {
    id: root
    required property var appWindow
    readonly property var window: appWindow
    property alias librarySection: librarySection
    readonly property var autoPlayController: typeof automix !== "undefined" ? automix : null
    readonly property var mixerContext: typeof mixerControl !== "undefined" ? mixerControl : null
    // Free height (library hidden, no page open). In all-in-one mode the deck rows sit directly on the
    // transport bar and the free height is split into equal gaps: under the header, between beat
    // strips and waveforms, and between waveforms and deck rows. The desktop layout keeps its single
    // gap above the deck rows.
    readonly property bool freeHeightAvailable: !window.effectiveLibraryVisible && !window.settingsPanelActive
        && !window.samplerPageActive && !window.fxPageActive && !window.sourcePageActive
    readonly property bool centerContent: window.allInOneMode && !window.allInOnePanelActive && freeHeightAvailable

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

    // Transport buttons of the all-in-one bar: an icon (plus an optional small value) instead of a word, so
    // nine of them fit a half-width deck without crowding. The text stays as accessible name and tooltip.
    component AioActionButton: Button {
        id: aioButton
        required property var owner
        property string actionText: ""
        property string iconKind: ""
        property string badgeText: ""

        text: actionText
        Accessible.name: actionText
        leftPadding: 2
        rightPadding: 2
        labelSize: 11
        accentColor: owner.accent
        enabled: owner.engine && owner.engine.hasTrack
        Layout.fillWidth: true
        Layout.minimumWidth: 30
        Layout.maximumWidth: 56
        Layout.preferredWidth: 1
        Layout.minimumHeight: 32
        Layout.preferredHeight: 32
        Layout.maximumHeight: 32
        Controls.ToolTip.visible: hovered && iconKind !== ""
        Controls.ToolTip.delay: 500
        Controls.ToolTip.text: actionText
        contentItem: iconKind === "" ? textLabel : iconLabel
        Text {
            id: textLabel
            visible: aioButton.iconKind === ""
            text: aioButton.text
            color: aioButton.labelColor
            font.pixelSize: aioButton.labelSize
            font.family: UiTheme.uiFontFamily
            font.weight: aioButton.emphasized ? Font.DemiBold : Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        Row {
            id: iconLabel
            visible: aioButton.iconKind !== ""
            spacing: 2
            UiIcon {
                kind: aioButton.iconKind
                ink: aioButton.labelColor
                width: 18; height: 18
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                visible: aioButton.badgeText !== ""
                anchors.verticalCenter: parent.verticalCenter
                text: aioButton.badgeText
                color: aioButton.labelColor
                font.pixelSize: 10
                font.family: UiTheme.numericFontFamily
                font.weight: Font.DemiBold
            }
        }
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
            font.pixelSize: 12
            font.bold: true
            Layout.leftMargin: 6
            Layout.rightMargin: 4
        }
        Item { Layout.fillWidth: true; Layout.preferredWidth: 1 }
        AioActionButton {
            owner: controls
            objectName: "aioPlay"
            iconKind: controls.engine && controls.engine.isPlaying ? "pause" : "play"
            variant: "accent"
            accentColor: UiTheme.play
            emphasized: !!controls.engine && controls.engine.isPlaying
            actionText: controls.engine && controls.engine.isPlaying ? "PAUSE" : "PLAY"
            onClicked: controls.engine.togglePlay()
        }
        AioActionButton {
            owner: controls
            objectName: "aioCue"
            iconKind: "cue"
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
            iconKind: "master"
            badgeText: qsTr("MASTER")
            actionText: qsTr("MASTER")
            Layout.minimumWidth: 76
            Layout.maximumWidth: 96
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
            iconKind: "sync"
            actionText: "SYNC"
            accentColor: UiTheme.sync
            checked: !!controls.engine && controls.engine.syncEnabled
            emphasized: checked
            onClicked: controls.engine.setSyncEnabled(!controls.engine.syncEnabled)
        }
        AioActionButton {
            owner: controls
            objectName: "aioJumpBack"
            iconKind: "jumpBack"
            badgeText: String(controls.engine ? controls.engine.beatJumpBeats : 4)
            actionText: "-" + (controls.engine ? controls.engine.beatJumpBeats : 4)
            onClicked: controls.engine.beatJump(-controls.engine.beatJumpBeats)
        }
        AioActionButton {
            owner: controls
            objectName: "aioJumpForward"
            iconKind: "jumpForward"
            badgeText: String(controls.engine ? controls.engine.beatJumpBeats : 4)
            actionText: "+" + (controls.engine ? controls.engine.beatJumpBeats : 4)
            onClicked: controls.engine.beatJump(controls.engine.beatJumpBeats)
        }
        AioActionButton {
            owner: controls
            objectName: "aioKeylock"
            iconKind: "keyLock"
            actionText: "KEY"
            Accessible.name: "Key Lock"
            checked: controls.engine ? controls.engine.keylock : false
            onClicked: controls.engine.keylock = !controls.engine.keylock
        }
        AioActionButton {
            owner: controls
            objectName: "aioSlip"
            iconKind: "slip"
            actionText: "SLIP"
            Accessible.name: "Slip Mode"
            checked: controls.engine ? controls.engine.slipActive : false
            onClicked: controls.engine.setSlip(!controls.engine.slipActive)
        }
        AioActionButton {
            owner: controls
            objectName: "aioQuantize"
            iconKind: "quantize"
            actionText: "QNT"
            Accessible.name: "Quantize"
            checked: controls.engine ? controls.engine.quantizeEnabled : false
            onClicked: controls.engine.quantizeEnabled = !controls.engine.quantizeEnabled
        }
        Item { Layout.fillWidth: true; Layout.preferredWidth: 1 }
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
            objectName: "centerSpacerTop"
            Layout.fillWidth: true
            Layout.fillHeight: root.centerContent
            Layout.preferredHeight: 0
            visible: root.centerContent
        }

        Item {
            id: beatStripArea
            objectName: "beatStripArea"
            visible: window.beatStripsVisible
            Layout.fillWidth: true
            Layout.minimumHeight: window.beatStripsHeight
            Layout.preferredHeight: window.beatStripsHeight
            Layout.maximumHeight: window.beatStripsHeight
            clip: true

            // The strip itself (without its label column) is centred on the area, so its
            // playhead sits exactly above the waveform playhead. Even pixel widths keep
            // the playhead on a whole pixel.
            readonly property int stripInnerWidth: 2 * Math.floor(Math.max(0,
                Math.min(window.beatStripWidth, width - 2 * window.beatStripLabelWidth)) / 2)
            readonly property int stripBlockWidth: stripInnerWidth + window.beatStripLabelWidth
            readonly property int stripBlockX: Math.round(width / 2 - stripInnerWidth / 2 - window.beatStripLabelWidth)

            Column {
                x: beatStripArea.stripBlockX
                width: beatStripArea.stripBlockWidth
                height: parent.height
                visible: !window.masterViewActive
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

            // Master view: same area as the strips, so nothing moves when switching.
            Item {
                id: masterView
                objectName: "beatStripMasterView"
                x: beatStripArea.stripBlockX
                width: beatStripArea.stripBlockWidth
                height: parent.height
                visible: window.masterViewActive
                readonly property var entry: window.masterEntry
                readonly property bool remoteMaster: !!entry && !entry.engine && !!entry.remote
                // Dual screen: the master plays in the other window, so its waveform is not below - show it here.
                readonly property bool otherWindowMaster: window.dualScreen && !!entry && !!entry.engine
                    && entry.engine !== deckA && entry.engine !== deckB
                readonly property color deckTone: entry ? UiTheme.deckColor(entry.name) : UiTheme.textMuted

                Rectangle {
                    anchors.fill: parent
                    color: UiTheme.displayBackground
                }
                // The master deck plays on this computer: its waveform is shown below anyway.
                Text {
                    anchors.centerIn: parent
                    visible: !masterView.remoteMaster && !masterView.otherWindowMaster
                    text: masterView.entry ? qsTr("MASTER DECK") : qsTr("NO MASTER DECK")
                    color: masterView.deckTone
                    font.pixelSize: Math.round(Math.max(parent.height * 0.4, 12))
                    font.bold: true
                    font.letterSpacing: 2
                }
                EnlargedWaveform {
                    objectName: "beatStripMasterWaveform"
                    x: window.beatStripLabelWidth
                    width: parent.width - window.beatStripLabelWidth
                    height: parent.height
                    visible: masterView.otherWindowMaster
                    engine: masterView.otherWindowMaster ? masterView.entry.engine : null
                    deckName: masterView.entry ? masterView.entry.name : "A"
                    backgroundColor: UiTheme.displayBackground
                    waveformZoom: window.waveformZoom
                    showBeatgridEditor: false
                }
                Rectangle {
                    visible: masterView.otherWindowMaster
                    width: window.beatStripLabelWidth
                    height: parent.height
                    color: masterView.deckTone
                    Text {
                        anchors.centerIn: parent
                        text: masterView.entry ? masterView.entry.name : ""
                        color: UiTheme.displayBackground
                        font.pixelSize: Math.round(Math.max(parent.height, 24) * 0.5)
                        font.bold: true
                    }
                }
                LinkWaveformItem {
                    id: linkWave
                    anchors.fill: parent
                    visible: masterView.remoteMaster
                    remote: masterView.remoteMaster ? masterView.entry.remote : null
                    accentColor: masterView.deckTone
                    backgroundColor: UiTheme.displayBackground
                    renderStyle: typeof settingsManager !== "undefined" && settingsManager ? settingsManager.waveformRenderStyle : 0
                }
                Text {
                    anchors.centerIn: parent
                    visible: masterView.remoteMaster && !linkWave.ready
                    text: qsTr("Receiving waveform of deck %1…").arg(masterView.entry ? masterView.entry.name : "")
                    color: UiTheme.textMuted
                    font.pixelSize: Math.round(Math.max(parent.height * 0.32, 10))
                }
                Rectangle {
                    visible: masterView.remoteMaster
                    width: window.beatStripLabelWidth
                    height: parent.height
                    color: masterView.deckTone
                    Text {
                        anchors.centerIn: parent
                        text: masterView.entry ? masterView.entry.name : ""
                        color: UiTheme.displayBackground
                        font.pixelSize: Math.round(Math.max(parent.height, 24) * 0.5)
                        font.bold: true
                    }
                }
                Timer {
                    interval: 1000
                    repeat: true
                    running: masterView.visible && masterView.remoteMaster && !linkWave.ready
                    triggeredOnStart: true
                    onTriggered: {
                        if (window.brockLinkRef && masterView.entry && masterView.entry.remote)
                            window.brockLinkRef.wantWaveform(masterView.entry.remote.instanceId, masterView.entry.slot)
                    }
                }
            }

            // Click anywhere on the area to switch between the beat strips and the master deck.
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: window.masterViewActive = !window.masterViewActive
                Accessible.role: Accessible.Button
                Accessible.name: window.masterViewActive ? qsTr("Show the beat strips of all decks")
                                                         : qsTr("Show the waveform of the master deck")
            }

            // Same per-frame cadence as the waveforms below.
            FrameAnimation {
                running: beatStripArea.visible
                onTriggered: {
                    for (var i = 0; i < stripRepeater.count; ++i)
                        stripRepeater.itemAt(i).requestUpdate()
                    if (masterView.visible && masterView.remoteMaster)
                        linkWave.requestUpdate()
                }
            }
        }

        Item {
            objectName: "centerSpacerStrips"
            Layout.fillWidth: true
            Layout.fillHeight: root.centerContent && window.beatStripsVisible
            Layout.preferredHeight: 0
            visible: Layout.fillHeight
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
                                singleDeck: window.singlePlayerActive ? "A" : ""
                                letterA: window.localLetters[0]
                                letterB: window.localLetters[1]
                            }
                        }
                    }

                    Loader {
                        id: fourDeckWaveformLoader
                        anchors.fill: parent
                        active: window.fourDeckMode
                        sourceComponent: Component {
                            Item {
                                EnlargedWaveform {
                                    x: 0
                                    y: 0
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

        Item {
            objectName: "centerSpacerDecks"
            Layout.fillWidth: true
            Layout.fillHeight: root.centerContent
            Layout.preferredHeight: 0
            visible: root.centerContent
        }

        Rectangle {
            visible: window.waveformsShown && !window.allInOnePanelActive && !window.sourcePageActive && (window.primaryDeckRowVisible || window.secondaryDeckRowVisible || window.crossfaderVisible || window.fxVisible || window.effectiveLibraryVisible)
            Layout.fillWidth: true
            Layout.minimumHeight: visible ? 1 : 0
            Layout.preferredHeight: visible ? 1 : 0
            Layout.maximumHeight: visible ? 1 : 0
            color: UiTheme.divider
        }

        // Deck information and overviews stay at the bottom of the screen: free space (library
        // hidden) goes between the waveforms and them.
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: root.freeHeightAvailable && !root.centerContent
            Layout.preferredHeight: 0
            visible: Layout.fillHeight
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
                        channelId: window.firstChannelId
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
                        channelId: window.secondChannelId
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

        // Compact player overview at the very bottom while the library is shown.
        CompactDeckBar {
            objectName: "compactDeckBar"
            Layout.fillWidth: true
            appWindow: window
            visible: window.compactDeckBarActive
        }

        Rectangle {
            id: libraryStatus
            objectName: "libraryWorkspaceStatus"
            visible: window.libraryWorkspaceActive === true
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            color: UiTheme.surface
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
                    color: UiTheme.textSecondary
                    font.family: UiTheme.uiFontFamily
                    font.pixelSize: 11
                }
                Text {
                    visible: librarySection.workspaceVisibleTrackCount >= 0
                    text: visible ? qsTr("%n track(s)", "", librarySection.workspaceVisibleTrackCount) : ""
                    color: UiTheme.textMuted
                    font.pixelSize: 11
                }
                Text {
                    Layout.fillWidth: true
                    visible: !!libraryStatus.analyzer && libraryStatus.analyzer.running
                    text: visible ? qsTr("Analyzing %1/%2 · %3% · %4")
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
                    visible: !window.singlePlayerActive
                    Layout.fillHeight: true
                    Layout.preferredWidth: 1
                    color: UiTheme.divider
                }
                AioDeckControls {
                    objectName: "aioDeck2Controls"
                    visible: !window.singlePlayerActive
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    engine: deckB
                    deckLabel: window.localLetters[1]
                    accent: UiTheme.deckColor(window.localLetters[1])
                }
            }
        }
    }
}
