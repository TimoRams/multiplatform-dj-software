import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import DJSoftware

Item {
    id: root

    property var engine: null
    property string deckName: "A"
    property color backgroundColor: UiTheme.bgDisplay
    property real waveformZoom: 0.22
    readonly property var zoomController: typeof waveformZoomController !== "undefined" ? waveformZoomController : null
    property bool dropHovered: false
    property bool beatgridEditMode: false
    property bool showBeatgridEditor: true
    property bool sameTrackDoubleHint: false
    readonly property real playheadPosition:
        (typeof settingsManager !== "undefined" && settingsManager)
        ? settingsManager.waveformPlayheadPosition : 0.5

    readonly property real renderDpr: {
        var value = Screen.devicePixelRatio
        return isFinite(value) && value > 0 ? value : 1.0
    }
    readonly property real physicalPixel: 1.0 / renderDpr
    readonly property bool waveformMotionActive:
        root.visible && root.engine !== null
        && (root.engine.isPlaying || root.engine.scratchVisualActive)
        && (typeof renderPressurePolicy === "undefined" || !renderPressurePolicy
            || renderPressurePolicy.tier !== "suspended")
    readonly property bool slipPreviewActive:
        root.engine !== null && root.engine.slipPreviewActive
    readonly property bool slipRendererReady:
        root.slipPreviewActive && slipWaveLoader.item !== null
        && slipWaveLoader.item.contentReady
    component BeatgridEditorPanel: Rectangle {
        id: root

        property var engine: null
        property string deckName: "A"
        property color accentColor: UiTheme.blue
        property bool editMode: false
        property bool expanded: false

        readonly property real deckHeight: parent ? parent.height : 80
        readonly property real deckWidth: parent ? parent.width : 400
        readonly property real btnSize: Math.max(20, Math.min(28, Math.floor(deckHeight / 3.2)))
        readonly property real maxRows: Math.min(3, Math.max(1, Math.floor((deckHeight - 6) / (btnSize + 2))))
        readonly property real cellW: btnSize + 2
        readonly property real cellH: btnSize + 2

        readonly property var toolItems: [
            { id: "collapse", label: "◂", tip: "Collapse", type: "action", action: "collapse" },
            { id: "edit",     label: "✎", tip: "Click waveform → set downbeat", type: "toggle", action: "edit" },
            { id: "bpm",      label: "",  tip: "BPM", type: "bpm" },
            { id: "downbeat", label: "I", tip: "Set downbeat at playhead", type: "downbeat", action: "downbeat" },
            { id: "double",   label: "×2",tip: "Double BPM", type: "action", action: "double" },
            { id: "halve",    label: "/2",tip: "Halve BPM", type: "action", action: "halve" },
            { id: "nudge-1b", label: "-1b", tip: "-1 beat", type: "action", action: "nudge-1b" },
            { id: "nudge-10", label: "-10", tip: "-10 ms", type: "action", action: "nudge-10" },
            { id: "nudge+10", label: "+10", tip: "+10 ms", type: "action", action: "nudge+10" },
            { id: "nudge+1b", label: "+1b", tip: "+1 beat", type: "action", action: "nudge+1b" },
            { id: "lock",     label: "Lock", tip: "Lock grid", type: "toggle", action: "lock" }
        ]

        readonly property int flowCols: Math.max(1, Math.ceil(toolItems.length / maxRows))
        readonly property real flowContentW: flowCols * cellW + 6
        readonly property real collapsedStripWidth: 30
        readonly property real expandedWidth: Math.min(deckWidth * 0.55, Math.max(96, flowContentW))
        readonly property real occupiedWidth: expanded ? expandedWidth : collapsedStripWidth

        width: occupiedWidth
        height: parent ? parent.height : implicitHeight
        color: UiTheme.surface
        z: 25
        clip: true

        Behavior on width { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }

        function runAction(action) {
            if (!root.engine && action !== "collapse" && action !== "edit") return
            switch (action) {
            case "collapse": root.expanded = false; break
            case "edit":     root.editMode = !root.editMode; break
            case "downbeat": root.engine.setDownbeatAtCurrentPosition(); break
            case "double":   root.engine.doubleBpm(); break
            case "halve":    root.engine.halveBpm(); break
            case "nudge-1b": root.engine.nudgeBeatgridBeats(-1); break
            case "nudge-10": root.engine.nudgeBeatgridMs(-10); break
            case "nudge+10": root.engine.nudgeBeatgridMs(10); break
            case "nudge+1b": root.engine.nudgeBeatgridBeats(1); break
            case "lock":     lockBox.checked = !lockBox.checked; break
            }
        }

        CheckBox {
            id: lockBox
            visible: false
            enabled: root.engine !== null
            checked: root.engine ? root.engine.beatgridLocked : false
            onToggled: { if (root.engine) root.engine.beatgridLocked = checked }
        }

        Connections {
            target: root.engine
            function onBeatgridLockedChanged() {
                if (root.engine) lockBox.checked = root.engine.beatgridLocked
            }
        }

        Rectangle {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 1
            color: UiTheme.borderSubtle
        }

        // Collapsed strip
        Item {
            anchors.fill: parent
            visible: !root.expanded

            Column {
                anchors.centerIn: parent
                spacing: 1
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.deckName
                    color: root.accentColor
                    font.pixelSize: Math.max(12, Math.min(18, root.deckHeight * 0.25))
                    font.bold: true
                    font.family: "monospace"
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "›"
                    color: stripHover.containsMouse ? UiTheme.textPrimary : UiTheme.textMuted
                    font.pixelSize: Math.max(11, Math.min(15, root.deckHeight * 0.2))
                    font.bold: true
                }
            }
            MouseArea {
                id: stripHover
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.expanded = true
            }
            ToolTip.visible: stripHover.containsMouse
            ToolTip.text: root.engine && root.engine.readOnlyExternalTrack
                && root.engine.externalGridEditMessage !== undefined
                ? root.engine.externalGridEditMessage : "Deck " + root.deckName + " beat grid menu"
            ToolTip.delay: 500
        }

        // Expanded — Flow: max 3 rows, rest flows horizontally
        Item {
            anchors.fill: parent
            visible: root.expanded

            Flow {
                id: toolFlow
                anchors.centerIn: parent
                width: root.expandedWidth - 4
                spacing: 2

                Repeater {
                    model: root.toolItems

                    Item {
                        required property var modelData
                        enabled: !root.engine || !root.engine.readOnlyExternalTrack
                            || modelData.action === "collapse" || root.engine.externalGridShiftAllowed
                        opacity: enabled ? 1 : 0.4
                        width: modelData.type === "bpm" ? root.btnSize * 2.2 : root.btnSize
                        height: root.btnSize

                        // BPM field
                        TextField {
                            id: bpmField
                            anchors.fill: parent
                            visible: modelData.type === "bpm"
                            enabled: root.engine && root.engine.trackData && root.engine.trackData.isBpmAnalyzed
                            color: UiTheme.textPrimary
                            placeholderText: "BPM"
                            placeholderTextColor: UiTheme.textMuted
                            background: Rectangle { color: UiTheme.panelInset; border.color: bpmField.activeFocus ? root.accentColor : UiTheme.border; border.width: 1; radius: 0 }
                            font.pixelSize: Math.max(9, Math.round(root.btnSize * 0.34))
                            font.family: UiTheme.numericFontFamily
                            horizontalAlignment: TextInput.AlignHCenter
                            validator: DoubleValidator { bottom: 20; top: 300; decimals: 1 }
                            text: {
                                if (!root.engine || !root.engine.trackData) return ""
                                var bpm = root.engine.trackData.bpm
                                return bpm > 0 ? bpm.toFixed(1) : ""
                            }
                            onEditingFinished: {
                                if (!root.engine) return
                                var v = parseFloat(text)
                                if (!isNaN(v) && v > 0) root.engine.setManualBpm(v)
                            }
                        }

                        // Button cell
                        Rectangle {
                            anchors.fill: parent
                            visible: modelData.type !== "bpm"
                            radius: 0
                            color: {
                                if (modelData.action === "edit" && root.editMode) return UiTheme.blueDim
                                if (modelData.action === "lock" && lockBox.checked) return UiTheme.blueDim
                                return cellHover.containsMouse ? UiTheme.panelRaised : UiTheme.panelInset
                            }
                            border.color: {
                                if (modelData.action === "edit" && root.editMode) return root.accentColor
                                if (modelData.action === "lock" && lockBox.checked) return root.accentColor
                                if (modelData.type === "downbeat") return UiTheme.error
                                return UiTheme.borderSubtle
                            }

                            Text {
                                anchors.centerIn: parent
                                visible: modelData.type !== "downbeat" && modelData.action !== "lock"
                                text: modelData.label
                                color: UiTheme.textSecondary
                                font.pixelSize: Math.max(9, Math.round(root.btnSize * 0.36))
                                font.weight: Font.Medium
                                font.family: UiTheme.uiFontFamily
                                renderType: Text.QtRendering
                            }

                            UiIcon {
                                anchors.centerIn: parent
                                visible: modelData.action === "lock"
                                kind: lockBox.checked ? "lock" : "unlock"
                                ink: lockBox.checked ? root.accentColor : UiTheme.textSecondary
                                width: Math.min(UiTheme.iconSmall, parent.width - 4)
                                height: width
                            }

                            Text {
                                anchors.centerIn: parent
                                visible: modelData.type === "downbeat"
                                text: "I"
                                color: UiTheme.error
                                font.pixelSize: Math.max(14, root.btnSize * 0.72)
                                font.bold: true
                            }

                            MouseArea {
                                id: cellHover
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.runAction(modelData.action)
                            }
                            ToolTip.visible: cellHover.containsMouse && modelData.tip
                            ToolTip.text: root.engine && root.engine.readOnlyExternalTrack
                                && root.engine.externalGridEditMessage !== undefined
                                ? root.engine.externalGridEditMessage : modelData.tip
                            ToolTip.delay: 350
                        }
                    }
                }
            }
        }
    }

    Layout.fillWidth: true
    Layout.fillHeight: true

    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list", "text/plain"]
        onEntered: (drag) => { drag.accept(Qt.CopyAction); root.dropHovered = true }
        onExited:  ()      => { root.dropHovered = false }
        onDropped: (drop)  => {
            root.dropHovered = false
            var path = ""
            if (drop.hasUrls && drop.urls.length > 0) path = drop.urls[0].toString()
            else if (drop.hasText)                    path = drop.text
            if (path.startsWith("file://")) path = path.substring(7)
            if (path !== "" && root.engine) root.engine.loadTrack(path)
        }
    }

    Rectangle {
        id: deckRect
        anchors.fill: parent
        color: root.backgroundColor

        // Keep one full-height waveform geometry and reveal only its upper half
        // while diverted. This avoids compressing a complete waveform into each
        // pane: together, both panes still look like one waveform split at zero.
        Item {
            id: audibleWaveClip
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: root.slipRendererReady ? parent.height * 0.5 : parent.height
            clip: true
            z: root.slipRendererReady ? 0 : 1

            ScrollingWaveformItem {
                id: waveItem
                width: parent.width
                height: deckRect.height
                clipUpperHalf: root.slipRendererReady
                engine: root.engine
                pixelsPerPoint: root.waveformZoom
                playheadPosition: root.playheadPosition
                backgroundColor: root.backgroundColor
                renderStyle: (typeof settingsManager !== "undefined" && settingsManager)
                             ? settingsManager.waveformRenderStyle : 0
                rasterWorkEnabled: (typeof renderPressurePolicy === "undefined"
                                    || !renderPressurePolicy)
                                   ? true
                                   : renderPressurePolicy.waveformRasterWorkEnabled
            }
        }

        Loader {
            id: slipWaveLoader
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: parent.height * 0.5
            active: root.slipPreviewActive
            visible: active
            clip: true
            z: 0

            sourceComponent: Item {
                readonly property bool contentReady: slipWaveItem.contentReady

                function requestUpdate() {
                    slipWaveItem.requestUpdate()
                }

                ScrollingWaveformItem {
                    id: slipWaveItem
                    width: slipWaveLoader.width
                    height: deckRect.height
                    y: -deckRect.height * 0.5
                    engine: root.engine
                    pixelsPerPoint: root.waveformZoom
                    playheadPosition: root.playheadPosition
                    backgroundColor: root.backgroundColor
                    renderStyle: (typeof settingsManager !== "undefined" && settingsManager)
                                 ? settingsManager.waveformRenderStyle : 0
                    slipPreview: true
                    opacity: 0.52
                    rasterWorkEnabled: (typeof renderPressurePolicy === "undefined"
                                        || !renderPressurePolicy)
                                       ? true
                                       : renderPressurePolicy.waveformRasterWorkEnabled
                }
            }
        }

        Binding {
            target: root.engine
            property: "pixelsPerSecond"
            value: waveItem.effectivePixelsPerSecond
            when: root.engine !== null
        }

        MouseArea {
            id: scrubArea
            anchors.fill: parent
            // Let clicks pass through to the grid overlay on the left strip.
            anchors.leftMargin: root.showBeatgridEditor ? beatgridPanel.occupiedWidth : 0
            preventStealing: true
            acceptedButtons: Qt.LeftButton

            property real pressMouseX: 0
            property real pressPlayheadSec: 0
            property real lastDragPx: 0
            property bool scrubEngaged: false
            property real scrubDeadzonePx: 0.0

            onPressed: (mouse) => {
                if (root.engine === null) return
                scrubEngaged = false
                lastDragPx = 0
                pressMouseX = mouse.x + (root.showBeatgridEditor ? beatgridPanel.occupiedWidth : 0)
                if (root.beatgridEditMode && mouse.button === Qt.LeftButton) {
                    pressPlayheadSec = root.engine.getVisualPositionQml()
                    return
                }
                pressPlayheadSec = root.engine.getVisualPositionQml()
                root.engine.pauseForScrub(pressPlayheadSec)
            }

            onPositionChanged: (mouse) => {
                if (root.engine === null || root.beatgridEditMode) return
                const dragPx = (mouse.x + (root.showBeatgridEditor ? beatgridPanel.occupiedWidth : 0)) - pressMouseX

                if (!scrubEngaged) {
                    if (Math.abs(dragPx) < scrubDeadzonePx)
                        return
                    scrubEngaged = true
                    // The first move is already measured from pointer-down.
                    // Dropping it makes a short, precise drag produce no sound.
                }

                if (waveItem.effectivePixelsPerSecond <= 0.0)
                    return

                const deltaPx = dragPx - lastDragPx
                lastDragPx = dragPx
                if (Math.abs(deltaPx) < 0.01)
                    return

                // Vinyl pull: drag right = earlier in track (negative delta seconds).
                const deltaSec = waveItem.screenDeltaToSeconds(-deltaPx)
                root.engine.scratchBySeconds(deltaSec)
            }

            onReleased: (mouse) => {
                if (root.engine === null) return
                if (root.beatgridEditMode && mouse.button === Qt.LeftButton && !scrubEngaged) {
                    // Hit testing uses the same configurable anchor as rendering.
                    if (waveItem.effectivePixelsPerSecond > 0) {
                        var wavePos = scrubArea.mapToItem(waveItem, mouse.x, mouse.y)
                        var clickedSec = waveItem.timelineSecondsAtX(
                            wavePos.x, pressPlayheadSec)
                        root.engine.setDownbeatAtPosition(clickedSec)
                    }
                    return
                }
                root.engine.resumeAfterScrub()
                scrubEngaged = false
                lastDragPx = 0
            }

            onCanceled: {
                if (root.engine)
                    root.engine.resumeAfterScrub()
                scrubEngaged = false
                lastDragPx = 0
            }
        }

        MultiPointTouchArea {
            id: waveformTouch
            objectName: "performanceWaveformTouch"
            anchors.fill: scrubArea
            // GestureEvent.grab() also grabs the mouse for the window. Keep
            // the default per-touch ownership so the other deck can scratch.
            mouseEnabled: false
            enabled: !!root.engine && root.engine.hasTrack && !root.beatgridEditMode && !scrubArea.pressed

            readonly property var deck: root.engine
            property var scratchDeck: null
            property int fingerId: -1
            property real lastX: 0
            property bool pinching: false
            property real pinchStartDistance: 0
            property real pinchStartZoom: 0

            function finishScratch() {
                if (scratchDeck) {
                    scratchDeck.resumeAfterScrub()
                    scratchDeck = null
                }
                fingerId = -1
            }

            function resetGesture() {
                finishScratch()
                if (pinching && root.zoomController)
                    root.zoomController.commitZoom()
                pinching = false
                pinchStartDistance = 0
            }

            onTouchUpdated: points => {
                if (points.length === 0) {
                    resetGesture()
                } else if (points.length >= 2) {
                    finishScratch()
                    pinching = true
                    if (points.length !== 2 || !root.zoomController) {
                        pinchStartDistance = 0
                        return
                    }
                    const distance = Math.hypot(points[0].x - points[1].x, points[0].y - points[1].y)
                    if (pinchStartDistance === 0) {
                        if (distance < 1)
                            return
                        pinchStartDistance = distance
                        pinchStartZoom = root.zoomController.zoom
                    } else {
                        root.zoomController.previewZoom(pinchStartZoom * distance / pinchStartDistance)
                    }
                } else if (!pinching) {
                    const finger = points[0]
                    if (fingerId !== finger.pointId) {
                        finishScratch()
                        fingerId = finger.pointId
                        lastX = finger.x
                        return
                    }
                    const delta = finger.x - lastX
                    if (!scratchDeck) {
                        // Leave a stationary first finger free to start a pinch.
                        if (deck.scrubbing || Math.abs(delta) < Application.styleHints.startDragDistance)
                            return
                        scratchDeck = deck
                        scratchDeck.pauseForScrub(scratchDeck.getVisualPositionQml())
                    }
                    lastX = finger.x
                    if (Math.abs(delta) >= 0.01)
                        scratchDeck.scratchBySeconds(waveItem.screenDeltaToSeconds(-delta))
                } else {
                    pinchStartDistance = 0
                }
            }
            onCanceled: resetGesture()
            onVisibleChanged: if (!visible) resetGesture()
            onEnabledChanged: if (!enabled) resetGesture()
            onDeckChanged: resetGesture()
            Component.onDestruction: resetGesture()
        }

        // Mouse wheel and touchpad scrolling zoom the waveform. This is a MouseArea and not a
        // WheelHandler because a handler only accepts the device types it knows, and some
        // systems report touchpads as "unknown". It takes no buttons, so dragging is unaffected.
        MouseArea {
            id: zoomWheel
            objectName: "waveformZoomWheel"
            anchors.fill: scrubArea
            acceptedButtons: Qt.NoButton
            property real pending: 0
            onWheel: wheel => {
                if (!root.zoomController || (wheel.angleDelta.y === 0 && wheel.pixelDelta.y === 0)) {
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
                        root.zoomController.zoomIn()
                    else
                        root.zoomController.zoomOut()
                    pending -= pending > 0 ? 120 : -120
                }
                wheel.accepted = true
            }
        }

        // Keep the timeline on the presentation clock under audio pressure.
        // Raster work has its own pressure gate and can yield independently.
        FrameAnimation {
            running: root.waveformMotionActive
            onTriggered: {
                waveItem.requestUpdate()
                if (slipWaveLoader.item)
                    slipWaveLoader.item.requestUpdate()
            }
        }

        Connections {
            target: (typeof controlClock !== "undefined") ? controlClock : null
            property int pausedTickDivider: 0
            function onWaveformTick() {
                if (root.engine !== null && !root.engine.isPlaying
                        && !root.engine.scratchVisualActive
                        && (++pausedTickDivider % 4) === 0)
                    waveItem.requestUpdate()
            }
        }

        Connections {
            target: root.engine
            function onPlayingChanged() {
                if (!root.engine.isPlaying) waveItem.requestUpdate()
            }
            function onProgressChanged() {
                // The adaptive timer repaints during play/scratch; only refresh when paused idle.
                if (root.engine && !root.engine.isPlaying && !root.engine.scratchVisualActive)
                    waveItem.requestUpdate()
            }
            function onScrubbingChanged() { waveItem.requestUpdate() }
            function onSlipPreviewChanged() {
                waveItem.requestUpdate()
                if (slipWaveLoader.item)
                    slipWaveLoader.item.requestUpdate()
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: parent.height * 0.5
            visible: root.slipRendererReady
            color: "#18000000"
            z: 8
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: root.physicalPixel
            color: UiTheme.separatorSubtle
            z: 22
        }

        Rectangle {
            objectName: "waveformPlayhead"
            x: Math.floor(parent.width * root.playheadPosition * root.renderDpr) / root.renderDpr
            width: root.physicalPixel
            height: parent.height
            color: UiTheme.playhead
            z: 23
        }

        // Grid editor overlays the left edge — does not shift waveform/playhead.
        BeatgridEditorPanel {
            objectName: "beatgridEditorPanel"
            id: beatgridPanel
            visible: root.showBeatgridEditor
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            engine: root.engine
            deckName: root.deckName
            accentColor: UiTheme.deckColor(root.deckName)
        }

        Binding {
            target: root
            property: "beatgridEditMode"
            value: root.showBeatgridEditor && beatgridPanel.editMode
        }

        // An empty deck: a quiet centre line and a hint, instead of a black hole.
        Item {
            objectName: "waveformEmptyState"
            anchors.fill: parent
            z: 5
            visible: !!root.engine && !root.engine.hasTrack && !root.dropHovered
            Rectangle {
                anchors.left: parent.left; anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: 1; color: UiTheme.borderSubtle
            }
            Column {
                // Always to the right of the play line, wherever the user has moved it.
                x: Math.round(parent.width * root.playheadPosition) + 18
                width: Math.max(0, parent.width - x - 12)
                anchors.bottom: parent.verticalCenter; anchors.bottomMargin: 10
                spacing: 4
                Text {
                    width: parent.width; elide: Text.ElideRight
                    text: qsTr("DECK %1  ·  NO TRACK").arg(root.deckName)
                    color: UiTheme.textMuted; opacity: 0.8
                    font.pixelSize: Math.max(11, Math.min(15, root.height * 0.06)); font.letterSpacing: 2; font.weight: Font.DemiBold
                }
                Text {
                    width: parent.width; elide: Text.ElideRight
                    text: qsTr("Drag a track here or load one from the library")
                    color: UiTheme.textMuted; opacity: 0.55
                    font.pixelSize: Math.max(10, Math.min(13, root.height * 0.05))
                }
            }
        }

        // Same file doubled on multiple playing decks — comb-filtering hint.
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 22
            z: 30
            visible: root.sameTrackDoubleHint
            color: UiTheme.orangeDim

            Text {
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.leftMargin: 8
                anchors.right: parent.right
                anchors.rightMargin: 8
                text: "Same track on multiple decks — may sound thin (comb filtering). Nudge, EQ, or polarity (−)."
                color: UiTheme.cue
                font.pixelSize: 9
                elide: Text.ElideRight
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        z: 50
        color: UiTheme.sync
        opacity: root.dropHovered ? 0.08 : 0.0
        Behavior on opacity { NumberAnimation { duration: 80 } }
    }
    Rectangle {
        anchors.fill: parent
        z: 50
        color: "transparent"
        border.color: UiTheme.sync
        border.width: 2
        visible: root.dropHovered
    }

    Rectangle {
        objectName: "inputExternalWaveformOverlay"
        anchors.fill: parent
        z: 50
        visible: root.engine ? root.engine.inputExternal : false
        color: "#99101214"

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => wheel.accepted = true
        }
    }
}
