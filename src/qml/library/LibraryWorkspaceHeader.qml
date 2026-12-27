import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Layouts
import DJSoftware

Rectangle {
    id: header
    objectName: "libraryWorkspaceHeader"
    required property var browser
    property var deck: null
    property string deckLetter: "A"
    property bool dual: false
    // The compact deck layout is used for one deck as well as for two.
    readonly property bool dense: true
    property bool expanded: false
    property bool sourceOpen: false
    property int dualDeckHeight: 154
    // Space kept free on the right for the crossfader in Dual Deck mode.
    property int rightReserve: 0
    readonly property bool primary: deckLetter === "A"
    readonly property bool deckVisible: visible && !expanded
    readonly property color deckAccent: UiTheme.deckColor(deckLetter)
    readonly property var autoPlayController: typeof automix !== "undefined" ? automix : null
    property real waveformZoom: 0.22
    readonly property var zoomController: typeof waveformZoomController !== "undefined" ? waveformZoomController : null
    signal performanceRequested()
    signal settingsRequested()
    signal autoPlayRequested()
    signal deckLayoutRequested(bool dual)
    signal expandRequested()
    signal sourceRequested()
    readonly property bool hasTrack: !!deck && deck.hasTrack
    readonly property string trackPath: hasTrack ? deck.trackFilePath : ""
    onTrackPathChanged: {
        markersDialog.close()
        cueMenu.close()
        cueEditor.close()
        bpmEditor.close()
        harmonyMap.close()
    }
    readonly property var secondDeck: typeof deckB !== "undefined" ? deckB : null
    readonly property real playheadPosition: settingsManager ? settingsManager.waveformPlayheadPosition : 0.5
    readonly property bool waveformMotionActive: deckVisible && !!deck
        && (deck.isPlaying || deck.scratchVisualActive)
        && (typeof renderPressurePolicy === "undefined" || !renderPressurePolicy
            || renderPressurePolicy.tier !== "suspended")
    readonly property int renderStyle: settingsManager ? settingsManager.waveformRenderStyle : 0
    readonly property string trackTitle: hasTrack
        ? deck.trackTitle || deck.trackFilePath.split("/").pop() : qsTr("Drop a track here")
    readonly property string trackCredits: hasTrack
        ? [deck.trackArtist, deck.trackAlbum].filter(value => !!value).join(" · ") : ""
    readonly property real duration: hasTrack ? deck.trackDurationSec : 0
    readonly property bool compact: width < 720
    readonly property bool stacked: false
    // Panels touch: a negative gap lets neighbouring 1 px borders overlap into a single line.
    readonly property int panelGap: -UiTheme.dividerWidth
    readonly property int panelInset: dense ? UiTheme.space2 : UiTheme.space4
    readonly property real positionSec: hasTrack ? duration * deck.progress : 0
    readonly property var songParts: hasTrack ? (deck.currentSegments || []) : []
    readonly property bool gridReady: hasTrack && deck.trackData && deck.trackData.isBpmAnalyzed
    readonly property bool gridEditable: gridReady && (!deck.readOnlyExternalTrack || deck.externalGridShiftAllowed)
    property int preparationPage: 0
    property bool remainingTime: false
    readonly property int memoryCount: hasTrack ? deck.memoryCues.length : 0
    readonly property real displayTime: Math.max(0, remainingTime ? duration - positionSec : positionSec)
    readonly property string timeText: (remainingTime ? "−" : "")
        + (browser ? browser.formatPreviewTime(displayTime) : "0:00")
    property real loopBeats: 4
    property int overviewHeight: 46

    Component.onCompleted: {
        if (settingsManager)
            overviewHeight = Math.max(24, Math.min(104,
                Number(settingsManager.getUiState("libraryOverviewHeight", "46")) || 46))
    }
    implicitHeight: (!expanded ? dualDeckHeight
        + (primary ? Math.max(UiTheme.sourceTileSide, workspaceBar.implicitHeight) + headerLayout.spacing : 0)
        : headerLayout.implicitHeight) + (!primary ? 0 : 12)
    color: UiTheme.background

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: UiTheme.borderSubtle
    }

    // Computer without audio: the player is the audio computer's, whether or not its file has
    // reached this computer yet.
    readonly property bool remoteControlled: typeof brockLink !== "undefined" && brockLink
        && brockLink.enabled && brockLink.controllerOnly
    function remoteSlot(letter) { return String(letter).charCodeAt(0) - 65 }
    function remoteHasTrack(letter) { return remoteControlled && brockLink.remoteDecks.length >= 0 && brockLink.remoteDeckHasTrack(remoteSlot(letter)) }
    function togglePlayback() {
        if (remoteControlled && remoteHasTrack(deckLetter))
            brockLink.sendDeckAction(remoteSlot(deckLetter), "togglePlay")
        else if (hasTrack)
            deck.togglePlay()
        else if (browser)
            browser.loadWorkspaceTrack(browser.getCursorFilePath(), browser.getCursorTrackId(), deckLetter)
    }

    Shortcut {
        sequences: [StandardKey.Find]
        enabled: header.visible && header.primary && !!header.browser
        onActivated: header.browser.setFocusedPanel("search")
    }

    component PrepButton: Button {
        id: prepControl
        property bool quiet: false
        property color ink: "transparent"
        touchTarget: header.compact && !!hostWindow && hostWindow.allInOneMode
        labelSize: header.dense ? 11 : UiTheme.fontBody
        implicitHeight: header.dense ? 24 : touchTarget ? 36 : UiTheme.controlHeightPrepare
        density: "compact"
        variant: quiet ? "ghost" : "outline"
        showActiveMarker: false
        leftPadding: header.dense ? UiTheme.space2 : UiTheme.space4
        rightPadding: leftPadding
    }

    component ToolButton: PrepButton {
        implicitHeight: 30
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Controls.ToolTip.visible: hovered && contentItem.truncated
        Controls.ToolTip.text: text
    }

    component Segment: PrepButton {
        variant: "segment"
        Accessible.selected: emphasized
    }

    component MemoryAction: IconButton {
        density: "compact"
        variant: "ghost"
        touchTarget: false
        Controls.ToolTip.visible: hovered
        Controls.ToolTip.text: Accessible.name
    }

    component PreparationTab: Segment {
        required property int page
        objectName: "libraryPreparationTab" + page
        Layout.fillWidth: header.dense
        Layout.minimumWidth: header.dense ? 0 : implicitWidth
        Layout.preferredWidth: header.dense ? 1 : implicitWidth
        implicitHeight: header.dense ? UiTheme.controlHeightSmall : (touchTarget ? 36 : UiTheme.controlHeightPrepare - UiTheme.px(4))
        leftPadding: header.dense ? UiTheme.space1 : UiTheme.space4
        rightPadding: leftPadding
        quiet: true
        emphasized: header.preparationPage === page
        accentColor: header.deckAccent
        onClicked: header.preparationPage = page
        background: Rectangle {
            radius: UiTheme.compactRadius
            color: parent.emphasized ? UiTheme.surfaceRaised
                 : parent.hovered ? UiTheme.hoverSurface : "transparent"
            border.width: parent.emphasized ? 1 : 0
            border.color: UiTheme.borderSubtle
        }
        contentItem: Text {
            text: parent.text
            color: parent.ink.a > 0 ? parent.ink : parent.emphasized ? UiTheme.textPrimary : UiTheme.textMuted
            font.pixelSize: parent.sp(parent.labelSize)
            font.family: UiTheme.uiFontFamily
            font.weight: Font.Medium
            renderType: Text.QtRendering
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    component HeldDeckButton: PrepButton {
        id: heldControl
        property var heldDeck: null
        signal deckPressed(var target)
        signal deckReleased(var target)

        function releaseDeck() {
            if (!heldDeck)
                return
            const target = heldDeck
            heldDeck = null
            deckReleased(target)
        }

        onPressed: {
            if (header.deck && !heldDeck) {
                heldDeck = header.deck
                deckPressed(heldDeck)
            }
        }
        onReleased: releaseDeck()
        onCanceled: releaseDeck()
        onEnabledChanged: if (!enabled) releaseDeck()
        onVisibleChanged: if (!visible) releaseDeck()
    }

    // Full-width top bar surface. Matches the Performance toolbar exactly
    // (same colour, same height, same divider) so switching modes does not
    // make the bar jump.
    Rectangle {
        visible: header.primary
        z: 0
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: UiTheme.toolbarHeight
        color: UiTheme.navigationSurface
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: UiTheme.dividerWidth
            color: UiTheme.borderSubtle
        }
    }

    // Static indicator in the corner. It looks like the other rail tiles but
    // does not react: the sources are chosen in the rail below.
    Item {
        objectName: "libraryWorkspaceSourceButton"
        visible: header.primary
        z: 2
        width: UiTheme.sourceTileSide
        height: width
        Accessible.role: Accessible.StaticText
        Accessible.name: qsTr("Internal library")
        Column {
            anchors.centerIn: parent
            spacing: UiTheme.space1
            UiIcon {
                anchors.horizontalCenter: parent.horizontalCenter
                kind: "library"
                ink: UiTheme.textSecondary
                width: UiTheme.iconNormal
                height: width
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Library")
                color: UiTheme.textMuted
                font.family: UiTheme.uiFontFamily
                font.pixelSize: UiTheme.fontMetadata
                font.weight: Font.DemiBold
            }
        }
    }

    ColumnLayout {
        id: headerLayout
        anchors.fill: parent
        anchors.leftMargin: 0
        anchors.rightMargin: 0
        anchors.topMargin: 0
        anchors.bottomMargin: 0
        spacing: header.panelGap

        RowLayout {
            id: workspaceBar
            visible: header.primary
            Layout.fillWidth: true
            Layout.minimumHeight: UiTheme.sourceTileSide
            Layout.preferredHeight: UiTheme.sourceTileSide
            spacing: UiTheme.space3

            Item { Layout.preferredWidth: UiTheme.sourceTileSide - UiTheme.space3 }
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: header.sourceOpen ? qsTr("Sources") : qsTr("Internal Library")
                elide: Text.ElideRight
                color: UiTheme.textPrimary
                font.family: UiTheme.uiFontFamily
                font.pixelSize: UiTheme.fontHeading
                font.weight: Font.DemiBold
            }
            SegmentedGroup {
                visible: !header.sourceOpen
                Segment {
                    text: qsTr("Single")
                    quiet: true
                    emphasized: !header.dual && !header.expanded
                    onClicked: header.deckLayoutRequested(false)
                }
                Segment {
                    text: qsTr("Dual")
                    quiet: true
                    emphasized: header.dual && !header.expanded
                    onClicked: header.deckLayoutRequested(true)
                }
                Segment {
                    text: header.expanded ? qsTr("Restore decks") : qsTr("Expand")
                    quiet: true
                    emphasized: header.expanded
                    onClicked: header.expandRequested()
                }
            }
            SegmentedGroup {
                visible: header.deckVisible && !!header.zoomController
                IconButton {
                    density: "compact"
                    touchTarget: false
                    objectName: "libraryWaveformZoomOut"
                    glyph: "minus"
                    variant: "ghost"
                    Accessible.name: qsTr("Zoom out waveform")
                    Controls.ToolTip.visible: hovered
                    Controls.ToolTip.text: Accessible.name
                    onClicked: header.zoomController.zoomOut()
                }
                Text {
                    visible: !header.compact
                    text: header.zoomController ? header.zoomController.zoomLabel : ""
                    color: UiTheme.textSecondary
                    font.family: UiTheme.numericFontFamily
                    font.pixelSize: UiTheme.fontMetadata
                    horizontalAlignment: Text.AlignHCenter
                    Layout.minimumWidth: UiTheme.px(32)
                    Accessible.name: qsTr("Waveform zoom %1").arg(text)
                }
                IconButton {
                    density: "compact"
                    touchTarget: false
                    objectName: "libraryWaveformZoomIn"
                    glyph: "plus"
                    variant: "ghost"
                    Accessible.name: qsTr("Zoom in waveform")
                    Controls.ToolTip.visible: hovered
                    Controls.ToolTip.text: Accessible.name
                    onClicked: header.zoomController.zoomIn()
                }
            }
            PrepButton {
                visible: header.expanded && !header.sourceOpen
                text: header.hasTrack && header.deck.isPlaying ? qsTr("Pause A") : qsTr("Play A")
                enabled: header.hasTrack || header.remoteHasTrack(header.deckLetter)
                onClicked: header.togglePlayback()
            }
            PrepButton {
                visible: header.expanded && header.dual && !header.sourceOpen
                text: header.secondDeck && header.secondDeck.isPlaying ? qsTr("Pause B") : qsTr("Play B")
                enabled: (!!header.secondDeck && header.secondDeck.hasTrack) || header.remoteHasTrack("B")
                onClicked: header.remoteHasTrack("B") ? brockLink.sendDeckAction(1, "togglePlay") : header.secondDeck.togglePlay()
            }
            PrepButton {
                id: djLinkButton
                visible: header.width >= 1060
                text: qsTr("DJ Network")
                emphasized: header.Window.window?.linkExportActive === true
                quiet: !emphasized
                Controls.ToolTip.visible: hovered
                Controls.ToolTip.text: emphasized ? qsTr("Sharing active") : qsTr("Deck monitor and library sharing")
                onClicked: header.Window.window.openDjNetwork()
            }
            PrepButton {
                id: libraryActions
                text: qsTr("Library")
                quiet: true
                onClicked: collectionMenu.open()

                UiMenu {
                    id: collectionMenu
                    MenuEntry {
                        visible: !djLinkButton.visible
                        enabled: !djLinkButton.visible
                        implicitHeight: enabled ? UiTheme.menuRowHeight : 0
                        text: djLinkButton.text
                        onTriggered: header.Window.window.openDjNetwork()
                    }
                    y: libraryActions.height
                    MenuEntry {
                        text: qsTr("New playlist…")
                        enabled: header.browser && header.browser.workspaceCanImport
                        onTriggered: header.browser.openCreatePlaylist("", "")
                    }
                    UiMenuSeparator {}
                    MenuEntry {
                        text: qsTr("Source tree")
                        checkable: true
                        checked: header.browser && header.browser.workspaceTreeVisible
                        onTriggered: {
                            header.browser.workspaceTreeVisible = checked
                            header.browser.saveWorkspacePanelSetting("libraryTreeVisible", checked)
                        }
                    }
                    MenuEntry {
                        text: qsTr("Track details")
                        checkable: true
                        enabled: header.browser && header.browser.workspaceInspectorAvailable
                        checked: header.browser && header.browser.workspaceInspectorVisible
                        onTriggered: {
                            header.browser.workspaceInspectorVisible = checked
                            header.browser.saveWorkspacePanelSetting("libraryInspectorVisible", checked)
                        }
                    }
                    MenuEntry {
                        visible: !prepareSettings.visible
                        enabled: !prepareSettings.visible
                        implicitHeight: enabled ? UiTheme.menuRowHeight : 0
                        text: qsTr("Settings…")
                        onTriggered: header.settingsRequested()
                    }
                }
            }
            IconButton {
                id: prepareSettings
                objectName: "prepareSettingsButton"
                visible: !header.compact
                glyph: "settings"
                variant: "ghost"
                density: "compact"
                Accessible.name: qsTr("Settings")
                Controls.ToolTip.visible: hovered || visualFocus
                Controls.ToolTip.text: Accessible.name
                onClicked: header.settingsRequested()
            }
            PrepButton { variant: "primary"; text: qsTr("Performance"); onClicked: header.performanceRequested() }
        }

        GridLayout {
            id: deckLayout
            visible: !header.expanded
            Layout.rightMargin: header.rightReserve
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: header.stacked ? 1 : header.dense ? 3 : 2
            columnSpacing: header.panelGap
            rowSpacing: header.panelGap

            Rectangle {
                Layout.fillWidth: header.stacked
                Layout.preferredWidth: header.stacked ? deckLayout.width
                    : Math.max(header.dense ? 152 : 178, Math.min(264, header.width * 0.22))
                implicitHeight: trackInfo.implicitHeight + 2 * header.panelInset
                Layout.fillHeight: true
                color: UiTheme.surface
                radius: UiTheme.cardRadius
                border.color: UiTheme.borderSubtle
                ColumnLayout {
                    id: trackInfo
                    anchors.fill: parent
                    anchors.margins: header.panelInset
                    anchors.leftMargin: header.panelInset + UiTheme.space1
                    spacing: header.dense ? UiTheme.space1 : UiTheme.space3

                    RowLayout {
                        Layout.fillWidth: true
                        UiBadge {
                            text: qsTr("Deck %1").arg(header.deckLetter)
                            ink: header.deckAccent
                            fill: UiTheme.surfaceInset
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            visible: !header.dense
                            text: !header.hasTrack ? qsTr("Empty") : header.deck.isPlaying ? qsTr("Playing")
                                : header.gridReady ? qsTr("Ready") : qsTr("No grid")
                            font.pixelSize: UiTheme.fontMetadata
                            color: header.hasTrack && header.deck.isPlaying ? UiTheme.play : UiTheme.textMuted
                        }
                        StatusDot {
                            visible: header.hasTrack
                            ink: header.deck && header.deck.isPlaying ? UiTheme.play
                                : header.gridReady ? UiTheme.textMuted : UiTheme.warning
                            description: header.deck && header.deck.isPlaying ? qsTr("Playing")
                                : header.gridReady ? qsTr("Beatgrid ready") : qsTr("Beatgrid unavailable")
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9

                        Rectangle {
                            Layout.preferredWidth: header.dense ? 42 : 56
                            Layout.preferredHeight: Layout.preferredWidth
                            color: UiTheme.surfaceRaised
                            radius: UiTheme.compactRadius
                            clip: true

                            UiIcon {
                                anchors.centerIn: parent
                                visible: artwork.status !== Image.Ready
                                kind: "album"
                                ink: UiTheme.textMuted
                            }
                            Image {
                                id: artwork
                                anchors.fill: parent
                                anchors.margins: 1
                                source: header.deckVisible && header.hasTrack ? header.deck.coverArtUrl : ""
                                sourceSize: Qt.size(104, 104)
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 4

                            Text {
                                objectName: "libraryPlayerTrackTitle"
                                Layout.fillWidth: true
                                text: header.trackTitle
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: UiTheme.textPrimary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: UiTheme.fontDeckTitle
                                font.weight: Font.DemiBold
                                Controls.ToolTip.visible: titleHover.hovered && truncated
                                Controls.ToolTip.text: text
                                HoverHandler { id: titleHover }
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: text.length > 0
                                readonly property string reloadNotice: header.deck ? (header.deck.analysisReloadNotice || "") : ""
                                text: reloadNotice || (header.trackCredits)
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: reloadNotice ? UiTheme.warning : UiTheme.textSecondary
                                font.pixelSize: UiTheme.fontMetadata
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        PrepButton {
                            objectName: "libraryTrackBpm"
                            quiet: true
                            leftPadding: 0
                            Layout.minimumWidth: 52
                            labelSize: header.dense ? 11 : UiTheme.fontValue
                            text: header.hasTrack && header.deck.currentBpm > 0
                                ? Number(header.deck.currentBpm).toFixed(header.dense ? 1 : 2) + " BPM" : "— BPM"
                            enabled: header.hasTrack && (!header.deck.readOnlyExternalTrack || header.gridEditable)
                            onClicked: bpmEditor.open()
                            Accessible.name: qsTr("Edit beatgrid tempo")
                        }
                        PrepButton {
                            objectName: "libraryTrackKey"
                            quiet: true
                            contentItem: Text {
                                text: parent.text
                                color: UiTheme.camelotColor(parent.text)
                                font.pixelSize: parent.sp(parent.labelSize)
                                font.family: UiTheme.uiFontFamily
                                font.weight: Font.DemiBold
                                renderType: Text.QtRendering
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            text: header.hasTrack ? header.deck.trackKey : ""
                            visible: text.length > 0
                            Accessible.name: qsTr("Key history · %1").arg(text)
                            Controls.ToolTip.visible: hovered
                            Controls.ToolTip.text: qsTr("Open key history")
                            onClicked: harmonyMap.open()
                        }
                        Item { Layout.fillWidth: true }
                        PrepButton {
                            objectName: "prepareTime"
                            quiet: true
                            labelSize: 12
                            text: header.timeText
                            Accessible.name: header.remainingTime ? qsTr("Remaining time") : qsTr("Elapsed time")
                            enabled: header.hasTrack
                            onClicked: header.remainingTime = !header.remainingTime
                        }
                    }
                    Item { Layout.fillHeight: true }
                    RowLayout {
                        // Two decks share the height; memory cues stay in the Cues & Loops dialog there.
                        visible: !header.dual
                        Layout.fillWidth: true
                        spacing: UiTheme.space1
                        MemoryAction {
                            glyph: "chevronLeft"
                            enabled: header.memoryCount > 0
                            Accessible.name: qsTr("Previous memory cue")
                            onClicked: header.deck.jumpMemoryCue(-1)
                        }
                        MemoryAction {
                            objectName: "prepareStoreMemory"
                            glyph: "plus"
                            text: qsTr("Memory") + (header.memoryCount ? " · " + header.memoryCount : "")
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            variant: "outline"
                            enabled: header.hasTrack && header.memoryCount < 32
                            Accessible.name: qsTr("Store memory cue")
                            onClicked: header.deck.storeMemoryCue(qsTr("Memory cue"))
                        }
                        MemoryAction {
                            glyph: "chevronRight"
                            enabled: header.memoryCount > 0
                            Accessible.name: qsTr("Next memory cue")
                            onClicked: header.deck.jumpMemoryCue(1)
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: UiTheme.space3
                        HeldDeckButton {
                            objectName: "libraryWorkspaceCue"
                            implicitHeight: header.dense ? 28 : UiTheme.fieldHeight("standard")
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            enabled: header.hasTrack
                            text: qsTr("Cue")
                            variant: "accent"
                            emphasized: down
                            accentColor: UiTheme.cue
                            onDeckPressed: target => target.cueButtonPress()
                            onDeckReleased: target => target.cueButtonRelease()
                        }
                        IconButton {
                            objectName: "libraryWorkspacePlay"
                            density: header.dense ? "compact" : "standard"
                            touchTarget: false
                            glyph: !header.hasTrack ? "load" : header.deck.isPlaying ? "pause" : "play"
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            text: !header.hasTrack && !header.remoteHasTrack(header.deckLetter) ? qsTr("Load")
                                : (header.deck.isPlaying ? qsTr("Pause") : qsTr("Play"))
                            enabled: header.deck && (header.hasTrack || header.remoteHasTrack(header.deckLetter) || (header.browser
                                && (!!header.browser.activeTrackFilePath
                                    || header.browser.isExternalTrack(header.browser.activeTrackId)
                                    || !!header.browser.fileCursorName)))
                            Accessible.name: !header.hasTrack ? qsTr("Load selected track")
                                : (header.deck.isPlaying ? qsTr("Pause") : qsTr("Play"))
                            accentColor: UiTheme.play
                            variant: header.hasTrack ? "accent" : "primary"
                            emphasized: header.hasTrack && header.deck.isPlaying
                            onClicked: header.togglePlayback()
                        }
                    }
                }
            }

            Item {
                objectName: "libraryWaveformSurface"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                implicitHeight: waveformLayout.implicitHeight + 2 * header.panelInset

                Rectangle {
                    anchors.fill: parent
                    z: -1
                    visible: !header.dense
                    color: header.color
                    radius: UiTheme.cardRadius
                    border.color: UiTheme.borderSubtle
                }

                GridLayout {
                    id: waveformLayout
                    anchors.fill: parent
                    anchors.margins: header.panelInset
                    columns: 1
                    rowSpacing: header.dense ? UiTheme.space1 : UiTheme.space2
                    columnSpacing: 0
                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: header.dense ? 24 : 40
                        Layout.preferredHeight: header.stacked ? 56 : 84
                        Layout.row: header.dense && header.primary ? 7 : 0
                        clip: true
                        ScrollingWaveformItem {
                            id: scrollingWaveform
                            objectName: "libraryScrollingWaveform"
                            anchors.fill: parent
                            anchors.margins: 1
                            numberedCues: true
                            engine: header.deckVisible ? header.deck : null
                            pixelsPerPoint: header.waveformZoom
                            playheadPosition: header.playheadPosition
                            backgroundColor: header.color
                            renderStyle: header.renderStyle
                            rasterWorkEnabled: (typeof renderPressurePolicy === "undefined" || !renderPressurePolicy)
                                ? true : renderPressurePolicy.waveformRasterWorkEnabled
                        }
                        UiIcon {
                            anchors.centerIn: parent
                            visible: !header.hasTrack
                            kind: "analysis"
                            ink: UiTheme.textMuted
                            width: UiTheme.space6
                            height: width
                        }
                        FrameAnimation {
                            running: header.waveformMotionActive
                            onTriggered: scrollingWaveform.requestUpdate()
                        }
                        Connections {
                            target: header.deckVisible ? header.deck : null
                            function onProgressChanged() {
                                if (!header.waveformMotionActive)
                                    scrollingWaveform.requestUpdate()
                            }
                            function onPlayingChanged() { scrollingWaveform.requestUpdate() }
                            function onScrubbingChanged() { scrollingWaveform.requestUpdate() }
                        }
                        Rectangle {
                            visible: header.hasTrack
                            x: Math.round(parent.width * header.playheadPosition)
                            width: 2
                            height: parent.height
                            color: UiTheme.playhead
                        }
                        MouseArea {
                            id: waveformScrub
                            objectName: "libraryScrollingWaveformScrub"
                            anchors.fill: parent
                            enabled: header.hasTrack
                            preventStealing: true
                            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                            Accessible.name: qsTr("Drag waveform to change playback position")
                            property real lastX: 0
                            property var grabbedDeck: null

                            onPressed: mouse => {
                                lastX = mouse.x
                                grabbedDeck = header.deck
                                grabbedDeck.pauseForScrub(grabbedDeck.getVisualPositionQml())
                            }
                            onPositionChanged: mouse => {
                                if (!pressed || !grabbedDeck)
                                    return
                                const delta = scrollingWaveform.screenDeltaToSeconds(lastX - mouse.x)
                                lastX = mouse.x
                                grabbedDeck.scratchBySeconds(delta)
                            }
                            function releaseDeck() {
                                if (!grabbedDeck)
                                    return
                                grabbedDeck.resumeAfterScrub()
                                grabbedDeck = null
                            }
                            onReleased: releaseDeck()
                            onCanceled: releaseDeck()
                            onVisibleChanged: if (!visible) releaseDeck()
                            onEnabledChanged: if (!enabled) releaseDeck()
                        }
                        // Mouse wheel and touchpad scrolling zoom the waveform. This is a MouseArea and not a
                        // WheelHandler because a handler only accepts the device types it knows, and some
                        // systems report touchpads as "unknown". It takes no buttons, so dragging is unaffected.
                        MouseArea {
                            id: zoomWheel
                            objectName: "waveformZoomWheel"
                            anchors.fill: parent
                            acceptedButtons: Qt.NoButton
                            property real pending: 0
                            onWheel: wheel => {
                                if (!header.zoomController || (wheel.angleDelta.y === 0 && wheel.pixelDelta.y === 0)) {
                                    wheel.accepted = false
                                    return
                                }
                                // A touchpad reports pixels (40 px per step); a wheel reports 120 per notch.
                                const step = wheel.pixelDelta.y !== 0 ? wheel.pixelDelta.y * 3 : wheel.angleDelta.y
                                // A change of direction starts a new gesture.
                                if (pending * step < 0)
                                    pending = 0
                                pending += step
                                while (Math.abs(pending) >= 120) {
                                    if (pending > 0)
                                        header.zoomController.zoomIn()
                                    else
                                        header.zoomController.zoomOut()
                                    pending -= pending > 0 ? 120 : -120
                                }
                                wheel.accepted = true
                            }
                        }
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.row: header.dense && header.primary ? 6 : 1
                        Layout.preferredHeight: header.dense ? 28 : header.overviewHeight
                        clip: true
                        OverviewWaveformItem {
                            objectName: "libraryOverviewWaveform"
                            anchors.fill: parent
                            anchors.margins: UiTheme.dividerWidth
                            numberedCues: true
                            engine: header.deckVisible ? header.deck : null
                            rectified: true
                            renderStyle: 0 // RGB frequency colours
                        }
                        Rectangle {
                            visible: header.hasTrack
                            width: 2
                            height: parent.height
                            x: header.deck ? Math.max(0, Math.min(parent.width - width,
                                parent.width * header.deck.progress)) : 0
                            color: UiTheme.playhead
                        }
                        Rectangle {
                            visible: header.hasTrack && header.deck.seekPreviewActive
                            width: 2
                            height: parent.height
                            x: header.deck ? Math.max(0, Math.min(parent.width - width,
                                parent.width * header.deck.seekPreviewPosition / Math.max(0.001, header.deck.trackDurationSec))) : 0
                            color: UiTheme.orange
                        }
                        MouseArea {
                            objectName: "libraryWorkspaceSeek"
                            anchors.fill: parent
                            enabled: header.visible && header.hasTrack
                            Accessible.name: qsTr("Playback position")
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            function normalized(mouseX) { return Math.max(0, Math.min(1, mouseX / width)) }
                            onPressed: mouse => { if (header.deck) header.deck.beginSeekPreview(normalized(mouse.x)) }
                            onPositionChanged: mouse => {
                                if (pressed && header.deck)
                                    header.deck.updateSeekPreview(normalized(mouse.x))
                            }
                            onReleased: mouse => {
                                if (!header.deck)
                                    return
                                header.deck.updateSeekPreview(normalized(mouse.x))
                                header.deck.commitSeekPreview()
                            }
                            onCanceled: if (header.deck) header.deck.cancelSeekPreview()
                        }
                    }

                    MouseArea {
                        id: overviewResize
                        objectName: "libraryOverviewResize"
                        visible: !header.dense
                        Layout.row: 2
                        Layout.fillWidth: true
                        Layout.preferredHeight: 7
                        Layout.topMargin: -4
                        Layout.bottomMargin: -3
                        hoverEnabled: true
                        cursorShape: Qt.SplitVCursor
                        Accessible.name: qsTr("Overview waveform height")
                        property real startY
                        property real startHeight

                        onPressed: mouse => {
                            startY = mapToItem(header, 0, mouse.y).y
                            startHeight = header.overviewHeight
                        }
                        onPositionChanged: mouse => {
                            if (pressed)
                                header.overviewHeight = Math.round(Math.max(24, Math.min(104,
                                    startHeight + mapToItem(header, 0, mouse.y).y - startY)))
                        }
                        onReleased: if (header.browser)
                            header.browser.saveWorkspacePanelSetting("libraryOverviewHeight", header.overviewHeight)
                        onDoubleClicked: {
                            header.overviewHeight = 46
                            if (header.browser)
                                header.browser.saveWorkspacePanelSetting("libraryOverviewHeight", header.overviewHeight)
                        }

                        Rectangle {
                            anchors.centerIn: parent
                            width: 26
                            height: 2
                            radius: 1
                            color: overviewResize.containsMouse || overviewResize.pressed ? UiTheme.blue : UiTheme.borderStrong
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.row: header.dense ? (header.primary ? 5 : 2) : 3
                        spacing: 6

                        Item {
                            objectName: "librarySongParts"
                            Layout.fillWidth: true
                            Layout.preferredHeight: 16
                            clip: true

                            Repeater {
                                model: header.songParts
                                delegate: Controls.AbstractButton {
                                    id: part
                                    required property var modelData
                                    readonly property real startSec: Number(modelData.startTime)
                                    readonly property real endSec: Number(modelData.endTime)
                                    readonly property bool current: header.positionSec >= startSec && header.positionSec < endSec
                                    x: header.duration > 0 ? Math.round(startSec * parent.width / header.duration) : 0
                                    width: header.duration > 0
                                        ? Math.max(0, Math.round(endSec * parent.width / header.duration) - x - 1) : 0
                                    height: parent.height
                                    text: String(modelData.label || "")
                                    Accessible.name: text
                                    hoverEnabled: true
                                    activeFocusOnTab: width > 0 && visible
                                    Controls.ToolTip.visible: hovered
                                    Controls.ToolTip.text: {
                                        const evidence = modelData.structureEvidence
                                        if (!evidence) return text
                                        const voice = evidence.vocal ? evidence.vocal.state : ""
                                        return [text, evidence.arrangementFunction,
                                            voice === "Unknown" || voice === text ? "" : voice].filter(value => value).join(" · ")
                                    }
                                    background: Rectangle {
                                        color: part.modelData.colorHex || UiTheme.knobTrack
                                        opacity: part.current || part.hovered ? 1 : 0.65
                                        border.color: part.visualFocus ? UiTheme.focus : "transparent"
                                        Repeater {
                                            model: part.modelData.phraseStarts || []
                                            Rectangle {
                                                required property real modelData
                                                x: header.duration > 0
                                                    ? Math.round((modelData - part.startSec) / header.duration * part.parent.width)
                                                    : 0
                                                width: 1
                                                height: Math.max(2, part.height / 3)
                                                anchors.bottom: parent.bottom
                                                color: UiTheme.playhead
                                            }
                                        }
                                    }
                                    contentItem: Text {
                                        leftPadding: 3
                                        text: part.width < 30 ? part.text.charAt(0) : part.text
                                        textFormat: Text.PlainText
                                        color: "white"
                                        font.pixelSize: 10
                                        font.bold: true
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    onClicked: {
                                        header.deck.beginSeekPreview(Math.max(0, Math.min(1, startSec / header.duration)))
                                        header.deck.commitSeekPreview()
                                    }
                                }
                            }
                        }

                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.row: 4
                        visible: !header.dense
                        spacing: 3
                        Text {
                            id: upcomingSegment
                            property int gridRevision: 0
                            Connections {
                                target: header.deck ? header.deck.trackData : null
                                function onBeatgridChanged() { upcomingSegment.gridRevision++ }
                            }
                            readonly property var timing: {
                                const revision = gridRevision
                                if (!header.visible || header.songParts.length === 0 || !header.gridReady || header.compact || !header.deck.beatDisplayInfo)
                                    return ({})
                                const beatPosition = header.positionSec
                                if (!Number.isFinite(beatPosition))
                                    return ({})
                                return header.deck.beatDisplayInfo()
                            }
                            visible: text.length > 0
                            Layout.maximumWidth: header.width / 4
                            text: timing.nextSegmentLabel && timing.barsToNextSegment > 0
                                ? qsTr("%1 in %n bar(s)", "", timing.barsToNextSegment).arg(timing.nextSegmentLabel) : ""
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: UiTheme.textSecondary
                            font.pixelSize: 11
                        }
                        Item { Layout.fillWidth: true }
                        PrepButton {
                            text: qsTr("Cues & Loops")
                            quiet: true
                            enabled: header.hasTrack
                            onClicked: markersDialog.open()
                        }
                        PrepButton {
                            text: qsTr("Quantize")
                            quiet: true
                            checkable: true
                            enabled: header.hasTrack
                            checked: header.hasTrack && header.deck.quantizeEnabled
                            onClicked: header.deck.quantizeEnabled = checked
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.row: header.dense && !header.primary ? 5 : header.dense ? 3 : 5
                        visible: header.preparationPage === 0
                        spacing: 4

                        Repeater {
                            objectName: "libraryHotCuePads"
                            model: 8
                            HeldDeckButton {
                                id: cuePad
                                required property int index
                                objectName: "libraryHotCuePad" + index
                                readonly property string slotLetter: "ABCDEFGH".charAt(index)
                                readonly property var hotCue: header.hasTrack ? header.deck.hotCues[index] : null
                                readonly property var loopCue: header.hasTrack ? header.deck.savedLoops[index] : null
                                readonly property var marker: loopCue && loopCue.set ? loopCue : hotCue
                                readonly property bool populated: !!marker && !!marker.set
                                readonly property bool isLoop: !!loopCue && !!loopCue.set
                                readonly property string timeLabel: populated && header.browser
                                    ? header.browser.formatPreviewTime(isLoop ? marker.inSec : marker.positionSec) : ""
                                readonly property string cueLabel: populated
                                    ? marker.label || (isLoop ? qsTr("Loop") + " " + timeLabel : timeLabel) : "+"
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                Layout.minimumWidth: 0
                                Layout.preferredHeight: 30
                                enabled: header.hasTrack
                                text: cueLabel
                                accentColor: populated && marker.color ? marker.color : UiTheme.cue
                                Accessible.name: populated ? qsTr("Hot Cue %1, %2").arg(slotLetter).arg(cueLabel)
                                    : qsTr("Set hot cue %1").arg(slotLetter)
                                Controls.ToolTip.visible: hovered && header.hasTrack
                                Controls.ToolTip.delay: 450
                                Controls.ToolTip.text: populated && marker.label ? marker.label + " · " + timeLabel : Accessible.name
                                onDeckPressed: target => target.pressHotCuePad(index)
                                onDeckReleased: target => target.releaseHotCuePad(index)

                                background: Rectangle {
                                    radius: UiTheme.compactRadius
                                    color: cuePad.down ? UiTheme.controlPressed
                                        : cuePad.hovered ? UiTheme.controlHover
                                        : cuePad.populated ? Qt.tint(UiTheme.surfaceRaised,
                                            Qt.rgba(cuePad.accentColor.r, cuePad.accentColor.g, cuePad.accentColor.b, 0.13))
                                        : UiTheme.surfaceInset
                                    border.width: cuePad.visualFocus || cuePad.down ? 1 : 0
                                    border.color: cuePad.visualFocus ? UiTheme.focus : cuePad.accentColor

                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.leftMargin: 1
                                        visible: cuePad.populated
                                        width: 3
                                        height: parent.height - 10
                                        radius: 1
                                        color: cuePad.accentColor
                                    }
                                }
                                contentItem: RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: UiTheme.space4
                                    anchors.rightMargin: UiTheme.space4
                                    spacing: 3
                                    Text {
                                        text: cuePad.slotLetter
                                        color: cuePad.populated ? cuePad.accentColor : UiTheme.textMuted
                                        font.pixelSize: UiTheme.fontMetadata
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: cuePad.populated ? cuePad.cueLabel : ""
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        horizontalAlignment: Text.AlignHCenter
                                        color: UiTheme.textPrimary
                                        font.pixelSize: UiTheme.fontMetadata
                                    }
                                    UiIcon {
                                        visible: !cuePad.populated && cuePad.hovered
                                        kind: "plus"
                                        ink: UiTheme.textPrimary
                                        Layout.preferredWidth: UiTheme.iconSmall
                                        Layout.preferredHeight: UiTheme.iconSmall
                                    }
                                    Text {
                                        visible: cuePad.populated && cuePad.width >= 112 && !cuePad.isLoop && cuePad.cueLabel !== cuePad.timeLabel
                                        text: cuePad.timeLabel
                                        color: UiTheme.textMuted
                                        font.family: UiTheme.numericFontFamily
                                        font.pixelSize: 10
                                    }
                                }
                                TapHandler {
                                    acceptedButtons: Qt.RightButton
                                    enabled: cuePad.populated
                                    onTapped: {
                                        cueMenu.targetDeck = header.deck
                                        cueMenu.trackPath = header.deck.trackFilePath
                                        cueMenu.slotIndex = cuePad.index
                                        cueMenu.marker = cuePad.marker
                                        cueMenu.popup()
                                    }
                                }
                            }
                        }
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        Layout.row: header.dense ? (header.primary ? 3 : 5) : 6
                        visible: header.preparationPage === 1
                        columns: 10
                        columnSpacing: 3
                        rowSpacing: 3

                        ToolButton {
                            text: qsTr("−%1 Beats").arg(header.hasTrack ? header.deck.beatJumpBeats : 4)
                            enabled: header.gridReady
                            onClicked: header.deck.beatJump(-header.deck.beatJumpBeats)
                        }
                        ComboBox {
                            id: jumpSize
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            density: "compact"
                            implicitHeight: 30
                            font.pixelSize: UiTheme.fontBody
                            model: [0.5, 1, 2, 4, 8, 16, 32, 64]
                            currentIndex: model.indexOf(header.hasTrack ? header.deck.beatJumpBeats : 4)
                            enabled: header.gridReady
                            Accessible.name: qsTr("Beat jump length in beats")
                            onActivated: index => header.deck.setBeatJumpBeats(model[index])
                        }
                        ToolButton {
                            text: qsTr("+%1 Beats").arg(header.hasTrack ? header.deck.beatJumpBeats : 4)
                            enabled: header.gridReady
                            onClicked: header.deck.beatJump(header.deck.beatJumpBeats)
                        }
                        ToolButton { text: qsTr("Loop In"); enabled: header.hasTrack; onClicked: header.deck.setLoopIn() }
                        ToolButton { text: qsTr("Loop Out"); enabled: header.hasTrack && header.deck.loopInSet; onClicked: header.deck.setLoopOut() }
                        ComboBox {
                            objectName: "prepareLoopLength"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            density: "compact"
                            implicitHeight: 30
                            font.pixelSize: UiTheme.fontBody
                            readonly property var lengths: [0.25, 0.5, 1, 2, 4, 8, 16, 32, 64]
                            model: lengths.map(n => qsTr("%1 Beats").arg(n))
                            currentIndex: lengths.indexOf(header.loopBeats)
                            Accessible.name: qsTr("Auto loop length")
                            onActivated: index => header.loopBeats = lengths[index]
                        }
                        ToolButton {
                            objectName: "prepareBeatLoop"
                            text: qsTr("Loop %1").arg(header.loopBeats)
                            enabled: header.gridReady
                            emphasized: header.hasTrack && header.deck.loopActive
                                && Math.abs(header.deck.loopLengthBeats - header.loopBeats) < 0.01
                            onClicked: header.deck.setBeatLoop(header.loopBeats)
                        }
                        ToolButton { text: qsTr("Loop ÷2"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.halveLoopLength() }
                        ToolButton { text: qsTr("Loop ×2"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.doubleLoopLength() }
                        ToolButton { text: qsTr("Loop off"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.deactivateLoop() }
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        Layout.row: header.dense ? (header.primary ? 3 : 5) : 7
                        visible: header.preparationPage === 2
                        columns: 9
                        columnSpacing: 3
                        rowSpacing: 3

                        ToolButton {
                            text: qsTr("Edit BPM")
                            enabled: header.hasTrack && (!header.deck.readOnlyExternalTrack || header.gridEditable)
                            onClicked: bpmEditor.open()
                        }
                        ToolButton {
                            text: qsTr("Downbeat")
                            Accessible.name: qsTr("Set downbeat")
                            enabled: header.gridEditable
                            onClicked: header.deck.setDownbeatAtCurrentPosition()
                        }
                        ToolButton { text: "−10 ms"; enabled: header.gridEditable; onClicked: header.deck.nudgeBeatgridMs(-10) }
                        ToolButton { text: "−1 ms"; enabled: header.gridEditable; onClicked: header.deck.nudgeBeatgridMs(-1) }
                        ToolButton { text: "+1 ms"; enabled: header.gridEditable; onClicked: header.deck.nudgeBeatgridMs(1) }
                        ToolButton { text: "+10 ms"; enabled: header.gridEditable; onClicked: header.deck.nudgeBeatgridMs(10) }
                        ToolButton { text: "÷2 BPM"; enabled: header.gridEditable; onClicked: header.deck.halveBpm() }
                        ToolButton { text: "×2 BPM"; enabled: header.gridEditable; onClicked: header.deck.doubleBpm() }
                        ToolButton {
                            objectName: "libraryGridLock"
                            enabled: header.gridReady && !header.deck.readOnlyExternalTrack
                            emphasized: header.hasTrack && header.deck.beatgridLocked
                            text: emphasized ? qsTr("Grid locked") : qsTr("Lock grid")
                            onClicked: header.deck.beatgridLocked = !header.deck.beatgridLocked
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.row: header.dense ? (header.primary ? 4 : 6) : 8
                        visible: header.preparationPage === 2 && text.length > 0
                        text: !header.hasTrack ? "" : header.deck.usbEditStatus
                            || (header.deck.readOnlyExternalTrack ? header.deck.externalGridEditMessage : "")
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: UiTheme.textSecondary
                        font.pixelSize: 10
                    }
                }
            }

                Rectangle {
                    visible: header.dense
                    Layout.fillHeight: true
                    Layout.preferredWidth: header.width >= 1000 ? 172 : 142
                    color: UiTheme.surface
                    border.color: UiTheme.borderSubtle

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: header.panelInset
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            Text {
                                Layout.fillWidth: true
                                text: header.hasTrack && header.deck.currentBpm > 0
                                    ? Number(header.deck.currentBpm).toFixed(2) + " BPM" : "— BPM"
                                color: UiTheme.textPrimary
                                font.family: UiTheme.numericFontFamily
                                font.pixelSize: UiTheme.fontValue
                                font.weight: Font.DemiBold
                            }
                            Text {
                                text: header.hasTrack ? Number(header.deck.tempoPercent).toFixed(1) + "%" : ""
                                color: UiTheme.textSecondary
                                font.family: UiTheme.numericFontFamily
                                font.pixelSize: 10
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            ToolButton {
                                objectName: "libraryDeckSync"
                                text: header.hasTrack && header.deck.syncMaster ? qsTr("Lead") : qsTr("Sync")
                                enabled: header.gridReady
                                emphasized: header.hasTrack && header.deck.syncEnabled
                                onClicked: header.deck.syncEnabled = !header.deck.syncEnabled
                            }
                            ToolButton {
                                text: qsTr("Keylock")
                                enabled: header.hasTrack
                                emphasized: header.hasTrack && header.deck.keylock
                                onClicked: header.deck.keylock = !header.deck.keylock
                            }
                            ToolButton {
                                text: qsTr("PFL")
                                Accessible.name: qsTr("Headphone cue")
                                emphasized: !!header.deck && header.deck.cueEnabled
                                enabled: !!header.deck
                                onClicked: header.deck.cueEnabled = !header.deck.cueEnabled
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            ToolButton {
                                objectName: "libraryDeckQuantize"
                                text: qsTr("Quantize")
                                enabled: header.hasTrack
                                emphasized: header.hasTrack && header.deck.quantizeEnabled
                                onClicked: header.deck.quantizeEnabled = !header.deck.quantizeEnabled
                            }
                            ToolButton {
                                text: qsTr("Tools")
                                onClicked: deckTools.open()
                                UiMenu {
                                    id: deckTools
                                    MenuEntry {
                                        text: qsTr("Cues & Loops")
                                        enabled: header.hasTrack
                                        onTriggered: markersDialog.open()
                                    }
                                    MenuEntry {
                                        text: qsTr("Tempo and channel level…")
                                        enabled: header.hasTrack
                                        onTriggered: deckAdjustments.open()
                                    }
                                    MenuEntry {
                                        text: qsTr("Eject track")
                                        enabled: header.hasTrack && !header.deck.isPlaying
                                        onTriggered: header.deck.ejectTrack()
                                    }
                                }
                            }
                        }
                        Item { Layout.fillHeight: true }
                        SegmentedGroup {
                            Layout.fillWidth: true
                            bordered: false
                            PreparationTab {
                                page: 0
                                text: qsTr("Cues")
                                Accessible.name: qsTr("Hot Cues")
                            }
                            PreparationTab {
                                page: 1
                                text: qsTr("Loop")
                                Accessible.name: qsTr("Loop & Jump")
                            }
                            PreparationTab {
                                page: 2
                                text: qsTr("Grid")
                                Accessible.name: qsTr("Beatgrid")
                            }
                        }
                    }
                }
        }
    }

    Controls.Popup {
        id: deckAdjustments
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: 300
        modal: true
        focus: true
        background: PopupFrame {}
        contentItem: ColumnLayout {
            Controls.Label { text: qsTr("Deck %1 · Tempo and channel").arg(header.deckLetter) }
            Controls.Label { text: qsTr("Tempo range") }
            ComboBox {
                id: tempoRange
                Layout.fillWidth: true
                Accessible.name: qsTr("Tempo range")
                readonly property var ranges: [6, 8, 10, 16, 20, 32, 100]
                model: ranges.map(value => value === 100 ? qsTr("Wide") : "±" + value + "%")
                currentIndex: header.deck ? ranges.indexOf(header.deck.tempoRangePercent) : -1
                onActivated: index => header.deck.tempoRangePercent = ranges[index]
            }
            Controls.Label {
                text: qsTr("Pitch: %1%").arg(header.deck ? Number(header.deck.tempoPercent).toFixed(2) : "0.00")
            }
            Slider {
                Layout.fillWidth: true
                Accessible.name: qsTr("Pitch adjustment")
                from: header.deck ? -header.deck.tempoRangePercent : -8
                to: -from
                value: header.deck ? header.deck.tempoPercent : 0
                stepSize: 0.1
                onMoved: if (header.deck) header.deck.tempoPercent = value
            }
            Controls.Label { text: qsTr("Channel fader") }
            Slider {
                Layout.fillWidth: true
                Accessible.name: qsTr("Channel fader")
                from: 0
                to: 1
                enabled: typeof mixerControl !== "undefined" && !!mixerControl && !!header.deck
                value: header.deck ? header.deck.volume : 0
                onMoved: if (enabled) mixerControl.setChannelFader(header.deckLetter, value)
            }
        }
    }

    UiDialog {
        id: markersDialog
        objectName: "libraryMarkersDialog"
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(540, header.width - 24)
        height: Math.min(500, parent ? parent.height - 24 : 500)
        modal: true
        title: qsTr("Cues & Loops")
        standardButtons: Controls.Dialog.Close

        contentItem: Controls.ScrollView {
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: markersDialog.availableWidth - UiTheme.space5
                spacing: UiTheme.space4

                RowLayout {
                    Controls.Label {
                        Layout.fillWidth: true
                        text: qsTr("Memory Cues")
                        font.bold: true
                    }
                    PrepButton {
                        text: qsTr("Save position")
                        enabled: header.hasTrack && header.deck.memoryCues.length < 32
                        onClicked: header.deck.storeMemoryCue(qsTr("Memory cue"))
                    }
                }
                Controls.Label {
                    visible: header.hasTrack && header.deck.memoryCues.length === 0
                    text: qsTr("No memory cues yet.")
                }
                Repeater {
                    model: markersDialog.visible && header.hasTrack ? header.deck.memoryCues : []
                    RowLayout {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true

                        PrepButton {
                            text: header.browser.formatPreviewTime(modelData.positionSec)
                            Accessible.name: qsTr("Jump to memory cue at %1").arg(text)
                            onClicked: header.deck.recallMemoryCue(index)
                        }
                        TextInputField {
                            id: memoryCueName
                            Layout.fillWidth: true
                            text: modelData.label || ""
                            maximumLength: 128
                            Accessible.name: qsTr("Memory cue name")
                            onAccepted: header.deck.renameMemoryCue(index, text)
                        }
                        PrepButton {
                            text: qsTr("Save")
                            enabled: memoryCueName.text !== (modelData.label || "")
                            onClicked: header.deck.renameMemoryCue(index, memoryCueName.text)
                        }
                        PrepButton {
                            text: qsTr("Delete")
                            onClicked: header.deck.deleteMemoryCue(index)
                        }
                    }
                }

                Controls.Label {
                    text: qsTr("Saved loops")
                    font.bold: true
                    topPadding: UiTheme.space4
                }
                Controls.Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Save a running loop to a free hot cue pad. Enable auto loop to start it automatically on playback.")
                }
                Repeater {
                    model: markersDialog.visible && header.hasTrack ? header.deck.savedLoops : []
                    RowLayout {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        visible: modelData.set

                        PrepButton {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: qsTr("%1 · %2").arg("ABCDEFGH".charAt(index))
                                .arg(modelData.label || header.browser.formatPreviewTime(modelData.inSec))
                            Accessible.name: qsTr("Jump to loop %1").arg(text)
                            onClicked: header.deck.triggerSavedLoop(index)
                        }
                        UiCheckBox {
                            text: qsTr("Auto-Loop")
                            Accessible.name: qsTr("Auto loop for pad %1").arg("ABCDEFGH".charAt(index))
                            checked: modelData.armed === true
                            onClicked: header.deck.setSavedLoopArmed(index, checked)
                        }
                    }
                }
            }
        }
    }

    Controls.Popup {
        id: harmonyMap
        objectName: "libraryHarmonyMap"
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(440, parent ? parent.width - 24 : 440)
        padding: UiTheme.space6
        modal: true
        focus: true
        background: PopupFrame { radius: UiTheme.dialogRadius }

        readonly property var evidence: visible && header.hasTrack
            ? (header.deck.trackData?.keyEvidence || ({})) : ({})
        readonly property var regions: evidence.regions || []
        readonly property int regionCount: regions.length
        function keyName(key) {
            if (!key || key.root === undefined) return "—"
            const names = ["C", "D♭", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"]
            return names[key.root] + (key.minor ? "m" : "")
        }
        contentItem: ColumnLayout {
            spacing: UiTheme.space3
            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    color: UiTheme.textPrimary
                    font.pixelSize: UiTheme.fontDeckTitle
                    font.weight: Font.DemiBold
                    text: qsTr("Key history")
                }
                UiBadge { text: header.hasTrack ? header.deck.trackKey : "—"; ink: UiTheme.camelotColor(text) }
                PrepButton {
                    text: "×"
                    quiet: true
                    Accessible.name: qsTr("Close")
                    onClicked: harmonyMap.close()
                }
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: UiTheme.textSecondary
                font.pixelSize: UiTheme.fontBody
                text: !harmonyMap.evidence.source
                    ? qsTr("Re-analyze with the Electronic profile to get key history.")
                    : qsTr("Overall · %1    Alternative · %2").arg(harmonyMap.keyName(harmonyMap.evidence.winner))
                        .arg(harmonyMap.keyName(harmonyMap.evidence.alternative))
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 18
                radius: UiTheme.controlRadius
                color: UiTheme.surfaceInset
                clip: true
                visible: harmonyMap.regions.length > 0
                Canvas {
                    anchors.fill: parent
                    readonly property var spans: harmonyMap.regions
                    readonly property real duration: header.duration
                    readonly property color ink: header.deckAccent
                    onSpansChanged: requestPaint()
                    onDurationChanged: requestPaint()
                    onInkChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.clearRect(0, 0, width, height)
                        if (duration <= 0) return
                        ctx.fillStyle = ink
                        for (const span of spans) {
                            const x = width * span.start / duration
                            ctx.fillRect(x, 0, Math.max(1, width * span.end / duration - x - 1), height)
                        }
                    }
                }
                Rectangle {
                    width: 2
                    height: parent.height
                    color: UiTheme.playhead
                    x: header.duration > 0 ? header.positionSec * parent.width / header.duration : 0
                }
            }
            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(224, contentHeight)
                clip: true
                model: harmonyMap.regions
                Controls.ScrollBar.vertical: Controls.ScrollBar {}
                delegate: Rectangle {
                    required property var modelData
                    id: keyRegion
                    readonly property bool active: header.positionSec >= modelData.start && header.positionSec < modelData.end
                    width: ListView.view.width
                    height: 32
                    radius: UiTheme.controlRadius
                    color: active ? UiTheme.surfaceRaised : "transparent"
                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 5
                        Text {
                            Layout.fillWidth: true
                            color: UiTheme.textSecondary
                            font.family: UiTheme.numericFontFamily
                            text: header.browser ? header.browser.formatPreviewTime(modelData.start)
                                + " – " + header.browser.formatPreviewTime(modelData.end) : ""
                        }
                        Text {
                            Layout.preferredWidth: 54
                            color: keyRegion.active ? header.deckAccent : UiTheme.textPrimary
                            font.bold: true
                            text: harmonyMap.keyName(modelData)
                        }
                        Text {
                            Layout.preferredWidth: 96
                            color: UiTheme.textSecondary
                            text: qsTr("Alt. %1").arg(harmonyMap.keyName(modelData.alternative))
                        }
                    }
                }
            }
            Text {
                Layout.fillWidth: true
                visible: !!harmonyMap.evidence.source
                color: UiTheme.textSecondary
                font.pixelSize: UiTheme.fontMetadata
                wrapMode: Text.WordWrap
                text: (harmonyMap.evidence.stemSource ? qsTr("Mix + Stems") : qsTr("Mix"))
                    + " · " + (harmonyMap.regions.length ? qsTr("Gaps mark uncertain sections.")
                        : qsTr("No stable key sections detected."))
            }
        }
    }

    Controls.Popup {
        id: bpmEditor
        objectName: "libraryBpmEditor"
        property var targetDeck: null
        property string trackPath: ""

        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(340, header.width - 24)
        padding: UiTheme.space6
        modal: true
        focus: true

        background: PopupFrame { radius: UiTheme.dialogRadius }

        function apply() {
            if (!bpmField.acceptableInput || !targetDeck || targetDeck !== header.deck
                    || !header.hasTrack || targetDeck.trackFilePath !== trackPath
                    || (targetDeck.readOnlyExternalTrack && !header.gridEditable))
                return
            const bpm = Number.fromLocaleString(Qt.locale(), bpmField.text)
            targetDeck.setManualBpm(bpm)
            close()
        }

        onOpened: {
            targetDeck = header.deck
            trackPath = targetDeck.trackFilePath
            bpmField.text = header.gridReady ? Number(targetDeck.trackData.bpm).toLocaleString(Qt.locale(), "f", 2) : ""
            bpmField.forceActiveFocus()
            bpmField.selectAll()
        }

        contentItem: ColumnLayout {
            spacing: UiTheme.space5
            Text {
                text: qsTr("Beatgrid tempo")
                font.pixelSize: UiTheme.fontHeading
                font.weight: Font.DemiBold
                color: UiTheme.textPrimary
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Adjusts the tempo. Dynamic grids keep their tempo changes.")
                color: UiTheme.textSecondary
                wrapMode: Text.WordWrap
                font.pixelSize: UiTheme.fontBody
            }
            TextInputField {
                id: bpmField
                objectName: "libraryBpmField"
                Layout.fillWidth: true
                placeholderText: qsTr("20–300 BPM")
                Accessible.name: qsTr("BPM")
                invalid: text.length > 0 && !acceptableInput
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                validator: DoubleValidator {
                    bottom: 20
                    top: 300
                    decimals: 2
                    notation: DoubleValidator.StandardNotation
                }
                onAccepted: bpmEditor.apply()
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button { variant: "outline"; text: qsTr("Cancel"); onClicked: bpmEditor.close() }
                Button {
                    variant: "primary"
                    text: qsTr("Apply")
                    enabled: bpmField.acceptableInput
                    onClicked: bpmEditor.apply()
                }
            }
        }
    }

    UiMenu {
        id: cueMenu
        property var targetDeck: null
        property var marker: null
        property string trackPath: ""
        property int slotIndex: -1
        MenuEntry {
            text: qsTr("Rename and recolor…")
            onTriggered: {
                cueEditor.targetDeck = cueMenu.targetDeck
                cueEditor.trackPath = cueMenu.trackPath
                cueEditor.slotIndex = cueMenu.slotIndex
                cueName.text = cueMenu.marker.label || ""
                cueColor.text = cueMenu.marker.color || String(header.deckAccent)
                cueEditor.open()
            }
        }
        MenuEntry {
            destructive: true
            text: qsTr("Clear cue pad")
            onTriggered: {
                if (cueMenu.targetDeck && cueMenu.targetDeck.trackFilePath === cueMenu.trackPath)
                    cueMenu.targetDeck.clearCuePad(cueMenu.slotIndex)
            }
        }

        UiDialog {
            id: cueEditor
            property var targetDeck: null
            property string trackPath: ""
            property int slotIndex: -1
            parent: Controls.Overlay.overlay
            anchors.centerIn: parent
            modal: true
            width: Math.min(360, header.width - 24)
            title: qsTr("Cue-Pad %1").arg("ABCDEFGH".charAt(slotIndex))
            standardButtons: Controls.Dialog.Ok | Controls.Dialog.Cancel
            onOpened: cueName.forceActiveFocus()
            onAccepted: {
                if (targetDeck && targetDeck.trackFilePath === trackPath && cueColor.acceptableInput)
                    targetDeck.editCuePad(slotIndex, cueName.text, cueColor.text)
            }
            contentItem: ColumnLayout {
                Controls.Label { text: qsTr("Name") }
                TextInputField { id: cueName; Layout.fillWidth: true; maximumLength: 80; Accessible.name: qsTr("Cue name") }
                Controls.Label { text: qsTr("Color") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: UiTheme.space2
                    Repeater {
                        model: ["#ef4444", "#f97316", "#facc15", "#4ade80", "#2dd4bf", "#60a5fa", "#a78bfa", "#f472b6"]
                        Controls.AbstractButton {
                            id: swatch
                            required property string modelData
                            Layout.fillWidth: true
                            implicitHeight: UiTheme.controlHeightSmall
                            Accessible.name: qsTr("Color %1").arg(modelData)
                            checked: cueColor.text.toLowerCase() === modelData
                            background: Rectangle {
                                color: swatch.modelData
                                radius: UiTheme.compactRadius
                                border.width: swatch.visualFocus || swatch.hovered ? 2 : 0
                                border.color: UiTheme.textPrimary
                            }
                            contentItem: UiIcon { visible: swatch.checked; kind: "check"; ink: UiTheme.background }
                            onClicked: cueColor.text = modelData
                        }
                    }
                }
                TextInputField {
                    id: cueColor
                    invalid: !acceptableInput
                    placeholderText: "#RRGGBB"
                    Layout.fillWidth: true
                    Accessible.name: qsTr("Cue color in hex")
                    validator: RegularExpressionValidator { regularExpression: /^#[0-9a-fA-F]{6}$/ }
                    onAcceptableInputChanged: {
                        const ok = cueEditor.standardButton(Controls.Dialog.Ok)
                        if (ok) ok.enabled = acceptableInput
                    }
                }
            }
        }
    }

    DropArea {
        id: trackDrop
        objectName: "libraryTrackDrop"
        x: headerLayout.x + deckLayout.x
        y: headerLayout.y + deckLayout.y
        width: deckLayout.width
        height: deckLayout.height
        enabled: header.deckVisible && !!header.deck && !!header.browser
        onEntered: drag => {
            if (!drag.hasUrls && drag.formats.indexOf("application/x-brockdj-track-id") < 0
                    && drag.formats.indexOf("application/x-brockdj-track-path") < 0)
                drag.accepted = false
        }
        onDropped: drop => {
            const pathFormat = "application/x-brockdj-track-path"
            const idFormat = "application/x-brockdj-track-id"
            let path = drop.formats.indexOf(pathFormat) >= 0 ? drop.getDataAsString(pathFormat) : ""
            const trackId = drop.formats.indexOf(idFormat) >= 0 ? drop.getDataAsString(idFormat) : ""
            if (!path && drop.hasUrls && drop.urls.length === 1)
                path = header.deck.localPathForDrop(drop.urls[0])
            if (path || header.browser.isExternalTrack(trackId)) {
                header.browser.loadWorkspaceTrack(path || "", trackId || "", header.deckLetter)
                drop.accept(Qt.CopyAction)
            }
        }
    }

    Rectangle {
        anchors.fill: trackDrop
        visible: trackDrop.containsDrag
        color: "transparent"
        border.color: UiTheme.playhead
        border.width: 2
    }
}
