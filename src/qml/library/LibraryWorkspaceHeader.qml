import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Layouts
import DJSoftware

Rectangle {
    id: header
    objectName: "libraryWorkspaceHeader"
    required property var browser
    property var deck: null
    property real waveformZoom: 0.22
    signal performanceRequested()
    signal settingsRequested()
    readonly property bool hasTrack: !!deck && deck.hasTrack
    readonly property real playheadPosition: settingsManager ? settingsManager.waveformPlayheadPosition : 0.5
    readonly property bool waveformMotionActive: visible && !!deck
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
    readonly property bool stacked: width < 480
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
    implicitHeight: headerLayout.implicitHeight + 20
    color: UiTheme.surfaceInset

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
            browser.loadWorkspaceTrack(browser.getCursorFilePath(), browser.getCursorTrackId())
    }

    Shortcut {
        sequence: StandardKey.Find
        enabled: header.visible && !!header.browser
        onActivated: header.browser.setFocusedPanel("search")
    }

    component PrepButton: Button {
        id: prepControl
        property bool quiet: false
        touchTarget: header.compact && !!hostWindow && hostWindow.allInOneMode
        labelSize: 11
        implicitHeight: touchTarget ? 36 : 28
        background: Rectangle {
            color: prepControl.down ? UiTheme.controlHover
                : prepControl.hovered || prepControl.emphasized ? UiTheme.surfaceRaised
                : prepControl.quiet ? "transparent" : UiTheme.surfaceInset
            border.color: prepControl.visualFocus ? UiTheme.focus
                : prepControl.quiet ? "transparent" : UiTheme.borderSubtle
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 2
                visible: prepControl.enabled && prepControl.emphasized
                color: prepControl.accentColor
            }
        }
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
        quiet: true
        emphasized: header.preparationPage === page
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

    ColumnLayout {
        id: headerLayout
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            Layout.minimumHeight: 30
            spacing: 6

            UiIcon {
                kind: "library"
                ink: UiTheme.textSecondary
                Layout.preferredWidth: 17
                Layout.preferredHeight: 17
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Library")
                color: UiTheme.textPrimary
                font.family: UiTheme.uiFontFamily
                font.pixelSize: 15
                font.weight: Font.DemiBold
            }
            RowLayout {
                visible: !header.stacked
                spacing: 2
                PrepButton {
                    objectName: "libraryCompactView"
                    quiet: true
                    text: qsTr("Kompakt")
                    emphasized: header.browser && header.browser.workspaceViewMode === "compact"
                    onClicked: header.browser.setWorkspaceViewMode("compact")
                }
                PrepButton {
                    objectName: "libraryLargeView"
                    quiet: true
                    text: qsTr("Groß")
                    emphasized: header.browser && header.browser.workspaceViewMode === "normal"
                    onClicked: header.browser.setWorkspaceViewMode("normal")
                }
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
                    Controls.MenuItem {
                        text: header.browser && header.browser.workspaceViewMode === "compact"
                            ? qsTr("Große Ansicht") : qsTr("Kompakte Ansicht")
                        visible: header.stacked
                        onTriggered: header.browser.setWorkspaceViewMode(
                            header.browser.workspaceViewMode === "compact" ? "normal" : "compact")
                    }
                    Controls.MenuItem {
                        text: qsTr("Playlist oder Rekordbox-XML importieren…")
                        enabled: header.browser && header.browser.workspaceCanImport
                        onTriggered: header.browser.openWorkspaceImport()
                    }
                    Controls.MenuItem {
                        text: qsTr("Playlist exportieren…")
                        enabled: header.browser && header.browser.workspaceCanExport
                        onTriggered: header.browser.openWorkspacePlaylistExport()
                    }
                    Controls.MenuSeparator {}
                    Controls.MenuItem {
                        text: qsTr("Quellenbaum")
                        checkable: true
                        checked: header.browser && header.browser.workspaceTreeVisible
                        onTriggered: header.browser.workspaceTreeVisible = checked
                    }
                    Controls.MenuItem {
                        text: qsTr("Track-Details")
                        checkable: true
                        enabled: header.browser && header.browser.width >= 1120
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
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: UiTheme.borderSubtle
        }

        GridLayout {
            Layout.fillWidth: true
            columns: header.stacked ? 1 : 2
            columnSpacing: 10
            rowSpacing: 6

            Rectangle {
                Layout.fillWidth: header.stacked
                Layout.preferredWidth: header.stacked ? header.width : Math.max(162, Math.min(232, header.width * 0.23))
                implicitHeight: trackInfo.implicitHeight + 16
                Layout.fillHeight: true
                color: UiTheme.surface
                border.color: UiTheme.borderSubtle
                radius: UiTheme.radiusSmall

                ColumnLayout {
                    id: trackInfo
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 5

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9

                        Rectangle {
                            Layout.preferredWidth: 34
                            Layout.preferredHeight: 34
                            color: UiTheme.surfaceRaised
                            border.color: UiTheme.borderSubtle
                            radius: UiTheme.radiusSmall
                            clip: true

                            Text {
                                anchors.centerIn: parent
                                visible: artwork.status !== Image.Ready
                                text: "♪"
                                color: UiTheme.textLabel
                                font.pixelSize: 24
                            }
                            Image {
                                id: artwork
                                anchors.fill: parent
                                anchors.margins: 1
                                source: header.visible && header.hasTrack ? header.deck.coverArtUrl : ""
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
                                font.pixelSize: 15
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
                                font.pixelSize: 11
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        PrepButton {
                            objectName: "libraryTrackBpm"
                            quiet: true
                            Layout.minimumWidth: 52
                            text: header.gridReady ? Number(header.deck.trackData.bpm).toFixed(2) + " BPM" : "— BPM"
                            enabled: header.hasTrack && (!header.deck.readOnlyExternalTrack || header.gridEditable)
                            onClicked: bpmEditor.open()
                            Accessible.name: qsTr("Beatgrid-Tempo bearbeiten")
                        }
                        Text {
                            text: header.hasTrack ? header.deck.trackKey : ""
                            visible: text.length > 0
                            textFormat: Text.PlainText
                            color: UiTheme.textSecondary
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                        }
                        Item { Layout.fillWidth: true }
                        PrepButton {
                            quiet: true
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
                                    || header.browser.activeTrackId.indexOf("rekordbox:") === 0
                                    || !!header.browser.fileCursorName)))
                            Accessible.name: !header.hasTrack ? qsTr("Ausgewählten Track laden")
                                : (header.deck.isPlaying ? qsTr("Pause") : qsTr("Abspielen"))
                            accentColor: UiTheme.play
                            emphasized: header.hasTrack && header.deck.isPlaying
                            onClicked: header.togglePlayback()
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 5
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: header.stacked ? 40 : 68
                    color: UiTheme.bgDisplay
                    border.color: UiTheme.borderSubtle
                    clip: true
                    ScrollingWaveformItem {
                        id: scrollingWaveform
                        objectName: "libraryScrollingWaveform"
                        anchors.fill: parent
                        anchors.margins: 1
                        engine: header.visible ? header.deck : null
                        pixelsPerPoint: header.waveformZoom
                        playheadPosition: header.playheadPosition
                        backgroundColor: UiTheme.bgDisplay
                        renderStyle: header.renderStyle
                        rasterWorkEnabled: (typeof renderPressurePolicy === "undefined" || !renderPressurePolicy)
                            ? true : renderPressurePolicy.waveformRasterWorkEnabled
                    }
                    FrameAnimation {
                        running: header.waveformMotionActive
                        onTriggered: scrollingWaveform.requestUpdate()
                    }
                    Connections {
                        target: header.visible ? header.deck : null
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
                            if (typeof waveformZoomController === "undefined" || !waveformZoomController) {
                                event.accepted = false
                                return
                            }
                            if (event.angleDelta.y > 0)
                                waveformZoomController.zoomIn()
                            else if (event.angleDelta.y < 0)
                                waveformZoomController.zoomOut()
                            event.accepted = event.angleDelta.y !== 0
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: header.overviewHeight
                    border.color: UiTheme.borderSubtle
                    color: UiTheme.bgDisplay
                    clip: true
                    OverviewWaveformItem {
                        objectName: "libraryOverviewWaveform"
                        anchors.fill: parent
                        anchors.topMargin: 3
                        anchors.bottomMargin: 1
                        engine: header.visible ? header.deck : null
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
                        onReleased: if (header.deck) header.deck.commitSeekPreview()
                        onCanceled: if (header.deck) header.deck.cancelSeekPreview()
                    }
                }

                MouseArea {
                    id: overviewResize
                    objectName: "libraryOverviewResize"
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
                    visible: header.songParts.length > 0 && header.duration > 0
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
                                Controls.ToolTip.text: text
                                background: Rectangle {
                                    color: part.modelData.colorHex || UiTheme.knobTrack
                                    opacity: part.current || part.hovered ? 1 : 0.65
                                    border.color: part.visualFocus ? UiTheme.focus : "transparent"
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
                    spacing: 3
                    PreparationTab { page: 0; text: qsTr("Hot Cues") }
                    PreparationTab { page: 1; text: qsTr("Loop & Jump") }
                    PreparationTab { page: 2; text: qsTr("Beatgrid") }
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
                        text: qsTr("Quantize")
                        checkable: true
                        enabled: header.hasTrack
                        checked: header.hasTrack && header.deck.quantizeEnabled
                        onClicked: header.deck.quantizeEnabled = checked
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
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
                            Layout.preferredHeight: Math.max(28, implicitHeight)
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
                                color: UiTheme.padBackground(cuePad.accentColor, cuePad.populated,
                                    cuePad.down, cuePad.hovered)
                                border.color: cuePad.visualFocus ? UiTheme.focus
                                    : cuePad.down ? cuePad.accentColor : UiTheme.borderSubtle

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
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
                            }
                            TapHandler {
                                acceptedButtons: Qt.RightButton
                                enabled: cuePad.populated
                                onTapped: {
                                    cueMenu.targetDeck = header.deck
                                    cueMenu.trackPath = header.deck.trackFilePath
                                    cueMenu.slotIndex = cuePad.index
                                    cueMenu.popup()
                                }
                            }
                        }
                    }
                }

                GridLayout {
                    Layout.fillWidth: true
                    visible: header.preparationPage === 1
                    columns: width >= 650 ? 8 : 4
                    columnSpacing: 3
                    rowSpacing: 3

                    ToolButton { text: qsTr("−4 Beats"); enabled: header.gridReady; onClicked: header.deck.beatJump(-4) }
                    ToolButton { text: qsTr("+4 Beats"); enabled: header.gridReady; onClicked: header.deck.beatJump(4) }
                    ToolButton { text: qsTr("Loop In"); enabled: header.hasTrack; onClicked: header.deck.setLoopIn() }
                    ToolButton { text: qsTr("Loop Out"); enabled: header.hasTrack && header.deck.loopInSet; onClicked: header.deck.setLoopOut() }
                    ToolButton { text: qsTr("4-Beat-Loop"); enabled: header.gridReady; onClicked: header.deck.toggleLoop4Beats() }
                    ToolButton { text: qsTr("Loop ÷2"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.halveLoopLength() }
                    ToolButton { text: qsTr("Loop ×2"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.doubleLoopLength() }
                    ToolButton { text: qsTr("Loop aus"); enabled: header.hasTrack && header.deck.loopActive; onClicked: header.deck.deactivateLoop() }
                }

                GridLayout {
                    Layout.fillWidth: true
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
    }

    Controls.Popup {
        id: bpmEditor
        objectName: "libraryBpmEditor"
        property var targetDeck: null
        property string trackPath: ""

        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(340, header.width - 24)
        padding: 14
        modal: true
        focus: true

        background: Rectangle {
            color: UiTheme.surfaceRaised
            border.color: UiTheme.borderSubtle
            radius: UiTheme.radiusSmall
        }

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
            spacing: 8
            Text {
                text: qsTr("Beatgrid-Tempo")
                font.pixelSize: 16
                font.weight: Font.DemiBold
                color: UiTheme.textPrimary
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Setzt ein Raster mit konstantem Tempo.")
                color: UiTheme.textSecondary
                wrapMode: Text.WordWrap
                font.pixelSize: 11
            }
            Controls.TextField {
                id: bpmField
                objectName: "libraryBpmField"
                Layout.fillWidth: true
                placeholderText: qsTr("20–300 BPM")
                Accessible.name: qsTr("BPM")
                color: UiTheme.textPrimary
                selectByMouse: true
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                validator: DoubleValidator {
                    bottom: 20
                    top: 300
                    decimals: 2
                    notation: DoubleValidator.StandardNotation
                }
                background: Rectangle {
                    color: UiTheme.surfaceInset
                    border.color: bpmField.activeFocus ? UiTheme.focus : UiTheme.borderSubtle
                }
                onAccepted: bpmEditor.apply()
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                PrepButton { text: qsTr("Abbrechen"); onClicked: bpmEditor.close() }
                PrepButton {
                    text: qsTr("Übernehmen")
                    emphasized: true
                    enabled: bpmField.acceptableInput
                    onClicked: bpmEditor.apply()
                }
            }
        }
    }

    Controls.Menu {
        id: cueMenu
        property var targetDeck: null
        property string trackPath: ""
        property int slotIndex: -1
        Controls.MenuItem {
            text: qsTr("Cue-Pad leeren")
            onTriggered: {
                if (cueMenu.targetDeck && cueMenu.targetDeck.trackFilePath === cueMenu.trackPath)
                    cueMenu.targetDeck.clearCuePad(cueMenu.slotIndex)
            }
        }
    }

    DropArea {
        id: trackDrop
        objectName: "libraryTrackDrop"
        anchors.fill: headerLayout
        enabled: header.visible && !!header.deck && !!header.browser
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
            if (path || (trackId && trackId.indexOf("rekordbox:") === 0)) {
                header.browser.loadWorkspaceTrack(path || "", trackId || "")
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
