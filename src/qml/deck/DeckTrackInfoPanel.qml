import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import DJSoftware

Item {
    id: root

    clip: true
    property string deckName: "A"
    property var engine: null
    property var beatmatchPeer: null
    property real beatmatchError: NaN
    property bool onAir: false
    property bool showRemainingTime: true
    readonly property int endWarningSeconds: typeof settingsManager !== "undefined" && settingsManager
        && settingsManager.endWarningSeconds !== undefined ? settingsManager.endWarningSeconds : 30
    readonly property bool trackEnding: hasTrack && engine && engine.isPlaying && !engine.loopActive
        && endWarningSeconds > 0 && duration > 0
        && (duration - displayedPlaybackSeconds) * tempoTimeScale <= endWarningSeconds
    // The last ten seconds blink twice as fast, like a CDJ's end-of-track alert.
    readonly property bool trackEndFinal: trackEnding
        && (duration - displayedPlaybackSeconds) * tempoTimeScale <= Math.min(10, endWarningSeconds)
    property bool endBlinkOn: false
    readonly property color clockColor: trackEnding && endBlinkOn ? UiTheme.warning : primaryText
    onTrackEndingChanged: endBlinkOn = trackEnding

    Timer {
        objectName: "deckEndWarningBlink"
        running: root.trackEnding && root.visible
        repeat: true
        interval: root.trackEndFinal ? 250 : 500
        onTriggered: root.endBlinkOn = !root.endBlinkOn
    }

    readonly property color panelColor: UiTheme.inspectorSurface
    readonly property color panelRaised: UiTheme.inspectorInset
    readonly property color outline: UiTheme.borderSubtle
    readonly property color primaryText: UiTheme.textPrimary
    readonly property color secondaryText: UiTheme.textSecondary
    readonly property color deckAccent: UiTheme.deckColor(deckName)
    readonly property color warningRed: UiTheme.error
    readonly property color functionOrange: UiTheme.cue
    readonly property color playingColor: UiTheme.play
    readonly property color rulerText: UiTheme.textLabel
    readonly property int beatmatchHeight: beatmatchPeer ? Math.max(7, Math.min(12, Math.round(height * 0.05))) : 0
    readonly property real metricScale: Math.max(0.35, Math.min(1.0, (height - beatmatchHeight) / 240, width / 480))
    readonly property int titleHeight: Math.round(60 * metricScale)
    readonly property int infoHeight: Math.round(84 * metricScale)
    readonly property int overviewHeight: Math.round(52 * metricScale)
    readonly property int rulerHeight: Math.round(22 * metricScale)
    readonly property real duration: engine && engine.trackDurationSec > 0 ? engine.trackDurationSec : 0
    readonly property bool hasTrack: engine && engine.hasTrack
    readonly property var trackData: engine && engine.trackData ? engine.trackData : null
    readonly property bool analysisRunning: hasTrack && trackData !== null && trackData.analyzing === true
    readonly property real analysisProgress: trackData
        ? Math.max(0, Math.min(1, Number(trackData.analysisProgress) || 0)) : 0
    // StemJobState: 1 = queued, 2 = separating.
    readonly property int stemsState: engine && engine.stemsState !== undefined ? Number(engine.stemsState) : 0
    readonly property bool stemsRunning: hasTrack && (stemsState === 1 || stemsState === 2)
    readonly property real stemsProgress: engine && stemsState === 2
        ? Math.max(0, Math.min(1, Number(engine.stemsProgress) || 0)) : 0
    // This is deliberately a concrete UI value, refreshed from the visual
    // transport clock.  The atomic audio playhead is only updated at audio
    // callback boundaries, whereas the visual clock extrapolates smoothly.
    property real displayedPlaybackSeconds: 0
    readonly property real playheadNormalized: duration > 0
                                                   ? Math.max(0, Math.min(1, displayedPlaybackSeconds / duration))
                                                   : 0
    // Positions and the duration are measured in the track's own timeline, so
    // they say nothing about how long playback actually takes. At +8 % the
    // track ends noticeably earlier than an unscaled readout claims, which is
    // exactly the number a DJ is reading when deciding when to mix. Scale the
    // clock by the current tempo so it reports real seconds; the playhead
    // fraction below is a ratio and stays untouched.
    readonly property real tempoTimeScale: {
        var ratio = engine ? Number(engine.tempoRatio) : 1
        return (isFinite(ratio) && ratio > 0.01) ? 1 / ratio : 1
    }
    readonly property real displayedTimeSeconds: (showRemainingTime
                                                  ? Math.max(0, duration - displayedPlaybackSeconds)
                                                  : displayedPlaybackSeconds) * tempoTimeScale
    readonly property int displayedWholeSeconds: Math.floor(displayedTimeSeconds)
    readonly property int displayedMilliseconds: Math.floor((displayedTimeSeconds - displayedWholeSeconds) * 1000 + 0.00001)
    readonly property string displayedTimeSign: !hasTrack || duration <= 0 ? "-" : (showRemainingTime ? "-" : " ")
    readonly property string displayedTimeClock: !hasTrack || duration <= 0 ? "---:--"
                                                : Math.floor(displayedWholeSeconds / 60).toString().padStart(3, "0")
                                                 + ":" + (displayedWholeSeconds % 60).toString().padStart(2, "0")
    readonly property string displayedTimeMillis: !hasTrack || duration <= 0 ? ".---"
                                                : "." + Math.min(999, displayedMilliseconds).toString().padStart(3, "0")

    function valuePx(reference, minimum) {
        return Math.max(minimum, Math.round(reference * metricScale))
    }

    function singleLine(value) {
        return String(value || "").replace(/[\r\n\t]+/g, " ").replace(/\s{2,}/g, " ").trim()
    }

    function playbackSeconds() {
        if (!engine || duration <= 0)
            return 0
        var visualPosition = engine.getVisualPositionQml()
        if (isFinite(visualPosition))
            return Math.max(0, Math.min(duration, visualPosition))

        var progress = Number(engine.progress)
        if (isFinite(progress))
            return Math.max(0, Math.min(duration, progress * duration))

        return Math.max(0, Math.min(duration, engine.getPlayheadPositionAtomic()))
    }

    function refreshDisplayedPlaybackPosition() {
        displayedPlaybackSeconds = playbackSeconds()
        refreshBeatmatch()
    }

    function refreshBeatmatch() {
        if (!visible || !hasTrack || !engine.isPlaying
                || !beatmatchPeer || !beatmatchPeer.hasTrack || !beatmatchPeer.isPlaying) {
            beatmatchError = NaN
            return
        }
        var delta = engine.visualBeatPhase() - beatmatchPeer.visualBeatPhase()
        beatmatchError = delta > 0.5 ? delta - 1 : (delta < -0.5 ? delta + 1 : delta)
    }

    function timeParts() {
        if (!hasTrack || duration <= 0)
            return { main: "--:--", millis: ".---", negative: false }
        return {
            main: displayedTimeSign + displayedTimeClock,
            millis: displayedTimeMillis,
            negative: showRemainingTime
        }
    }

    function formattedTrackNumber() {
        if (!engine || !engine.trackNumber)
            return "--"
        var digits = engine.trackNumber.toString().match(/^\d+/)
        if (!digits || digits.length === 0)
            return "--"
        return digits[0].padStart(2, "0")
    }

    function tempoRangeLabel() {
        if (!engine)
            return "±8"
        var range = Number(engine.tempoRangePercent)
        return range >= 100 ? "WIDE" : "±" + Math.round(range)
    }

    function tempoText() {
        if (!engine)
            return "0.00%"
        var tempo = Number(engine.tempoPercent)
        if (!isFinite(tempo)) tempo = 0
        return (tempo > 0 ? "+" : "") + tempo.toFixed(2) + "%"
    }

    function bpmText() {
        if (!engine || !hasTrack || !isFinite(Number(engine.currentBpm)) || Number(engine.currentBpm) <= 0)
            return "---.-"
        return Number(engine.currentBpm).toFixed(1)
    }

    function rulerMarks() {
        if (!hasTrack || duration <= 0)
            return []
        var interval = duration <= 180 ? 30 : (duration <= 600 ? 60 : (duration <= 1800 ? 120 : 300))
        var marks = []
        for (var second = interval; second < duration; second += interval) {
            // Same reasoning as displayedTimeSeconds: the mark sits at a fixed
            // point in the track, but its label is a countdown in real seconds.
            var remaining = Math.max(0, Math.round((duration - second) * tempoTimeScale))
            var minutes = Math.floor(remaining / 60)
            var secs = remaining % 60
            marks.push({ position: second / duration,
                         label: "-" + minutes.toString() + ":" + secs.toString().padStart(2, "0") })
        }
        return marks
    }

    readonly property var timeMarks: rulerMarks()

    // The time readout is deliberately slower than the waveform: 30 Hz is
    // plenty for text and a whole-track playhead that moves a fraction of a
    // pixel per tick. Under audio pressure it still has to give way, so take
    // the slower of the two rather than pinning a rate the policy cannot lower.
    Timer {
        interval: {
            if (typeof renderPressurePolicy === "undefined" || !renderPressurePolicy)
                return 33
            return Math.max(33, renderPressurePolicy.waveformUpdateIntervalMs)
        }
        repeat: true
        running: root.visible && root.engine !== null && root.hasTrack
        triggeredOnStart: true
        onTriggered: root.refreshDisplayedPlaybackPosition()
    }

    onEngineChanged: refreshDisplayedPlaybackPosition()
    onBeatmatchPeerChanged: refreshBeatmatch()
    onHasTrackChanged: refreshBeatmatch()
    onVisibleChanged: refreshBeatmatch()

    Connections {
        target: root.beatmatchPeer
        ignoreUnknownSignals: true
        function onTrackMetadataChanged() { root.refreshBeatmatch() }
        function onPlayingChanged() { root.refreshBeatmatch() }
    }

    Connections {
        target: root.engine
        function onProgressChanged() { root.refreshDisplayedPlaybackPosition() }
        function onTrackMetadataChanged() { root.refreshDisplayedPlaybackPosition() }
        function onPlayingChanged() { root.refreshDisplayedPlaybackPosition() }
    }

    Rectangle {
        anchors.fill: parent
        color: root.panelColor
        border.color: root.outline
        border.width: 1
        radius: 0
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 1
        spacing: 0

        Rectangle {
            objectName: "deckBeatmatchGuide"
            visible: root.beatmatchHeight > 0
            Layout.fillWidth: true
            Layout.preferredHeight: root.beatmatchHeight
            Layout.minimumHeight: Layout.preferredHeight
            Layout.maximumHeight: Layout.preferredHeight
            color: root.panelRaised
            Accessible.name: qsTr("Beat alignment: left is behind, right is ahead")

            Item {
                anchors.fill: parent
                anchors.leftMargin: root.valuePx(18, 8)
                anchors.rightMargin: root.valuePx(18, 8)
                readonly property bool valid: isFinite(root.beatmatchError)
                readonly property real center: Math.floor(width / 2)
                readonly property real offset: valid ? root.beatmatchError * 2 * center : 0

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width
                    height: 1
                    color: root.outline
                }
                Rectangle {
                    objectName: "deckBeatmatchFill"
                    visible: parent.valid
                    x: parent.center + Math.min(0, parent.offset)
                    width: Math.abs(parent.offset)
                    height: Math.max(2, parent.height - 4)
                    anchors.verticalCenter: parent.verticalCenter
                    color: root.deckAccent
                }
                Rectangle {
                    x: parent.center
                    width: 1
                    height: parent.height - 2
                    color: parent.valid && Math.abs(root.beatmatchError) <= 0.02
                        ? root.playingColor : root.secondaryText
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: root.titleHeight
            Layout.minimumHeight: root.titleHeight
            Layout.maximumHeight: root.titleHeight

            Rectangle {
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: root.valuePx(52, 36)
                color: "transparent"
                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 3
                    color: root.deckAccent
                }

                Text {
                    anchors.top: parent.top
                    anchors.topMargin: root.valuePx(7, 4)
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "DECK"
                    color: root.secondaryText
                    font.pixelSize: root.valuePx(11, 9)
                    font.weight: Font.Medium
                    font.letterSpacing: 0.5
                }
                Text {
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: root.valuePx(4, 2)
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.deckName
                    color: root.primaryText
                    font.pixelSize: root.valuePx(27, 18)
                    font.weight: Font.Medium
                    font.family: "monospace"
                }
            }

            Text {
                id: titleText
                objectName: "deckInfoTrackTitle"
                anchors.left: parent.left
                anchors.leftMargin: root.valuePx(68, 46)
                anchors.right: onAirBadge.visible ? onAirBadge.left : parent.right
                anchors.rightMargin: root.valuePx(16, 9)
                anchors.top: parent.top
                anchors.topMargin: root.valuePx(9, 5)
                text: root.hasTrack ? root.singleLine(root.engine.trackTitle) : "No Track Loaded"
                color: root.hasTrack ? root.primaryText : UiTheme.textMuted
                font.pixelSize: root.valuePx(22, 14)
                font.weight: Font.DemiBold
                wrapMode: Text.NoWrap
                elide: Text.ElideRight
                maximumLineCount: 1
                verticalAlignment: Text.AlignVCenter
            }

            Text {
                anchors.left: titleText.left
                anchors.right: titleText.right
                anchors.top: titleText.bottom
                anchors.topMargin: root.valuePx(3, 2)
                readonly property string reloadNotice: root.engine ? (root.engine.analysisReloadNotice || "") : ""
                text: reloadNotice || (root.hasTrack ? root.singleLine(root.engine.trackArtist) : "Load a track to begin")
                color: reloadNotice ? UiTheme.warning : root.secondaryText
                font.pixelSize: root.valuePx(14, 10)
                wrapMode: Text.NoWrap
                elide: Text.ElideRight
                maximumLineCount: 1
            }

            Rectangle {
                id: onAirBadge
                visible: root.onAir || root.trackEnding
                anchors.top: parent.top
                anchors.right: parent.right
                width: root.valuePx(92, 62)
                height: root.valuePx(30, 20)
                color: Qt.rgba(root.playingColor.r, root.playingColor.g, root.playingColor.b, 0.15)
                objectName: "deckEndWarningBadge"
                border.color: root.trackEnding ? UiTheme.warning : root.playingColor
                opacity: root.trackEnding && !root.endBlinkOn ? 0.35 : 1
                radius: 0
                Text {
                    anchors.centerIn: parent
                    text: root.trackEnding ? "TRACK END" : "ON AIR"
                    color: root.trackEnding ? UiTheme.warning : root.playingColor
                    font.pixelSize: root.valuePx(14, 9)
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.4
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: root.infoHeight
            Layout.minimumHeight: root.infoHeight
            Layout.maximumHeight: root.infoHeight

            Item {
                id: trackSection
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: Math.round(parent.width * 0.12) - root.valuePx(12, 7)
                anchors.leftMargin: root.valuePx(12, 7)

                Text {
                    anchors.top: parent.top
                    anchors.topMargin: root.valuePx(9, 5)
                    text: "TRACK"
                    color: root.secondaryText
                    font.pixelSize: root.valuePx(13, 10)
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.6
                }
                Text {
                    anchors.top: parent.top
                    anchors.topMargin: root.valuePx(29, 18)
                    text: root.formattedTrackNumber()
                    color: root.hasTrack ? root.primaryText : UiTheme.textMuted
                    font.pixelSize: root.valuePx(28, 20)
                    font.family: "monospace"
                    font.weight: Font.Medium
                }
                Text {
                    visible: root.hasTrack
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: root.valuePx(4, 3)
                    text: (root.engine && root.engine.trackKey ? root.engine.trackKey : "—")
                          + (root.engine && root.engine.quantizeEnabled ? " · QNT" : "")
                    color: root.engine && root.engine.quantizeEnabled ? root.functionOrange : root.secondaryText
                    font.pixelSize: root.valuePx(11, 9)
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.5
                }
            }

            Item {
                id: timeSection
                anchors.left: trackSection.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: Math.round(parent.width * 0.40)
                clip: true

                Text {
                    id: timeLabel
                    objectName: "deckTimeHeading"
                    anchors.top: parent.top
                    anchors.topMargin: root.valuePx(9, 5)
                    text: root.showRemainingTime ? "REMAIN" : "TIME"
                    color: root.secondaryText
                    font.pixelSize: root.valuePx(13, 10)
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.6
                }
                // Phrase counter: 8 bar blocks of the current 8-bar phrase plus the
                // next analysed section countdown ("DROP 4" = drop in 4 bars).
                Row {
                    id: phraseCounter
                    objectName: "deckPhraseCounter"
                    readonly property var info: {
                        var _position = root.displayedPlaybackSeconds
                        var _segments = root.engine ? root.engine.currentSegments : null
                        return root.hasTrack && root.engine && root.engine.beatDisplayInfo
                            ? root.engine.beatDisplayInfo() : ({ valid: false })
                    }
                    readonly property bool hasNext: info.valid && info.barsToNextSegment > 0
                                                    && String(info.nextSegmentLabel || "") !== ""
                    readonly property bool externalTrack: root.engine && root.engine.readOnlyExternalTrack === true
                    readonly property bool hasSegments: root.engine && root.engine.currentSegments
                                                        && root.engine.currentSegments.length > 0
                    visible: !root.analysisRunning && info.valid && (!externalTrack || hasSegments)
                             && x >= timeLabel.x + timeLabel.width + root.valuePx(8, 4)
                    anchors.right: parent.right
                    anchors.rightMargin: root.valuePx(8, 4)
                    anchors.verticalCenter: timeLabel.verticalCenter
                    spacing: root.valuePx(6, 3)
                    Text {
                        objectName: "deckPhraseLabel"
                        anchors.verticalCenter: parent.verticalCenter
                        text: !phraseCounter.info.valid ? ""
                            : phraseCounter.hasNext
                                ? String(phraseCounter.info.nextSegmentLabel).toUpperCase() + " " + phraseCounter.info.barsToNextSegment
                                : "PH " + phraseCounter.info.phraseNumber
                        color: phraseCounter.hasNext && phraseCounter.info.barsToNextSegment <= 2
                               ? root.functionOrange : root.secondaryText
                        font.pixelSize: root.valuePx(12, 9)
                        font.weight: Font.DemiBold
                        font.family: UiTheme.numericFontFamily
                    }
                    Row {
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2
                        Repeater {
                            model: 8
                            Rectangle {
                                required property int index
                                readonly property int bar: phraseCounter.info.valid ? phraseCounter.info.barInPhrase : 0
                                width: root.valuePx(7, 4)
                                height: root.valuePx(10, 6)
                                color: index + 1 < bar ? Qt.darker(root.deckAccent, 1.8)
                                     : index + 1 === bar ? root.deckAccent
                                     : UiTheme.knobTrack
                                opacity: index + 1 === bar && phraseCounter.info.beatInBar !== 1 ? 0.7 : 1
                            }
                        }
                    }
                }
                TextMetrics {
                    id: fullAnalysisText
                    font: analysisLabel.font
                    text: "ANALYZING 100%"
                }
                TextMetrics {
                    id: shortAnalysisText
                    font: analysisLabel.font
                    text: "ANL 100%"
                }
                TextMetrics {
                    id: analysisPercentageText
                    font: analysisLabel.font
                    text: "100%"
                }
                Row {
                    id: analysisIndicator
                    objectName: "deckAnalysisProgress"
                    readonly property real progress: root.analysisProgress
                    readonly property real availableWidth: Math.max(0,
                        parent.width - timeLabel.x - timeLabel.width
                        - 2 * root.valuePx(8, 4))
                    readonly property real minimumBarWidth: root.valuePx(18, 10)
                    readonly property int labelMode:
                        availableWidth >= fullAnalysisText.width + spacing + minimumBarWidth ? 2
                        : availableWidth >= shortAnalysisText.width + spacing + minimumBarWidth ? 1 : 0
                    visible: root.analysisRunning && availableWidth > 0
                    anchors.right: parent.right
                    anchors.rightMargin: root.valuePx(8, 4)
                    anchors.verticalCenter: timeLabel.verticalCenter
                    spacing: root.valuePx(6, 3)
                    Accessible.role: Accessible.ProgressBar
                    Accessible.name: "Track analysis " + Math.round(progress * 100) + "%"
                    Text {
                        id: analysisLabel
                        objectName: "deckAnalysisLabel"
                        anchors.verticalCenter: parent.verticalCenter
                        readonly property real reservedWidth: analysisIndicator.labelMode === 2
                            ? fullAnalysisText.width : analysisIndicator.labelMode === 1
                            ? shortAnalysisText.width : analysisPercentageText.width
                        width: Math.min(analysisIndicator.availableWidth, reservedWidth)
                        text: (analysisIndicator.labelMode === 2 ? "ANALYZING "
                               : analysisIndicator.labelMode === 1 ? "ANL " : "")
                              + Math.round(analysisIndicator.progress * 100) + "%"
                        color: root.secondaryText
                        font.pixelSize: root.valuePx(12, 9)
                        font.weight: Font.DemiBold
                        font.family: UiTheme.numericFontFamily
                        elide: Text.ElideRight
                    }
                    Rectangle {
                        objectName: "deckAnalysisProgressTrack"
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(0, Math.min(8 * root.valuePx(7, 4) + 7 * 2,
                            analysisIndicator.availableWidth - analysisLabel.width - analysisIndicator.spacing))
                        height: root.valuePx(10, 6)
                        visible: width > 0
                        color: UiTheme.knobTrack
                        Rectangle {
                            objectName: "deckAnalysisProgressFill"
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: Math.round(parent.width * analysisIndicator.progress)
                            color: root.deckAccent
                            Behavior on width { NumberAnimation { duration: 180 } }
                        }
                    }
                }
                Rectangle {
                    id: stemsIndicator
                    objectName: "deckStemsProgress"
                    readonly property real progress: root.stemsProgress
                    readonly property Item anchorItem: phraseCounter.visible ? phraseCounter
                        : analysisIndicator.visible ? analysisIndicator : null
                    visible: root.stemsRunning
                    anchors.right: parent.right
                    anchors.rightMargin: root.valuePx(8, 4)
                    anchors.top: parent.top
                    anchors.topMargin: root.valuePx(2, 1)
                    width: Math.max(0, Math.min(
                        parent.width - timeLabel.x - timeLabel.width - 2 * root.valuePx(8, 4),
                        anchorItem ? anchorItem.width : 8 * root.valuePx(7, 4) + 7 * 2))
                    height: root.valuePx(3, 2)
                    radius: height / 2
                    color: UiTheme.knobTrack
                    Accessible.role: Accessible.ProgressBar
                    Accessible.name: root.stemsState === 1 ? "Stems queued"
                        : "Stems " + Math.round(progress * 100) + "%"
                    ToolTip.visible: stemsIndicator.visible && stemProgressHover.containsMouse
                    ToolTip.delay: 400
                    ToolTip.text: root.stemsState === 1 ? "Stems: queued"
                        : "Stems: " + Math.round(progress * 100) + "%"
                    Rectangle {
                        objectName: "deckStemsProgressFill"
                        visible: root.stemsState === 2
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: Math.round(parent.width * stemsIndicator.progress)
                        radius: parent.radius
                        color: root.functionOrange
                        Behavior on width { NumberAnimation { duration: 180 } }
                    }
                    Rectangle {
                        id: stemQueuedMarker
                        objectName: "deckStemsQueuedMarker"
                        visible: root.stemsState === 1
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: Math.min(parent.width, root.valuePx(8, 4))
                        radius: parent.radius
                        color: root.functionOrange
                        SequentialAnimation on opacity {
                            running: stemQueuedMarker.visible && root.visible
                            loops: Animation.Infinite
                            onRunningChanged: if (!running) stemQueuedMarker.opacity = 1
                            NumberAnimation { to: 0.35; duration: 600 }
                            NumberAnimation { to: 1; duration: 600 }
                        }
                    }
                    MouseArea {
                        id: stemProgressHover
                        objectName: "deckStemsProgressHover"
                        anchors.fill: parent
                        anchors.topMargin: -root.valuePx(2, 1)
                        anchors.bottomMargin: -root.valuePx(6, 4)
                        hoverEnabled: true
                        acceptedButtons: Qt.NoButton
                    }
                }
                Item {
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: root.valuePx(3, 2)
                    width: parent.width
                    height: root.valuePx(70, 42)
                    Text {
                        id: timeSign
                        objectName: "deckTimeSign"
                        anchors.left: parent.left
                        anchors.bottom: parent.bottom
                        width: root.valuePx(20, 12)
                        text: root.displayedTimeSign
                        color: root.clockColor
                        font.pixelSize: root.valuePx(44, 24)
                        font.family: UiTheme.numericFontFamily
                        font.weight: Font.Medium
                        Component.onCompleted: UiTheme.applyNumericFontMetrics(this)
                        horizontalAlignment: Text.AlignLeft
                    }
                    Item {
                        id: timeMain
                        objectName: "deckClockDigits"
                        anchors.left: timeSign.right
                        anchors.leftMargin: root.valuePx(4, 2)
                        width: root.valuePx(26, 14) * root.displayedTimeClock.length
                        anchors.bottom: parent.bottom
                        height: parent.height

                        // A clock is a fixed-position display: each character gets
                        // its own cell so proportional glyph metrics cannot move it.
                        Repeater {
                            model: root.displayedTimeClock.length

                            Text {
                                required property int index
                                width: timeMain.width / root.displayedTimeClock.length
                                height: parent.height
                                x: index * width
                                text: root.displayedTimeClock.charAt(index)
                                color: root.clockColor
                                font.pixelSize: root.valuePx(44, 24)
                                font.family: UiTheme.numericFontFamily
                                font.weight: Font.Medium
                                Component.onCompleted: UiTheme.applyNumericFontMetrics(this)
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignBottom
                            }
                        }
                    }
                    Item {
                        id: timeMillis
                        objectName: "deckTimeMillis"
                        anchors.left: timeMain.right
                        anchors.leftMargin: root.valuePx(2, 1)
                        anchors.bottom: parent.bottom
                        readonly property real digitPx: root.valuePx(18, 11)
                        // Reserve four fixed character cells for ".mmm"; its width
                        // must never depend on the currently displayed digits.
                        width: digitPx * 2.5
                        height: parent.height

                        Repeater {
                            model: root.displayedTimeMillis.length

                            Text {
                                required property int index
                                width: timeMillis.width / root.displayedTimeMillis.length
                                height: parent.height
                                x: index * width
                                text: root.displayedTimeMillis.charAt(index)
                                color: root.secondaryText
                                font.pixelSize: timeMillis.digitPx
                                font.family: UiTheme.numericFontFamily
                                font.weight: Font.Medium
                                Component.onCompleted: UiTheme.applyNumericFontMetrics(this)
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignBottom
                            }
                        }
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: root.showRemainingTime = !root.showRemainingTime
                }
            }

            Item {
                id: tempoSection
                anchors.left: timeSection.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: Math.round(parent.width * 0.22)
                clip: true

                Text {
                    anchors.top: parent.top
                    anchors.topMargin: root.valuePx(9, 5)
                    text: "TEMPO"
                    color: root.secondaryText
                    font.pixelSize: root.valuePx(13, 10)
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.6
                }
                Rectangle {
                    anchors.top: parent.top
                    anchors.topMargin: root.valuePx(4, 2)
                    anchors.right: parent.right
                    width: root.valuePx(73, 46)
                    height: root.valuePx(35, 22)
                    color: root.panelRaised
                    border.color: root.outline
                    radius: 0
                    Text {
                        anchors.centerIn: parent
                        text: root.tempoRangeLabel()
                        color: root.secondaryText
                        font.pixelSize: root.valuePx(13, 10)
                        font.weight: Font.DemiBold
                    }
                }
                Text {
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: root.valuePx(8, 4)
                    text: root.tempoText()
                    color: root.primaryText
                    font.pixelSize: root.valuePx(34, 20)
                    font.family: UiTheme.numericFontFamily
                    font.weight: Font.Medium
                    Component.onCompleted: UiTheme.applyNumericFontMetrics(this)
                    horizontalAlignment: Text.AlignRight
                    elide: Text.ElideLeft
                }
            }

            Rectangle {
                id: bpmSection
                anchors.left: tempoSection.right
                anchors.leftMargin: root.valuePx(6, 3)
                anchors.right: parent.right
                anchors.rightMargin: root.valuePx(8, 4)
                anchors.top: parent.top
                anchors.topMargin: root.valuePx(4, 2)
                anchors.bottom: parent.bottom
                anchors.bottomMargin: root.valuePx(5, 3)
                color: root.panelRaised
                border.width: 1
                border.color: root.outline
                radius: 0
                clip: true
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: root.valuePx(8, 4)
                    anchors.top: parent.top
                    anchors.topMargin: root.valuePx(5, 3)
                    text: "BPM"
                    color: root.secondaryText
                    font.pixelSize: root.valuePx(13, 10)
                    font.weight: Font.DemiBold
                }
                Rectangle {
                    visible: root.engine && root.engine.syncMaster && bpmSection.width >= root.valuePx(86, 56)
                    anchors.right: parent.right
                    anchors.rightMargin: 1
                    anchors.top: parent.top
                    anchors.topMargin: 1
                    width: root.valuePx(72, 43)
                    height: root.valuePx(28, 18)
                    color: "transparent"
                    Text {
                        anchors.centerIn: parent
                        text: "MASTER"
                        color: root.functionOrange
                        font.pixelSize: root.valuePx(12, 8)
                        font.weight: Font.DemiBold
                    }
                }
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: root.valuePx(8, 4)
                    anchors.right: parent.right
                    anchors.rightMargin: root.valuePx(6, 3)
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: root.valuePx(4, 2)
                    text: root.bpmText()
                    color: root.engine && root.engine.syncMaster ? root.functionOrange : root.primaryText
                    font.pixelSize: root.valuePx(42, 24)
                    font.family: UiTheme.numericFontFamily
                    font.weight: Font.Medium
                    Component.onCompleted: UiTheme.applyNumericFontMetrics(this)
                    elide: Text.ElideRight
                }
            }
        }

        Item {
            id: overviewArea
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: root.overviewHeight
            Layout.minimumHeight: root.overviewHeight
            Layout.leftMargin: root.valuePx(18, 9)
            Layout.rightMargin: root.valuePx(18, 9)
            clip: true

            OverviewWaveformItem {
                anchors.fill: parent
                engine: root.engine
                rectified: true
                renderStyle: (typeof settingsManager !== "undefined" && settingsManager)
                             ? settingsManager.waveformRenderStyle : 0
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: Math.max(2, root.valuePx(2, 2))
                color: root.rulerText
            }
            Rectangle {
                visible: root.hasTrack
                width: Math.max(3, root.valuePx(3, 3))
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                x: Math.round(root.playheadNormalized * parent.width - width / 2)
                color: UiTheme.playhead
            }
            Rectangle {
                visible: root.hasTrack && root.engine && root.engine.seekPreviewActive
                width: Math.max(3, root.valuePx(3, 3))
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                x: root.engine && root.duration > 0
                   ? Math.round(root.engine.seekPreviewPosition / root.duration
                                * parent.width - width / 2)
                   : 0
                color: root.functionOrange
            }
            Canvas {
                visible: root.hasTrack && root.engine && root.engine.mainCueSec > 0 && root.duration > 0
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                width: root.valuePx(16, 10)
                height: root.valuePx(12, 8)
                x: root.engine && root.duration > 0
                   ? Math.round(Math.max(0, Math.min(parent.width - width,
                                                      root.engine.mainCueSec / root.duration * parent.width - width / 2)))
                   : 0
                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    ctx.fillStyle = root.functionOrange
                    ctx.beginPath()
                    ctx.moveTo(0, height)
                    ctx.lineTo(width * 0.5, 0)
                    ctx.lineTo(width, height)
                    ctx.closePath()
                    ctx.fill()
                }
            }
            Rectangle {
                visible: overviewSeekArea.previewToken > 0
                width: 3
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                x: Math.min(parent.width - width, overviewSeekArea.cuePosition * parent.width)
                color: root.functionOrange
            }
            MouseArea {
                id: overviewSeekArea
                anchors.fill: parent
                enabled: root.hasTrack && root.duration > 0
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                preventStealing: true

                readonly property var preview: typeof libraryPreview !== "undefined" ? libraryPreview : null
                readonly property string trackPath: root.engine && root.engine.trackFilePath || ""
                property real previewToken: 0
                property bool cueGesture: false
                property real cuePosition: 0.0

                function normalizedPosition(mouseX) {
                    return Math.max(0.0, Math.min(1.0, mouseX / width))
                }

                function endCue() {
                    if (preview && previewToken > 0)
                        preview.endMomentaryPreview(previewToken)
                    previewToken = 0
                }

                onTrackPathChanged: endCue()
                onEnabledChanged: if (!enabled) endCue()
                Component.onDestruction: endCue()

                onPressed: (mouse) => {
                    cueGesture = touchCueMode.checked
                    const position = normalizedPosition(mouse.x)
                    if (cueGesture) {
                        cuePosition = position
                        if (preview)
                            previewToken = preview.beginMomentaryPreview(trackPath, position)
                    } else {
                        root.engine.beginSeekPreview(position)
                    }
                }
                onPositionChanged: (mouse) => {
                    if (pressed && !cueGesture)
                        root.engine.updateSeekPreview(normalizedPosition(mouse.x))
                }
                onReleased: {
                    if (cueGesture) endCue()
                    else root.engine.commitSeekPreview()
                }
                onCanceled: {
                    if (cueGesture) endCue()
                    else if (root.engine) root.engine.cancelSeekPreview()
                }
            }

            Row {
                anchors.top: parent.top
                anchors.right: parent.right
                spacing: 3

                Text {
                    readonly property var loops: root.engine && root.engine.savedLoops || []
                    visible: !!(root.engine && root.engine.emergencyLoopActive) || loops.some(function(loop) { return loop.armed })
                    text: root.engine && root.engine.emergencyLoopActive ? "EMERGENCY LOOP" : "LOOP ARMED"
                    color: root.functionOrange
                    anchors.verticalCenter: parent.verticalCenter
                    font.pixelSize: 9
                }
                ComboBox {
                    id: quantizeGridSize
                    visible: root.hasTrack && root.engine && root.engine.quantizeEnabled === true
                    readonly property var beatValues: [1, 0.5, 0.25, 0.125]
                    model: ["Q 1", "Q ½", "Q ¼", "Q ⅛"]
                    currentIndex: root.engine ? Math.max(0, beatValues.indexOf(root.engine.quantizeBeats)) : 0
                    width: 54
                    height: Math.min(overviewArea.height, 22)
                    onActivated: root.engine.quantizeBeats = beatValues[currentIndex]
                    Accessible.name: "Quantize beat value"
                }
                Button {
                    visible: root.hasTrack && !!root.engine && !!root.engine.saveHotCueBank
                    text: "BANK"
                    height: Math.min(overviewArea.height, 22)
                    onClicked: cueBankMenu.open()
                    Popup {
                        id: cueBankMenu
                        property string status: ""
                        contentItem: ColumnLayout {
                            Repeater {
                                model: 4
                                RowLayout {
                                    required property int index
                                    Label { text: "Bank " + (parent.index + 1) }
                                    Button {
                                        text: "Recall"
                                        onClicked: {
                                            cueBankMenu.status = root.engine.recallHotCueBank(parent.index)
                                                ? "" : "Bank unavailable for this track"
                                            if (!cueBankMenu.status) cueBankMenu.close()
                                        }
                                    }
                                    Button {
                                        text: "Save"
                                        onClicked: {
                                            cueBankMenu.status = root.engine.saveHotCueBank(parent.index)
                                                ? "" : "Bank could not be saved"
                                            if (!cueBankMenu.status) cueBankMenu.close()
                                        }
                                    }
                                }
                            }
                            Label {
                                visible: !!cueBankMenu.status
                                text: cueBankMenu.status
                            }
                        }
                    }
                    ToolTip.visible: hovered && cueBankMenu.status.length > 0
                    ToolTip.text: cueBankMenu.status
                }
                Button {
                    id: touchCueMode
                    visible: root.hasTrack && overviewSeekArea.preview !== null
                    checkable: true
                    text: checked ? "TOUCH CUE ON" : "TOUCH CUE"
                    ToolTip.visible: hovered
                    ToolTip.text: overviewSeekArea.preview && overviewSeekArea.preview.error
                        ? overviewSeekArea.preview.error
                        : "Hold a point on the overview to preview it in headphones."
                    height: Math.min(overviewArea.height, 22)
                }
            }
        }

        // Song-part strip (Intro / Build / Drop / Breakdown / Outro), click jumps to the part.
        Item {
            id: songPartStrip
            objectName: "deckSongPartStrip"
            readonly property var parts: root.hasTrack && root.engine && root.engine.currentSegments
                                         ? root.engine.currentSegments : []
            visible: parts.length > 0 && root.duration > 0
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? root.valuePx(14, 9) : 0
            Layout.minimumHeight: Layout.preferredHeight
            Layout.maximumHeight: Layout.preferredHeight
            Layout.topMargin: visible ? 1 : 0
            Layout.leftMargin: root.valuePx(18, 9)
            Layout.rightMargin: root.valuePx(18, 9)
            clip: true

            Repeater {
                model: songPartStrip.parts
                Rectangle {
                    required property var modelData
                    objectName: "deckSongPart"
                    readonly property real startSec: Number(modelData.startTime) || 0
                    readonly property real endSec: Number(modelData.endTime) || 0
                    readonly property bool current: root.displayedPlaybackSeconds >= startSec
                                                    && root.displayedPlaybackSeconds < endSec
                    x: Math.round(startSec / root.duration * songPartStrip.width)
                    width: Math.max(1, Math.round(endSec / root.duration * songPartStrip.width) - x - 1)
                    height: songPartStrip.height
                    radius: 2
                    color: modelData.colorHex || UiTheme.knobTrack
                    opacity: current ? 1.0 : 0.55
                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 3
                        anchors.rightMargin: 2
                        verticalAlignment: Text.AlignVCenter
                        text: {
                            var label = String(parent.modelData.label || "").toUpperCase()
                            return parent.width >= root.valuePx(58, 40) ? label : label.charAt(0)
                        }
                        visible: parent.width >= root.valuePx(10, 8)
                        color: UiTheme.playhead
                        font.pixelSize: root.valuePx(10, 7)
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (!root.engine || root.duration <= 0)
                                return
                            root.engine.beginSeekPreview(Math.max(0, Math.min(1, parent.startSec / root.duration)))
                            root.engine.commitSeekPreview()
                        }
                    }
                }
            }
        }

        Text {
            objectName: "deckUsbPathRecoveryLabel"
            readonly property string detail: root.engine ? (root.engine.usbPathRecovery || "") : ""
            visible: root.hasTrack && detail.length > 0
            text: qsTr("USB-Pfad rekonstruiert")
            Layout.fillWidth: true
            Layout.leftMargin: root.valuePx(18, 9)
            Layout.rightMargin: root.valuePx(18, 9)
            color: UiTheme.warning
            font.pixelSize: root.valuePx(11, 9)
            elide: Text.ElideRight
            Accessible.description: detail
            HoverHandler { id: recoveryHover }
            TapHandler { id: recoveryPress }
            ToolTip.visible: visible && (recoveryHover.hovered || recoveryPress.pressed)
            ToolTip.delay: 350
            ToolTip.text: detail
        }

        Text {
            objectName: "usbEditStatus"
            visible: root.engine && root.engine.usbEditStatus !== undefined
                && root.engine.usbEditStatus !== ""
            Layout.fillWidth: true
            Layout.leftMargin: root.valuePx(18, 9)
            Layout.rightMargin: root.valuePx(18, 9)
            text: root.engine && root.engine.usbEditStatus !== undefined ? root.engine.usbEditStatus : ""
            color: UiTheme.textSecondary
            font.family: UiTheme.uiFontFamily
            font.pixelSize: 10
            wrapMode: Text.WordWrap
        }

        Rectangle {
            visible: root.hasTrack && root.engine
                     && (root.engine.externalCacheProgress > 0 || root.engine.externalCacheReady)
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? root.valuePx(5, 3) : 0
            Layout.minimumHeight: Layout.preferredHeight
            Layout.maximumHeight: Layout.preferredHeight
            Layout.leftMargin: root.valuePx(18, 9)
            Layout.rightMargin: root.valuePx(18, 9)
            color: UiTheme.panelInset
            Rectangle {
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: parent.width * (root.engine ? root.engine.externalCacheProgress : 0)
                color: root.engine && root.engine.externalCacheReady ? root.playingColor : root.functionOrange
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: root.rulerHeight
            Layout.minimumHeight: root.rulerHeight
            Layout.maximumHeight: root.rulerHeight
            Layout.leftMargin: root.valuePx(18, 9)
            Layout.rightMargin: root.valuePx(18, 9)
            Repeater {
                model: root.timeMarks
                Item {
                    required property var modelData
                    x: Math.round(modelData.position * parent.width)
                    width: root.valuePx(56, 34)
                    height: parent.height
                    Rectangle {
                        width: 1
                        height: root.valuePx(10, 6)
                        color: root.rulerText
                    }
                    Text {
                        anchors.top: parent.top
                        anchors.topMargin: root.valuePx(10, 6)
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: modelData.label
                        color: root.rulerText
                        font.pixelSize: root.valuePx(13, 8)
                        font.family: "monospace"
                    }
                }
            }
        }
    }
}
