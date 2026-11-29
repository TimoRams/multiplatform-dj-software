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
    implicitHeight: headerLayout.implicitHeight + 20
    color: UiTheme.surface

    function togglePlayback() {
        if (hasTrack)
            deck.togglePlay()
        else if (browser)
            browser.loadWorkspaceTrack(browser.getCursorFilePath(), browser.getCursorTrackId())
    }

    component HeldDeckButton: Button {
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
            spacing: 6

            Text {
                Layout.fillWidth: true
                text: qsTr("Library")
                color: UiTheme.textPrimary
                font.family: UiTheme.uiFontFamily
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }
            Button {
                text: qsTr("Ordner")
                checkable: true
                checked: header.browser && header.browser.workspaceTreeVisible
                onClicked: if (header.browser) header.browser.workspaceTreeVisible = checked
            }
            Button { text: qsTr("Performance"); onClicked: header.performanceRequested() }
            Button { text: qsTr("Einstellungen"); onClicked: header.settingsRequested() }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Rectangle {
                Layout.preferredWidth: Math.max(234, Math.min(336, header.width * 0.27))
                Layout.fillHeight: true
                color: UiTheme.surfaceInset
                border.color: UiTheme.borderSubtle
                radius: UiTheme.radiusSmall

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 7

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9

                        Rectangle {
                            Layout.preferredWidth: 52
                            Layout.preferredHeight: 52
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
                                text: header.trackCredits
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: UiTheme.textSecondary
                                font.pixelSize: 11
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 7
                        Text {
                            text: header.hasTrack && header.deck.currentBpm > 0
                                ? header.deck.currentBpm.toFixed(1) + " BPM" : ""
                            visible: text.length > 0
                            color: UiTheme.textPrimary
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: header.hasTrack ? header.deck.trackKey : ""
                            visible: text.length > 0
                            textFormat: Text.PlainText
                            color: UiTheme.blue
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: header.browser ? header.browser.formatPreviewTime(
                                header.duration * (header.hasTrack ? header.deck.progress : 0))
                                + " / " + header.browser.formatPreviewTime(header.duration) : ""
                            color: UiTheme.textSecondary
                            font.family: UiTheme.numericFontFamily
                            font.pixelSize: 11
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
                        Button {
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
                Item {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 76
                    clip: true
                    ScrollingWaveformItem {
                        id: scrollingWaveform
                        objectName: "libraryScrollingWaveform"
                        anchors.fill: parent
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
                    Layout.preferredHeight: 26
                    color: UiTheme.bgDisplay
                    clip: true
                    OverviewWaveformItem {
                        objectName: "libraryOverviewWaveform"
                        anchors.fill: parent
                        engine: header.visible ? header.deck : null
                        rectified: true
                        renderStyle: header.renderStyle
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

                RowLayout {
                    Layout.fillWidth: true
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
                            Layout.preferredHeight: Math.max(38, implicitHeight)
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
