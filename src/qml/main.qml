import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import DJSoftware

ApplicationWindow {
    id: window
    width: 1280
    height: 800
    minimumWidth: 800
    minimumHeight: 600
    visible: true
    // Dual-screen mode: the window bar says which player this window is.
    title: window.dualScreen ? "BrockDJ \u2014 Screen " + window.screenNumber + " \u00b7 Player "
                                 + (window.singlePlayerMode ? window.localLetters[0] : window.localLetters[0] + " + " + window.localLetters[1])
                             : "BrockDJ"
    color: UiTheme.background
    palette: ControlPalette {}
    background: Rectangle {
        color: UiTheme.surfaceInset
    }
    FontLoader {
        id: interFont
        source: "qrc:/DJSoftware/assets/fonts/InterVariable.ttf"
    }
    font.hintingPreference: Font.PreferFullHinting
    font.family: interFont.status === FontLoader.Ready ? UiTheme.uiFontFamily : font.family
    // 0: the normal window. 2: the second window of the dual-screen mode (set when it is created).
    property int windowRole: 0
    readonly property bool secondaryScreen: windowRole === 2
    readonly property int screenNumber: secondaryScreen ? 2 : 1
    readonly property var dualController: typeof dualScreenController !== "undefined" ? dualScreenController : null
    // Both windows are players of one program, each in single-player form.
    readonly property bool dualScreen: dualController !== null && dualController.enabled
    // Mirrors the controller so the view menu can switch the mode like every other view option.
    property bool dualScreenEnabled: dualController !== null && dualController.enabled
    onDualScreenEnabledChanged: {
        // Switching on: the second window starts like this one (single player or two decks per screen).
        if (!window.secondaryScreen && dualController && dualScreenEnabled)
            dualController.playersPerScreen = window.singlePlayerMode ? 1 : 2
        if (dualController && dualController.enabled !== dualScreenEnabled)
            dualController.enabled = dualScreenEnabled
    }
    // Controller input meant for "the screen" (select wheel, library shortcuts) goes to one window.
    // Terminal mode (--tui): the window stays hidden and the terminal interface owns the controller input.
    property bool headless: false
    readonly property bool isActiveScreen: !window.headless && ScreenFocus.isActive(window, window.dualScreen)
    onActiveChanged: if (active) ScreenFocus.claim(window)
    Connections {
        target: window.dualController
        function onEnabledChanged() { window.dualScreenEnabled = window.dualController.enabled }
    }
    // The window the select wheel drives shows a thin line in its player colour.
    Rectangle {
        objectName: "activeScreenMarker"
        parent: window.contentItem
        z: 10000
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 2
        visible: window.dualScreen && window.isActiveScreen
        color: UiTheme.deckColor(window.localLetters[0])
        enabled: false
    }
    // Any click, touch or wheel turn in a window makes it the screen the select wheel drives
    // (the dual-screen controller calls this from its window-level event filter).
    function claimScreen() { ScreenFocus.claim(window) }
    property bool libraryExpanded: false
    function openSamplerEditor(pad, path) {
        openMainPage("sampler")
        Qt.callLater(function() { performanceWorkspace.openSamplerEditor(pad, path || "") })
    }
    property string linkedDeckName: ""
    property bool exitPromptVisible: false
    property bool restoreLinkAfterCancel: false
    property bool exitShutdownInProgress: false
    property bool exitManualBackupRequested: false
    property bool allowDirectClose: false
    property bool exitCleanupTriggered: false
    property bool startupLibraryReady: false
    property bool startupReady: false
    property string startupAudioError: ""
    property real exitProgress: 0.0
    readonly property color unifiedGray: UiTheme.bg1
    property bool showWaveforms: true
    property bool showBeatStrips: true
    // One player only (like a single CDJ): one waveform, one beat strip, pads in one row.
    property bool singlePlayerMode: false
    readonly property bool singlePlayerActive: singlePlayerMode && !fourDeckMode
    // Which real deck each of the two local players of this window is (0 = A ... 3 = D). Normally A and B.
    // Dual screen: with two players per screen window 1 plays A + C and window 2 plays B + D; with single
    // players window 1 is A and window 2 is B (the other deck is its second beat strip).
    readonly property var deckMap: !window.dualScreen ? [0, 1]
        : window.singlePlayerMode ? (window.secondaryScreen ? [1, 0] : [0, 1])
        : (window.secondaryScreen ? [1, 3] : [0, 2])
    readonly property string firstChannelId: "deck" + String.fromCharCode(65 + window.deckMap[0])
    readonly property string secondChannelId: "deck" + String.fromCharCode(65 + window.deckMap[1])
    // The real engine of a deck index; in dual screen the window context renames decks, so ask the controller.
    function engineAtReal(index) {
        // "available" turns true once the controller knows the decks. Reading it here makes every binding that
        // asks for an engine (the beat strips!) run again then; at program start with dual screen already on,
        // window 1 is built before that.
        if (window.dualScreen && window.dualController && window.dualController.available)
            return window.dualController.engineAt(index)
        return [deckA, deckB, deckC, deckD][index]
    }
    // The local decks are always engines A, B (C, D in 4-deck mode). The
    // player slot letters that are *shown* come from the link (A+C / B+D when
    // two players are linked, B for a single player that is deck B, ...).
    // A single player always runs on engine A, so switching single <-> two decks
    // never moves a track: it stays on the same deck.
    readonly property int singlePlayerIndex: 0
    readonly property var localLetters: {
        var link = typeof brockLink !== "undefined" ? brockLink : null
        var slots = link ? link.localSlots : []
        var out = []
        for (var i = 0; i < 4; ++i) {
            var real = window.realDeckIndex(i)
            var slot = real < slots.length && slots[real] >= 0 ? slots[real] : real
            out.push(String.fromCharCode(65 + slot))
        }
        return out
    }
    // Dual screen: the decks this window shows (see deckMap).
    // Real engines by their real letter (A-D), whatever this window calls them. Library menus that say
    // "Load to Deck B" must mean the real deck B, not the second deck of this window.
    function engineForLetter(letter) {
        var index = String(letter).charCodeAt(0) - 65
        return index >= 0 && index < 4 ? window.engineAtReal(index) : null
    }
    // A window-local letter (A = first deck of this window, B = second) as the real deck letter.
    function realLetterOfLocal(letter) {
        var index = String(letter).charCodeAt(0) - 65
        return index >= 0 && index < 4 ? String.fromCharCode(65 + window.realDeckIndex(index)) : String(letter)
    }
    function realDeckIndex(index) {
        return index < 2 ? window.deckMap[index] : index
    }
    readonly property string singlePlayerDeckName: singlePlayerActive ? localLetters[0] : ""
    readonly property var singlePlayerEngine: deckA
    property bool showDeckA: true
    property bool showDeckB: true
    property bool showMixer: false
    property bool showFxBar: false
    property bool showLibrary: true
    property bool showCrossfader: true
    // Desktop-only bridge while we develop the standalone/AIO surface.
    property bool showDevelopmentControls: false
    property bool showAioDeckControls: true
    property bool fourDeckMode: false
    property bool allInOneMode: true
    property string activeMainTab: "performance"
    property string workspaceMode: "performance"
    property bool workspaceChoicePending: false
    readonly property bool libraryWorkspaceActive: workspaceMode === "library"
    readonly property var workspaceDeck: typeof deckA !== "undefined" ? deckA : null
    property bool libraryDualDeck: false
    property bool libraryBrowserExpanded: false
    property int libraryDeckHeight: 308
    readonly property bool libraryPreparationRoute: libraryWorkspaceActive && !libraryDualDeck
    onLibraryPreparationRouteChanged: updateLibraryAudioRoute()
    onWorkspaceDeckChanged: updateLibraryAudioRoute()
    onStartupReadyChanged: {
        if (startupReady)
            initializeWorkspace()
        // The first window tells the dual-screen controller that the program is up.
        if (startupReady && !window.secondaryScreen && window.dualController)
            window.dualController.primaryReady(window)
    }

    function updateLibraryAudioRoute() {
        if (libraryPreparationRoute && typeof automix !== "undefined" && automix && automix.enabled)
            automix.enabled = false
        if (workspaceDeck)
            workspaceDeck.setLibraryPlayback(libraryPreparationRoute)
    }

    function initializeWorkspace() {
        if (window.secondaryScreen) {
            window.selectWorkspace("performance")
            return
        }
        const mode = settingsManager ? settingsManager.getUiState("startupWorkspace", "performance") : "performance"
        if (mode === "library" || mode === "performance")
            selectWorkspace(mode)
        else
            workspaceChoicePending = true
    }

    function selectWorkspace(mode) {
        if (mode !== "performance" && mode !== "library")
            return
        workspaceMode = mode
        if (mode === "performance") {
            activeMainTab = "performance"
            libraryExpanded = false
        }
        workspaceChoicePending = false
        closeTopBarPullDown()
    }

    property string sourceReturnTab: "performance"
    // Temporary quick-access overlay, controlled by the handle in TopHeader.
    // This intentionally is not persisted: it is a momentary touch affordance.
    property real topBarPullProgress: 0.0
    property bool topBarPullDragging: false
    Behavior on topBarPullProgress {
        enabled: !window.topBarPullDragging
        NumberAnimation { duration: 210; easing.type: Easing.OutCubic }
    }
    property bool _desktopShowMixer: true
    property bool _desktopShowFxBar: true
    property bool _uiStateRestoring: false
    readonly property bool samplerPageActive: !libraryWorkspaceActive && activeMainTab === "sampler"
    readonly property bool fxPageActive: !libraryWorkspaceActive && activeMainTab === "fx"
    readonly property bool utilityPageActive: samplerPageActive || fxPageActive
    readonly property bool allInOnePanelActive: libraryWorkspaceActive || (window.allInOneMode && window.activeMainTab !== "performance") || utilityPageActive
    readonly property bool libraryPanelActive: window.allInOneMode && window.activeMainTab === "library"
    readonly property bool settingsPanelActive: !libraryWorkspaceActive && window.allInOneMode && window.activeMainTab === "settings"
    readonly property bool sourcePageActive: window.activeMainTab === "source"
    readonly property bool effectiveLibraryVisible: libraryWorkspaceActive || (!utilityPageActive && (window.allInOneMode ? window.libraryPanelActive : window.showLibrary))
    readonly property bool sourcePanelActive: window.sourcePageActive
    readonly property bool aioTwoDeckWaveformSlots:
        window.allInOneMode && !window.fourDeckMode && !window.allInOnePanelActive

    function openMainPage(tab) {
        activeMainTab = tab
        libraryExpanded = false
        closeTopBarPullDown()
    }

    // A press anywhere else ends what is open, like clicking away from a menu: a text line that is being
    // edited is saved and closed (OutsidePress; it sees presses on free areas).
    OutsidePress {
        objectName: "outsidePressHandler"
    }

    // While the quick access tray is pulled down, an invisible area covers everything below it. Pressing
    // anywhere on it folds the tray back up and does nothing else, so a click away from the tray can never
    // trigger a cue or a button by accident. The header bar itself and the tray stay usable.
    MouseArea {
        id: trayScrim
        objectName: "quickTrayScrim"
        readonly property real trayBottom: topHeader.mapToItem(window.contentItem, 0, 0).y
            + topHeader.collapsedHeight + topHeader.quickTrayHeight * window.topBarPullProgress
        visible: window.topBarPullProgress > 0.0 && topHeader.visible
        x: 0
        y: trayBottom
        width: window.contentItem.width
        height: Math.max(0, window.contentItem.height - y)
        z: 10000
        acceptedButtons: Qt.AllButtons
        preventStealing: true
        onPressed: window.closeTopBarPullDown()
        onWheel: wheel => { window.closeTopBarPullDown(); wheel.accepted = true }
    }

    function closeTopBarPullDown() {
        if (topBarPullProgress !== 0.0)
            topBarPullProgress = 0.0
    }

    function openTopBarPullDown() {
        if (topBarPullProgress !== 1.0)
            topBarPullProgress = 1.0
    }

    function toggleTopBarPullDown() {
        if (topBarPullProgress >= 0.5)
            closeTopBarPullDown()
        else
            openTopBarPullDown()
    }

    function isDuplicatePlayingTrack(engine) {
        if (!engine || !engine.hasTrack || !engine.isPlaying || !engine.trackFilePath)
            return false
        const path = engine.trackFilePath
        const decks = []
        if (typeof deckA !== "undefined" && deckA) decks.push(deckA)
        if (typeof deckB !== "undefined" && deckB) decks.push(deckB)
        if (typeof deckC !== "undefined" && deckC) decks.push(deckC)
        if (typeof deckD !== "undefined" && deckD) decks.push(deckD)
        let count = 0
        for (let i = 0; i < decks.length; ++i) {
            const d = decks[i]
            if (d.hasTrack && d.isPlaying && d.trackFilePath === path)
                count++
        }
        return count >= 2
    }

    function requestAppClose() {
        // Closing the second window only leaves the dual-screen mode.
        if (window.secondaryScreen) {
            if (window.dualController)
                window.dualController.enabled = false
            return
        }
        if (exitShutdownInProgress || exitPromptVisible)
            return
        // Qt Quick popups stack above the in-scene exit overlay.
        restoreLinkAfterCancel = networkPage.visible
        if (restoreLinkAfterCancel)
            networkPage.dismissForQuit()
        exitManualBackupRequested = false
        exitPromptVisible = true
    }

    function setAllInOneMode(enabled) {
        if (enabled === allInOneMode)
            return
        if (enabled) {
            window._desktopShowMixer = window.showMixer
            window._desktopShowFxBar = window.showFxBar
            window.showMixer = false
            window.showFxBar = false
        } else {
            window.showMixer = window._desktopShowMixer
            window.showFxBar = window._desktopShowFxBar
        }
        allInOneMode = enabled
        libraryExpanded = false
        activeMainTab = "performance"
        closeTopBarPullDown()
    }

    function toggleAllInOneLibrary() {
        if (libraryWorkspaceActive) {
            libraryBrowserExpanded = !libraryBrowserExpanded
            return
        }
        if (!allInOneMode) {
            showLibrary = activeMainTab === "library" ? !showLibrary : true
            activeMainTab = showLibrary ? "library" : "performance"
            return
        }
        activeMainTab = libraryPanelActive ? "performance" : "library"
        libraryExpanded = false
        closeTopBarPullDown()
    }

    function openLibrarySourceView() {
        if (!sourcePageActive) sourceReturnTab = activeMainTab
        activeMainTab = "source"
        libraryExpanded = false
        closeTopBarPullDown()
    }

    function toggleLibrarySourceView() {
        if (sourcePageActive) {
            activeMainTab = sourceReturnTab
            closeTopBarPullDown()
        } else openLibrarySourceView()
    }

    function toggleAllInOneSettings() {
        if (!allInOneMode)
            return false
        activeMainTab = settingsPanelActive ? "performance" : "settings"
        libraryExpanded = false
        closeTopBarPullDown()
        return true
    }

    function _persistUiState() {
        // The second window never overwrites what the first one saved.
        if (_uiStateRestoring || window.secondaryScreen)
            return
        if (typeof settingsManager === "undefined" || !settingsManager)
            return
        var s = function(key, val) { settingsManager.setUiState(key, val ? "1" : "0") }
        // What this window is (4 decks / single player) belongs to this instance only.
        var si = function(key, val) { settingsManager.setInstanceState(key, val ? "1" : "0") }
        si("fourDeckMode", window.fourDeckMode)
        s("showWaveforms", window.showWaveforms)
        s("showBeatStrips", window.showBeatStrips)
        si("singlePlayerMode", window.singlePlayerMode)
        s("showDeckA", window.showDeckA)
        s("showDeckB", window.showDeckB)
        // Persist the desktop intent for mixer/FX (stashed while AIO is active).
        s("showMixer", window.allInOneMode ? window._desktopShowMixer : window.showMixer)
        s("showFxBar", window.allInOneMode ? window._desktopShowFxBar : window.showFxBar)
        s("showLibrary", window.showLibrary)
        s("showCrossfader", window.showCrossfader)
        s("showDevelopmentControls", window.showDevelopmentControls)
        s("showAioDeckControls", window.showAioDeckControls)
        settingsManager.setUiState("activeMainTab", window.activeMainTab)
    }

    function _restoreUiState() {
        if (typeof settingsManager === "undefined" || !settingsManager)
            return
        _uiStateRestoring = true
        var b = function(key, def) { return settingsManager.getUiState(key, def ? "1" : "0") === "1" }
        window.showWaveforms  = b("showWaveforms", true)
        window.showBeatStrips = b("showBeatStrips", true)
        window.singlePlayerMode = settingsManager.getInstanceState("singlePlayerMode", "0") === "1"
        window.showDeckA      = b("showDeckA", true)
        window.showDeckB      = b("showDeckB", true)
        window.showLibrary    = b("showLibrary", true)
        window.showCrossfader = b("showCrossfader", true)
        window.showDevelopmentControls = b("showDevelopmentControls", false)
        window.showAioDeckControls = b("showAioDeckControls", true)
        window.fourDeckMode   = settingsManager.getInstanceState("fourDeckMode", "0") === "1"
        window._desktopShowMixer = b("showMixer", true)
        window._desktopShowFxBar = b("showFxBar", true)
        var tab = settingsManager.getUiState("activeMainTab", "performance")
        if (tab === "library" || tab === "settings" || tab === "source" || tab === "performance" || tab === "sampler" || tab === "fx")
            window.activeMainTab = tab === "settings" && !window.allInOneMode ? "performance" : tab
        _uiStateRestoring = false
    }

    function _scheduleUiPersist() {
        if (!_uiStateRestoring)
            uiStatePersistTimer.restart()
    }

    Timer {
        id: uiStatePersistTimer
        interval: 200
        repeat: false
        onTriggered: window._persistUiState()
    }

    onAllInOneModeChanged: {
        closeTopBarPullDown()
        _scheduleUiPersist()
    }
    onFourDeckModeChanged: {
        // Two windows are two players: four decks do not combine with it.
        if (window.fourDeckMode && window.dualScreen)
            window.fourDeckMode = false
        _scheduleUiPersist()
    }
    onDualScreenChanged: if (window.dualScreen && window.fourDeckMode) window.fourDeckMode = false
    onShowWaveformsChanged: _scheduleUiPersist()
    onShowBeatStripsChanged: _scheduleUiPersist()
    onSinglePlayerModeChanged: {
        // Dual screen: both windows are single players or two-deck players together.
        if (window.dualScreen && window.dualController)
            window.dualController.playersPerScreen = window.singlePlayerMode ? 1 : 2
        _scheduleUiPersist()
    }
    Connections {
        target: window.dualController
        function onPlayersPerScreenChanged() {
            if (window.dualScreen)
                window.singlePlayerMode = window.dualController.playersPerScreen === 1
        }
    }
    onShowDeckAChanged:     _scheduleUiPersist()
    onShowDeckBChanged:     _scheduleUiPersist()
    onShowMixerChanged:     _scheduleUiPersist()
    onShowFxBarChanged:     _scheduleUiPersist()
    onShowLibraryChanged:   _scheduleUiPersist()
    onShowCrossfaderChanged:_scheduleUiPersist()
    onShowDevelopmentControlsChanged: _scheduleUiPersist()
    onShowAioDeckControlsChanged: _scheduleUiPersist()
    onActiveMainTabChanged: {
        // Opening the library makes this window the one the select wheel drives.
        if (activeMainTab === "library" || activeMainTab === "source")
            ScreenFocus.claim(window)
        closeTopBarPullDown()
        _scheduleUiPersist()
    }

    function cancelAppClosePrompt() {
        if (exitShutdownInProgress)
            return
        exitManualBackupRequested = false
        exitPromptVisible = false
        if (restoreLinkAfterCancel) {
            restoreLinkAfterCancel = false
            networkPage.open()
        }
    }

    function confirmAppClose() {
        if (exitShutdownInProgress)
            return

        exitShutdownInProgress = true
        exitCleanupTriggered = false
        exitProgress = 0.0
        exitShutdownTimer.restart()
    }

    function finalizeAppClose() {
        allowDirectClose = true
        exitPromptVisible = false
        window.visible = false
        if (typeof appExit !== "undefined" && appExit)
            appExit.finalizeExit(window.exitManualBackupRequested)
        else
            Qt.quit()
    }

    onClosing: function(close) {
        if (window.secondaryScreen) {
            close.accepted = true
            ScreenFocus.release(window, null)
            if (window.dualController && window.dualController.enabled)
                window.dualController.enabled = false
            return
        }
        if (allowDirectClose) {
            close.accepted = true
            return
        }

        close.accepted = false
        requestAppClose()
    }

    Timer {
        id: exitShutdownTimer
        interval: 70
        repeat: true
        running: false
        onTriggered: {
            if (!window.exitShutdownInProgress) {
                stop()
                return
            }

            window.exitProgress = Math.min(1.0, window.exitProgress + 0.09)

            if (!window.exitCleanupTriggered && window.exitProgress >= 0.25) {
                window.exitCleanupTriggered = true
                if (typeof settingsManager !== "undefined" && settingsManager && settingsManager.flushToDisk)
                    settingsManager.flushToDisk()
            }

            if (window.exitProgress >= 1.0) {
                stop()
                window.finalizeAppClose()
            }
        }
    }

    // Two stacked performance waveforms need enough vertical room for their
    // beat grid and fixed playhead; deck controls live below in a compact row.
    readonly property real baseWaveformHeight: 340
    readonly property real baseDeckMixerHeight: baseUiHeight - baseWaveformHeight

    function _isTextInputFocused() {
        var focused = activeFocusItem
        if (!focused)
            return false
        return (typeof focused.echoMode !== "undefined")
            || (typeof focused.inputMask === "string")
            || (typeof focused.cursorPosition === "number")
            || (typeof focused.inputMethodComposing === "boolean")
    }

    function _handleLinkEnabledChanged() {
        if (typeof linkManager === "undefined" || linkManager === null)
            return
        if (!linkManager.enabled)
            window.linkedDeckName = ""
    }

    function _refreshLibraryAfterStartup() {
        if (!startupLibraryReady || !performanceWorkspace.librarySection)
            return

        var librarySection = performanceWorkspace.librarySection
        librarySection.loadPlaylists()
        librarySection.loadAllTags()
        librarySection.loadSmartCollections()
        librarySection.loadFavorites()
        librarySection.loadCrate()
        librarySection.loadQueue()

        if (typeof libraryDb !== "undefined" && libraryDb) {
            var vm = libraryDb.getSetting("library_view_mode", librarySection.viewMode)
            if (vm === "compact" || vm === "normal")
                librarySection.viewMode = vm
        }

        if (typeof libraryDb !== "undefined" && libraryDb && typeof libraryModel !== "undefined" && libraryModel) {
            var sf = libraryDb.getSetting("allTracks_sf", "title")
            var sa = libraryDb.getSetting("allTracks_sa", "1") === "1"
            libraryModel.setSort(sf, sa)
        }

        librarySection.syncSidebarCursorToSelection()
        librarySection.ensureActiveTrackForCurrentTab()
    }

    onStartupLibraryReadyChanged: _refreshLibraryAfterStartup()

    Timer {
        id: secondaryLibraryTimer
        interval: 120
        repeat: true
        running: window.secondaryScreen
        property int attempts: 0
        onTriggered: {
            // The second window starts after the library is ready: fill its library view.
            if (performanceWorkspace.librarySection || ++attempts > 40) {
                stop()
                window._refreshLibraryAfterStartup()
            }
        }
    }

    Component.onCompleted: {
        window._restoreUiState()
        if (window.secondaryScreen) {
            window.singlePlayerMode = window.dualController ? window.dualController.playersPerScreen === 1 : false
            window.fourDeckMode = false
            window.workspaceMode = "performance"
            window.workspaceChoicePending = false
            window.activeMainTab = "performance"
        }
        if (settingsManager) {
            libraryDualDeck = settingsManager.getUiState("libraryDeckLayout", "single") === "dual"
            libraryDeckHeight = Math.max(260, Math.min(520,
                Number(settingsManager.getUiState("libraryDeckHeight", "308")) || 308))
        }
        updateLibraryAudioRoute()
        if (typeof linkManager !== "undefined" && linkManager !== null)
            linkManager.enabledChanged.connect(window._handleLinkEnabledChanged)
    }

    Component.onDestruction: {
        if (typeof linkManager !== "undefined" && linkManager !== null)
            linkManager.enabledChanged.disconnect(window._handleLinkEnabledChanged)
    }

    // BROCKDJ Link: a peer vanished (warning) and file transfers in flight.
    Rectangle {
        id: linkNotice
        objectName: "brockLinkNotice"
        readonly property var link: window.brockLinkRef
        readonly property string warningText: link ? link.warning : ""
        readonly property string transferText: link ? link.transferText : ""
        // Transfers and load results are only logged in the terminal; the notice is for warnings.
        visible: warningText !== ""
        z: 900
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: window.topBarHeight + UiTheme.space2
        width: Math.min(parent.width - 2 * UiTheme.space4, 640)
        height: noticeColumn.implicitHeight + 2 * UiTheme.space2
        radius: UiTheme.compactRadius
        color: warningText !== "" ? Qt.rgba(0.35, 0.22, 0.02, 0.96) : UiTheme.surfaceRaised
        border.width: 1
        border.color: warningText !== "" ? UiTheme.warning : UiTheme.borderSubtle
        Column {
            id: noticeColumn
            anchors.fill: parent
            anchors.margins: UiTheme.space2
            spacing: UiTheme.space1
            RowLayout {
                visible: linkNotice.warningText !== ""
                width: parent.width
                Text {
                    Layout.fillWidth: true
                    text: "\u26a0 " + linkNotice.warningText
                    wrapMode: Text.WordWrap
                    color: UiTheme.textPrimary
                    font.family: UiTheme.uiFontFamily
                    font.pixelSize: UiTheme.fontBody
                }
                Button {
                    text: qsTr("Dismiss")
                    onClicked: linkNotice.link.dismissWarning()
                }
            }
        }
    }

    // A linked player was lost: soft red frame that fades in and pulses until
    // the player is back or the warning is dismissed.
    Item {
        id: linkAlarm
        objectName: "brockLinkAlarm"
        anchors.fill: parent
        z: 880
        readonly property bool active: linkNotice.warningText !== ""
        property real fade: active ? 1 : 0
        property real pulse: 1
        readonly property real edge: Math.round(Math.min(width, height) * 0.09)
        readonly property color strong: Qt.rgba(0.92, 0.12, 0.12, 0.48)
        readonly property color none: Qt.rgba(0.92, 0.12, 0.12, 0)
        Behavior on fade { NumberAnimation { duration: 600; easing.type: Easing.InOutSine } }
        opacity: fade * pulse
        visible: fade > 0.001
        enabled: false
        SequentialAnimation on pulse {
            running: linkAlarm.visible
            loops: Animation.Infinite
            NumberAnimation { from: 1.0; to: 0.3; duration: 1000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.3; to: 1.0; duration: 1000; easing.type: Easing.InOutSine }
        }
        Rectangle {
            anchors { left: parent.left; right: parent.right; top: parent.top }
            height: linkAlarm.edge
            gradient: Gradient {
                GradientStop { position: 0.0; color: linkAlarm.strong }
                GradientStop { position: 1.0; color: linkAlarm.none }
            }
        }
        Rectangle {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: linkAlarm.edge
            gradient: Gradient {
                GradientStop { position: 0.0; color: linkAlarm.none }
                GradientStop { position: 1.0; color: linkAlarm.strong }
            }
        }
        Rectangle {
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            width: linkAlarm.edge
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: linkAlarm.strong }
                GradientStop { position: 1.0; color: linkAlarm.none }
            }
        }
        Rectangle {
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
            width: linkAlarm.edge
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: linkAlarm.none }
                GradientStop { position: 1.0; color: linkAlarm.strong }
            }
        }
    }

    AppOverlays {
        id: appOverlays
        anchors.fill: parent
        appWindow: window
        mainLayout: mainLayout
    }

    readonly property real _refHeight: 800
    // Height-based font sizing stays bounded around the 800 px reference.
    readonly property real responsiveFontScale: {
        var hs = Math.max(360, height) / _refHeight
        return Math.max(0.84, Math.min(1.18, hs))
    }
    // True on small panels — used to tighten fixed-height bars for 10" screens.
    readonly property string layoutProfile: UiTheme.layoutProfile(width, height, UiTheme.scale)
    readonly property bool compactLayout: layoutProfile === "compact"
    // AIO reference sizes for layout DoD (see docs/testing/regression-checklist.md).
    readonly property bool aioPrimaryProfile: width <= 1280 && height <= 800
    readonly property bool aioCompactProfile: width <= 1024 && height <= 600

    function _dpr() {
        var dpr = Screen.devicePixelRatio
        if (!isFinite(dpr) || dpr <= 0)
            dpr = 1.0
        return dpr
    }

    function _snapScaleToPhysicalPixels(rawScale) {
        if (!isFinite(rawScale) || rawScale <= 0)
            rawScale = 1.0
        var dpr = _dpr()
        var scaledPhysicalWidth = Math.round(window.baseUiWidth * rawScale * dpr)
        if (!isFinite(scaledPhysicalWidth) || scaledPhysicalWidth <= 0)
            return 1.0
        return scaledPhysicalWidth / (window.baseUiWidth * dpr)
    }

    function _snapLengthToPhysicalPixels(length) {
        if (!isFinite(length) || length <= 0)
            return 0
        var dpr = _dpr()
        return Math.round(length * dpr) / dpr
    }

    function _scaledFontSize(basePx) {
        var scaled = UiTheme.fontSize(basePx, height, UiTheme.scale)
        var dpr = _dpr()

        var snapped = Math.round(scaled * dpr) / dpr
        return Math.max(1, snapped)
    }

    function sp(basePx) {
        return Math.round(_scaledFontSize(basePx))
    }

    function spViewport(basePx) {
        var logicalPx = _scaledFontSize(basePx)

        if (basePx <= 6)
            logicalPx += 1.4
        else if (basePx <= 8)
            logicalPx += 1.0
        else if (basePx <= 10)
            logicalPx += 0.6

        var dpr = _dpr()
        var snapped = Math.round(logicalPx * dpr) / dpr
        return Math.max(1, Math.round(snapped))
    }
    readonly property real waveformZoom: waveformZoomController ? waveformZoomController.zoom : 0.22

    component UiShortcutManager: Item {
        id: shortcutRoot
        required property var appWindow
        // Application-wide shortcuts act on one window; two enabled copies would be ambiguous.
        readonly property bool shortcutsActive: appWindow.isActiveScreen !== false

        function textInputFocused() {
            return appWindow && appWindow._isTextInputFocused()
        }

        Shortcut {
            sequence: "Ctrl+="
            context: Qt.ApplicationShortcut
            enabled: shortcutRoot.shortcutsActive
            onActivated: if (!shortcutRoot.textInputFocused() && waveformZoomController)
                             waveformZoomController.zoomIn()
        }
        Shortcut {
            sequence: "Ctrl++"
            context: Qt.ApplicationShortcut
            enabled: shortcutRoot.shortcutsActive
            onActivated: if (!shortcutRoot.textInputFocused() && waveformZoomController)
                             waveformZoomController.zoomIn()
        }
        Shortcut {
            sequence: "Ctrl+-"
            context: Qt.ApplicationShortcut
            enabled: shortcutRoot.shortcutsActive
            onActivated: if (!shortcutRoot.textInputFocused() && waveformZoomController)
                             waveformZoomController.zoomOut()
        }
        Shortcut {
            sequence: "Ctrl+0"
            context: Qt.ApplicationShortcut
            enabled: shortcutRoot.shortcutsActive
            onActivated: if (!shortcutRoot.textInputFocused() && waveformZoomController)
                             waveformZoomController.reset()
        }
        Shortcut {
            sequence: "Ctrl+Shift+="
            context: Qt.ApplicationShortcut
            enabled: shortcutRoot.shortcutsActive
            onActivated: if (!shortcutRoot.textInputFocused() && uiScaleController)
                             uiScaleController.increase()
        }
        Shortcut {
            sequence: "Ctrl+Shift++"
            context: Qt.ApplicationShortcut
            enabled: shortcutRoot.shortcutsActive
            onActivated: if (!shortcutRoot.textInputFocused() && uiScaleController)
                             uiScaleController.increase()
        }
        Shortcut {
            sequence: "Ctrl+Shift+-"
            context: Qt.ApplicationShortcut
            enabled: shortcutRoot.shortcutsActive
            onActivated: if (!shortcutRoot.textInputFocused() && uiScaleController)
                             uiScaleController.decrease()
        }
        Shortcut {
            sequence: "Ctrl+Shift+0"
            context: Qt.ApplicationShortcut
            enabled: shortcutRoot.shortcutsActive
            onActivated: if (!shortcutRoot.textInputFocused() && uiScaleController)
                             uiScaleController.reset()
        }
    }

    UiShortcutManager {
        appWindow: window
    }

    Shortcut {
        sequence: "Space"
        context: Qt.ApplicationShortcut
        enabled: window.isActiveScreen
        onActivated: {
            if (window._isTextInputFocused())
                return
            if (window.exitPromptVisible || window.workspaceChoicePending)
                return
            if (window.libraryWorkspaceActive) {
                libraryDecks.togglePlayback()
                return
            }
            if (window.allInOneMode)
                window.toggleAllInOneLibrary()
            else
                window.libraryExpanded = !window.libraryExpanded
        }
    }

    Shortcut {
        sequence: "Escape"
        context: Qt.ApplicationShortcut
        enabled: window.isActiveScreen
        onActivated: {
            if (window._isTextInputFocused())
                return

            if (window.exitPromptVisible) {
                window.cancelAppClosePrompt()
                return
            }

            if (window.topBarPullProgress > 0.0) {
                window.closeTopBarPullDown()
                return
            }

            if (window.allInOnePanelActive) {
                window.activeMainTab = "performance"
                return
            }

            window.requestAppClose()
        }
    }

    Connections {
        target: (typeof linkManager !== "undefined" && linkManager !== null) ? linkManager : null
    }

    Connections {
        target: (typeof midiManager !== "undefined" && midiManager !== null) ? midiManager : null
        enabled: window.isActiveScreen
        function onLibraryViewToggleRequested() {
            window.toggleAllInOneLibrary()
        }
    }

    // Keep the established reference size; only shrink when the window needs it.
    // Above the reference height, additional desktop space belongs to the library.
    readonly property bool desktopLibraryLayout: !allInOneMode && effectiveLibraryVisible && !sourcePageActive
    readonly property real performanceSizingHeight: desktopLibraryLayout ? Math.min(height, Math.max(minimumHeight, _refHeight)) : height
    readonly property real baseUiWidth: 1600
    // Width stretches the content columns; only height sizes the controls.
    function performanceScaleForHeight(viewportHeight, userScale, deckRows) {
        var available = Math.max(1, viewportHeight - topBarHeight - 6)
        var rows = Math.max(1, deckRows)
        var requested = available / (baseWaveformHeight + rows * baseDeckMixerHeight + 180)
        var fitting = available / (rows * baseDeckMixerHeight + 180 + 160)
        return Math.max(0.1, Math.min(1.15 * userScale, requested * userScale, fitting))
    }
    readonly property real rawUiScale: performanceScaleForHeight(
        performanceSizingHeight, uiScaleController ? uiScaleController.scale : 1.0, fourDeckMode ? 2 : 1)
    readonly property real uiScale: _snapScaleToPhysicalPixels(rawUiScale)
    readonly property real scaledWaveformHeight:
        _snapLengthToPhysicalPixels(window.baseWaveformHeight * window.uiScale)
    readonly property int scaledDeckMixerHeight: Math.round(window.baseDeckMixerHeight * window.uiScale)
    // The quick-access tray floats above the workspace; it must never resize
    // or push the decks, waveform, or library below it.
    readonly property int topBarHeight: UiTheme.toolbarHeight
    readonly property int fxBarHeight: UiTheme.px(window.compactLayout ? 74 : 90)
    readonly property int crossfaderBarHeight: UiTheme.px(window.compactLayout ? 30 : 36)
    readonly property int mixerBaseWidth: UiTheme.mixerPreferredWidth
    // Reserve 200 px for track information and 100 px for performance pads.
    // baseDeckMixerHeight is derived from these two values.
    readonly property real baseUiHeight: baseWaveformHeight + 300 + 4
    // The primary display keeps mixer/FX separate; AIO has an optional compact transport bar.
    // With the library shown, the deck controls give way to a compact player overview at the bottom.
    readonly property bool compactDeckBarActive: window.effectiveLibraryVisible && !window.libraryWorkspaceActive
                                                  && !window.utilityPageActive && !window.sourcePageActive
                                                  && !window.settingsPanelActive
    readonly property bool primaryDeckRowVisible: !window.libraryExpanded
                                                   && !window.allInOnePanelActive
                                                   && !window.sourcePageActive
                                                   && !window.compactDeckBarActive
                                                   && (window.showDeckA || window.showDeckB)
    readonly property bool secondaryDeckRowVisible: window.fourDeckMode && !window.compactDeckBarActive && !window.libraryExpanded && !window.allInOnePanelActive && !window.sourcePageActive
    readonly property bool crossfaderVisible: false
    readonly property bool fxVisible: false
    readonly property int aioDeckControlsHeight:
        !libraryWorkspaceActive && window.allInOneMode && window.showAioDeckControls ? 42 : 0
    // CDJ-style beat strips (one per visible deck) sit above the waveforms.
    readonly property int beatStripRowHeight: UiTheme.px(window.compactLayout ? 26 : 34)
    readonly property int beatStripLabelWidth: UiTheme.px(window.compactLayout ? 22 : 28)
    // Wide windows get a wide strip (like the beat grid on a CDJ screen) instead of a small one in the middle.
    readonly property int beatStripWidth: Math.round(Math.max(UiTheme.px(window.compactLayout ? 520 : 760),
        Math.min(window.width * 0.6, UiTheme.px(1400))))
    readonly property bool beatStripsVisible: window.showWaveforms && window.showBeatStrips
                                               && !window.allInOnePanelActive && !window.sourcePageActive
    Binding {
        target: window.brockLinkRef
        property: "placementFollowsMode"
        value: !window._uiStateRestoring
        when: window.brockLinkRef !== null && !window.secondaryScreen
    }
    Binding {
        target: window.brockLinkRef
        property: "deckCount"
        value: window.fourDeckMode ? 4 : window.dualScreen ? (window.singlePlayerMode ? 2 : 4) : window.singlePlayerMode ? 1 : 2
        when: window.brockLinkRef !== null && !window.secondaryScreen
    }
    readonly property var brockLinkRef: typeof brockLink !== "undefined" ? brockLink : null
    // This computer plays no audio. Its decks only mirror the decks of the audio instance
    // (waveforms, beat grids, positions) and its controller drives those decks.
    readonly property bool controllerOnlyActive: brockLinkRef !== null && brockLinkRef.enabled && brockLinkRef.controllerOnly
    readonly property bool waveformsShown: showWaveforms
    // One entry per strip: local decks plus decks of linked BROCKDJ instances,
    // ordered by link player slot (A-D) once peers are present.
    readonly property var beatStripModel: {
        var link = window.brockLinkRef
        var linked = link && link.enabled
        var localSlots = link ? link.localSlots : []
        var remotes = linked ? link.remoteDecks : []
        // Real deck indices that get a strip. Dual screen: this window's decks first; with two players per
        // screen the other window's decks follow, so all four beats can be compared in both windows.
        var picks = window.controllerOnlyActive ? []
                  : window.dualScreen ? (window.singlePlayerMode ? window.deckMap
                        : window.deckMap.concat([0, 1, 2, 3].filter(function(n) { return window.deckMap.indexOf(n) < 0 })))
                  : window.singlePlayerActive ? [0]
                  : window.fourDeckMode ? [0, 1, 2, 3] : [0, 1]
        var entries = []
        for (var i = 0; i < picks.length; ++i) {
            var real = picks[i]
            var slot = localSlots[real]
            if (slot === undefined || slot < 0)
                slot = real
            var letter = String.fromCharCode(65 + slot)
            entries.push({ name: letter, slot: slot, engine: window.engineAtReal(real), remote: null,
                           localLetter: String.fromCharCode(65 + real) })
        }
        for (var r = 0; r < remotes.length; ++r)
            entries.push({ name: remotes[r].name, slot: remotes[r].slot, engine: null, remote: remotes[r].deck,
                           localLetter: "" })
        entries = entries.slice(0, 4)
        // The strip area always shows at least two players (A and B first):
        // free slots appear as empty strips so the layout never jumps.
        if (!window.controllerOnlyActive || entries.length > 0) {
            for (var s = 0; s < 4 && entries.length < 2; ++s) {
                var taken = false
                for (var e = 0; e < entries.length; ++e)
                    if (entries[e].slot === s)
                        taken = true
                if (!taken) {
                    entries.push({ name: String.fromCharCode(65 + s), slot: s, engine: null, remote: null,
                                   localLetter: "", placeholder: true })
                }
            }
        }
        // Order of the layers: C A B D.
        entries.sort(function(a, b) { return window.layerOrder(a.slot) - window.layerOrder(b.slot) })
        return entries
    }
    // Left to right the layers are C A B D, so the strips and waveforms stack in that order.
    function layerOrder(slot) { return [1, 2, 0, 3][slot] }
    // Clicking the beat strips switches them to the waveform of the tempo master deck (same area).
    property bool masterViewActive: false
    readonly property var masterEntry: {
        var list = window.beatStripModel
        for (var i = 0; i < list.length; ++i) {
            var e = list[i]
            if (e.placeholder)
                continue
            if (e.engine ? e.engine.syncMaster === true : (e.remote ? e.remote.isMaster === true : false))
                return e
        }
        return null
    }
    // Library load targets: the same players as the strips (2 in 2-deck mode,
    // 1 in single mode, plus linked remote decks), ordered by player slot.
    readonly property var loadTargetModel: {
        var list = window.beatStripModel.filter(function(e) { return !e.placeholder })
        // A computer without audio can send to every player of the audio computer as soon as it is
        // known (its hello), without waiting for the first deck state.
        var link = window.brockLinkRef
        if (window.controllerOnlyActive && link) {
            var known = link.playerTargets
            for (var t = 0; t < known.length; ++t) {
                var present = false
                for (var q = 0; q < list.length; ++q)
                    if (list[q].slot === known[t].slot && list[q].remote)
                        present = true
                if (!present)
                    list.push({ name: known[t].name, slot: known[t].slot, engine: null,
                                remote: { instanceId: known[t].instanceId, slot: known[t].slot },
                                localLetter: "" })
            }
        }
        list.sort(function(a, b) { return a.slot - b.slot })
        return list
    }
    // Single player: the other decks never keep playing.
    function _silenceOtherDecks() {
        // In dual-screen mode the other deck belongs to the other window.
        if (window.dualScreen)
            return
        if (!window.singlePlayerActive && !window.controllerOnlyActive)
            return
        var engines = [deckA, deckB, deckC, deckD]
        for (var i = 0; i < engines.length; ++i)
            if ((window.controllerOnlyActive || i !== 0) && engines[i] && engines[i].isPlaying)
                engines[i].pause()
    }
    onControllerOnlyActiveChanged: _silenceOtherDecks()
    onSinglePlayerActiveChanged: _silenceOtherDecks()
    onSinglePlayerIndexChanged: _silenceOtherDecks()

    // Tracks sent by a linked BROCKDJ player.
    Connections {
        target: window.brockLinkRef
        enabled: !window.secondaryScreen
        function onLoadRequested(engineIndex, path, fromPeer) {
            var engine = window.engineAtReal(engineIndex)
            if (engine && !engine.isPlaying)
                engine.loadTrack(path)
        }
    }
    // The area is always two rows high; with 3-4 players the rows get thinner.
    readonly property int beatStripsHeight: window.beatStripsVisible ? window.beatStripRowHeight * 2 : 0
    readonly property real beatStripRowActual: window.beatStripsHeight / Math.max(2, window.beatStripModel.length)
    readonly property real waveformMinimumHeight:
        Math.min(window.scaledWaveformHeight, window.adaptiveWaveformHeight)
    readonly property int libraryReserveHeight: !window.effectiveLibraryVisible ? 0 : Math.round(180 * window.uiScale)
    readonly property int fixedPerformanceHeight:
        (window.primaryDeckRowVisible ? window.scaledDeckMixerHeight : 0)
        + (window.secondaryDeckRowVisible ? window.scaledDeckMixerHeight : 0)
        + (window.crossfaderVisible ? window.crossfaderBarHeight + 1 : 0)
        + (window.fxVisible ? window.fxBarHeight : 0)
    readonly property real waveformAvailableHeight: _snapLengthToPhysicalPixels(Math.max(
        0,
        performanceSizingHeight - window.topBarHeight - window.fixedPerformanceHeight
        - window.aioDeckControlsHeight - window.libraryReserveHeight - window.beatStripsHeight - 6
    ))
    // One player row is as high as a row in two-player mode, whatever the window size: the area
    // never grows beyond the scaled reference height. Single mode shows one row, two-player mode
    // two, and the four-player mode divides the two-row area among four.
    // All-in-one with nothing else open: the waveforms take the free height like on a CDJ screen,
    // instead of leaving empty bands between the rows.
    readonly property bool aioWaveformsFillSpace: window.allInOneMode && !window.effectiveLibraryVisible
        && !window.settingsPanelActive && !window.samplerPageActive && !window.fxPageActive
        && !window.sourcePageActive && !window.allInOnePanelActive
    readonly property real adaptiveWaveformHeight: !window.waveformsShown ? 0
        : _snapLengthToPhysicalPixels(Math.max(0,
            Math.min(window.waveformAvailableHeight, window.aioWaveformsFillSpace
                                                      ? window.scaledWaveformHeight * 2.4 : window.scaledWaveformHeight)
            * (window.singlePlayerActive ? 0.5 : 1.0)))
    // MAIN LAYOUT – direct child, no async Loader wrapping
    DjNetworkPage { id: networkPage; deck: window.workspaceDeck }
    readonly property bool linkExportActive: networkPage.exporting
    function openEmulatorSetup() { networkPage.openEmulatorSetup() }
    function openDjNetwork() { networkPage.open() }
    DevelopmentControlsWindow {
        id: developmentControlsWindow
        appWindow: window
    }
    ColumnLayout {
        id: mainLayout
        anchors.fill: parent
        spacing: 0
        visible: false
        TopHeader {
            id: topHeader
            onAutoPlayRequested: performanceWorkspace.toggleAutoPlay()
            visible: !window.libraryWorkspaceActive
            onSearchRequested: {
                window.activeMainTab = "library"
                window.showLibrary = true
                Qt.callLater(function() { performanceWorkspace.librarySection.setFocusedPanel("search") })
            }
            selectedSourceType: performanceWorkspace.librarySection.activeTab === "usb" ? "usb" : "local"
            selectedSourceName: selectedSourceType === "usb" && deviceLibraryManager
                                ? deviceLibraryManager.selectedDeviceName : "Lokale Library"
            Layout.fillWidth: true
            Layout.minimumHeight: window.topBarHeight
            Layout.preferredHeight: window.topBarHeight
            Layout.maximumHeight: window.topBarHeight
            z: 10
        }

        LibraryWorkspaceDecks {
            id: libraryDecks
            objectName: "libraryWorkspaceDecks"
            Layout.fillWidth: true
            appWindow: window
            browser: performanceWorkspace.librarySection
            onSettingsRequested: topHeader.showStandaloneSettings()
            onAutoPlayRequested: performanceWorkspace.toggleAutoPlay()
        }

        PerformanceWorkspace {
            id: performanceWorkspace
            Layout.fillWidth: true
            Layout.fillHeight: true
            appWindow: window
        }

        LinkDeckStrip {
            Layout.fillWidth: true
            visible: window.libraryWorkspaceActive && networkPage.exporting
            network: networkPage.session
            browser: performanceWorkspace.librarySection
            onOpenRequested: networkPage.open()
        }
    }

    LibraryWorkspaceChooser {
        anchors.centerIn: parent
        visible: window.workspaceChoicePending && window.startupReady
                 && !appOverlays.startupOverlayVisible && !window.exitPromptVisible
        onWorkspaceSelected: mode => window.selectWorkspace(mode)
    }
}
