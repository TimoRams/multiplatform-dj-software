import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import DJSoftware

Item {
    id: root
    clip: true
    property var deckAEngine: null
    property var deckBEngine: null
    property var fx: null
    property real waveformZoom: 0.22
    property string selectedDeck: "A"
    // "A" or "B" shows only that deck at full height (single-player mode).
    property string singleDeck: ""
    // Letter (A-D) shown for the single player's deck.
    // Letters shown for the two decks (the player slots, e.g. B and D).
    property string letterA: "A"
    property string letterB: "B"
    property string leftPanel: "deck" // closed | deck | grid
    property bool rightPanelOpen: false
    property bool panelStateReady: false
    Component.onCompleted: {
        if (typeof settingsManager !== "undefined" && settingsManager && !singleMode)
            rightPanelOpen = settingsManager.getUiState("performanceFxPanelOpen", "0") === "1"
        if (singleMode)
            collapseSidePanels()
        panelStateReady = true
    }
    onRightPanelOpenChanged: {
        if (panelStateReady && !singleMode && typeof settingsManager !== "undefined" && settingsManager)
            settingsManager.setUiState("performanceFxPanelOpen", rightPanelOpen ? "1" : "0")
    }
    // Single player: the deck info and effects panels start out of the way
    // (they can still be opened with their handles).
    function collapseSidePanels() {
        leftPanel = "closed"
        rightPanelOpen = false
    }
    onSingleModeChanged: if (singleMode) collapseSidePanels()

    readonly property real panelWidth: UiTheme.px(wideLayout ? 232 : 208)
    readonly property real handleWidth: UiTheme.touchTarget
    readonly property bool wideLayout: UiTheme.layoutProfile(width,
        Window.window ? Window.window.height : height, UiTheme.scale) === "wide"
    property real leftPanelReveal: leftPanel === "closed" ? 0.0 : 1.0
    property real rightPanelReveal: rightPanelOpen ? 1.0 : 0.0
    readonly property var selectedEngine: selectedDeck === "A" ? deckAEngine : deckBEngine
    readonly property real renderDpr: {
        var value = Screen.devicePixelRatio
        return isFinite(value) && value > 0 ? value : 1.0
    }
    readonly property real separatorHeight:
        Math.max(1.0 / renderDpr, Math.round(2.0 * renderDpr) / renderDpr)
    readonly property bool singleMode: singleDeck === "A" || singleDeck === "B"
    readonly property real deckAHeight: singleMode ? (singleDeck === "A" ? height : 0)
        : Math.floor(Math.max(0, height - separatorHeight) * renderDpr * 0.5) / renderDpr
    readonly property real deckBY: singleMode ? 0 : deckAHeight + separatorHeight

    function toggleDeckPanel() { leftPanel = leftPanel === "deck" ? "closed" : "deck" }
    function openGrid(deck) { selectedDeck = deck; leftPanel = "grid" }
    function closeLeftPanel() { leftPanel = "closed" }

    component PerformanceText: Text {
        font.family: UiTheme.uiFontFamily
        renderType: Text.QtRendering
    }

    component PerformanceScroll: Flickable {
        clip: true
        contentWidth: width
        flickableDirection: Flickable.VerticalFlick
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
    }

    component PerformanceActionButton: Button {
        required property string label
        required property real rowHeight
        required property color accent
        property bool active: false
        text: label
        accentColor: accent
        emphasized: active
        labelSize: 12
        Layout.fillWidth: true
        Layout.preferredHeight: Math.max(UiTheme.touchTarget, rowHeight)
        Layout.minimumHeight: Math.max(UiTheme.touchTarget, rowHeight)
        ToolTip.visible: hovered
        ToolTip.delay: 600
        ToolTip.text: label
    }

    component PerformanceLevelDial: Item {
        id: dial
        property real amount: 0
        property color accent: UiTheme.blue
        property bool engaged: false
        signal edited(real amount)
        readonly property real arcRadius: Math.max(1, Math.min(width, height) / 2 - UiTheme.space3)
        readonly property real startAngle: 135
        readonly property real sweepAngle: 270
        readonly property real valueSweep: sweepAngle * Math.max(0, Math.min(1, amount))
        readonly property color ink: engaged ? accent : UiTheme.textSecondary

        Shape {
            anchors.fill: parent
            antialiasing: true

            ShapePath {
                fillColor: "transparent"
                strokeColor: UiTheme.borderStrong
                strokeWidth: UiTheme.px(3)
                capStyle: ShapePath.RoundCap
                PathAngleArc {
                    centerX: dial.width / 2
                    centerY: dial.height / 2
                    radiusX: dial.arcRadius
                    radiusY: dial.arcRadius
                    startAngle: dial.startAngle
                    sweepAngle: dial.sweepAngle
                }
            }
            ShapePath {
                fillColor: "transparent"
                strokeColor: dial.ink
                strokeWidth: UiTheme.px(3)
                capStyle: ShapePath.RoundCap
                PathAngleArc {
                    centerX: dial.width / 2
                    centerY: dial.height / 2
                    radiusX: dial.arcRadius
                    radiusY: dial.arcRadius
                    startAngle: dial.startAngle
                    sweepAngle: dial.valueSweep
                }
            }
        }

        Rectangle {
            readonly property real angle: (dial.startAngle + dial.valueSweep) * Math.PI / 180
            width: UiTheme.space4
            height: width
            x: (dial.width - width) / 2 + Math.cos(angle) * dial.arcRadius
            y: (dial.height - height) / 2 + Math.sin(angle) * dial.arcRadius
            radius: width / 2
            color: dial.ink
            antialiasing: true
        }

        Column {
            anchors.centerIn: parent
            spacing: 3
            PerformanceText {
                anchors.horizontalCenter: parent.horizontalCenter
                text: Math.round(dial.amount * 100) + "%"
                color: UiTheme.textPrimary
                font.pixelSize: Math.max(12, Math.min(32, dial.width * 0.23))
                font.weight: Font.Medium
            }
            PerformanceText {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: dial.width >= 96
                text: qsTr("Level / depth"); color: UiTheme.textSecondary
                font.pixelSize: UiTheme.fontLabel
            }
        }
        MouseArea {
            objectName: "fxLevelDialInput"
            anchors.fill: parent
            cursorShape: Qt.SizeVerCursor
            preventStealing: true
            property real startY: 0
            property real startAmount: 0
            onPressed: (mouse) => { startY = mouse.y; startAmount = dial.amount }
            onPositionChanged: (mouse) => {
                if (pressed) dial.edited(Math.max(0, Math.min(1, startAmount + (startY - mouse.y) / 150)))
            }
            onDoubleClicked: dial.edited(0)
            onWheel: (wheel) => {
                dial.edited(Math.max(0, Math.min(1, dial.amount + wheel.angleDelta.y / 120 * 0.025)))
                wheel.accepted = true
            }
        }
    }

    component PerformanceBeatgridPanel: Rectangle {
        id: root

        property var engine: null
        property string deckName: "A"
        signal closeRequested()
        implicitHeight: gridContent.implicitHeight + 2

        readonly property int headerHeight: 32
        readonly property int rowHeight: 32
        readonly property int panelMargin: 10
        readonly property color accentColor: UiTheme.deckColor(deckName)

        color: UiTheme.inspectorSurface
        border.color: UiTheme.borderSubtle
        border.width: 1
        radius: 0



        PerformanceScroll {
            id: gridScroll
            objectName: "gridScroll"
            anchors.fill: parent
            anchors.margins: 1
            contentHeight: gridContent.height
        }
        ColumnLayout {
            id: gridContent
            parent: gridScroll.contentItem
            width: gridScroll.width
            height: implicitHeight
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: root.headerHeight
                Layout.minimumHeight: root.headerHeight
                color: Qt.rgba(1, 1, 1, 0.06)
                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 2
                    color: root.accentColor
                }
                PerformanceText {
                    anchors.left: parent.left; anchors.leftMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: "‹"
                    color: UiTheme.textSecondary; font.pixelSize: 24
                }
                PerformanceText {
                    anchors.left: parent.left; anchors.leftMargin: 36
                    anchors.right: parent.right; anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    text: "BEATGRID  ·  DECK " + root.deckName
                    color: UiTheme.textPrimary; font.pixelSize: 12; font.weight: Font.DemiBold
                    font.letterSpacing: 0.8
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignHCenter
                }
                MouseArea { anchors.fill: parent; onClicked: root.closeRequested() }
            }

            RowLayout {
                Layout.fillWidth: true; Layout.preferredHeight: root.rowHeight
                Layout.minimumHeight: root.rowHeight
                Layout.leftMargin: root.panelMargin; Layout.rightMargin: root.panelMargin
                PerformanceText { text: "TEMPO"; color: UiTheme.textLabel; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 0.5 }
                Item { Layout.fillWidth: true }
                PerformanceText {
                    Layout.maximumWidth: Math.max(56, parent.width - 82)
                    text: root.engine && root.engine.trackData && root.engine.trackData.isBpmAnalyzed
                          ? root.engine.trackData.bpm.toFixed(2) + " BPM" : "BPM —"
                    color: UiTheme.textPrimary; font.pixelSize: 18
                    elide: Text.ElideRight; horizontalAlignment: Text.AlignRight
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: UiTheme.borderSubtle }

            Text {
                visible: root.engine && root.engine.readOnlyExternalTrack
                Layout.fillWidth: true
                Layout.leftMargin: root.panelMargin
                Layout.rightMargin: root.panelMargin
                text: root.engine && root.engine.externalGridEditMessage !== undefined
                    ? root.engine.externalGridEditMessage : ""
                color: UiTheme.textSecondary
                font.pixelSize: 10
                wrapMode: Text.WordWrap
            }

            GridLayout {
                Layout.fillWidth: true
                Layout.leftMargin: root.panelMargin; Layout.rightMargin: root.panelMargin
                Layout.topMargin: root.panelMargin
                columns: 2
                columnSpacing: 4; rowSpacing: 4
                PerformanceActionButton {
                    rowHeight: root.rowHeight
                    enabled: !root.engine || !root.engine.readOnlyExternalTrack || root.engine.externalGridShiftAllowed
                    accent: root.accentColor; label: "÷2 BPM"; onClicked: if (root.engine) root.engine.halveBpm() }
                PerformanceActionButton {
                    rowHeight: root.rowHeight
                    enabled: !root.engine || !root.engine.readOnlyExternalTrack || root.engine.externalGridShiftAllowed
                    accent: root.accentColor; label: "×2 BPM"; onClicked: if (root.engine) root.engine.doubleBpm() }
                PerformanceActionButton {
                        objectName: "gridNudgeMinusBeat"
                        rowHeight: root.rowHeight
                        enabled: !root.engine || !root.engine.readOnlyExternalTrack || root.engine.externalGridShiftAllowed
                    accent: root.accentColor; label: "− 1 BEAT"; onClicked: if (root.engine) root.engine.nudgeBeatgridBeats(-1) }
                PerformanceActionButton {
                    rowHeight: root.rowHeight
                    enabled: !root.engine || !root.engine.readOnlyExternalTrack || root.engine.externalGridShiftAllowed
                    accent: root.accentColor; label: "+ 1 BEAT"; onClicked: if (root.engine) root.engine.nudgeBeatgridBeats(1) }
                PerformanceActionButton {
                    rowHeight: root.rowHeight
                    enabled: !root.engine || !root.engine.readOnlyExternalTrack || root.engine.externalGridShiftAllowed
                    accent: root.accentColor; label: "− 10 ms"; onClicked: if (root.engine) root.engine.nudgeBeatgridMs(-10) }
                PerformanceActionButton {
                    rowHeight: root.rowHeight
                    enabled: !root.engine || !root.engine.readOnlyExternalTrack || root.engine.externalGridShiftAllowed
                    accent: root.accentColor; label: "+ 10 ms"; onClicked: if (root.engine) root.engine.nudgeBeatgridMs(10) }
                PerformanceActionButton {
                    rowHeight: root.rowHeight
                    enabled: !root.engine || !root.engine.readOnlyExternalTrack || root.engine.externalGridShiftAllowed
                    accent: root.accentColor; label: "SET DOWNBEAT"; onClicked: if (root.engine) root.engine.setDownbeatAtCurrentPosition() }
                PerformanceActionButton {
                    objectName: "gridLockButton"
                    rowHeight: root.rowHeight
                    accent: root.accentColor
                    label: root.engine && root.engine.beatgridLocked ? "GRID LOCKED" : "LOCK GRID"
                    active: root.engine && root.engine.beatgridLocked
                    onClicked: if (root.engine) root.engine.beatgridLocked = !root.engine.beatgridLocked
                }
            }

        }
    }

    component PerformanceDeckQuickPanel: Rectangle {
        id: root

        property var engine: null
        property string deckName: "A"
        property bool selected: false
        signal selectedRequested()
        signal gridRequested()
        implicitHeight: deckContent.implicitHeight + 2 * verticalPadding + 2

        readonly property int horizontalPadding: 5
        readonly property int verticalPadding: 4
        readonly property real contentScale: Math.min(1, Math.max(1, deckScroll.height - 2 * verticalPadding)
                                                        / Math.max(1, deckContent.implicitHeight))
        // Short columns (two decks per window) drop the least useful row and tighten the others, so the
        // text stays at its real size instead of being scaled down to fit.
        readonly property bool compact: deckScroll.height < 200
        readonly property int rowSpacing: compact ? 1 : 2
        readonly property int bpmTenths: engine && engine.currentBpm > 0
                                        ? Math.round(engine.currentBpm * 10) : 0
        readonly property color panelText: UiTheme.textPrimary
        readonly property color mutedText: UiTheme.textSecondary
        readonly property color lineColor: UiTheme.borderSubtle
        readonly property color rowColor: UiTheme.inspectorInset
        readonly property color accentColor: UiTheme.deckColor(deckName)
        readonly property color playingColor: UiTheme.play
        readonly property bool externalSourceTrack: engine && engine.hasTrack
                                                    && engine.readOnlyExternalTrack
        readonly property string usbPathRecovery: externalSourceTrack ? (engine.usbPathRecovery || "") : ""
        readonly property color sourceColor: externalSourceTrack ? UiTheme.blue : UiTheme.textSecondary

        // Ejecting mid-playback would cut the output, so the button only arms once
        // the deck is stopped — paused, or sitting at the end of the track.
        readonly property bool canEject: engine && engine.hasTrack && !engine.isPlaying

        color: UiTheme.inspectorSurface
        border.color: lineColor
        border.width: 1
        radius: 0

        function loadedSourceLabel() {
            if (!engine || !engine.hasTrack)
                return "NO SOURCE"
            if (!engine.readOnlyExternalTrack)
                return "LOCAL"
            if (usbPathRecovery)
                return qsTr("USB-Pfad rekonstruiert")

            var sourceId = engine.externalSourceId || ""
            if (typeof deviceLibraryManager !== "undefined" && deviceLibraryManager) {
                var devices = deviceLibraryManager.devices
                for (var index = 0; index < devices.length; ++index) {
                    var device = devices[index]
                    if (String(device.id) === String(sourceId))
                        return "USB " + (index + 1)
                               + (device.name ? " · " + device.name : "")
                }
            }
            return "USB"
        }

        PerformanceScroll {
            id: deckScroll
            objectName: "deckScroll"
            anchors.fill: parent
            anchors.margins: 1
            contentHeight: height
            interactive: false
            ScrollBar.vertical.policy: ScrollBar.AlwaysOff
        }
        ColumnLayout {
            id: deckContent
            parent: deckScroll.contentItem
            x: root.horizontalPadding
            y: root.verticalPadding
            transformOrigin: Item.TopLeft
            scale: root.contentScale
            width: Math.max(0, deckScroll.width - 2 * root.horizontalPadding) / scale
            height: Math.max(1, deckScroll.height - 2 * root.verticalPadding) / scale
            spacing: root.rowSpacing

            // ── Deck header ─────────────────────────────────────────────────────
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: root.compact ? 22 : 24
                Layout.minimumHeight: root.compact ? 22 : 24
                color: "transparent"

                Rectangle {
                    id: deckChip
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 7
                    width: 3; height: 18
                    opacity: root.selected ? 1.0 : 0.4
                    color: root.accentColor
                }

                PerformanceText {
                    anchors.left: deckChip.right
                    anchors.leftMargin: 7
                    anchors.verticalCenter: parent.verticalCenter
                    text: "DECK " + root.deckName
                    color: root.panelText
                    font.pixelSize: 13; font.weight: Font.DemiBold; font.letterSpacing: 0.8
                }

                PerformanceText {
                    id: deckState
                    anchors.right: ejectButton.left
                    anchors.rightMargin: 7
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.engine && root.engine.isPlaying ? "PLAYING" : "READY"
                    color: root.engine && root.engine.isPlaying ? root.playingColor : root.mutedText
                    font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 0.6
                }

                // Eject sits directly beside the state caption, where the player is
                // reporting that it is not currently playing anything.
                Item {
                    id: ejectButton
                    anchors.right: parent.right
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    width: 24; height: 24
                    opacity: root.canEject ? 1.0 : 0.28

                    Canvas {
                        id: ejectGlyph
                        anchors.centerIn: parent
                        width: 13; height: 13
                        property color glyphColor: ejectArea.containsMouse && root.canEject
                                                   ? UiTheme.blue : root.panelText
                        onGlyphColorChanged: requestPaint()
                        onPaint: {
                            var ctx = getContext("2d")
                            ctx.reset()
                            ctx.fillStyle = glyphColor
                            ctx.beginPath()
                            ctx.moveTo(width * 0.5, 0)
                            ctx.lineTo(width, height * 0.62)
                            ctx.lineTo(0, height * 0.62)
                            ctx.closePath()
                            ctx.fill()
                            ctx.fillRect(0, height * 0.79, width, height * 0.21)
                        }
                    }

                    MouseArea {
                        id: ejectArea
                        objectName: "deckEjectArea"
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: root.canEject
                        onClicked: if (root.engine) root.engine.ejectTrack()
                    }
                }

                MouseArea {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.right: ejectButton.left
                    onClicked: root.selectedRequested()
                }
            }

            Rectangle {
                id: trackDisplay
                objectName: "sidebarTrackDisplay"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: root.compact ? 38 : 42
                Layout.minimumHeight: root.compact ? 38 : 42
                color: "transparent"
                Column {
                    anchors.left: parent.left; anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: coverShell.visible ? 6 : 1
                    Item {
                        id: coverShell
                        width: parent.width
                        height: Math.min(112, Math.max(0, trackDisplay.height - 68))
                        visible: trackDisplay.height >= 124
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: parent.height; height: width; radius: 0
                            color: root.rowColor
                            border.color: root.lineColor
                            Rectangle {
                                anchors.centerIn: parent
                                width: parent.width * 0.6; height: width; radius: width / 2
                                color: "transparent"; border.color: UiTheme.borderStrong
                                Rectangle {
                                    anchors.centerIn: parent; width: 6; height: 6; radius: width / 2
                                    color: root.mutedText
                                }
                            }
                            Image {
                                anchors.fill: parent
                                source: root.visible && coverShell.visible && root.engine
                                        ? (root.engine.coverArtUrl || "") : ""
                                sourceSize: Qt.size(256, 256)
                                asynchronous: true; cache: true
                                fillMode: Image.PreserveAspectFit
                            }
                        }
                    }
                    PerformanceText {
                        width: parent.width
                        objectName: "deckTrackTitle"
                        text: root.engine && root.engine.hasTrack
                              ? (root.engine.trackTitle || "Untitled track") : "No track loaded"
                        color: root.panelText
                        font.pixelSize: root.compact ? 13 : 14; font.weight: Font.DemiBold
                        wrapMode: Text.Wrap
                        maximumLineCount: trackDisplay.height >= 124 ? 2 : 1
                        elide: Text.ElideRight
                    }
                    PerformanceText {
                        width: parent.width
                        objectName: "deckTrackArtist"
                        readonly property string reloadNotice: root.engine ? (root.engine.analysisReloadNotice || "") : ""
                        text: reloadNotice || (root.engine && root.engine.hasTrack
                              ? (root.engine.trackArtist || "Unknown artist") : "Load a track to begin")
                        color: reloadNotice ? UiTheme.warning : root.mutedText
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                    PerformanceText {
                        width: parent.width
                        objectName: "deckTrackSource"
                        visible: !root.compact
                        text: root.loadedSourceLabel()
                        color: root.usbPathRecovery ? UiTheme.warning : UiTheme.textLabel
                        font.pixelSize: 10
                        font.capitalization: Font.AllUppercase
                        elide: Text.ElideRight
                        Accessible.description: root.usbPathRecovery
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    hoverEnabled: root.usbPathRecovery.length > 0
                    ToolTip.visible: (containsMouse || pressed) && root.usbPathRecovery.length > 0
                    ToolTip.delay: 350
                    ToolTip.text: root.usbPathRecovery
                    onClicked: root.selectedRequested()
                }
            }

            // ── BPM ─────────────────────────────────────────────────────────────
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: root.compact ? 38 : Math.min(52, Math.max(32, root.height * 0.13))
                Layout.minimumHeight: root.compact ? 38 : 32
                color: root.rowColor
                PerformanceText {
                    anchors.left: parent.left; anchors.leftMargin: 9
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: -7
                    text: "BPM"; color: UiTheme.textLabel
                    font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 0.6
                }
                PerformanceText {
                    anchors.left: parent.left; anchors.leftMargin: 9
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: 7
                    width: 80
                    textFormat: Text.StyledText
                    text: "KEY  " + (root.engine && root.engine.trackKey
                          ? "<b><font color='" + UiTheme.camelotColor(root.engine.trackKey) + "'>" + root.engine.trackKey + "</font></b>" : "—")
                    color: root.mutedText; font.pixelSize: 12
                    elide: Text.ElideRight
                }
                // Split so the decimal stays small, the way a player prints a tempo.
                PerformanceText {
                    id: bpmDecimals
                    objectName: "bpmDecimals"
                    anchors.right: parent.right; anchors.rightMargin: 9
                    anchors.baseline: bpmWhole.baseline
                    text: root.bpmTenths > 0 ? "." + (root.bpmTenths % 10) : ".-"
                    color: root.panelText; font.pixelSize: 14
                }
                PerformanceText {
                    id: bpmWhole
                    objectName: "bpmWhole"
                    anchors.right: bpmDecimals.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.bpmTenths > 0 ? Math.floor(root.bpmTenths / 10).toString() : "---"
                    color: root.panelText; font.pixelSize: 26; font.weight: Font.DemiBold
                }
                MouseArea { anchors.fill: parent; onClicked: root.selectedRequested() }
            }

            Rectangle {
                objectName: "bpmSeparator"
                Layout.fillWidth: true
                Layout.minimumHeight: 1
                Layout.preferredHeight: 1
                Layout.maximumHeight: 1
                color: root.lineColor
            }

            // ── BEAT JUMP ───────────────────────────────────────────────────────
            Rectangle {
                Layout.fillWidth: true; Layout.preferredHeight: 28
                Layout.minimumHeight: 28
                color: root.rowColor
                PerformanceText {
                    anchors.left: parent.left; anchors.leftMargin: 9
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: jumpMinus.left; anchors.rightMargin: 6
                    text: "JUMP"; color: UiTheme.textLabel; lineHeight: 0.95
                    font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 0.6
                    elide: Text.ElideRight
                }
                Rectangle {
                    id: jumpMinus
                    objectName: "beatJumpMinus"
                    anchors.right: jumpValue.left; anchors.rightMargin: 3
                    anchors.verticalCenter: parent.verticalCenter
                    width: 24; height: 24
                    color: UiTheme.surface; border.color: root.lineColor; border.width: 1
                    PerformanceText { anchors.centerIn: parent; text: "−"; color: root.panelText; font.pixelSize: 13 }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: if (root.engine)
                            root.engine.beatJumpBeats = Math.max(0.5, root.engine.beatJumpBeats / 2)
                    }
                }
                PerformanceText {
                    id: jumpValue
                    anchors.right: jumpPlus.left; anchors.rightMargin: 3
                    anchors.verticalCenter: parent.verticalCenter
                    width: 30
                    height: 24
                    text: root.engine ? root.engine.beatJumpBeats.toString() : "4"; color: root.panelText
                    font.pixelSize: 15
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    MouseArea { anchors.fill: parent; onClicked: if (root.engine) root.engine.beatJump(root.engine.beatJumpBeats) }
                }
                Rectangle {
                    id: jumpPlus
                    anchors.right: parent.right; anchors.rightMargin: 7
                    anchors.verticalCenter: parent.verticalCenter
                    width: 24; height: 24
                    color: UiTheme.surface; border.color: root.lineColor; border.width: 1
                    PerformanceText { anchors.centerIn: parent; text: "+"; color: root.panelText; font.pixelSize: 13 }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: if (root.engine)
                            root.engine.beatJumpBeats = Math.min(64, root.engine.beatJumpBeats * 2)
                    }
                }
            }

            // ── Quantize ────────────────────────────────────────────────────────
            RowLayout {
                Layout.fillWidth: true
                spacing: 2
                Repeater {
                    model: [{label: "MEM −", action: -1}, {label: "MEM +", action: 1}, {label: "STORE", action: 0}]
                    Button {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredWidth: 1
                        Layout.preferredHeight: root.compact ? 28 : 32
                        Layout.maximumHeight: root.compact ? 28 : 32
                        text: modelData.label
                        leftPadding: 2; rightPadding: 2
                        labelSize: 11
                        enabled: root.engine && root.engine.hasTrack
                        Accessible.name: modelData.action === 0 ? "Store memory cue" : (modelData.action < 0 ? "Previous memory cue" : "Next memory cue")
                        onClicked: {
                            if (modelData.action === 0) root.engine.storeMemoryCue()
                            else root.engine.jumpMemoryCue(modelData.action)
                        }
                    }
                }
                Button {
                    objectName: "deckGridButton"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 1
                    Layout.preferredHeight: root.compact ? 28 : 32
                    Layout.maximumHeight: root.compact ? 28 : 32
                    text: qsTr("Grid")
                    leftPadding: 2; rightPadding: 2
                    labelSize: 11
                    enabled: root.engine && root.engine.hasTrack
                    Accessible.name: qsTr("Edit beatgrid")
                    onClicked: root.gridRequested()
                }
            }
            Rectangle {
                objectName: "quantizeRow"
                // The transport bar has a quantize button; short columns spend the space on bigger text instead.
                visible: !root.compact
                Layout.fillWidth: true; Layout.preferredHeight: 26
                Layout.minimumHeight: 26
                color: root.rowColor
                PerformanceText {
                    anchors.left: parent.left; anchors.leftMargin: 9
                    anchors.verticalCenter: parent.verticalCenter
                    text: "QUANTIZE"
                    color: root.engine && root.engine.quantizeEnabled ? root.accentColor : root.mutedText
                    font.pixelSize: 12; font.weight: Font.DemiBold
                }
                PerformanceText {
                    anchors.right: parent.right; anchors.rightMargin: 9
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.engine && root.engine.quantizeEnabled ? "ON" : "OFF"
                    color: root.engine && root.engine.quantizeEnabled ? root.panelText : root.mutedText
                    font.pixelSize: 12; font.weight: Font.DemiBold
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: if (root.engine) root.engine.quantizeEnabled = !root.engine.quantizeEnabled
                }
            }
        }
    }

    component FxButton: Button {
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.preferredHeight: UiTheme.fieldHeight("compact")
        Layout.minimumHeight: UiTheme.fieldHeight("compact")
        density: "compact"
        variant: "outline"
        hoverEnabled: true
        leftPadding: UiTheme.space1
        rightPadding: UiTheme.space1
        labelSize: 11
    }

    component PerformanceBeatFxPanel: Rectangle {
        id: root
        property var fx: null
        signal closeRequested()
        implicitHeight: fxContent.implicitHeight + 2 * verticalPadding + 2

        readonly property int horizontalPadding: UiTheme.space4
        readonly property int verticalPadding: UiTheme.space2
        readonly property real contentScale: Math.min(1, Math.max(1, fxScroll.height - 2 * verticalPadding)
                                                        / Math.max(1, fxContent.implicitHeight))
        readonly property int headerHeight: UiTheme.controlHeightNormal
        readonly property color panelText: UiTheme.textPrimary
        readonly property color mutedText: UiTheme.textSecondary
        readonly property color lineColor: UiTheme.borderSubtle
        readonly property color activeColor: UiTheme.blue

        readonly property bool expandedMixControl: height >= UiTheme.px(400)
        readonly property bool percentParameter: fx && fx.effectType1 === "Reverb"
        readonly property bool timingRelevant: fx && ["Echo", "Low Cut Echo", "MT Delay", "Multi-Tap Delay",
            "Spiral", "Flanger", "Phaser", "Trans", "Tremolo", "Enigma Jet", "Roll", "Slip Roll",
            "Roll Out", "Mobius Saw", "Mobius Tri"].indexOf(fx.effectType1) >= 0
        readonly property var beatDivisions: fx && typeof fx.beatDivisionOptions === "function"
            ? fx.beatDivisionOptions(fx.effectType1) : [
            { label: "1/16", value: 0.0625 }, { label: "1/8", value: 0.125 },
            { label: "1/4", value: 0.25 }, { label: "1/2", value: 0.5 },
            { label: "1", value: 1.0 }, { label: "2", value: 2.0 }, { label: "4", value: 4.0 }
        ]
        readonly property var divisions: percentParameter
            ? fx.reverbSizeSteps.map(function(value) {
                return { label: Math.round(value * 100) + "%", value: value }
            }) : beatDivisions
        readonly property bool wrapDivisions: !percentParameter && divisions[0].value < 0
        readonly property real currentDiv: fx
            ? (percentParameter ? fx.primaryParam1 : fx.beatDiv1) : 0.25
        readonly property int currentDivIndex: {
            var index = 0
            var nearest = Number.MAX_VALUE
            for (var i = 0; i < divisions.length; ++i) {
                var distance = Math.abs(currentDiv - divisions[i].value)
                if (distance < nearest) { nearest = distance; index = i }
            }
            return index
        }
        readonly property real effectMs: {
            var bpm = fx && fx.displayBpm1 > 0 ? fx.displayBpm1 : 0
            return bpm > 0 ? Math.abs(divisions[currentDivIndex].value) * 60000 / bpm : 0
        }
        readonly property int bandMask: fx ? (fx.bandMask1 ?? 7) : 7
        // The unit's own engage flag, not a guess derived from the mix amount.
        // Reading it off wetDry1 meant a mix of zero — the resting position of the
        // hardware LEVEL knob — looked identical to "off", so pressing ON appeared
        // to do nothing.
        readonly property bool effectOn: fx && fx.effectType1 !== "---" && fx.enabled1

        color: UiTheme.inspectorSurface
        border.color: lineColor
        border.width: 1
        radius: 0

        readonly property var effectOptions: ["Echo", "Reverb", "Flanger", "Roll", "Phaser",
            "Low Cut Echo", "MT Delay", "Spiral", "Trans", "Enigma Jet", "Stretch", "Slip Roll",
            "Mobius Saw", "Mobius Tri", "---"]

        function selectNextEffect() {
            if (!fx) return
            var index = effectOptions.indexOf(fx.effectType1)
            fx.setEffectType(1, effectOptions[(index + 1) % effectOptions.length])
        }

        // ON needs a selected effect: raising the mix on a slot still set to "---"
        // is silent, so the button would look dead. The mix amount itself is left
        // alone — switching back on restores whatever the user had dialled in.
        function toggleEffect() {
            if (!fx) return
            if (effectOn) {
                fx.setUnitEnabled(1, false)
                return
            }
            if (fx.effectType1 === "---")
                fx.setEffectType(1, effectOptions[0])
            fx.setUnitEnabled(1, true)
        }

        function setDivisionIndex(index) {
            if (!fx) return
            index = Math.max(0, Math.min(divisions.length - 1, index))
            if (percentParameter)
                fx.setPrimaryParam(1, divisions[index].value)
            else {
                fx.setBeatDivision(1, divisions[index].value)
                fx.setSyncEnabled(1, true)
            }
        }

        // Dragging the mix is a request to hear the effect, so it engages the unit
        // explicitly. The amount itself never engages anything on its own — a
        // hardware knob streams its resting position and would switch FX on unasked.
        function setMix(amount) {
            if (!fx) return
            amount = Math.max(0, Math.min(1, amount))
            fx.setWetDry(1, amount)
            if (amount > 0.001 && !fx.enabled1) {
                if (fx.effectType1 === "---")
                    fx.setEffectType(1, effectOptions[0])
                fx.setUnitEnabled(1, true)
            }
        }

        PerformanceScroll {
            id: fxScroll
            objectName: "fxScroll"
            anchors.fill: parent
            anchors.margins: 1
            contentHeight: height
            interactive: false
            ScrollBar.vertical.policy: ScrollBar.AlwaysOff
        }
        ColumnLayout {
            id: fxContent
            parent: fxScroll.contentItem
            x: root.horizontalPadding
            y: root.verticalPadding
            transformOrigin: Item.TopLeft
            scale: root.contentScale
            width: Math.max(0, fxScroll.width - 2 * root.horizontalPadding) / scale
            height: Math.max(1, fxScroll.height - 2 * root.verticalPadding) / scale
            spacing: UiTheme.space2

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: root.headerHeight
                Layout.minimumHeight: root.headerHeight

                PerformanceText {
                    Layout.fillWidth: true
                    text: qsTr("Beat FX")
                    color: root.panelText
                    font.pixelSize: UiTheme.fontBody
                    font.weight: Font.DemiBold
                }

                IconButton {
                    objectName: "fxPanelClose"
                    glyph: "close"
                    variant: "ghost"
                    density: "compact"
                    Layout.preferredWidth: root.headerHeight
                    Layout.preferredHeight: root.headerHeight
                    Accessible.name: qsTr("Close Beat FX")
                    ToolTip.visible: hovered
                    ToolTip.text: Accessible.name
                    onClicked: root.closeRequested()
                }
            }

            FxButton {
                id: effectSelector
                objectName: "fxCycleEffect"
                Layout.preferredHeight: UiTheme.px(42)
                Layout.minimumHeight: UiTheme.px(42)
                leftPadding: UiTheme.space4
                rightPadding: UiTheme.space4
                text: root.fx && root.fx.effectType1 !== "---" ? root.fx.effectType1 : qsTr("Select effect")
                Accessible.name: qsTr("Effect · %1").arg(text)
                enabled: !!root.fx
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Select next effect")
                onClicked: root.selectNextEffect()

                contentItem: Item {
                    Column {
                        anchors.left: parent.left
                        anchors.right: effectChevron.left
                        anchors.rightMargin: UiTheme.space2
                        anchors.verticalCenter: parent.verticalCenter

                        PerformanceText {
                            text: qsTr("Effect")
                            color: UiTheme.textSecondary
                            font.pixelSize: UiTheme.fontLabel
                        }
                        PerformanceText {
                            width: parent.width
                            text: effectSelector.text
                            elide: Text.ElideRight
                            color: root.panelText
                            font.pixelSize: UiTheme.fontValue
                            font.weight: Font.DemiBold
                        }
                    }

                    UiIcon {
                        id: effectChevron
                        kind: "chevronRight"
                        ink: effectSelector.labelColor
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: UiTheme.iconSmall
                        height: width
                    }
                }
            }

            FxButton {
                id: tempoSync
                objectName: "fxTempoSyncRow"
                Layout.preferredHeight: UiTheme.controlHeightNormal
                leftPadding: UiTheme.space4
                rightPadding: UiTheme.space4
                text: qsTr("Tempo sync")
                opacity: root.timingRelevant ? 1.0 : 0.5
                checked: !!root.fx && root.fx.syncEnabled1
                enabled: !!root.fx
                ToolTip.visible: hovered
                ToolTip.text: text
                onClicked: root.fx.setSyncEnabled(1, !root.fx.syncEnabled1)

                contentItem: RowLayout {
                    spacing: UiTheme.space2
                    PerformanceText {
                        Layout.fillWidth: true
                        text: qsTr("Tempo")
                        color: UiTheme.textSecondary
                        font.pixelSize: UiTheme.fontMetadata
                    }
                    PerformanceText {
                        text: root.fx && root.fx.displayBpm1 > 0 ? root.fx.displayBpm1.toFixed(1) : "—"
                        color: root.panelText
                        font.family: UiTheme.numericFontFamily
                        font.pixelSize: UiTheme.fontValue
                        font.weight: Font.Medium
                    }
                    PerformanceText {
                        text: root.fx && root.fx.manualBpm1 ? qsTr("Tap BPM") : qsTr("Auto BPM")
                        color: tempoSync.checked ? root.activeColor : UiTheme.textSecondary
                        font.pixelSize: UiTheme.fontLabel
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: UiTheme.space2

                Repeater {
                    model: 3
                    FxButton {
                        required property int index
                        readonly property int neighbor: root.currentDivIndex + index - 1
                        readonly property int divIndex: root.wrapDivisions
                            ? (neighbor + root.divisions.length) % root.divisions.length : neighbor
                        readonly property bool available: divIndex >= 0 && divIndex < root.divisions.length
                        text: available ? root.divisions[divIndex].label : ""
                        checked: index === 1
                        enabled: !!root.fx && available
                        focusPolicy: checked ? Qt.NoFocus : Qt.StrongFocus
                        Accessible.role: checked ? Accessible.StaticText : Accessible.Button
                        opacity: available ? 1 : 0
                        onClicked: if (!checked) root.setDivisionIndex(divIndex)
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: UiTheme.px(26)
                Layout.minimumHeight: UiTheme.px(26)
                Layout.leftMargin: UiTheme.space4
                Layout.rightMargin: UiTheme.space4
                spacing: UiTheme.space2

                PerformanceText {
                    Layout.fillWidth: true
                    text: root.percentParameter ? qsTr("Room size") : qsTr("Time")
                    color: UiTheme.textSecondary
                    font.pixelSize: UiTheme.fontMetadata
                }
                PerformanceText {
                    objectName: "fxParameterValue"
                    text: root.percentParameter ? Math.round(root.currentDiv * 100).toString()
                          : (root.effectMs > 0 ? Math.round(root.effectMs).toString() : "—")
                    color: root.panelText
                    font.family: UiTheme.numericFontFamily
                    font.pixelSize: UiTheme.fontValue
                    font.weight: Font.Medium
                }
                PerformanceText {
                    text: root.percentParameter ? "%" : "ms"
                    color: UiTheme.textSecondary
                    font.pixelSize: UiTheme.fontLabel
                }
            }

            Item {
                objectName: "fxLevelDisplay"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                Layout.preferredHeight: 0
                PerformanceLevelDial {
                    objectName: "fxLevelDial"
                    anchors.centerIn: parent
                    width: Math.max(0, Math.min(parent.width - 20, parent.height - UiTheme.space4, 168))
                    height: width
                    visible: root.expandedMixControl && width >= 56
                    amount: root.fx ? root.fx.wetDry1 : 0
                    accent: root.activeColor
                    engaged: root.effectOn
                    onEdited: (amount) => root.setMix(amount)
                }
            }

            PerformanceText {
                Layout.fillWidth: true
                Layout.preferredHeight: 16
                Layout.minimumHeight: 16
                visible: !root.expandedMixControl
                text: qsTr("Level / depth")
                verticalAlignment: Text.AlignVCenter
                color: UiTheme.textLabel
                font.pixelSize: UiTheme.fontMetadata; font.weight: Font.Medium
            }

            ControlFrame {
                id: mixBar
                objectName: "fxMixBar"
                visible: !root.expandedMixControl
                Layout.fillWidth: true; Layout.preferredHeight: 30
                Layout.minimumHeight: 30
                Layout.leftMargin: 0
                Layout.rightMargin: 0
                color: mixInput.containsMouse ? UiTheme.controlHover : UiTheme.surfaceInset
                Accessible.role: Accessible.Slider
                Accessible.name: qsTr("Effect level")
                Accessible.description: levelText.text
                border.width: 1

                Rectangle {
                    objectName: "fxMixFill"
                    anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                    anchors.margins: 1
                    width: Math.max(0, (parent.width - 2) * (root.fx ? root.fx.wetDry1 : 0))
                    radius: Math.min(width / 2, Math.max(0, mixBar.radius - 1))
                    color: root.effectOn ? UiTheme.blueDim : UiTheme.surfaceRaised
                }
                PerformanceText {
                    id: levelText
                    anchors.centerIn: parent
                    text: root.fx ? Math.round(root.fx.wetDry1 * 100) + " %" : "0 %"
                    color: root.panelText; font.pixelSize: 15; font.weight: Font.Medium
                }
                MouseArea {
                    id: mixInput
                    anchors.fill: parent
                    enabled: !!root.fx
                    hoverEnabled: true
                    cursorShape: Qt.SizeHorCursor
                    preventStealing: true
                    onPressed: (mouse) => root.setMix(mouse.x / width)
                    onPositionChanged: (mouse) => { if (pressed) root.setMix(mouse.x / width) }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: UiTheme.space2

                Repeater {
                    model: ["A", "B", "C", "D", "M"]
                    FxButton {
                        required property int index
                        required property string modelData
                        checked: !!root.fx && (index === 4 ? root.fx.masterFxUnit === 1 : root.fx["deck1" + modelData])
                        accentColor: index === 4 ? root.activeColor : UiTheme.deckColor(modelData)
                        text: modelData
                        Accessible.name: index === 4 ? qsTr("Route to master") : qsTr("Route to deck %1").arg(modelData)
                        enabled: !!root.fx
                        ToolTip.visible: hovered
                        ToolTip.text: Accessible.name
                        onClicked: {
                            if (index === 4) root.fx.setMasterAssignment(1, !checked)
                            else root.fx.setDeckAssignment(1, index + 1, !checked)
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: UiTheme.space2

                Repeater {
                    model: [qsTr("Low"), qsTr("Mid"), qsTr("High")]
                    FxButton {
                        required property int index
                        required property string modelData
                        objectName: "beatFxBand" + index
                        text: modelData
                        checked: (root.bandMask & (1 << index)) !== 0
                        enabled: !!root.fx
                        Accessible.checkable: true
                        Accessible.checked: checked
                        onClicked: root.fx.toggleBand(1, index)
                    }
                }
                FxButton {
                    text: qsTr("Tap")
                    enabled: root.timingRelevant
                    onClicked: root.fx.tapBpm(1)
                }
                FxButton {
                    text: qsTr("Auto")
                    enabled: !!root.fx && root.fx.manualBpm1
                    onClicked: root.fx.useAutoBpm(1)
                }
            }

            PerformanceActionButton {
                objectName: "fxQuantizeRow"
                opacity: root.timingRelevant ? 1.0 : 0.5
                Layout.leftMargin: 0
                Layout.rightMargin: 0
                Layout.bottomMargin: 2
                rowHeight: 28
                label: active ? qsTr("Quantize · On") : qsTr("Quantize · Off")
                variant: "outline"
                accent: root.activeColor
                active: root.fx ? root.fx.quantizeEnabled1 : false
                enabled: root.fx !== null
                onClicked: if (root.fx) root.fx.setQuantizeEnabled(1, !root.fx.quantizeEnabled1)
                ToolTip.text: "Align effect starts and modulation to the beatgrid. Enables BPM sync."
                Accessible.role: Accessible.CheckBox
                Accessible.name: "FX Quantize"
                Accessible.checkable: true
                Accessible.checked: active
                Accessible.onPressAction: clicked()
            }

            FxButton {
                objectName: "fxEngageRow"
                Layout.preferredHeight: UiTheme.controlHeightNormal
                Layout.minimumHeight: UiTheme.controlHeightNormal
                variant: checked ? "accent" : "outline"
                labelSize: 12
                text: checked ? qsTr("Effect on") : qsTr("Enable effect")
                checked: root.effectOn
                enabled: !!root.fx
                onClicked: root.toggleEffect()
            }
        }
    }

    Behavior on leftPanelReveal {
        NumberAnimation { duration: UiTheme.motionPanel; easing.type: Easing.OutCubic }
    }
    Behavior on rightPanelReveal {
        NumberAnimation { duration: UiTheme.motionPanel; easing.type: Easing.OutCubic }
    }

    // Fill the handle gutters as well as the waveform viewport when docked.
    Rectangle {
        anchors.fill: parent
        color: UiTheme.displayBackground
    }

    // The capture source contains only waveforms: never the panels or their blur.
    Item {
        id: waveformBacking
        objectName: "waveformBacking"
        anchors.fill: parent
        Rectangle { anchors.fill: parent; color: UiTheme.displayBackground }

        EnlargedWaveform {
            x: 0
            y: 0
            visible: root.singleDeck !== "B"
            width: waveformBacking.width
            height: root.deckAHeight
            deckName: root.letterA
            engine: root.deckAEngine
            backgroundColor: UiTheme.displayBackground
            waveformZoom: root.waveformZoom
            showBeatgridEditor: false
        }

        Rectangle {
            x: 0
            y: root.deckAHeight
            visible: !root.singleMode
            width: waveformBacking.width
            height: root.separatorHeight
            color: UiTheme.borderSubtle
        }

        EnlargedWaveform {
            x: 0
            y: root.deckBY
            visible: root.singleDeck !== "A"
            width: waveformBacking.width
            height: Math.max(0, root.height - y)
            deckName: root.letterB
            engine: root.deckBEngine
            backgroundColor: UiTheme.displayBackground
            waveformZoom: root.waveformZoom
            showBeatgridEditor: false
        }
    }

    // Zoom sits in the bottom-right corner, out of the way of both playheads.
    Row {
        anchors.right: parent.right
        anchors.rightMargin: UiTheme.space6
        anchors.bottom: parent.bottom
        anchors.bottomMargin: UiTheme.space4
        spacing: UiTheme.space2
        opacity: 0.92
        z: 20

        IconButton {
            objectName: "waveformZoomOut"
            width: UiTheme.touchTarget; height: UiTheme.touchTarget
            glyph: "minus"
            variant: "outline"
            Accessible.name: qsTr("Zoom out")
            ToolTip.visible: hovered
            ToolTip.text: Accessible.name
            onClicked: if (waveformZoomController) waveformZoomController.zoomOut()
        }

        ControlFrame {
            id: zoomReadout
            objectName: "waveformZoomReadout"
            width: UiTheme.px(56); height: UiTheme.touchTarget
            color: UiTheme.surfaceInset
            readonly property string zoomValue: waveformZoomController ? waveformZoomController.zoomLabel : "–"
            Accessible.role: Accessible.StaticText
            Accessible.name: qsTr("Waveform zoom %1").arg(zoomValue)

            Column {
                anchors.centerIn: parent
                anchors.verticalCenterOffset: -UiTheme.space1

                PerformanceText {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("Zoom")
                    color: UiTheme.textSecondary
                    font.pixelSize: UiTheme.fontLabel
                }
                PerformanceText {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: zoomReadout.zoomValue
                    color: UiTheme.textPrimary
                    font.family: UiTheme.numericFontFamily
                    font.pixelSize: UiTheme.fontMetadata
                    font.weight: Font.DemiBold
                }
            }

            UiProgress {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: UiTheme.space4
                anchors.rightMargin: UiTheme.space4
                anchors.bottomMargin: UiTheme.space3
                height: UiTheme.space1
                value: waveformZoomController ? waveformZoomController.zoomFraction : 0
            }
        }

        IconButton {
            objectName: "waveformZoomIn"
            width: UiTheme.touchTarget; height: UiTheme.touchTarget
            glyph: "plus"
            variant: "outline"
            Accessible.name: qsTr("Zoom in")
            ToolTip.visible: hovered
            ToolTip.text: Accessible.name
            onClicked: if (waveformZoomController) waveformZoomController.zoomIn()
        }

    }

    Item {
        id: leftHost
        width: root.panelWidth
        anchors.top: parent.top; anchors.bottom: parent.bottom
        x: -width * (1.0 - root.leftPanelReveal)
        visible: root.leftPanelReveal > 0.001
        z: 30

        PerformanceBackdrop {
            objectName: "leftBackdrop"
            frameVisible: false
            anchors.fill: parent
            sourceItem: waveformBacking
            sourceOrigin: Qt.point(leftHost.x, leftHost.y)
            requested: leftHost.visible
        }
        PerformanceBeatgridPanel {
            id: gridPanel
            objectName: "beatgridPanelInstance"
            width: parent.width; height: parent.height
            visible: root.leftPanel === "grid"
            engine: root.selectedEngine
            deckName: root.selectedDeck === "A" ? root.letterA : root.letterB
            onCloseRequested: root.leftPanel = "deck"
        }

        Item {
            anchors.fill: parent
            visible: root.leftPanel === "deck"
            Item {
                anchors.fill: parent
                PerformanceDeckQuickPanel {
                    id: quickPanelA
                    objectName: "deckQuickPanelA"
                    visible: root.singleDeck !== "B"
                    width: parent.width; height: root.deckAHeight
                    engine: root.deckAEngine; deckName: root.letterA; selected: root.selectedDeck === "A"
                    onSelectedRequested: root.selectedDeck = "A"
                    onGridRequested: root.openGrid("A")
                }
                Rectangle {
                    visible: !root.singleMode
                    width: parent.width; y: root.deckAHeight
                    height: root.separatorHeight; color: UiTheme.borderSubtle
                }
                PerformanceDeckQuickPanel {
                    id: quickPanelB
                    objectName: "deckQuickPanelB"
                    visible: root.singleDeck !== "A"
                    width: parent.width; y: root.deckBY
                    height: Math.max(0, root.height - y)
                    engine: root.deckBEngine; deckName: root.letterB; selected: root.selectedDeck === "B"
                    onSelectedRequested: root.selectedDeck = "B"
                    onGridRequested: root.openGrid("B")
                }
            }
        }
    }

    IconButton {
        objectName: "deckPanelHandle"
        width: root.handleWidth
        height: UiTheme.touchTarget
        anchors.left: leftHost.right
        anchors.leftMargin: UiTheme.space2
        anchors.top: parent.top
        anchors.topMargin: UiTheme.space2
        variant: "outline"
        z: 32
        glyph: root.leftPanel === "closed" ? "chevronRight" : "chevronLeft"
        checked: root.leftPanel !== "closed"
        Accessible.name: root.leftPanel === "deck" ? qsTr("Hide deck information") : qsTr("Show deck information")
        ToolTip.visible: hovered
        ToolTip.text: Accessible.name
        onClicked: root.toggleDeckPanel()
    }

    Item {
        id: rightHost
        width: root.panelWidth
        anchors.top: parent.top
        height: root.height
        x: root.width - width * root.rightPanelReveal
        visible: root.rightPanelReveal > 0.001
        z: 30
        PerformanceBackdrop {
            objectName: "rightBackdrop"
            frameVisible: false
            anchors.fill: parent
            sourceItem: waveformBacking
            sourceOrigin: Qt.point(rightHost.x, rightHost.y)
            requested: rightHost.visible
        }
        PerformanceBeatFxPanel {
            id: fxPanel
            objectName: "beatFxPanelInstance"
            anchors.fill: parent
            fx: root.fx
            onCloseRequested: root.rightPanelOpen = false
        }
    }

    IconButton {
        objectName: "effectPanelHandle"
        width: root.handleWidth
        height: UiTheme.touchTarget
        anchors.right: rightHost.left
        anchors.rightMargin: UiTheme.space2
        anchors.top: parent.top
        anchors.topMargin: UiTheme.space2
        variant: "outline"
        z: 32
        glyph: root.rightPanelOpen ? "chevronRight" : "chevronLeft"
        checked: root.rightPanelOpen
        Accessible.name: root.rightPanelOpen ? qsTr("Hide effects") : qsTr("Show effects")
        ToolTip.visible: hovered
        ToolTip.text: Accessible.name
        onClicked: root.rightPanelOpen = !root.rightPanelOpen
    }
}
