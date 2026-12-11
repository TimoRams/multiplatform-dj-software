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
    property bool expanded: false
    property bool sourceOpen: false
    property int dualDeckHeight: 154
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
    onTrackPathChanged: markersDialog.close()
    readonly property var secondDeck: typeof deckB !== "undefined" ? deckB : null
    readonly property real playheadPosition: settingsManager ? settingsManager.waveformPlayheadPosition : 0.5
    readonly property bool waveformMotionActive: deckVisible && !!deck
        && (deck.isPlaying || deck.scratchVisualActive)
        && (typeof renderPressurePolicy === "undefined" || !renderPressurePolicy
            || renderPressurePolicy.tier !== "suspended")
    readonly property int renderStyle: settingsManager ? settingsManager.waveformRenderStyle : 0
    readonly property string trackTitle: hasTrack
        ? deck.trackTitle || deck.trackFilePath.split("/").pop() : qsTr("Track hierher ziehen")
    readonly property string trackCredits: hasTrack
        ? [deck.trackArtist, deck.trackAlbum].filter(value => !!value).join(" · ") : ""
    readonly property real duration: hasTrack ? deck.trackDurationSec : 0
    readonly property bool compact: width < 720
    readonly property bool stacked: !dual && width < 480
    readonly property int panelGap: dual ? UiTheme.space2 : UiTheme.space4
    readonly property int panelInset: dual ? UiTheme.space2 : UiTheme.space4
    readonly property real positionSec: hasTrack ? duration * deck.progress : 0
    readonly property var songParts: hasTrack ? (deck.currentSegments || []) : []
    readonly property bool gridReady: hasTrack && deck.trackData && deck.trackData.isBpmAnalyzed
    readonly property bool gridEditable: gridReady && (!deck.readOnlyExternalTrack || deck.externalGridShiftAllowed)
    property int preparationPage: 0
    property bool remainingTime: false
    property int overviewHeight: 46

    Component.onCompleted: {
        if (settingsManager)
            overviewHeight = Math.max(24, Math.min(104,
                Number(settingsManager.getUiState("libraryOverviewHeight", "46")) || 46))
    }
    implicitHeight: (dual && !expanded ? dualDeckHeight
        + (primary ? workspaceBar.implicitHeight + headerLayout.spacing : 0)
        : headerLayout.implicitHeight) + (dual && !primary ? 0 : 12)
    color: UiTheme.background

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: UiTheme.borderSubtle
    }

    function togglePlayback() {
        if (hasTrack)
            deck.togglePlay()
        else if (browser)
            browser.loadWorkspaceTrack(browser.getCursorFilePath(), browser.getCursorTrackId(), deckLetter)
    }

    Shortcut {
        sequence: StandardKey.Find
        enabled: header.visible && header.primary && !!header.browser
        onActivated: header.browser.setFocusedPanel("search")
    }

    component PrepButton: Button {
        id: prepControl
        property bool quiet: false
        touchTarget: header.compact && !!hostWindow && hostWindow.allInOneMode
        labelSize: 11
        implicitHeight: touchTarget ? 36 : 28
        density: "compact"
        variant: quiet ? "ghost" : "outline"
        showActiveMarker: emphasized
    }

    component ToolButton: PrepButton {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Controls.ToolTip.visible: hovered && contentItem.truncated
        Controls.ToolTip.text: text
    }

    component PreparationTab: PrepButton {
        required property int page
        objectName: "libraryPreparationTab" + page
        Layout.fillWidth: header.dual
        Layout.minimumWidth: header.dual ? 0 : implicitWidth
        Layout.preferredWidth: header.dual ? 1 : implicitWidth
        implicitHeight: header.dual ? UiTheme.controlHeightSmall : (touchTarget ? 36 : 28)
        leftPadding: header.dual ? UiTheme.space1 : UiTheme.space4
        rightPadding: leftPadding
        quiet: true
        emphasized: header.preparationPage === page
        accentColor: header.deckAccent
        onClicked: header.preparationPage = page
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

    NavigationTile {
        objectName: "libraryWorkspaceSourceButton"
        visible: header.primary
        z: 2
        width: UiTheme.sourceTileSide
        height: width
        text: qsTr("Source")
        iconKind: header.browser && header.browser.workspacePhysicalSourceId ? "usb" : "computer"
        checked: header.sourceOpen
        Accessible.name: qsTr("Choose music source")
        onClicked: header.sourceRequested()
    }

    ColumnLayout {
        id: headerLayout
        anchors.fill: parent
        anchors.leftMargin: UiTheme.space4
        anchors.rightMargin: UiTheme.space4
        anchors.topMargin: 0
        anchors.bottomMargin: header.primary ? UiTheme.space3 : 0
        spacing: header.panelGap

        RowLayout {
            id: workspaceBar
            visible: header.primary
            Layout.fillWidth: true
            Layout.minimumHeight: UiTheme.sourceTileSide
            Layout.preferredHeight: UiTheme.sourceTileSide
            spacing: UiTheme.space3

            Item { Layout.preferredWidth: UiTheme.sourceTileSide - UiTheme.space3 }
            UiIcon {
                kind: "library"
                ink: UiTheme.productAccent
                Layout.preferredWidth: 17
                Layout.preferredHeight: 17
            }
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: header.sourceOpen ? qsTr("Sources") : qsTr("Prepare")
                elide: Text.ElideRight
                color: UiTheme.textPrimary
                font.family: UiTheme.uiFontFamily
                font.pixelSize: UiTheme.fontHeading
                font.weight: Font.DemiBold
            }
            SegmentedGroup {
                visible: !header.sourceOpen
                PrepButton {
                    text: qsTr("Single")
                    quiet: true
                    emphasized: !header.dual && !header.expanded
                    onClicked: header.deckLayoutRequested(false)
                }
                PrepButton {
                    text: qsTr("Dual")
                    quiet: true
                    emphasized: header.dual && !header.expanded
                    onClicked: header.deckLayoutRequested(true)
                }
                PrepButton {
                    text: header.expanded ? qsTr("Restore decks") : qsTr("Expand")
                    quiet: true
                    emphasized: header.expanded
                    onClicked: header.expandRequested()
                }
            }
            SegmentedGroup {
                visible: header.deckVisible && !!header.zoomController
                IconButton {
                    objectName: "libraryWaveformZoomOut"
                    glyph: "minus"
                    variant: "ghost"
                    Accessible.name: qsTr("Wellenform verkleinern")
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
                    Accessible.name: qsTr("Wellenform-Zoom %1").arg(text)
                }
                IconButton {
                    objectName: "libraryWaveformZoomIn"
                    glyph: "plus"
                    variant: "ghost"
                    Accessible.name: qsTr("Wellenform vergrößern")
                    Controls.ToolTip.visible: hovered
                    Controls.ToolTip.text: Accessible.name
                    onClicked: header.zoomController.zoomIn()
                }
            }
            PrepButton {
                visible: header.expanded && !header.sourceOpen
                text: header.hasTrack && header.deck.isPlaying ? qsTr("Pause A") : qsTr("Play A")
                enabled: header.hasTrack
                onClicked: header.togglePlayback()
            }
            PrepButton {
                visible: header.expanded && header.dual && !header.sourceOpen
                text: header.secondDeck && header.secondDeck.isPlaying ? qsTr("Pause B") : qsTr("Play B")
                enabled: !!header.secondDeck && header.secondDeck.hasTrack
                onClicked: header.secondDeck.togglePlay()
            }
            PrepButton {
                objectName: "libraryAutoPlayButton"
                visible: !!header.autoPlayController
                text: qsTr("Auto Play")
                emphasized: !!header.autoPlayController && header.autoPlayController.enabled
                Controls.ToolTip.visible: hovered && !!header.autoPlayController
                Controls.ToolTip.text: header.autoPlayController ? header.autoPlayController.statusText : ""
                onClicked: header.autoPlayRequested()
            }
            PrepButton {
                id: libraryActions
                text: qsTr("Sammlung")
                onClicked: collectionMenu.open()

                Controls.Menu {
                    id: collectionMenu
                    y: libraryActions.height
                    Controls.MenuItem {
                        text: qsTr("Neue Playlist…")
                        enabled: header.browser && header.browser.workspaceCanImport
                        onTriggered: header.browser.openCreatePlaylist("", "")
                    }
                    Controls.MenuSeparator {}
                    Controls.MenuItem {
                        text: qsTr("Quellenbaum")
                        checkable: true
                        checked: header.browser && header.browser.workspaceTreeVisible
                        onTriggered: {
                            header.browser.workspaceTreeVisible = checked
                            header.browser.saveWorkspacePanelSetting("libraryTreeVisible", checked)
                        }
                    }
                    Controls.MenuItem {
                        text: qsTr("Track-Details")
                        checkable: true
                        enabled: header.browser && header.browser.workspaceInspectorAvailable
                        checked: header.browser && header.browser.workspaceInspectorVisible
                        onTriggered: {
                            header.browser.workspaceInspectorVisible = checked
                            header.browser.saveWorkspacePanelSetting("libraryInspectorVisible", checked)
                        }
                    }
                    Controls.MenuItem {
                        text: qsTr("Einstellungen…")
                        onTriggered: header.settingsRequested()
                    }
                }
            }
            PrepButton { text: qsTr("Performance"); onClicked: header.performanceRequested() }
        }

        Rectangle {
            visible: header.primary && !header.dual && !header.expanded
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: UiTheme.borderSubtle
        }

        GridLayout {
            id: deckLayout
            visible: !header.expanded
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: header.stacked ? 1 : header.dual ? 3 : 2
            columnSpacing: header.panelGap
            rowSpacing: header.panelGap

            Rectangle {
                Layout.fillWidth: header.stacked
                Layout.preferredWidth: header.stacked ? deckLayout.width
                    : Math.max(header.dual ? 152 : 178, Math.min(264, header.width * 0.22))
                implicitHeight: trackInfo.implicitHeight + 2 * header.panelInset
                Layout.fillHeight: true
                color: UiTheme.surface
                border.color: UiTheme.borderSubtle
                Rectangle {
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.margins: 1
                    width: UiTheme.dividerWidth
                    color: header.hasTrack ? header.deckAccent : UiTheme.borderStrong
                }

                ColumnLayout {
                    id: trackInfo
                    anchors.fill: parent
                    anchors.margins: header.panelInset
                    anchors.leftMargin: header.panelInset + UiTheme.space1
                    spacing: header.dual ? UiTheme.space1 : UiTheme.space3

                    RowLayout {
                        Layout.fillWidth: true
                        UiBadge {
                            text: qsTr("Deck %1").arg(header.deckLetter)
                            ink: header.deckAccent
                            fill: UiTheme.surfaceInset
                        }
                        Item { Layout.fillWidth: true }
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
                            Layout.preferredWidth: header.dual ? 42 : 54
                            Layout.preferredHeight: Layout.preferredWidth
                            color: UiTheme.surfaceRaised
                            border.color: UiTheme.borderSubtle
                            radius: UiTheme.radiusSmall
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
                            Layout.minimumWidth: 52
                            labelSize: header.dual ? 11 : 13
                            text: header.hasTrack && header.deck.currentBpm > 0
                                ? Number(header.deck.currentBpm).toFixed(1) + " BPM" : "— BPM"
                            enabled: header.hasTrack && (!header.deck.readOnlyExternalTrack || header.gridEditable)
                            onClicked: bpmEditor.open()
                            Accessible.name: qsTr("Beatgrid-Tempo bearbeiten")
                        }
                        UiBadge {
                            text: header.hasTrack ? header.deck.trackKey : ""
                            visible: text.length > 0
                            fill: UiTheme.surfaceInset
                        }
                        Item { Layout.fillWidth: true }
                        PrepButton {
                            quiet: true
                            labelSize: header.dual ? 12 : 15
                            text: header.browser
                                ? (header.remainingTime ? "−" : "") + header.browser.formatPreviewTime(
                                    Math.max(0, header.remainingTime ? header.duration - header.positionSec
                                                                     : header.positionSec)) : ""
                            Accessible.name: header.remainingTime ? qsTr("Restzeit") : qsTr("Spielzeit")
                            enabled: header.hasTrack
                            onClicked: header.remainingTime = !header.remainingTime
                        }
                    }
                    Item { Layout.fillHeight: true }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        HeldDeckButton {
                            objectName: "libraryWorkspaceCue"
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
                        PrepButton {
                            objectName: "libraryWorkspacePlay"
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            text: !header.hasTrack ? qsTr("Laden")
                                : (header.deck.isPlaying ? qsTr("Ⅱ  Pause") : qsTr("▶  Play"))
                            enabled: header.deck && (header.hasTrack || (header.browser
                                && (!!header.browser.activeTrackFilePath
                                    || header.browser.isExternalTrack(header.browser.activeTrackId)
                                    || !!header.browser.fileCursorName)))
                            Accessible.name: !header.hasTrack ? qsTr("Ausgewählten Track laden")
                                : (header.deck.isPlaying ? qsTr("Pause") : qsTr("Abspielen"))
                            accentColor: UiTheme.play
                            variant: header.hasTrack ? "accent" : "primary"
                            emphasized: header.hasTrack && header.deck.isPlaying
                            onClicked: header.togglePlayback()
                        }
                    }
                }
            }

            Rectangle {
                objectName: "libraryWaveformSurface"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                implicitHeight: waveformLayout.implicitHeight + 2 * header.panelInset
                color: UiTheme.surface
                border.color: UiTheme.borderSubtle

                GridLayout {
                    id: waveformLayout
                    anchors.fill: parent
                    anchors.margins: header.panelInset
                    columns: 1
                    rowSpacing: header.dual ? UiTheme.space1 : UiTheme.space2
                    columnSpacing: 0
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: header.dual ? 24 : 40
                        Layout.preferredHeight: header.stacked ? 56 : 84
                        Layout.row: header.dual && header.primary ? 7 : 0
                        color: UiTheme.bgDisplay
                        border.color: UiTheme.borderSubtle
                        clip: true
                        ScrollingWaveformItem {
                            id: scrollingWaveform
                            objectName: "libraryScrollingWaveform"
                            anchors.fill: parent
                            anchors.margins: 1
                            engine: header.deckVisible ? header.deck : null
                            pixelsPerPoint: header.waveformZoom
                            playheadPosition: header.playheadPosition
                            backgroundColor: UiTheme.bgDisplay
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
                            Accessible.name: qsTr("Waveform ziehen und Abspielposition ändern")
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
                        WheelHandler {
                            acceptedModifiers: Qt.ControlModifier
                            onWheel: event => {
                                if (!header.zoomController) {
                                    event.accepted = false
                                    return
                                }
                                if (event.angleDelta.y > 0)
                                    header.zoomController.zoomIn()
                                else if (event.angleDelta.y < 0)
                                    header.zoomController.zoomOut()
                                event.accepted = event.angleDelta.y !== 0
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.row: header.dual && header.primary ? 6 : 1
                        Layout.preferredHeight: header.dual ? 28 : header.overviewHeight
                        border.color: UiTheme.borderSubtle
                        color: UiTheme.bgDisplay
                        clip: true
                        OverviewWaveformItem {
                            objectName: "libraryOverviewWaveform"
                            anchors.fill: parent
                            anchors.margins: UiTheme.dividerWidth
                            engine: header.deckVisible ? header.deck : null
                            rectified: true
                            renderStyle: 0 // RGB frequency colours
                        }
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: UiTheme.borderStrong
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
                            Accessible.name: qsTr("Wiedergabeposition")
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
                        visible: !header.dual
                        Layout.row: 2
                        Layout.fillWidth: true
                        Layout.preferredHeight: 7
                        Layout.topMargin: -4
                        Layout.bottomMargin: -3
                        hoverEnabled: true
                        cursorShape: Qt.SplitVCursor
                        Accessible.name: qsTr("Höhe der Übersichtswellenform")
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
                        Layout.row: header.dual ? (header.primary ? 5 : 2) : 3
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
                        visible: !header.dual
                        spacing: 3
                        SegmentedGroup {
                            PreparationTab { page: 0; text: qsTr("Hot Cues") }
                            PreparationTab { page: 1; text: qsTr("Loop & Jump") }
                            PreparationTab { page: 2; text: qsTr("Beatgrid") }
                        }
                        Text {
                            readonly property var timing: {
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
                                ? qsTr("%1 in %n Takt(en)", "", timing.barsToNextSegment).arg(timing.nextSegmentLabel) : ""
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: UiTheme.textSecondary
                            font.pixelSize: 11
                        }
                        Item { Layout.fillWidth: true }
                        PrepButton {
                            text: qsTr("Cues & Loops")
                            enabled: header.hasTrack
                            onClicked: markersDialog.open()
                        }
                        PrepButton {
                            text: qsTr("Quantize")
                            checkable: true
                            enabled: header.hasTrack
                            checked: header.hasTrack && header.deck.quantizeEnabled
                            onClicked: header.deck.quantizeEnabled = checked
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.row: header.dual && !header.primary ? 5 : header.dual ? 3 : 5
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
                                Layout.preferredHeight: header.dual ? 33 : Math.max(28, implicitHeight)
                                enabled: header.hasTrack
                                text: cueLabel
                                accentColor: populated && marker.color ? marker.color : UiTheme.cue
                                Accessible.name: populated ? qsTr("Hot Cue %1, %2").arg(slotLetter).arg(cueLabel)
                                    : qsTr("Hot Cue %1 setzen").arg(slotLetter)
                                Controls.ToolTip.visible: hovered && header.hasTrack
                                Controls.ToolTip.delay: 450
                                Controls.ToolTip.text: populated && marker.label ? marker.label + " · " + timeLabel : Accessible.name
                                onDeckPressed: target => target.pressHotCuePad(index)
                                onDeckReleased: target => target.releaseHotCuePad(index)

                                background: Rectangle {
                                    radius: UiTheme.radiusSmall
                                    color: cuePad.down ? UiTheme.controlPressed
                                        : cuePad.hovered ? UiTheme.controlHover : UiTheme.surfaceRaised
                                    border.color: cuePad.visualFocus ? UiTheme.focus
                                        : cuePad.down ? cuePad.accentColor : UiTheme.borderSubtle

                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: 1
                                        visible: cuePad.populated
                                        height: 2
                                        color: cuePad.accentColor
                                    }
                                }
                                contentItem: RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 5
                                    anchors.rightMargin: 5
                                    spacing: 3
                                    Text {
                                        text: cuePad.slotLetter
                                        color: cuePad.populated ? cuePad.accentColor : UiTheme.textMuted
                                        font.pixelSize: 10
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: cuePad.cueLabel
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        horizontalAlignment: Text.AlignHCenter
                                        color: cuePad.populated ? UiTheme.textPrimary : UiTheme.textLabel
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        visible: cuePad.populated && cuePad.width >= 112 && cuePad.cueLabel !== cuePad.timeLabel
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
                        Layout.row: header.dual ? (header.primary ? 3 : 5) : 6
                        visible: header.preparationPage === 1
                        columns: width >= 750 ? 9 : 5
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
                            model: [0.5, 1, 2, 4, 8, 16, 32, 64]
                            currentIndex: model.indexOf(header.hasTrack ? header.deck.beatJumpBeats : 4)
                            enabled: header.gridReady
                            Accessible.name: qsTr("Beat-Jump-Länge in Beats")
                            onActivated: index => header.deck.setBeatJumpBeats(model[index])
                        }
                        ToolButton {
                            text: qsTr("+%1 Beats").arg(header.hasTrack ? header.deck.beatJumpBeats : 4)
                            enabled: header.gridReady
                            onClicked: header.deck.beatJump(header.deck.beatJumpBeats)
                        }
                        ToolButton { text: qsTr("Loop In"); enabled: header.hasTrack; onClicked: header.deck.setLoopIn() }
                        ToolButton { text: qsTr("Loop Out"); enabled: header.hasTrack && header.deck.loopInSet; onClicked: header.deck.setLoopOut() }
                        ToolButton { text: qsTr("4-Beat-Loop"); enabled: header.gridReady; onClicked: header.deck.toggleLoop4Beats() }
                        ToolButton { text: qsTr("Loop ÷2"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.halveLoopLength() }
                        ToolButton { text: qsTr("Loop ×2"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.doubleLoopLength() }
                        ToolButton { text: qsTr("Loop aus"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.deactivateLoop() }
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        Layout.row: header.dual ? (header.primary ? 3 : 5) : 7
                        visible: header.preparationPage === 2
                        columns: width >= 690 ? 7 : 4
                        columnSpacing: 3
                        rowSpacing: 3

                        ToolButton {
                            text: qsTr("BPM bearbeiten")
                            enabled: header.hasTrack && (!header.deck.readOnlyExternalTrack || header.gridEditable)
                            onClicked: bpmEditor.open()
                        }
                        ToolButton { text: qsTr("Downbeat setzen"); enabled: header.gridEditable; onClicked: header.deck.setDownbeatAtCurrentPosition() }
                        ToolButton { text: "−10 ms"; enabled: header.gridEditable; onClicked: header.deck.nudgeBeatgridMs(-10) }
                        ToolButton { text: "+10 ms"; enabled: header.gridEditable; onClicked: header.deck.nudgeBeatgridMs(10) }
                        ToolButton { text: "÷2 BPM"; enabled: header.gridEditable; onClicked: header.deck.halveBpm() }
                        ToolButton { text: "×2 BPM"; enabled: header.gridEditable; onClicked: header.deck.doubleBpm() }
                        ToolButton {
                            objectName: "libraryGridLock"
                            enabled: header.gridReady && !header.deck.readOnlyExternalTrack
                            emphasized: header.hasTrack && header.deck.beatgridLocked
                            text: emphasized ? qsTr("Grid gesperrt") : qsTr("Grid sperren")
                            onClicked: header.deck.beatgridLocked = !header.deck.beatgridLocked
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.row: header.dual ? (header.primary ? 4 : 6) : 8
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
                    visible: header.dual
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
                            ToolButton { text: "÷2"; enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.halveLoopLength() }
                            ToolButton {
                                text: header.hasTrack && header.deck.loopActive
                                    ? qsTr("%1 beats").arg(Number(header.deck.loopLengthBeats).toPrecision(2)) : qsTr("Loop")
                                emphasized: header.hasTrack && header.deck.loopActive
                                enabled: header.gridReady
                                onClicked: header.deck.toggleLoop4Beats()
                            }
                            ToolButton { text: "×2"; enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.doubleLoopLength() }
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
                                Controls.Menu {
                                    id: deckTools
                                    Controls.MenuItem {
                                        text: qsTr("Cues & Loops")
                                        enabled: header.hasTrack
                                        onTriggered: markersDialog.open()
                                    }
                                    Controls.MenuItem {
                                        text: qsTr("Tempo and channel level…")
                                        enabled: header.hasTrack
                                        onTriggered: deckAdjustments.open()
                                    }
                                    Controls.MenuItem {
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
                            PreparationTab {
                                page: 0
                                objectName: "libraryDualPreparationTab0"
                                text: qsTr("Cues")
                                Accessible.name: qsTr("Hot Cues")
                            }
                            PreparationTab {
                                page: 1
                                objectName: "libraryDualPreparationTab1"
                                text: qsTr("Loop")
                                Accessible.name: qsTr("Loop & Jump")
                            }
                            PreparationTab {
                                page: 2
                                objectName: "libraryDualPreparationTab2"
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
            Controls.ComboBox {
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
            Controls.Slider {
                Layout.fillWidth: true
                Accessible.name: qsTr("Pitch adjustment")
                from: header.deck ? -header.deck.tempoRangePercent : -8
                to: -from
                value: header.deck ? header.deck.tempoPercent : 0
                stepSize: 0.1
                onMoved: if (header.deck) header.deck.tempoPercent = value
            }
            Controls.Label { text: qsTr("Channel fader") }
            Controls.Slider {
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

    Controls.Dialog {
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
                        text: qsTr("Position speichern")
                        enabled: header.hasTrack && header.deck.memoryCues.length < 32
                        onClicked: header.deck.storeMemoryCue(qsTr("Memory Cue"))
                    }
                }
                Controls.Label {
                    visible: header.hasTrack && header.deck.memoryCues.length === 0
                    text: qsTr("Keine Memory Cues vorhanden.")
                }
                Repeater {
                    model: markersDialog.visible && header.hasTrack ? header.deck.memoryCues : []
                    RowLayout {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true

                        PrepButton {
                            text: header.browser.formatPreviewTime(modelData.positionSec)
                            Accessible.name: qsTr("Zu Memory Cue bei %1 springen").arg(text)
                            onClicked: header.deck.recallMemoryCue(index)
                        }
                        TextInputField {
                            id: memoryCueName
                            Layout.fillWidth: true
                            text: modelData.label || ""
                            maximumLength: 128
                            Accessible.name: qsTr("Name des Memory Cues")
                            onAccepted: header.deck.renameMemoryCue(index, text)
                        }
                        PrepButton {
                            text: qsTr("Speichern")
                            enabled: memoryCueName.text !== (modelData.label || "")
                            onClicked: header.deck.renameMemoryCue(index, memoryCueName.text)
                        }
                        PrepButton {
                            text: qsTr("Löschen")
                            onClicked: header.deck.deleteMemoryCue(index)
                        }
                    }
                }

                Controls.Label {
                    text: qsTr("Gespeicherte Loops")
                    font.bold: true
                    topPadding: UiTheme.space4
                }
                Controls.Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Speichere einen laufenden Loop über ein freies Hot-Cue-Pad. Aktiviere Auto-Loop, damit er beim Abspielen automatisch startet.")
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
                            Accessible.name: qsTr("Loop %1 anspringen").arg(text)
                            onClicked: header.deck.triggerSavedLoop(index)
                        }
                        Controls.CheckBox {
                            text: qsTr("Auto-Loop")
                            Accessible.name: qsTr("Auto-Loop für Pad %1").arg("ABCDEFGH".charAt(index))
                            checked: modelData.armed === true
                            onClicked: header.deck.setSavedLoopArmed(index, checked)
                        }
                    }
                }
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
                text: qsTr("Beatgrid-Tempo")
                font.pixelSize: UiTheme.fontHeading
                font.weight: Font.DemiBold
                color: UiTheme.textPrimary
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Setzt ein Raster mit konstantem Tempo.")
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
                Button { variant: "outline"; text: qsTr("Abbrechen"); onClicked: bpmEditor.close() }
                Button {
                    variant: "primary"
                    text: qsTr("Übernehmen")
                    enabled: bpmField.acceptableInput
                    onClicked: bpmEditor.apply()
                }
            }
        }
    }

    Controls.Menu {
        id: cueMenu
        property var targetDeck: null
        property var marker: null
        property string trackPath: ""
        property int slotIndex: -1
        Controls.MenuItem {
            text: qsTr("Edit cue name and color…")
            onTriggered: {
                cueEditor.targetDeck = cueMenu.targetDeck
                cueEditor.trackPath = cueMenu.trackPath
                cueEditor.slotIndex = cueMenu.slotIndex
                cueName.text = cueMenu.marker.label || ""
                cueColor.text = cueMenu.marker.color || String(header.deckAccent)
                cueEditor.open()
            }
        }
        Controls.MenuItem {
            text: qsTr("Cue-Pad leeren")
            onTriggered: {
                if (cueMenu.targetDeck && cueMenu.targetDeck.trackFilePath === cueMenu.trackPath)
                    cueMenu.targetDeck.clearCuePad(cueMenu.slotIndex)
            }
        }

        Controls.Dialog {
            id: cueEditor
            property var targetDeck: null
            property string trackPath: ""
            property int slotIndex: -1
            parent: Controls.Overlay.overlay
            anchors.centerIn: parent
            modal: true
            title: qsTr("Edit cue pad %1").arg("ABCDEFGH".charAt(slotIndex))
            standardButtons: Controls.Dialog.Ok | Controls.Dialog.Cancel
            onOpened: cueName.forceActiveFocus()
            onAccepted: {
                if (targetDeck && targetDeck.trackFilePath === trackPath && cueColor.acceptableInput)
                    targetDeck.editCuePad(slotIndex, cueName.text, cueColor.text)
            }
            contentItem: ColumnLayout {
                Controls.Label { text: qsTr("Name") }
                Controls.TextField { id: cueName; Layout.fillWidth: true; maximumLength: 80; Accessible.name: qsTr("Cue name") }
                Controls.Label { text: qsTr("Color (hex)") }
                Controls.TextField {
                    id: cueColor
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
