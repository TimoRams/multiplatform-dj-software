import QtQuick
import QtQml.Models
import QtQuick.Layouts
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import DJSoftware as Design

Rectangle {
    id: libraryRoot
    color: libraryRoot.bgBase
    focus: true
    readonly property var stemsController: typeof stems !== "undefined" ? stems : null

    readonly property var analysisJob: typeof libraryAnalyzer !== "undefined" ? libraryAnalyzer : null
    readonly property string selectedBeatEngine: typeof settingsManager !== "undefined" && settingsManager
        ? (settingsManager.beatAnalysisEngine || "classic") : "classic"
    readonly property string selectedBeatEngineLabel: selectedBeatEngine === "small" ? "Beat This! Small"
        : selectedBeatEngine === "full" ? "Beat This! Full" : "Classic DSP"
    readonly property bool offerSmallAnalysis: typeof settingsManager !== "undefined" && settingsManager
        && settingsManager.beatThisAvailable === true && selectedBeatEngine !== "small"

    function analyzeContextWith(engine) {
        if (analysisJob && ctxTrackId && ctxFilePath)
            analysisJob.analyzeTrack(ctxTrackId, ctxFilePath, ctxTitle, engine)
    }

    // ── External API ───────────────────────────────────────────────────────
    readonly property bool workspaceMode: window && window.libraryWorkspaceActive === true
    readonly property bool workspaceDualDeck: workspaceMode && window.libraryDualDeck === true
    property bool drivesOpen: false
    property int drivesWidth: 250
    property var openDrives: ({})
    readonly property int drivesLimit: Math.max(204, Math.min(460, Math.floor(width * 0.35)))
    property bool workspaceTreeVisible: true
    readonly property var columnSpecs: ({
        artwork: { label: qsTr("Cover"), width: 44 },
        title: { label: qsTr("Title"), width: 200, sort: "title" },
        artist: { label: qsTr("Artist"), width: 152, sort: "artist" },
        waveform: { label: qsTr("Waveform"), width: 160 },
        album: { label: qsTr("Album"), width: 155, sort: "album" },
        genre: { label: qsTr("Genre"), width: 105, sort: "genre" },
        durationSec: { label: qsTr("Length"), width: 66, sort: "time" },
        bpm: { label: "BPM", width: 66, sort: "bpm" },
        key: { label: qsTr("Key"), width: 70, sort: "key" },
        rating: { label: qsTr("Rating"), width: 88, sort: "rating" },
        bitrateKbps: { label: qsTr("Bitrate"), width: 76, sort: "kbps" },
        comment: { label: qsTr("Comment"), width: 190, sort: "comment" },
        playCount: { label: qsTr("Plays"), width: 76, sort: "playCount" },
        filePath: { label: qsTr("File path"), width: 250, sort: "filePath" }
    })
    readonly property var defaultColumnOrder: ["artwork", "title", "artist", "waveform", "durationSec", "bpm", "key",
        "rating", "album", "genre", "bitrateKbps", "playCount", "comment", "filePath"]
    readonly property var defaultHiddenColumns: ["album", "genre", "bitrateKbps", "playCount", "comment", "filePath"]
    property var columnOrder: defaultColumnOrder
    property var hiddenColumns: defaultHiddenColumns
    property var columnWidths: ({})
    property real columnOffset: 0
    readonly property var visibleColumns: columnOrder.filter(key => !hiddenColumns.includes(key))
    readonly property real totalColumnWidth: visibleColumns.reduce((total, key) => total + columnWidth(key), 0)
    readonly property bool workspaceColumnTable: workspaceMode
        && (activeTab === "library" || activeTab === "playlist" || (activeTab === "usb" && usbTrackViewVisible))

    function numericColumn(key) {
        return key === "bpm" || key === "durationSec" || key === "bitrateKbps"
            || key === "rating" || key === "playCount"
    }

    function baseColumnWidth(key) {
        if (columnWidths[key])
            return columnWidths[key]
        const natural = key === "waveform" && widePreview ? 232 : columnSpecs[key].width
        return workspaceMode && key !== "artwork" ? Math.round(natural * Math.max(1.0, tableZoom)) : natural
    }

    // Width of the table viewport, reported by the column header. When the
    // columns do not fill it, the title (or last) column takes the slack so the
    // table always spans the full width instead of ending in empty space.
    property real tableViewWidth: 0
    readonly property string stretchColumnKey: visibleColumns.includes("title")
        ? "title" : (visibleColumns.length ? visibleColumns[visibleColumns.length - 1] : "")

    function columnWidth(key) {
        const base = baseColumnWidth(key)
        if (key !== stretchColumnKey || columnWidths[key] || tableViewWidth <= 0)
            return base
        const used = visibleColumns.reduce((total, column) => total + baseColumnWidth(column), 0)
        return base + Math.max(0, tableViewportWidth(tableViewWidth) - used)
    }

    function tableViewportWidth(viewWidth) {
        return Math.max(0, viewWidth - 16 - (viewWidth >= 520 ? 36 : 6))
    }

    function columnSettingsKey() {
        return activeTab === "usb" && workspaceExternalSourceId
            ? "libraryColumns/" + workspaceExternalSourceId : "libraryColumns"
    }

    function restoreColumns() {
        columnOrder = defaultColumnOrder
        hiddenColumns = defaultHiddenColumns
        columnWidths = ({})
        if (typeof settingsManager === "undefined" || !settingsManager)
            return
        try {
            const layout = JSON.parse(settingsManager.getUiState(columnSettingsKey(), "{}"))
            const order = Array.isArray(layout.order) ? layout.order.filter(key => defaultColumnOrder.includes(key)) : []
            if (order.length > 0 && !order.includes("waveform"))
                order.splice(order.indexOf("artist") + 1, 0, "waveform")
            columnOrder = Array.from(new Set(order.concat(defaultColumnOrder)))
            hiddenColumns = Array.isArray(layout.hidden)
                ? layout.hidden.filter(key => defaultColumnOrder.includes(key))
                : defaultHiddenColumns
            if (visibleColumns.length === 0)
                hiddenColumns = defaultHiddenColumns
            const widths = {}
            for (const key of defaultColumnOrder) {
                const width = layout.widths && Number(layout.widths[key])
                if (Number.isFinite(width))
                    widths[key] = Math.min(560, Math.max(key === "artwork" ? 36 : 54, width))
            }
            columnWidths = widths
        } catch (error) {
            console.warn("Unable to restore library columns", error)
        }
    }

    function saveColumns() {
        saveWorkspacePanelSetting(columnSettingsKey(), JSON.stringify({
            order: columnOrder, hidden: hiddenColumns, widths: columnWidths
        }))
    }

    function toggleColumn(key) {
        if (visibleColumns.length === 1 && visibleColumns[0] === key)
            return
        hiddenColumns = hiddenColumns.includes(key)
            ? hiddenColumns.filter(value => value !== key) : hiddenColumns.concat(key)
        saveColumns()
    }

    function moveColumn(key, target) {
        if (key === target)
            return
        const order = columnOrder.slice()
        const index = order.indexOf(target)
        order.splice(order.indexOf(key), 1)
        order.splice(index, 0, key)
        columnOrder = order
        saveColumns()
    }

    function resetColumns() {
        columnOrder = defaultColumnOrder
        hiddenColumns = defaultHiddenColumns
        columnWidths = ({})
        columnOffset = 0
        saveColumns()
    }

    function openColumnMenu() {
        columnMenu.popup()
    }

    property bool workspaceInspectorVisible: true
    readonly property bool workspaceInspectorAvailable: workspaceMode && width >= 1120
    property int workspaceTreeWidth: 216
    property int workspaceInspectorWidth: 214
    readonly property int workspaceTreeLimit: Math.max(154, Math.min(360, Math.floor(width * 0.34)))
    readonly property int workspaceInspectorLimit: Math.min(340, Math.floor(width * 0.24))
    readonly property bool workspaceCanImport: !!libraryDb
    readonly property bool workspaceCanExport: !!libraryDb && activeTab === "playlist" && !!currentPlaylistId

    readonly property int workspaceVisibleTrackCount: {
        if (!workspaceMode)
            return -1
        switch (activeTab) {
        case "library": return libTrackList.count
        case "playlist": return plTrackList.count
        case "usb": return usbTrackViewVisible ? usbTrackList.count : -1
        case "files": return filteredFileTracks.length
        case "favorites":
        case "history":
        case "crate":
        case "queue":
        case "smartcoll": return varlistTrackList.count
        default: return -1
        }
    }

    function openCreatePlaylist(parentId, trackId) {
        createPlaylistDialog.parentId = parentId
        createPlaylistDialog.pendingTrackId = trackId
        createPlaylistDialog.open()
    }

    function openPlaylistActions(playlistId, name, parentId) {
        playlistContextMenu.targetId = playlistId
        playlistContextMenu.targetName = name
        playlistContextMenu.targetParentId = parentId
        _popupMenuAt(playlistContextMenu)
    }

    function openCurrentPlaylistActions() {
        const playlist = allPlaylists.find(entry => entry.id === currentPlaylistId)
        if (playlist) openPlaylistActions(playlist.id, playlist.name, playlist.parentId || "")
    }

    function openWorkspaceImport() {
        importPlaylistFileDialog.parentId = ""
        importPlaylistFileDialog.open()
    }

    function openWorkspacePlaylistExport() {
        if (workspaceCanExport)
            openPlaylistExport(currentPlaylistId, currentPlaylistName)
    }

    function openRbPlaylistExport(playlistId = currentPlaylistId, playlistName = currentPlaylistName) {
        if (!libraryDb || !playlistId)
            return
        rbPlaylistExportDialog.playlistId = playlistId
        rbPlaylistExportDialog.playlistName = playlistName
        rbPlaylistExportDialog.selectedFile = rbPlaylistExportDialog.currentFolder + "/"
            + encodeURIComponent(_playlistFileBaseName(playlistName)) + ".xml"
        rbPlaylistExportDialog.open()
    }

    readonly property bool usbExporterAvailable: !!libraryDb

    function openRbUsbExport(playlistId = currentPlaylistId, playlistName = currentPlaylistName) {
        if (!usbExporterAvailable || !playlistId || libraryDb.healthBusy)
            return
        rbUsbExportDialog.playlistId = playlistId
        rbUsbExportDialog.trackId = ""
        rbUsbExportDialog.selectionName = playlistName
        rbUsbExportDialog.deviceId = ""
        rbUsbExportDialog.open()
    }

    readonly property bool canExportContextTrack: usbExporterAvailable && !!ctxTrackId
        && !!ctxFilePath && !isExternalTrack(ctxTrackId)

    function openRbUsbTrackExport() {
        if (!canExportContextTrack || libraryDb.healthBusy)
            return
        rbUsbExportDialog.playlistId = ""
        rbUsbExportDialog.trackId = ctxTrackId
        rbUsbExportDialog.selectionName = ctxTitle
        rbUsbExportDialog.deviceId = ""
        rbUsbExportDialog.open()
    }

    readonly property var rbUsbImportDevice: activeTab === "usb" && typeof deviceLibraryManager !== "undefined"
        && deviceLibraryManager
        ? workspaceUsbDevices.find(device => device.id === deviceLibraryManager.selectedDeviceId
            && device.ready && device.readEnabled && device.libraryAvailable && !device.recoveryRequired
            && (device.libraryType === "rekordboxLegacy" || device.libraryType === "rekordboxDeviceLibraryPlus"))
        : null
    readonly property bool canImportRbUsb: !!libraryDb && !libraryDb.healthBusy && !!rbUsbImportDevice

    function openRbUsbImport() {
        if (canImportRbUsb) {
            rbUsbImportDialog.deviceId = rbUsbImportDevice.id
            rbUsbImportDialog.mountPath = rbUsbImportDevice.mountPath
            rbUsbImportDialog.open()
        }
    }

    function openPlaylistExport(playlistId, name) {
        exportPlaylistFileDialog.playlistId = playlistId
        exportPlaylistFileDialog.selectedFile = exportPlaylistFileDialog.currentFolder + "/"
            + encodeURIComponent(_playlistFileBaseName(name)) + ".m3u8"
        exportPlaylistFileDialog.open()
    }

    property string workspaceLocalTab: "library"
    readonly property bool workspaceUtilityActive: workspaceMode && isWorkspaceUtility(activeTab)
    readonly property bool workspaceCollectionActive: activeTab !== "usb" && !workspaceUtilityActive

    function isWorkspaceUtility(tab) {
        return tab === "files" || tab === "streaming" || tab === "health"
    }

    function openWorkspaceUtility(tab) {
        if (!isWorkspaceUtility(tab) || activeTab === tab)
            return
        if (workspaceCollectionActive || (activeTab === "usb" && workspaceProviderReady && !pendingWorkspaceBrowseRestore))
            rememberWorkspaceBrowse()
        ++workspaceBrowseGeneration
        pendingWorkspaceBrowseRestore = null
        activeTab = tab
        searchText = ""
        setFocusedPanel("tracks")
    }
    property var workspaceUsbExpanded: ({})
    property int workspaceCollectionRevision: 0
    property int workspaceExternalRevision: 0
    readonly property var workspaceTrack: {
        if (!workspaceMode)
            return ({})
        if (activeTab === "files") {
            const path = getCursorFilePath()
            return path ? { title: fileCursorName, filePath: path } : ({})
        }
        if (!browserCursorActive || browserCursorIndex < 0)
            return ({})
        if (activeTab === "usb") {
            return (usbTrackViewVisible && deviceLibraryManager && workspaceExternalRevision >= 0)
                ? deviceLibraryManager.trackAt(browserCursorIndex) : ({})
        }
        if (activeTab === "library" && libraryModel && libraryModel.trackDetailsAtRow
                && workspaceCollectionRevision >= 0) {
            // Track details are read through an invokable. In-place edits must also invalidate it.
            return libraryModel.trackDetailsAtRow(browserCursorIndex) || ({})
        }
        return currentListTracks[browserCursorIndex] || ({})
    }

    function loadWorkspaceTrack(path, trackId, deckLetter = "A") {
        if (deckLetter === "A" || (deckLetter === "B" && workspaceDualDeck))
            loadTrackToDeck(deckLetter, path, trackId)
    }

    readonly property var workspaceDevices: typeof deviceLibraryManager !== "undefined" && deviceLibraryManager
        ? deviceLibraryManager.devices : []
    readonly property var workspaceLocalRb: workspaceDevices.find(device => device.localRb) || null
    readonly property bool workspaceLocalRbActive: activeTab === "usb" && workspaceExternalSourceId === "local-rb"
    readonly property var workspaceUsbDevices: workspaceDevices.filter(device => !device.localRb)
    property string workspaceExternalSourceId: ""
    readonly property string workspacePhysicalSourceId: activeTab === "usb" && workspaceExternalSourceId !== "local-rb"
        ? workspaceExternalSourceId : ""
    readonly property var workspaceActiveProvider: workspaceDevices.find(device => device.id === workspaceExternalSourceId) || null
    readonly property bool workspaceProviderReady: !!workspaceActiveProvider && workspaceActiveProvider.ready
        && workspaceActiveProvider.libraryAvailable && deviceLibraryManager.selectedDeviceId === workspaceExternalSourceId
    property var workspaceBrowseStates: ({})
    property int workspaceBrowseGeneration: 0

    function workspaceBrowseList() {
        return activeTab === "usb" ? usbTrackList : activeTab === "playlist" ? plTrackList
            : activeTab === "library" ? libTrackList : varlistTrackList
    }

    function rememberWorkspaceBrowse() {
        const external = activeTab === "usb"
        const key = external ? workspaceExternalSourceId : "collection"
        if (!key)
            return
        const list = workspaceBrowseList()
        workspaceBrowseStates[key] = {
            search: searchText, row: browserCursorIndex, track: activeTrackId, y: list.contentY, offset: columnOffset,
            panel: focusedPanel,
            playlist: external ? usbPreviewPlaylistId : "", folders: workspaceUsbExpanded,
            browseMode: usbBrowseMode, focusArea: usbFocusArea, level: usbPlaylistLevelId,
            playlistRow: usbPrimaryCursorIndex, origin: usbPlaylistTrackOrigin,
            sort: external && deviceLibraryManager ? deviceLibraryManager.sortField : "",
            ascending: external && deviceLibraryManager ? deviceLibraryManager.sortAscending : true
        }
        if (!external)
            workspaceLocalTab = activeTab
    }

    function restoreWorkspaceBrowse(key, state, list) {
        if (!state)
            return
        searchText = state.search
        const generation = workspaceBrowseGeneration
        function restore() {
            if (generation !== workspaceBrowseGeneration
                    || (activeTab === "usb" ? workspaceExternalSourceId : "collection") !== key)
                return
            if (key !== "collection" && !workspaceProviderReady)
                return
            activeTrackId = state.track
            browserCursorIndex = state.row
            ensureActiveTrackForCurrentTab()
            setFocusedPanel(state.panel)
            columnOffset = state.offset
            list.contentY = Math.max(list.originY, Math.min(list.originY + Math.max(0, list.contentHeight - list.height), state.y))
        }
        pendingWorkspaceBrowseRestore = key !== "collection" && deviceLibraryManager.trackRowsLoading ? restore : null
        if (!pendingWorkspaceBrowseRestore)
            Qt.callLater(restore)
    }
    property var pendingWorkspaceBrowseRestore: null

    function openWorkspaceCollection() {
        if (workspaceCollectionActive)
            return
        if (activeTab === "usb" && workspaceProviderReady && !pendingWorkspaceBrowseRestore)
            rememberWorkspaceBrowse()
        ++workspaceBrowseGeneration
        pendingWorkspaceBrowseRestore = null
        const state = workspaceBrowseStates.collection
        searchText = state ? state.search : ""
        activeTab = workspaceLocalTab
        restoreColumns()
        restoreWorkspaceBrowse("collection", state, workspaceBrowseList())
    }

    function openWorkspaceProvider(id) {
        const device = workspaceDevices.find(entry => entry.id === id)
        if (!device || !device.ready || device.locked || device.libraryAvailable === false)
            return false
        if (activeTab === "usb" && workspaceExternalSourceId === id && usbBrowseMode !== "source"
                && deviceLibraryManager.selectedDeviceId === id)
            return true
        if (workspaceCollectionActive || (activeTab === "usb" && workspaceProviderReady
                && usbBrowseMode !== "source" && !pendingWorkspaceBrowseRestore))
            rememberWorkspaceBrowse()
        ++workspaceBrowseGeneration
        pendingWorkspaceBrowseRestore = null
        workspaceExternalSourceId = id
        workspaceProviderDetached = false
        const state = workspaceBrowseStates[id]
        resetUsbNavigation()
        deviceLibraryManager.chooseDevice(id)
        workspaceUsbExpanded = state ? state.folders : ({})
        searchText = state ? state.search : ""
        activeTab = "usb"
        setFocusedPanel("tracks")
        restoreColumns()
        deviceLibraryManager.setFilterText(searchText)
        const playlist = state && deviceLibraryManager.currentPlaylists.find(entry => entry.id === state.playlist)
        if (playlist && state.browseMode === "playlistTracks")
            openUsbPlaylistTracks(playlist, state.origin)
        else if (state && state.browseMode === "playlists") {
            openUsbPlaylists()
            usbPlaylistLevelId = state.level
            usbPrimaryCursorIndex = state.playlistRow
        } else
            openUsbAllTracks()
        if (state)
            usbFocusArea = state.focusArea
        if (state && state.sort)
            deviceLibraryManager.setSort(state.sort, state.ascending)
        restoreWorkspaceBrowse(id, state, usbTrackList)
        return true
    }

    function openWorkspaceUsbIfReady() {
        if (!workspaceMode || activeTab !== "usb" || !deviceLibraryManager)
            return
        const device = workspaceActiveProvider
        if (device && device.libraryAvailable && !device.locked) {
            if (deviceLibraryManager.selectedDeviceId !== device.id || workspaceProviderDetached)
                openWorkspaceProvider(device.id)
        } else if (usbBrowseMode !== "source") {
            ++workspaceBrowseGeneration
            pendingWorkspaceBrowseRestore = null
            workspaceProviderDetached = true
            resetUsbNavigation()
        }
    }
    property bool workspaceProviderDetached: false

    function workspaceUsbFolderOpen(entry) {
        return workspaceUsbExpanded[entry.id] === true
    }

    function toggleWorkspaceUsbFolder(id) {
        const expanded = Object.assign({}, workspaceUsbExpanded)
        expanded[id] = !expanded[id]
        workspaceUsbExpanded = expanded
    }

    function workspaceUsbTrail(entry) {
        const names = []
        const seen = new Set()
        while (entry && !seen.has(entry.id)) {
            names.unshift(entry.name)
            seen.add(entry.id)
            entry = usbPlaylistById(entry.parentId)
        }
        return names.join("  /  ")
    }

    readonly property var workspaceUsbTree: workspaceMode && activeTab === "usb" && workspaceProviderReady
        ? buildWorkspaceUsbTree(usbAllPlaylists, workspaceUsbExpanded) : []

    function buildWorkspaceUsbTree(playlists, expanded) {
        const children = Object.create(null)
        for (const entry of playlists) {
            const parentId = entry.parentId || ""
            if (!children[parentId])
                children[parentId] = []
            children[parentId].push(entry)
        }
        for (const siblings of Object.values(children))
            siblings.sort((a, b) => a.sortOrder - b.sortOrder || a.name.localeCompare(b.name))
        const rows = []
        function append(parentId, guides) {
            const siblings = children[parentId]
            if (!siblings || guides.length >= 32)
                return
            siblings.forEach((entry, index) => {
                const last = index === siblings.length - 1
                rows.push({ entry: entry, guides: guides, last: last })
                if (entry.folder && expanded[entry.id] === true)
                    append(entry.id, guides.concat(!last))
            })
        }
        append("", [])
        return rows
    }

    onWorkspaceModeChanged: if (workspaceMode) {
        if (activeTab === "usb" && !workspaceExternalSourceId && deviceLibraryManager)
            workspaceExternalSourceId = deviceLibraryManager.selectedDeviceId
        openWorkspaceUsbIfReady()
        restoreColumns()
    }

    property string activeTab:         "library"  // "library" | "playlist" | "files" | "streaming" | "usb"
    property string librarySubTab:     "allSongs"
    property string searchText:        ""
    property string currentPlaylistId: ""
    property var playlistBank: [null, null, null, null]
    readonly property var bankPlaylist: {
        if (activeTab === "playlist" && currentPlaylistId)
            return { id: currentPlaylistId, name: currentPlaylistName, device: "" }
        if (activeTab === "usb" && usbPreviewPlaylist && deviceLibraryManager)
            return { id: usbPreviewPlaylist.id, name: usbPreviewPlaylist.name,
                     device: deviceLibraryManager.selectedDeviceId }
        return null
    }

    function storePlaylistBank(index) {
        if (!bankPlaylist || !settingsManager)
            return
        const slots = playlistBank.slice()
        slots[index] = bankPlaylist
        playlistBank = slots
        settingsManager.setUiState("playlistBank", JSON.stringify(slots))
    }

    function bankSlotAvailable(slot) {
        if (!slot)
            return false
        if (slot.device)
            return deviceLibraryManager && deviceLibraryManager.devices.some(function(device) {
                return device.id === slot.device && device.ready
            })
        return allPlaylists.some(function(playlist) { return playlist.id === slot.id })
    }

    function openPlaylistBank(index) {
        const slot = playlistBank[index]
        if (!slot) {
            storePlaylistBank(index)
            return
        }
        if (!bankSlotAvailable(slot))
            return
        if (!slot.device) {
            if (workspaceMode)
                openWorkspaceCollection()
            const playlist = allPlaylists.find(function(entry) { return entry.id === slot.id })
            aioOpenPlaylist(playlist.id, playlist.name)
            return
        }
        if (workspaceMode) {
            if (openWorkspaceProvider(slot.device))
                openUsbPlaylistTracks(usbPlaylistById(slot.id), "source")
            return
        }
        activeTab = "usb"
        if (deviceLibraryManager.selectedDeviceId !== slot.device)
            deviceLibraryManager.chooseDevice(slot.device)
        openUsbPlaylistTracks(usbPlaylistById(slot.id), "source")
    }

    property string currentPlaylistName: ""
    property string usbBrowseMode: "source" // source | tracks | playlists | playlistTracks
    property string usbFocusArea: "source" // source | primary | tracks
    property int usbSourceCursorIndex: 0
    property string usbPlaylistLevelId: ""
    property int usbPrimaryCursorIndex: 0
    property string usbPreviewPlaylistId: ""
    property string usbPlaylistTrackOrigin: ""
    readonly property bool usbTrackViewVisible: usbBrowseMode === "tracks"
                                                 || usbBrowseMode === "playlistTracks"
    readonly property var usbAllPlaylists: deviceLibraryManager
                                          ? deviceLibraryManager.currentPlaylists : []
    readonly property var usbPrimaryPlaylists: usbPlaylistChildren(usbPlaylistLevelId)
    readonly property var usbPrimaryEntry: usbPlaylistEntryAt(usbPrimaryPlaylists,
                                                               usbPrimaryCursorIndex)
    readonly property var usbPreviewFolder: usbPrimaryEntry && usbPrimaryEntry.folder
                                            ? usbPrimaryEntry : null
    readonly property var usbPreviewFolderEntries: usbPreviewFolder
                                                   ? usbPlaylistChildren(usbPreviewFolder.id) : []
    readonly property var usbPreviewPlaylist: usbPlaylistById(usbPreviewPlaylistId)

    // Playlist data (loaded from C++ on demand)
    property var allPlaylists:   []   // [{id, name, parentId, sortOrder, trackCount}, ...]
    property var playlistTracks: []   // [{trackId, title, artist, ...}, ...] for currentPlaylistId
    property var expandedPlaylists: ({})  // id → true if expanded

    // ── New library data ───────────────────────────────────────────────────
    property var favoriteTracks:          []
    property var historyTracks:           []
    property var prepareCrateTracks:      []
    property var queueTracks:             []
    property var allTags:                 []
    property var smartCollections:        []
    property var smartCollectionTracks:   []
    property string currentSmartCollectionId:   ""
    property string currentSmartCollectionName: ""
    property string historyPeriod:        "all"  // "today" | "week" | "month" | "all"

    // Context menu state (shared between library + playlist views)
    property bool ctxUsbNeedsRepair: false
    property string ctxUsbExpectedPath: ""
    property string ctxUsbIssue: ""
    property string ctxTrackId:   ""
    property string ctxFilePath:  ""
    property string ctxTitle:     ""
    property bool ctxTrackAnalyzed: false

    // Track notes panel state
    property bool   notesPanelOpen:    false
    property string notesPanelTrackId: ""
    property string notesPanelTitle:   ""

    // ── Browser cursor + focus system ─────────────────────────────────────
    // focusedPanel: which panel receives keyboard input
    //   "tracks"  — main track list (default)
    //   "sidebar" — playlist tree
    //   "search"  — search TextField has active focus
    property string focusedPanel: "tracks"

    property string fileCursorName: ""
    property string fileCursorFolder: ""
    readonly property bool fileCursorInFolder: libraryManager && fileCursorFolder === libraryManager.currentFolder
    property int  browserCursorIndex:  -1
    property bool browserCursorActive: false

    property int  sidebarCursorIndex:  -1
    property bool sidebarCursorActive: false
    property string sidebarCursorPlaylistId: ""

    // ── Active track selection (single source of truth) ─────────────────
    property string activeTrackId:       ""
    property string activeTrackFilePath: ""
    property int    activeTrackIndex:    -1
    property string activeTrackSource:   ""   // "library" | "playlist" | "usb"

    // ── Sidebar keyboard navigation map ─────────────────────────────────
    readonly property int sidebarTopNavCount: 5   // All Tracks + Favorites + History + Crate + Queue
    readonly property int sidebarBottomNavCount: 3 // Files / Streaming / Health
    // Check named by a "health:<check>" term in the search, for the "mark as fine" menu entry.
    readonly property string activeHealthCheck: {
        const m = /(?:^|\s)health:(\w+)/i.exec(searchText)
        return m ? m[1].toLowerCase() : ""
    }

    function showHealthQuery(query) {
        searchText = query
        activeTab = "library"
    }
    readonly property int sidebarSmartCollCount: smartCollections.length
    readonly property int sidebarPlaylistStartIndex: sidebarTopNavCount + sidebarSmartCollCount

    onActiveTabChanged: {
        columnOffset = 0
        syncSidebarCursorToSelection()
        ensureActiveTrackForCurrentTab()
        if      (activeTab === "favorites")  loadFavorites()
        else if (activeTab === "history")    loadHistory()
        else if (activeTab === "crate")      loadCrate()
        else if (activeTab === "queue")      loadQueue()
        else if (activeTab === "smartcoll")  loadSmartCollectionTracks(currentSmartCollectionId)
    }

    onVisiblePlaylistsChanged: {
        const savedIndex = focusedPanel === "sidebar" && sidebarCursorPlaylistId
                         ? _playlistIndexForId(sidebarCursorPlaylistId) : -1
        if (savedIndex >= 0) {
            sidebarCursorIndex = sidebarPlaylistStartIndex + savedIndex
            sidebarCursorActive = true
            _ensureSidebarVisible(sidebarCursorIndex)
        } else {
            syncSidebarCursorToSelection()
        }
    }

    onSidebarCursorIndexChanged: {
        if (sidebarCursorIndex < 0) return
        const entry = sidebarEntryAt(sidebarCursorIndex)
        sidebarCursorPlaylistId = entry && entry.type === "playlist" && entry.data ? entry.data.id : ""
    }

    onCurrentPlaylistIdChanged: {
        syncSidebarCursorToSelection()
    }

    onPlaylistTracksChanged: {
        if (activeTab === "playlist") ensureActiveTrackForCurrentTab()
    }

    onPlaylistSortFieldChanged: {
        if (activeTab === "playlist") ensureActiveTrackForCurrentTab()
    }

    onPlaylistSortAscendingChanged: {
        if (activeTab === "playlist") ensureActiveTrackForCurrentTab()
    }

    // ── Theme ───────────────────────────────────────────────────────────────
    readonly property color bgBase:      Design.UiTheme.displayBackground
    readonly property color bgSidebar:   workspaceMode ? Design.UiTheme.surfaceInset : Design.UiTheme.navigationSurface
    readonly property color bgSidebarHv: Design.UiTheme.controlHover
    readonly property color bgToolbar:   Design.UiTheme.surface
    readonly property color bgHeader:    workspaceMode ? Design.UiTheme.surfaceInset : Design.UiTheme.navigationSurface
    readonly property color bgRowEven:   Design.UiTheme.displayBackground
    readonly property color bgRowOdd:    workspaceMode ? Design.UiTheme.surfaceInset : Design.UiTheme.displayBackground
    readonly property color bgRowHover:  Design.UiTheme.surfaceRaised
    readonly property color bgRowActive: workspaceMode ? Design.UiTheme.selectionSurface : Design.UiTheme.browserSelectionSurface
    readonly property color borderSub:   Design.UiTheme.borderSubtle
    readonly property color borderMain:  Design.UiTheme.borderSubtle
    readonly property color borderHigh:  Design.UiTheme.borderStrong
    readonly property color textPrimary: Design.UiTheme.textPrimary
    readonly property color textSecond:  Design.UiTheme.textSecondary
    readonly property color textDim:     Design.UiTheme.textDim
    readonly property color textMuted:   Design.UiTheme.textMuted
    readonly property color accentBlue:  Design.UiTheme.blue
    readonly property color accentBlueLt:Design.UiTheme.blue
    readonly property color accentGreen: Design.UiTheme.green
    readonly property color accentGreenLt:Design.UiTheme.greenBright
    readonly property color accentOrange:Design.UiTheme.orange
    readonly property color accentRed:   Design.UiTheme.red
    readonly property color accentKey:   Design.UiTheme.blue
    readonly property color accentKeyMatch: Design.UiTheme.green
    readonly property color accentKeyCompat: Design.UiTheme.deckD
    readonly property color sidebarSel:  bgRowActive
    readonly property color textMeta:    Design.UiTheme.textLabel
    readonly property color textNav:     Design.UiTheme.textSecondary

    // Prepare table zoom: scales row height and text together (0.9 … 1.4).
    property real tableZoom: 1.0
    function tableFont(base) { return Math.round(window.sp(base) * (workspaceMode ? tableZoom : 1.0)) }
    function setTableZoom(zoom) {
        tableZoom = Math.max(0.85, Math.min(1.5, zoom))
        saveWorkspacePanelSetting("libraryTableZoom", String(tableZoom))
    }
    readonly property int rowH:       workspaceMode ? Math.round((widePreview ? 44
        : workspaceViewMode === "standard" ? 34 : 28) * tableZoom) : 34
    readonly property int hdrH:       workspaceMode ? Math.round(30 * Math.max(1.0, Math.min(1.25, tableZoom))) : 34
    readonly property int toolbarH:   workspaceMode ? Design.UiTheme.toolbarContentHeight : touchMode ? 56 : 48
    readonly property int sidebarW:   touchMode ? 0 : workspaceMode ? Math.min(workspaceTreeWidth, workspaceTreeLimit) : 216
    property string viewMode: "compact"
    property string workspaceViewMode: "compact"
    property string aioViewMode: "normal"
    readonly property string trackViewMode: workspaceMode ? "compact" : touchMode ? aioViewMode : viewMode
    readonly property bool widePreview: workspaceMode
        ? workspaceViewMode === "normal" || window.libraryBrowserExpanded === true
        : trackViewMode === "normal" || window.libraryExpanded === true
    readonly property string workspaceSourceLabel: activeTab === "playlist" ? currentPlaylistName
        : activeTab === "smartcoll" ? currentSmartCollectionName
        : activeTab === "usb" ? (workspaceMode && !workspaceProviderReady
            ? qsTr("Library unavailable") : deviceLibraryManager ? deviceLibraryManager.selectedDeviceName : qsTr("USB"))
        : activeTab === "library" ? qsTr("All Tracks")
        : activeTab === "favorites" ? qsTr("Favorites") : activeTab === "history" ? qsTr("History")
        : activeTab === "queue" ? qsTr("Queue") : activeTab === "crate" ? qsTr("Prepare Crate")
        : activeTab === "files" ? qsTr("Local folders") : qsTr("Collection")

    function setWorkspaceViewMode(mode) {
        if (!["compact", "standard", "normal"].includes(mode))
            return
        workspaceViewMode = mode
        saveWorkspacePanelSetting("libraryWorkspaceViewMode", mode)
    }
    readonly property bool touchMode: !libraryRoot.workspaceMode && window.allInOneMode
    property string aioBrowseScreen: "home" // home | artist | album | key | playlist | history | matching | folder
    readonly property int aioNavPanelW: touchMode ? Design.UiTheme.sourceTileSide : 0
    property string aioBrowseSelection: ""
    property string aioBrowseFocusKey: ""
    property int aioBrowseFocusIndex: -1
    property bool aioBrowseDrilled: false
    // AIO cursor zones: nav (category tiles) → picker → tracks (→ drilled)
    property string aioFocusZone: "tracks"
    property int aioNavCursorIndex: 2
    readonly property bool aioCursorTracksActive: !touchMode || aioFocusZone === "tracks"
    readonly property bool aioCursorPickerActive: touchMode && aioFocusZone === "picker"
    readonly property bool aioCursorNavActive: touchMode && aioFocusZone === "nav"
    property var aioArtistList: []
    property var aioAlbumList: []
    property var aioKeyList: []
    readonly property bool aioLibSplitBrowse: touchMode && activeTab !== "usb" && (
           aioBrowseScreen === "artist" || aioBrowseScreen === "album"
        || aioBrowseScreen === "key" || aioBrowseScreen === "matching")
    readonly property bool aioPlaylistSplitBrowse: touchMode && activeTab !== "usb"
                                                   && aioBrowseScreen === "playlist"
    readonly property bool aioHistorySplitBrowse: touchMode && activeTab !== "usb"
                                                  && aioBrowseScreen === "history"
    readonly property bool aioFolderSplitBrowse: touchMode && activeTab !== "usb"
                                                 && aioBrowseScreen === "folder"
    readonly property bool previewActive: typeof libraryPreview !== "undefined"
                                            && libraryPreview && libraryPreview.playing
    readonly property int previewBarHeight: previewActive && !workspaceMode ? (touchMode ? 58 : 50) : 0
    readonly property int previewBarReserve: previewBarHeight
    property int openSwipeRowIndex: -1
    property bool filterPanelOpen: false
    readonly property bool filtersActive: libraryModel && (
        libraryModel.filterBpmMin > 0 || libraryModel.filterBpmMax > 0
        || (libraryModel.filterKey && libraryModel.filterKey.length > 0)
        || (libraryModel.filterArtist && libraryModel.filterArtist.length > 0)
        || (libraryModel.filterAlbum && libraryModel.filterAlbum.length > 0)
        || (libraryModel.filterSourcePath && libraryModel.filterSourcePath.length > 0)
        || (libraryModel.filterGenre && libraryModel.filterGenre.length > 0)
        || libraryModel.filterRatingMin > 0 || libraryModel.filterEnergyMin > 0
    )

    function trackRowHeight() {
        if (touchMode) {
            if (trackViewMode === "compact")
                return Math.min(52, Design.UiTheme.touchTarget)
            if (aioBrowseDrilled)
                return 96
            if ((aioLibSplitBrowse || aioPlaylistSplitBrowse) && aioBrowseFocusKey.length > 0)
                return 56
            return 80
        }
        return trackViewMode === "normal" ? 64 : rowH
    }

    function isExternalTrack(trackId) {
        return !!trackId && (trackId.startsWith("engine:") || trackId.startsWith("rekordbox:") || trackId.startsWith("local-rb:") || trackId.startsWith("link:"))
    }

    function autoPlayRows() {
        if (activeTab === "library")
            return libraryModel ? libraryModel.playbackRows() : []
        if (activeTab === "usb")
            return usbTrackViewVisible && deviceLibraryManager && !deviceLibraryManager.trackRowsLoading
                ? deviceLibraryManager.currentTracks() : []
        if (activeTab === "files")
            return libraryManager ? filteredFileTracks.map(name => ({
                filePath: libraryManager.currentFolder + "/" + name
            })) : []
        return currentListTracks
    }

    function autoPlaySelectedRow() {
        if (activeTab === "files")
            return fileCursorInFolder ? filteredFileTracks.indexOf(fileCursorName) : -1
        return activeTrackSource === activeTab ? activeTrackIndex : -1
    }

    // Single-player mode: every load target (swipe, quick bar) is the selected deck.
    // Letters shown for the two local decks (the player slots) and the engine
    // letter a single player loads onto (always engine A).
    readonly property string singleLoadLetter: typeof window !== "undefined" && window && window.singlePlayerActive ? window.singlePlayerDeckName : ""
    readonly property string singleLoadEngine: singleLoadLetter !== "" ? "A" : ""
    readonly property var shownLetters: typeof window !== "undefined" && window && window.localLetters ? window.localLetters : ["A", "B"]
    // Load targets: this instance's decks (A+B in 2-deck mode, one in single mode)
    // plus decks of linked BROCKDJ players, which receive the file path.
    readonly property var loadTargets: typeof window !== "undefined" && window && window.loadTargetModel
        ? window.loadTargetModel
        : [{ name: "A", localLetter: "A", remote: null }, { name: "B", localLetter: "B", remote: null }]

    function loadToTarget(target, filePath, trackId) {
        if (target.remote) {
            // A track of another player's library is fetched here and handed on.
            if (trackId && trackId.startsWith("link:") && typeof deviceLibraryManager !== "undefined" && deviceLibraryManager) {
                closeAllSwipes()
                deviceLibraryManager.requestLinkSend(trackId, target.remote.instanceId, target.remote.slot)
                return
            }
            // Only local files can be handed to another instance.
            if (!filePath || isExternalTrack(trackId) || typeof brockLink === "undefined" || !brockLink)
                return
            closeAllSwipes()
            brockLink.sendLoad(target.remote.instanceId, target.remote.slot, filePath)
            return
        }
        // The target carries the real deck (its letter is the real one), whatever this window calls it.
        loadTrackToDeck(target.localLetter, filePath, trackId, true)
    }

    // The same track to the decks of all other BROCKDJ players on the network (a deck that is
    // playing refuses it on its own computer).
    readonly property var remoteLoadTargets: loadTargets.filter(t => !!t.remote)
    function loadToAllRemotes(filePath, trackId) {
        remoteLoadTargets.forEach(t => loadToTarget(t, filePath, trackId))
    }

    // deckLetter is the window's own name for a deck (A = first deck of this window) unless realDeck is
    // set, in which case it is the real deck letter (dual-screen windows rename their decks).
    function loadTrackToDeck(deckLetter, filePath, trackId, realDeck) {
        // A computer without audio: the track goes to the deck of the audio computer, which plays it.
        if (typeof brockLink !== "undefined" && brockLink && brockLink.enabled && brockLink.controllerOnly
                && (!isExternalTrack(trackId) || (trackId && trackId.startsWith("link:")))) {
            const remoteTarget = loadTargets.find(t => !!t.remote && t.name === deckLetter)
            if (remoteTarget) {
                loadToTarget(remoteTarget, filePath, trackId)
                return
            }
        }
        const usbTrack = isExternalTrack(trackId)
        if (!filePath && !usbTrack) return
        if (typeof libraryPreview !== "undefined" && libraryPreview)
            libraryPreview.stop()
        const hasWindow = typeof window !== "undefined" && window
        var deck = realDeck && hasWindow && window.engineForLetter ? window.engineForLetter(deckLetter)
                 : deckLetter === "A" ? deckA
                 : deckLetter === "B" ? deckB
                 : deckLetter === "C" ? deckC
                 : deckLetter === "D" ? deckD : null
        if (!deck) return
        closeAllSwipes()
        if (usbTrack && typeof deviceLibraryManager !== "undefined" && deviceLibraryManager) {
            const realLetter = !realDeck && hasWindow && window.realLetterOfLocal ? window.realLetterOfLocal(deckLetter) : deckLetter
            deviceLibraryManager.requestDeckLoad(trackId, realLetter)
            return
        }
        if (!filePath) return
        if (touchMode && window)
            window.activeMainTab = "performance"
        var doubleSource = workspaceMode ? null : instantDoubleSource(deck, filePath)
        Qt.callLater(function() {
            if (!doubleSource || !deck.instantDoubleFrom(doubleSource))
                deck.loadTrack(filePath)
        })
    }

    // CDJ-style Instant Doubles: the playing (else any) other deck that
    // already holds this file, when the preference is enabled.
    function instantDoubleSource(targetDeck, filePath) {
        if (typeof settingsManager === "undefined" || !settingsManager
                || !settingsManager.instantDoubles)
            return null
        var decks = [deckA, deckB,
                     typeof deckC !== "undefined" ? deckC : null,
                     typeof deckD !== "undefined" ? deckD : null]
        var fallback = null
        for (var i = 0; i < decks.length; ++i) {
            var d = decks[i]
            if (!d || d === targetDeck || !d.hasTrack || d.trackFilePath !== filePath)
                continue
            if (d.isPlaying)
                return d
            if (!fallback)
                fallback = d
        }
        return fallback
    }

    function usbPlaylistChildren(parentId) {
        var children = []
        var wantedParent = parentId || ""
        for (var i = 0; i < usbAllPlaylists.length; ++i) {
            var playlist = usbAllPlaylists[i]
            if (String(playlist.parentId || "") === wantedParent)
                children.push(playlist)
        }
        children.sort(function(a, b) {
            return Number(a.sortOrder || 0) - Number(b.sortOrder || 0)
        })
        return children
    }

    function usbPlaylistEntryAt(entries, index) {
        return index >= 0 && index < entries.length ? entries[index] : null
    }

    function usbPlaylistById(playlistId) {
        for (var i = 0; i < usbAllPlaylists.length; ++i) {
            if (String(usbAllPlaylists[i].id) === String(playlistId))
                return usbAllPlaylists[i]
        }
        return null
    }

    function usbPlaylistParentId(playlistId) {
        for (var i = 0; i < usbAllPlaylists.length; ++i) {
            var playlist = usbAllPlaylists[i]
            if (playlist.id === playlistId)
                return playlist.parentId || ""
        }
        return ""
    }

    function usbPlaylistLevelLabel() {
        if (!usbPlaylistLevelId)
            return "PLAYLISTS"
        for (var i = 0; i < usbAllPlaylists.length; ++i) {
            if (usbAllPlaylists[i].id === usbPlaylistLevelId)
                return usbAllPlaylists[i].name || "PLAYLISTS"
        }
        return "PLAYLISTS"
    }

    function resetUsbNavigation() {
        usbBrowseMode = "source"
        usbFocusArea = "source"
        usbSourceCursorIndex = 0
        usbPlaylistLevelId = ""
        usbPrimaryCursorIndex = 0
        usbPreviewPlaylistId = ""
        usbPlaylistTrackOrigin = ""
        browserCursorActive = false
        _applyActiveTrack(-1, "", "", "")
    }

    function selectUsbSource(index) {
        if (usbFocusArea !== "source" || usbSourceCursorIndex !== index) {
            usbFocusArea = "source"
            usbSourceCursorIndex = index
            return
        }
        activateUsbCursor()
    }

    function updateUsbPlaylistPreview() {
        var playlist = usbPrimaryEntry
        if (!playlist || playlist.folder) {
            usbPreviewPlaylistId = ""
            if (deviceLibraryManager)
                deviceLibraryManager.choosePlaylists()
            return
        }
        usbPreviewPlaylistId = playlist.id
        if (deviceLibraryManager)
            deviceLibraryManager.choosePlaylist(playlist.id)
    }

    function enterUsbPlaylistFolder(folder) {
        if (!folder || !folder.folder)
            return
        usbPlaylistLevelId = folder.id
        usbPrimaryCursorIndex = 0
        usbPreviewPlaylistId = ""
        usbFocusArea = "primary"
        if (deviceLibraryManager)
            deviceLibraryManager.choosePlaylists()
        Qt.callLater(function() { updateUsbPlaylistPreview() })
    }

    function selectUsbPlaylistEntry(index) {
        if (usbFocusArea !== "primary" || usbPrimaryCursorIndex !== index) {
            usbFocusArea = "primary"
            usbPrimaryCursorIndex = index
            updateUsbPlaylistPreview()
            return
        }
        activateUsbCursor()
    }

    function openUsbAllTracks() {
        if (!deviceLibraryManager || (workspaceMode && !workspaceProviderReady))
            return
        usbBrowseMode = "tracks"
        usbFocusArea = "tracks"
        usbPreviewPlaylistId = ""
        deviceLibraryManager.chooseTracks()
        Qt.callLater(function() { ensureActiveTrackForCurrentTab() })
    }

    function openUsbPlaylists() {
        if (!deviceLibraryManager || (workspaceMode && !workspaceProviderReady))
            return
        usbBrowseMode = "playlists"
        usbFocusArea = "primary"
        usbPlaylistLevelId = ""
        usbPrimaryCursorIndex = 0
        usbPreviewPlaylistId = ""
        deviceLibraryManager.choosePlaylists()
        Qt.callLater(function() { updateUsbPlaylistPreview() })
    }

    function openUsbPlaylistTracks(playlist, origin) {
        if (!playlist || playlist.folder || !deviceLibraryManager || (workspaceMode && !workspaceProviderReady))
            return
        usbBrowseMode = "playlistTracks"
        usbFocusArea = "tracks"
        usbPreviewPlaylistId = playlist.id
        usbPlaylistTrackOrigin = origin
        deviceLibraryManager.choosePlaylist(playlist.id)
        Qt.callLater(function() { ensureActiveTrackForCurrentTab() })
    }

    function activateUsbCursor() {
        if (usbFocusArea === "source") {
            if (usbSourceCursorIndex === 0)
                openUsbAllTracks()
            else
                openUsbPlaylists()
            return
        }

        if (usbFocusArea === "primary") {
            if (!usbPrimaryEntry)
                return
            if (usbPrimaryEntry.folder)
                enterUsbPlaylistFolder(usbPrimaryEntry)
            else
                openUsbPlaylistTracks(usbPrimaryEntry, "primary")
        }
    }

    function moveUsbCursor(rawDelta) {
        var steps = Math.max(1, Math.min(24, Math.round(Math.abs(rawDelta))))
        var delta = rawDelta > 0 ? steps : -steps
        if (usbFocusArea === "source") {
            usbSourceCursorIndex = Math.max(0, Math.min(1, usbSourceCursorIndex + delta))
        } else if (usbFocusArea === "primary") {
            if (usbPrimaryPlaylists.length === 0)
                return
            usbPrimaryCursorIndex = Math.max(0, Math.min(usbPrimaryPlaylists.length - 1,
                                                          usbPrimaryCursorIndex + delta))
            usbPrimaryList.positionViewAtIndex(usbPrimaryCursorIndex, ListView.Contain)
            updateUsbPlaylistPreview()
        }
    }

    function usbNavigateBack() {
        if (workspaceMode && (!workspaceProviderReady || usbBrowseMode === "tracks"
                || (usbBrowseMode === "playlists" && !usbPlaylistLevelId))) {
            window.openLibrarySourceView()
            return
        }
        if (usbFocusArea === "tracks") {
            if (usbBrowseMode === "playlistTracks") {
                usbBrowseMode = "playlists"
                usbFocusArea = usbPlaylistTrackOrigin || "primary"
                return
            }
            usbBrowseMode = "source"
            usbFocusArea = "source"
            return
        }

        if (usbFocusArea === "primary" && usbPlaylistLevelId) {
            var currentFolderId = usbPlaylistLevelId
            usbPlaylistLevelId = usbPlaylistParentId(currentFolderId)
            var siblings = usbPlaylistChildren(usbPlaylistLevelId)
            var index = 0
            for (var i = 0; i < siblings.length; ++i) {
                if (siblings[i].id === currentFolderId) {
                    index = i
                    break
                }
            }
            usbPrimaryCursorIndex = index
            usbPreviewPlaylistId = ""
            if (deviceLibraryManager)
                deviceLibraryManager.choosePlaylists()
            return
        }

        if (usbFocusArea === "primary") {
            usbBrowseMode = "source"
            usbFocusArea = "source"
            return
        }

        if (window && window.openLibrarySourceView)
            window.openLibrarySourceView()
    }

    function navigateBrowserBack() {
        if (workspaceUtilityActive && focusedPanel === "sidebar") {
            openWorkspaceCollection()
            return
        }
        if (activeTab === "usb") {
            usbNavigateBack()
            return
        }
        if (touchMode) {
            if (aioFocusZone === "nav" && !aioBrowseDrilled) {
                if (window && window.openLibrarySourceView) window.openLibrarySourceView()
            } else {
                aioBrowseCursorLeft()
            }
            return
        }
        if (focusedPanel !== "sidebar") {
            setFocusedPanel("sidebar")
            return
        }
        const entry = sidebarEntryAt(sidebarCursorIndex)
        if (entry && entry.type === "playlist" && entry.data
                && (entry.data.parentId || expandedPlaylists[entry.data.id])) {
            collapseSidebarItem()
        } else if (window && window.openLibrarySourceView) {
            window.openLibrarySourceView()
        }
    }

    function activateSidebarCursor() {
        const entry = sidebarEntryAt(sidebarCursorIndex)
        if (!entry) return
        const folder = entry.type === "playlist" && entry.data && entry.data.hasChildren
        selectSidebarItem()
        if (!folder) setFocusedPanel("tracks")
    }

    function confirmLibrarySelection(deckLetter) {
        if (touchMode && activeTab !== "usb" && aioFocusZone !== "tracks") {
            aioBrowseCursorActivate()
            return
        }
        if (!touchMode && focusedPanel === "sidebar") {
            activateSidebarCursor()
            return
        }
        if (activeTab === "usb" && usbFocusArea !== "tracks") {
            activateUsbCursor()
            return
        }
        loadCursorTrackToDeck(deckLetter)
    }

    function loadCursorTrackToDeck(deckLetter) {
        loadTrackToDeck(deckLetter, getCursorFilePath(), getCursorTrackId())
    }

    function deckLetterForModifiers(modifiers) {
        if (modifiers & Qt.ShiftModifier)
            return "B"
        if (modifiers & Qt.ControlModifier)
            return "C"
        if (modifiers & Qt.AltModifier)
            return "D"
        return "A"
    }

    function closeAllSwipes() {
        openSwipeRowIndex = -1
    }

    function togglePreview(filePath) {
        if (!filePath || typeof libraryPreview === "undefined" || !libraryPreview)
            return
        libraryPreview.togglePreview(filePath)
    }

    function formatPreviewTime(sec) {
        if (!isFinite(sec) || sec < 0)
            return "0:00"
        var m = Math.floor(sec / 60)
        var s = Math.floor(sec % 60)
        return m + ":" + (s < 10 ? "0" : "") + s
    }

    function aioNavScreens() {
        return ["artist", "album", "home", "key", "playlist", "history", "matching", "folder"]
    }

    function aioHasSplitBrowse() {
        return aioLibSplitBrowse || aioPlaylistSplitBrowse
            || aioHistorySplitBrowse || aioFolderSplitBrowse
    }

    function aioHasPicker() {
        return aioHasSplitBrowse() && !aioBrowseDrilled
    }

    function aioSyncNavCursorToScreen() {
        var screens = aioNavScreens()
        var screen = aioBrowseScreen
        if (screen === "home" || (screen === "home" && activeTab === "library"))
            screen = "home"
        var idx = screens.indexOf(screen)
        if (idx >= 0)
            aioNavCursorIndex = idx
    }

    function aioNavScreenAt(index) {
        var screens = aioNavScreens()
        if (index < 0 || index >= screens.length)
            return ""
        return screens[index]
    }

    function aioMoveNavCursor(delta) {
        var count = aioNavScreens().length
        aioNavCursorIndex = Math.max(0, Math.min(count - 1, aioNavCursorIndex + delta))
    }

    function aioMovePickerCursor(delta) {
        var items = aioBrowsePickerItems()
        if (items.length === 0)
            return
        var idx = aioBrowseFocusIndex < 0 ? 0 : aioBrowseFocusIndex + delta
        idx = Math.max(0, Math.min(items.length - 1, idx))
        aioPreviewBrowseEntryByIndex(idx)
    }

    function aioActivateBrowsePickerEntry(index) {
        aioPreviewBrowseEntryByIndex(index)
        aioFocusZone = "picker"
    }

    function aioBrowseCursorRight() {
        forceActiveFocus()
        if (aioFocusZone === "nav") {
            var screen = aioNavScreenAt(aioNavCursorIndex)
            if (screen === "home")
                aioOpenAllTracks()
            else
                aioEnterBrowse(screen)
            aioFocusZone = aioHasPicker() ? "picker" : "tracks"
            if (aioFocusZone === "tracks")
                ensureActiveTrackForCurrentTab()
            return
        }
        if (aioFocusZone === "picker") {
            aioFocusZone = "tracks"
            ensureActiveTrackForCurrentTab()
            return
        }
        if (aioFocusZone === "tracks" && aioHasPicker() && !aioBrowseDrilled
                && aioBrowseFocusIndex >= 0) {
            aioDrillBrowseEntryByIndex(aioBrowseFocusIndex)
        }
    }

    function aioBrowseCursorLeft() {
        forceActiveFocus()
        if (aioBrowseDrilled) {
            aioBrowseUnDrill()
            aioFocusZone = "tracks"
            return
        }
        if (aioFocusZone === "tracks" && aioHasPicker()) {
            aioFocusZone = "picker"
            return
        }
        if (aioFocusZone === "picker" || aioFocusZone === "tracks") {
            aioFocusZone = "nav"
            aioSyncNavCursorToScreen()
        }
    }

    function aioBrowseCursorActivate() {
        if (aioFocusZone === "nav") {
            aioBrowseCursorRight()
            return
        }
        if (aioFocusZone === "picker") {
            aioFocusZone = "tracks"
            ensureActiveTrackForCurrentTab()
            return
        }
        if (aioFocusZone === "tracks")
            loadTrackToDeck("A", getCursorFilePath(), getCursorTrackId())
    }

    function aioMoveBrowseVertical(rawDelta) {
        if (!touchMode)
            return
        forceActiveFocus()
        var absD = Math.abs(rawDelta)
        var steps = absD <= 1 ? 1 : (absD <= 3 ? absD * 2 : absD * 3)
        steps = Math.min(steps, 24)
        var delta = rawDelta >= 0 ? steps : -steps

        if (aioFocusZone === "nav") {
            aioMoveNavCursor(delta)
            return
        }
        if (aioFocusZone === "picker") {
            aioMovePickerCursor(delta)
            return
        }
        moveCursor(rawDelta)
    }

    function aioResetToHome() {
        aioBrowseScreen = "home"
        aioBrowseSelection = ""
    }

    function aioWarmBrowseCaches() {
        if (!touchMode || !libraryDb)
            return
        aioArtistList = libraryDb.getDistinctArtists()
        aioAlbumList = libraryDb.getDistinctAlbums()
        aioKeyList = libraryDb.getDistinctKeys()
    }

    function aioRefreshBrowseData(screen) {
        if (!libraryDb)
            return
        if (screen === "artist")
            aioArtistList = libraryDb.getDistinctArtists()
        else if (screen === "album")
            aioAlbumList = libraryDb.getDistinctAlbums()
        else if (screen === "key" || screen === "matching")
            aioKeyList = libraryDb.getDistinctKeys()
    }

    function aioEnterBrowse(screen) {
        aioBrowseScreen = screen
        aioBrowseSelection = ""
        aioBrowseFocusKey = ""
        aioBrowseFocusIndex = -1
        aioBrowseDrilled = false
        aioRefreshBrowseData(screen)
        closeAllSwipes()
        aioSyncNavCursorToScreen()

        if (screen === "folder") {
            activeTab = "files"
            aioFocusZone = "picker"
            return
        }

        switch (screen) {
        case "artist":
        case "album":
        case "key":
        case "matching":
            activeTab = "library"
            break
        case "playlist":
            activeTab = "playlist"
            currentPlaylistId = ""
            currentPlaylistName = ""
            playlistTracks = []
            break
        case "history":
            activeTab = "history"
            break
        default:
            break
        }

        aioFocusZone = aioHasPicker() ? "picker" : "tracks"

        Qt.callLater(function() {
            var items = libraryRoot.aioBrowsePickerItems()
            if (items.length > 0
                    && (libraryRoot.aioLibSplitBrowse
                        || libraryRoot.aioPlaylistSplitBrowse
                        || libraryRoot.aioHistorySplitBrowse))
                libraryRoot.aioPreviewBrowseEntryByIndex(0)
            else if (libraryRoot.aioLibSplitBrowse)
                libraryRoot.aioHoldBrowseFilter()
            else if (libraryRoot.aioFocusZone === "tracks")
                libraryRoot.ensureActiveTrackForCurrentTab()
        })
    }

    function aioBrowseUnDrill() {
        aioBrowseDrilled = false
        aioBrowseSelection = ""
        if (aioBrowseScreen === "playlist") {
            currentPlaylistId = ""
            currentPlaylistName = ""
            playlistTracks = []
        }
        var items = aioBrowsePickerItems()
        if (items.length > 0) {
            var idx = aioBrowseFocusIndex >= 0 ? aioBrowseFocusIndex : 0
            idx = Math.min(idx, items.length - 1)
            aioPreviewBrowseEntryByIndex(idx)
        } else {
            aioHoldBrowseFilter()
        }
        aioFocusZone = aioHasPicker() ? "tracks" : "tracks"
        ensureActiveTrackForCurrentTab()
    }

    function aioBrowseEntryAt(index) {
        var items = aioBrowsePickerItems()
        if (index >= 0 && index < items.length)
            return items[index]
        return null
    }

    function aioBrowseEntryLabel(entry) {
        if (!entry)
            return ""
        var name = entry.name
        if (name === undefined || name === null || name === "")
            name = entry.label
        if (name === undefined || name === null || name === "")
            name = entry["name"] || entry["label"] || ""
        return String(name)
    }

    function aioPreviewBrowseEntryByIndex(index) {
        if (index < 0 || aioBrowseDrilled)
            return
        if (index === aioBrowseFocusIndex && aioBrowseFocusKey.length > 0)
            return
        var entry = aioBrowseEntryAt(index)
        if (!entry)
            return
        aioBrowseFocusIndex = index
        aioBrowseFocusKey = aioBrowseEntryKey(entry)
        aioApplyBrowseFilter(entry, false)
    }

    function aioDrillBrowseEntryByIndex(index) {
        var entry = aioBrowseEntryAt(index)
        if (!entry)
            return
        closeAllSwipes()
        aioBrowseDrilled = true
        aioBrowseFocusIndex = index
        aioBrowseSelection = aioBrowseEntryKey(entry)
        aioBrowseFocusKey = aioBrowseSelection
        aioApplyBrowseFilter(entry, true)
        aioFocusZone = "tracks"
        ensureActiveTrackForCurrentTab()
    }

    function aioPreviewBrowseEntry(entry, index) {
        if (index !== undefined && index >= 0) {
            aioPreviewBrowseEntryByIndex(index)
            return
        }
        if (!entry || aioBrowseDrilled)
            return
        aioBrowseFocusKey = aioBrowseEntryKey(entry)
        aioApplyBrowseFilter(entry, false)
    }

    function aioDrillBrowseEntry(entry) {
        if (!entry)
            return
        var items = aioBrowsePickerItems()
        for (var i = 0; i < items.length; ++i) {
            if (aioBrowseEntryKey(items[i]) === aioBrowseEntryKey(entry)) {
                aioDrillBrowseEntryByIndex(i)
                return
            }
        }
        closeAllSwipes()
        aioBrowseDrilled = true
        aioBrowseSelection = aioBrowseEntryKey(entry)
        aioBrowseFocusKey = aioBrowseSelection
        aioApplyBrowseFilter(entry, true)
        aioFocusZone = "tracks"
        ensureActiveTrackForCurrentTab()
    }

    function aioApplyBrowseFilter(entry, drilled) {
        var key = aioBrowseEntryKey(entry)
        var label = aioBrowseEntryLabel(entry)

        if (aioBrowseScreen === "artist") {
            activeTab = "library"
            if (libraryModel)
                libraryModel.applyAioBrowseFilter("artist", label)
            return
        }
        if (aioBrowseScreen === "album") {
            activeTab = "library"
            if (libraryModel)
                libraryModel.applyAioBrowseFilter("album", label)
            return
        }
        if (aioBrowseScreen === "key") {
            activeTab = "library"
            if (libraryModel)
                libraryModel.applyAioBrowseFilter("key", label)
            return
        }
        if (aioBrowseScreen === "playlist") {
            activeTab = "playlist"
            currentPlaylistId = entry.id || ""
            currentPlaylistName = entry.name || ""
            if (currentPlaylistId)
                loadPlaylistTracks()
            if (drilled)
                aioBrowseSelection = entry.id || ""
            return
        }
        if (aioBrowseScreen === "history") {
            activeTab = "history"
            loadHistory(key)
            if (drilled)
                aioBrowseSelection = key
            return
        }
        if (aioBrowseScreen === "matching") {
            if (key === "harmonic") {
                if (drilled) {
                    aioOpenHarmonicMatch()
                } else {
                    refreshReferenceKeys()
                    var hkeys = []
                    var hentries = aioCompatibleKeyEntries()
                    for (var hi = 0; hi < hentries.length; ++hi)
                        hkeys.push(aioBrowseEntryLabel(hentries[hi]))
                    activeTab = "library"
                    if (libraryModel)
                        libraryModel.applyAioBrowseFilter("keys", "", hkeys)
                }
                return
            }
            if (entry.smart) {
                if (drilled) {
                    aioOpenSmartCollection(entry.id, entry.name)
                    aioBrowseSelection = entry.id
                }
                return
            }
            activeTab = "library"
            if (libraryModel)
                libraryModel.applyAioBrowseFilter("key", label)
            return
        }
        if (aioBrowseScreen === "folder") {
            activeTab = "files"
            if (drilled) {
                if (key === "__up__") {
                    if (libraryManager)
                        libraryManager.navigateUp()
                } else if (libraryManager) {
                    libraryManager.enterFolder(entry.name)
                }
            }
        }
    }

    function aioBrowsePickerTitle() {
        switch (aioBrowseScreen) {
        case "artist":   return "ARTISTS"
        case "album":    return "ALBUMS"
        case "key":      return "KEYS"
        case "playlist": return "PLAYLISTS"
        case "history":  return "HISTORY"
        case "matching": return "MATCHING"
        case "folder":   return "FOLDERS"
        default:         return ""
        }
    }

    function aioBrowsePickerItems() {
        switch (aioBrowseScreen) {
        case "artist":
            return aioArtistList
        case "album":
            return aioAlbumList
        case "key":
            return aioKeyList
        case "playlist":
            return allPlaylists
        case "history":
            return [
                { key: "today", name: "TODAY",  trackCount: -1 },
                { key: "week",  name: "WEEK",   trackCount: -1 },
                { key: "month", name: "MONTH",  trackCount: -1 },
                { key: "all",   name: "ALL",    trackCount: -1 }
            ]
        case "matching": {
            var m = [{ key: "harmonic", name: "HARMONIC", trackCount: -1 }]
            var keys = aioCompatibleKeyEntries()
            for (var k = 0; k < keys.length; ++k)
                m.push({ key: keys[k].name, name: keys[k].name, trackCount: keys[k].trackCount })
            for (var j = 0; j < smartCollections.length; ++j) {
                var sc = smartCollections[j]
                m.push({ key: sc.id, name: sc.name || "Rule", id: sc.id, trackCount: -1, smart: true })
            }
            return m
        }
        case "folder": {
            var folders = libraryManager ? libraryManager.folders : []
            var out = []
            if (libraryManager && libraryManager.canNavigateUp)
                out.push({ key: "__up__", name: "UP", trackCount: -1 })
            for (var f = 0; f < folders.length; ++f)
                out.push({ key: folders[f], name: folders[f], trackCount: -1 })
            return out
        }
        default:
            return []
        }
    }

    function aioBrowseEntryKey(entry) {
        if (!entry)
            return ""
        if (entry.key !== undefined)
            return String(entry.key)
        if (entry.id !== undefined)
            return String(entry.id)
        return entry.name || ""
    }

    function aioReapplySearchFilter() {
        if (libraryModel && searchText.length > 0)
            libraryModel.setFilterText(searchText)
    }

    function aioHoldBrowseFilter() {
        if (!libraryModel)
            return
        var none = "\u0000"
        if (aioBrowseScreen === "artist")
            libraryModel.applyAioBrowseFilter("artist", none)
        else if (aioBrowseScreen === "album")
            libraryModel.applyAioBrowseFilter("album", none)
        else if (aioBrowseScreen === "key")
            libraryModel.applyAioBrowseFilter("key", none)
    }

    function aioOpenLibraryFiltered(applyFilter) {
        activeTab = "library"
        if (libraryModel) {
            libraryModel.clearFilters()
            if (applyFilter)
                applyFilter()
        }
        focusedPanel = "tracks"
        closeAllSwipes()
    }

    function aioOpenAllTracks() {
        aioBrowseScreen = "home"
        aioBrowseSelection = ""
        aioBrowseFocusKey = ""
        aioBrowseFocusIndex = -1
        aioBrowseDrilled = false
        aioOpenLibraryFiltered(null)
        librarySubTab = "allSongs"
        aioSyncNavCursorToScreen()
        aioFocusZone = "tracks"
        ensureActiveTrackForCurrentTab()
    }

    function aioOpenArtist(name) {
        aioBrowseSelection = name
        aioOpenLibraryFiltered(function() { libraryModel.setFilterArtist(name) })
    }

    function aioOpenAlbum(name) {
        aioBrowseSelection = name
        aioOpenLibraryFiltered(function() { libraryModel.setFilterAlbum(name) })
    }

    function aioOpenKeyFilter(key) {
        aioBrowseSelection = key
        aioOpenLibraryFiltered(function() { libraryModel.setFilterKey(key) })
    }

    function aioOpenSourcePath(path, label) {
        aioBrowseSelection = label || path
        aioOpenLibraryFiltered(function() { libraryModel.setFilterSourcePath(path) })
    }

    function aioCompatibleKeyEntries() {
        refreshReferenceKeys()
        var out = []
        var seen = {}
        for (var i = 0; i < referenceKeys.length; ++i) {
            var ref = parseCamelotKey(referenceKeys[i])
            if (!ref)
                continue
            for (var j = 0; j < aioKeyList.length; ++j) {
                var entry = aioKeyList[j]
                var kn = entry.name
                if (seen[kn])
                    continue
                var pk = parseCamelotKey(kn)
                if (pk && camelotCompatibility(ref, pk) > 0) {
                    seen[kn] = true
                    out.push(entry)
                }
            }
        }
        return out
    }

    function aioOpenHarmonicMatch() {
        refreshReferenceKeys()
        var keys = []
        var entries = aioCompatibleKeyEntries()
        for (var i = 0; i < entries.length; ++i)
            keys.push(entries[i].name)
        activeTab = "library"
        if (libraryModel) {
            libraryModel.clearFilters()
            libraryModel.setFilterKeys(keys)
        }
        aioBrowseSelection = "harmonic"
        aioBrowseDrilled = true
        focusedPanel = "tracks"
        closeAllSwipes()
    }

    function aioOpenTracks(tab, extraAction) {
        activeTab = tab
        if (extraAction)
            extraAction()
        focusedPanel = "tracks"
        closeAllSwipes()
    }

    function aioOpenPlaylist(id, name) {
        currentPlaylistId = id
        currentPlaylistName = name
        activeTab = "playlist"
        loadPlaylistTracks()
        focusedPanel = "tracks"
        closeAllSwipes()
    }

    function aioOpenSmartCollection(id, name) {
        currentSmartCollectionId = id
        currentSmartCollectionName = name
        loadSmartCollectionTracks(id)
        activeTab = "smartcoll"
        focusedPanel = "tracks"
        closeAllSwipes()
    }

    function aioToolbarBack() {
        aioBrowseScreen = "home"
        aioBrowseSelection = ""
    }

    function aioBrowseFocusLabel() {
        var items = aioBrowsePickerItems()
        for (var i = 0; i < items.length; ++i) {
            if (aioBrowseEntryKey(items[i]) === aioBrowseFocusKey)
                return aioBrowseEntryLabel(items[i])
        }
        return ""
    }

    function aioScreenTitle() {
        if (aioBrowseDrilled) {
            if (aioBrowseScreen === "playlist")
                return currentPlaylistName || "Playlist"
            if (aioBrowseScreen === "matching" && activeTab === "smartcoll")
                return currentSmartCollectionName || "Matching"
            var drilled = aioBrowseFocusLabel()
            if (drilled.length > 0)
                return drilled
            return aioBrowsePickerTitle()
        }
        if (aioBrowseFocusKey.length > 0 && aioBrowseScreen !== "home") {
            var preview = aioBrowseFocusLabel()
            if (preview.length > 0)
                return preview
        }
        if (aioBrowseScreen !== "home")
            return aioBrowsePickerTitle()
        if (activeTab === "library")
            return "All Tracks"
        if (activeTab === "playlist")
            return currentPlaylistName || "Playlist"
        if (activeTab === "history")
            return "History"
        if (activeTab === "smartcoll")
            return currentSmartCollectionName || "Matching"
        if (activeTab === "files")
            return "Folder"
        if (activeTab === "streaming")
            return "Streaming"
        return "USB"
    }

    Connections {
        target: typeof window !== "undefined" ? window : null
        function onAllInOneModeChanged() {
            if (window && window.allInOneMode) {
                libraryRoot.aioBrowseScreen = "home"
                libraryRoot.aioWarmBrowseCaches()
            }
        }
    }

    onAioFocusZoneChanged: {
        if (touchMode && aioFocusZone === "tracks")
            focusedPanel = "tracks"
    }

    onVisibleChanged: {
        if (visible && touchMode) {
            if (!_aioWasVisible)
                aioBrowseScreen = "home"
            aioWarmBrowseCaches()
        }
        _aioWasVisible = visible
    }
    property bool _aioWasVisible: false

    property var referenceKeys: []
    property int referenceKeysTick: 0

    function refreshReferenceKeys() {
        referenceKeysTick++
        var keys = []
        var bpms = []
        var decks = [deckA, deckB, deckC, deckD]
        for (var i = 0; i < decks.length; ++i) {
            var d = decks[i]
            if (d && d.hasTrack) {
                var k = (d.trackKey || "").trim()
                if (k.length > 0 && keys.indexOf(k) < 0)
                    keys.push(k)
                if (d.currentBpm > 0)
                    bpms.push(d.currentBpm)
            }
        }
        referenceKeys = keys
        if (libraryModel)
            libraryModel.setSearchDeckContext(keys, bpms)
    }

    function parseCamelotKey(key) {
        if (!key || key.length === 0)
            return null
        var m = String(key).trim().match(/^(1[0-2]|[1-9])\s*([ABab])$/)
        if (!m)
            m = String(key).trim().match(/\b(1[0-2]|[1-9])\s*([ABab])\b/)
        if (!m)
            return null
        var n = parseInt(m[1], 10)
        if (n < 1 || n > 12)
            return null
        return { n: n, l: m[2].toUpperCase() }
    }

    function camelotWrap(n) {
        if (n < 1) return 12
        if (n > 12) return 1
        return n
    }

    // 0 = none, 1 = compatible (±1 / relative), 2 = exact match
    function camelotCompatibility(a, b) {
        if (!a || !b)
            return 0
        if (a.n === b.n && a.l === b.l)
            return 2
        if (a.n === b.n)
            return 1
        if (a.l === b.l && (a.n === camelotWrap(b.n + 1) || a.n === camelotWrap(b.n - 1)))
            return 1
        return 0
    }

    function keyMatchLevel(rowKey) {
        var _tick = referenceKeysTick
        if (!rowKey || referenceKeys.length === 0)
            return 0
        var parts = parseCamelotKey(rowKey)
        if (!parts)
            return 0
        var best = 0
        for (var i = 0; i < referenceKeys.length; ++i) {
            var ref = parseCamelotKey(referenceKeys[i])
            if (!ref)
                continue
            var lvl = camelotCompatibility(parts, ref)
            if (lvl > best)
                best = lvl
            if (best === 2)
                return 2
        }
        return best
    }

    function keyMatchColor(rowKey) {
        // Camelot keys always use their wheel colour; compatibility is shown
        // elsewhere (chip outline).
        if (parseCamelotKey(rowKey))
            return Design.UiTheme.camelotColor(rowKey)
        var lvl = keyMatchLevel(rowKey)
        if (lvl === 2) return accentKeyMatch
        if (lvl === 1) return accentKeyCompat
        return rowKey ? textSecond : textDim
    }

    function openSmartCollEditor(sc) {
        if (!sc) return
        createSmartCollDialog.pendingSc = sc
        createSmartCollDialog.editId = sc.id
        createSmartCollDialog.open()
    }

    // ── Fixed column widths ────────────────────────────────────────────────
    readonly property int colStatus: 36
    readonly property int colTime:   56
    readonly property int colBpm:    62
    readonly property int colKey:    50
    readonly property int colKbps:   50
    readonly property int colPad:    50

    // ── Resizable title/artist split ───────────────────────────────────────
    // titleFraction is dragged via the header resize handle.
    property real titleFraction: 0.52
    function bitrateColumnWidth(viewWidth) {
        return workspaceMode && viewWidth < 610 ? 0 : colKbps
    }

    function flexWidth(viewWidth) {
        const trackActions = viewWidth >= 520 ? 55 : 0
        return Math.max(0, viewWidth - colStatus - colTime - colBpm - colKey
                        - bitrateColumnWidth(viewWidth) - colPad - trackActions)
    }
    function colTitle(viewWidth) {
        return Math.max(80, Math.round(flexWidth(viewWidth) * titleFraction))
    }
    function colArtist(viewWidth) {
        return Math.max(60, flexWidth(viewWidth) - colTitle(viewWidth))
    }

    // ── Helpers ────────────────────────────────────────────────────────────
    function _matchesSearch(value) {
        if (!searchText || searchText.length === 0) return true
        if (value === undefined || value === null) return false
        return value.toString().toLowerCase().indexOf(searchText.toLowerCase()) !== -1
    }

    function _isContextClick(mouse) {
        return mouse.button === Qt.RightButton
            || (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.ControlModifier))
    }

    function _popupMenuAt(menu) {
        Qt.callLater(function() { menu.popup() })
    }

    function _pad2(value) {
        return value < 10 ? "0" + value : "" + value
    }

    function formatHistoryTime(epochSeconds) {
        if (!epochSeconds || epochSeconds <= 0) return "Unknown time"
        var d = new Date(epochSeconds * 1000)
        return _pad2(d.getHours()) + ":" + _pad2(d.getMinutes()) + ":" + _pad2(d.getSeconds())
    }

    function formatHistoryDate(epochSeconds) {
        if (!epochSeconds || epochSeconds <= 0) return "Unknown date"
        var d = new Date(epochSeconds * 1000)
        var today = new Date()
        var yesterday = new Date()
        yesterday.setDate(today.getDate() - 1)
        if (d.toDateString() === today.toDateString()) return "Today"
        if (d.toDateString() === yesterday.toDateString()) return "Yesterday"
        return _pad2(d.getDate()) + "." + _pad2(d.getMonth() + 1) + "." + d.getFullYear()
    }

    function formatHistoryStamp(epochSeconds) {
        if (!epochSeconds || epochSeconds <= 0) return "Played"
        return "Played " + formatHistoryDate(epochSeconds) + " at " + formatHistoryTime(epochSeconds)
    }

    readonly property var filteredFileTracks: {
        if (!libraryManager || !libraryManager.tracks) return []
        const tracks = libraryManager.tracks
        return searchText.trim().length > 0 && libraryManager.searchFiles
            ? libraryManager.searchFiles(searchText) : tracks
    }

    function loadPlaylists() {
        allPlaylists = libraryDb ? libraryDb.getAllPlaylists() : []
    }

    function loadPlaylistTracks() {
        playlistTracks = (libraryDb && currentPlaylistId)
            ? libraryDb.getPlaylistTracks(currentPlaylistId)
            : []
        loadPlaylistSort(currentPlaylistId)
    }

    function loadFavorites()  { favoriteTracks      = libraryDb ? libraryDb.getFavoriteTracks()                     : [] }
    function loadHistory(p)   {
        var period = p !== undefined ? p : historyPeriod
        historyPeriod = period
        historyTracks = libraryDb ? libraryDb.getPlayHistory(period) : []
    }
    function loadCrate()      { prepareCrateTracks   = libraryDb ? libraryDb.getPrepareCrateTracks()     : [] }
    function loadQueue()      { queueTracks          = libraryDb ? libraryDb.getQueueTracks()            : [] }
    function loadAllTags()    { allTags              = libraryDb ? libraryDb.getAllTags()                 : [] }
    function loadSmartCollections() { smartCollections = libraryDb ? libraryDb.getAllSmartCollections()  : [] }
    function loadSmartCollectionTracks(id) {
        if (!id || !libraryDb) { smartCollectionTracks = []; return }
        var sc = smartCollections.find(function(s) { return s.id === id })
        smartCollectionTracks = sc ? libraryDb.evaluateSmartCollection(sc.rulesJson) : []
    }

    function toggleExpanded(id) {
        var e = Object.assign({}, expandedPlaylists)
        if (e[id]) delete e[id]; else e[id] = true
        expandedPlaylists = e
    }

    // Sidebar playlist tree: flat visible list (pre-order DFS), arbitrary depth.
    readonly property var visiblePlaylists: {
        const children = Object.create(null)
        for (const playlist of allPlaylists) {
            const parentId = playlist.parentId || ""
            if (!children[parentId])
                children[parentId] = []
            children[parentId].push(playlist)
        }
        for (const siblings of Object.values(children))
            siblings.sort((a, b) => a.sortOrder - b.sortOrder)

        const result = []
        const pending = [{ entries: children[""] || [], depth: 0, index: 0 }]
        while (pending.length > 0) {
            const level = pending[pending.length - 1]
            if (level.index >= level.entries.length) {
                pending.pop()
                continue
            }
            const playlist = level.entries[level.index++]
            const descendants = children[playlist.id]
            result.push({ id: playlist.id, name: playlist.name, trackCount: playlist.trackCount,
                          parentId: playlist.parentId || "", sortOrder: playlist.sortOrder,
                          depth: level.depth, hasChildren: !!descendants })
            if (descendants && expandedPlaylists[playlist.id])
                pending.push({ entries: descendants, depth: level.depth + 1, index: 0 })
        }
        return result
    }

    // ── Per-playlist / all-tracks sort state ──────────────────────────────
    property string playlistSortField: "title"
    property bool   playlistSortAscending: true

    function loadPlaylistSort(playlistId) {
        if (!libraryDb || !playlistId) return
        playlistSortField     = libraryDb.getSetting("pl_" + playlistId + "_sf",  "title")
        playlistSortAscending = libraryDb.getSetting("pl_" + playlistId + "_sa",  "1") === "1"
    }
    function savePlaylistSort(playlistId) {
        if (!libraryDb || !playlistId) return
        libraryDb.setSetting("pl_" + playlistId + "_sf", playlistSortField)
        libraryDb.setSetting("pl_" + playlistId + "_sa", playlistSortAscending ? "1" : "0")
    }

    // Sorted playlist tracks (QML-side, reactive to sort state changes).
    readonly property var sortedPlaylistTracks: {
        playlistTracks; playlistSortField; playlistSortAscending
        var arr = playlistTracks.slice()
        var f = playlistSortField
        var asc = playlistSortAscending
        arr.sort(function(a, b) {
            var va = a[f] !== undefined ? a[f] : ""
            var vb = b[f] !== undefined ? b[f] : ""
            if (["durationSec", "bpm", "bitrateKbps", "rating", "playCount"].includes(f)) {
                va = Number(va) || 0; vb = Number(vb) || 0
            } else {
                va = String(va).toLowerCase(); vb = String(vb).toLowerCase()
            }
            if (va < vb) return asc ? -1 : 1
            if (va > vb) return asc ? 1 : -1
            return 0
        })
        return arr
    }

    // Unified track list for all non-library/non-playlist tabs.
    readonly property var currentListTracks: {
        var t = activeTab
        if (t === "favorites")  return favoriteTracks
        if (t === "history")    return historyTracks
        if (t === "crate")      return prepareCrateTracks
        if (t === "queue")      return queueTracks
        if (t === "smartcoll")  return smartCollectionTracks
        if (t === "playlist")   return sortedPlaylistTracks
        return []
    }

    function togglePlaylistSort(field) {
        if (playlistSortField === field)
            playlistSortAscending = !playlistSortAscending
        else {
            playlistSortField = field
            playlistSortAscending = true
        }
        savePlaylistSort(currentPlaylistId)
    }

    function startAnalyzeCurrentView(includeAnalyzed) {
        if (!libraryAnalyzer || libraryAnalyzer.running) return
        if (activeTab === "playlist" && currentPlaylistId)
            libraryAnalyzer.analyzePlaylist(currentPlaylistId, includeAnalyzed === true)
        else
            libraryAnalyzer.analyzeAll(includeAnalyzed === true)
    }

    function startStemPreanalysisCurrentView() {
        if (!stemsController) return
        if (activeTab === "playlist" && currentPlaylistId)
            stemsController.preanalyzePlaylist(currentPlaylistId)
        else if (activeTab === "library")
            stemsController.preanalyzeAll()
        else if (activeTab === "files") {
            var tracks = []
            for (var i = 0; i < filteredFileTracks.length; ++i)
                tracks.push({filePath: libraryManager.currentFolder + "/" + filteredFileTracks[i],
                             title: filteredFileTracks[i]})
            stemsController.preanalyzeTracks(tracks)
        } else if (activeTab === "usb")
            stemsController.preanalyzeTracks(deviceLibraryManager ? deviceLibraryManager.currentTracks() : [])
        else
            stemsController.preanalyzeTracks(currentListTracks)
    }

    component StemCacheBadge: Rectangle {
        id: badge
        property string filePath: ""
        readonly property bool ready: {
            var ctl = libraryRoot.stemsController
            if (!ctl || !filePath) return false
            ctl.cacheRevision
            return ctl.hasCachedStems(filePath)
        }
        objectName: "stemCacheBadge"
        width: 16; height: 14
        visible: ready
        color: Design.UiTheme.greenDim
        border.color: libraryRoot.accentGreen
        Text {
            anchors.centerIn: parent
            text: "S"
            color: libraryRoot.accentGreen
            font.pixelSize: window.sp(9)
            font.bold: true
        }
        MouseArea { id: badgeHover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
        ToolTip.visible: badgeHover.containsMouse
        ToolTip.text: "Stems cached: ready without separating the track again"
    }

    component StemPreanalysisButton: Rectangle {
        id: stemButton
        readonly property var ctl: libraryRoot.stemsController
        readonly property bool running: ctl && ctl.preanalysisRunning
        readonly property bool compact: libraryRoot.width < 760
        Layout.preferredWidth: compact ? 88 : 164
        Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
        Layout.alignment: Qt.AlignVCenter
        objectName: "stemPreanalysisButton"
        visible: ctl !== null && libraryRoot.activeTab !== "streaming" && libraryRoot.activeTab !== "health"
        color: stemHover.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
        border.color: running ? libraryRoot.accentGreen : libraryRoot.borderSub
        clip: true
        Rectangle {
            objectName: "stemPreanalysisFill"
            anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
            anchors.margins: 1
            width: Math.max(0, parent.width - 2) * (stemButton.ctl ? stemButton.ctl.preanalysisProgress : 0)
            visible: stemButton.running
            color: Design.UiTheme.greenDim
            Behavior on width { NumberAnimation { duration: 120 } }
        }
        Row {
            anchors.centerIn: parent
            spacing: 6
            Text {
                text: stemButton.compact
                    ? (stemButton.running ? "Stop" : "Stems")
                    : (stemButton.running ? "Stems Stop" : "Stems Preanalysis")
                color: libraryRoot.textPrimary
                font.pixelSize: window.sp(10)
                font.weight: Font.Medium
            }
            Text {
                visible: stemButton.running
                text: Math.round(stemButton.ctl ? stemButton.ctl.preanalysisProgress * 100 : 0) + "%"
                color: libraryRoot.accentGreen
                font.pixelSize: window.sp(9)
                font.family: Design.UiTheme.numericFontFamily
            }
        }
        MouseArea {
            id: stemHover
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                if (!stemButton.ctl) return
                if (stemButton.running) stemButton.ctl.cancelPreanalysis()
                else libraryRoot.startStemPreanalysisCurrentView()
            }
        }
        ToolTip.visible: stemHover.containsMouse
        ToolTip.text: ctl ? (ctl.error || (running
            ? ctl.preanalysisCompleted + "/" + ctl.preanalysisTotal + " · " + ctl.preanalysisTitle
            : "Preanalyse stems for this view. Cached tracks are skipped; live decks have priority.")) : ""
    }

    // ── Cursor navigation ──────────────────────────────────────────────────

    function sidebarTotalCount() {
        return sidebarTopNavCount + sidebarSmartCollCount + visiblePlaylists.length + sidebarBottomNavCount
    }

    function sidebarIndexForTab(tab) {
        if (tab === "library")   return 0
        if (tab === "favorites") return 1
        if (tab === "history")   return 2
        if (tab === "crate")     return 3
        if (tab === "queue")     return 4
        if (tab === "smartcoll") {
            for (var i = 0; i < smartCollections.length; i++)
                if (smartCollections[i].id === currentSmartCollectionId)
                    return sidebarTopNavCount + i
            return sidebarTopNavCount
        }
        var bottomStart = sidebarTopNavCount + sidebarSmartCollCount + visiblePlaylists.length
        if (tab === "files")      return bottomStart
        if (tab === "streaming")  return bottomStart + 1
        if (tab === "health")     return bottomStart + 2
        return -1
    }

    function _playlistIndexForId(playlistId) {
        if (!playlistId) return -1
        for (var i = 0; i < visiblePlaylists.length; i++) {
            if (visiblePlaylists[i].id === playlistId) return i
        }
        return -1
    }

    function sidebarEntryAt(index) {
        if (index < 0) return null

        if (index === 0) return { type: "nav", tab: "library",   item: navAllTracks }
        if (index === 1) return { type: "nav", tab: "favorites", item: navFavorites }
        if (index === 2) return { type: "nav", tab: "history",   item: navHistory }
        if (index === 3) return { type: "nav", tab: "crate",     item: navCrate }
        if (index === 4) return { type: "nav", tab: "queue",     item: navQueue }

        var scIndex = index - sidebarTopNavCount
        if (scIndex >= 0 && scIndex < sidebarSmartCollCount) {
            return {
                type: "smartcoll",
                data: smartCollections[scIndex],
                item: smartCollRepeater.itemAt(scIndex)
            }
        }

        var bottomStart = sidebarTopNavCount + sidebarSmartCollCount + visiblePlaylists.length
        var plIndex = index - sidebarTopNavCount - sidebarSmartCollCount
        if (plIndex >= 0 && plIndex < visiblePlaylists.length) {
            return {
                type: "playlist",
                data: visiblePlaylists[plIndex],
                item: sidebarPlaylistRepeater.itemAt(plIndex)
            }
        }

        var bottomIndex = index - bottomStart
        if (bottomIndex === 0) return { type: "nav", tab: "files", item: workspaceMode ? sourceRail.filesTile : navFiles }
        if (bottomIndex === 1) return { type: "nav", tab: "streaming", item: workspaceMode ? sourceRail.streamingTile : navStreaming }
        if (bottomIndex === 2) return { type: "nav", tab: "health", item: workspaceMode ? sourceRail.healthTile : navHealth }
        return null
    }

    function _applyActiveTrack(index, trackId, filePath, source) {
        activeTrackIndex = index
        activeTrackId = trackId || ""
        activeTrackFilePath = filePath || ""
        activeTrackSource = source || ""
    }

    function setActiveTrackFromRow(index, trackId, filePath, source) {
        focusedPanel = "tracks"
        if (touchMode) aioFocusZone = "tracks"
        if (activeTab === "usb") usbFocusArea = "tracks"
        browserCursorIndex = index
        browserCursorActive = true
        _applyActiveTrack(index, trackId, filePath, source || activeTab)
    }

    function _playlistIndexForTrackId(trackId) {
        if (!trackId) return -1
        for (var i = 0; i < sortedPlaylistTracks.length; i++) {
            if (sortedPlaylistTracks[i].trackId === trackId) return i
        }
        return -1
    }

    function syncActiveTrackFromCursor() {
        if (!browserCursorActive || browserCursorIndex < 0) {
            _applyActiveTrack(-1, "", "", "")
            return
        }
        if (activeTab === "library") {
            var id = libraryModel ? libraryModel.trackIdAtRow(browserCursorIndex) : ""
            var fp = libraryModel ? libraryModel.filePathAtRow(browserCursorIndex) : ""
            _applyActiveTrack(browserCursorIndex, id, fp, "library")
            return
        }
        if (activeTab === "usb") {
            var usbTrack = (deviceLibraryManager && browserCursorIndex < deviceLibraryManager.trackCount)
                ? deviceLibraryManager.trackAt(browserCursorIndex) : null
            if (usbTrack)
                _applyActiveTrack(browserCursorIndex, usbTrack.trackId || "",
                                  usbTrack.filePath || "", "usb")
            return
        }
        // Covers playlist + all varlist tabs
        var t = currentListTracks[browserCursorIndex]
        if (t) _applyActiveTrack(browserCursorIndex, t.trackId || "", t.filePath || "", activeTab)
    }

    readonly property var _varlistTabs: ["favorites","history","crate","queue","smartcoll"]

    function ensureActiveTrackForCurrentTab() {
        var isNavList = activeTab === "library" || activeTab === "playlist"
                     || activeTab === "usb"
                     || _varlistTabs.indexOf(activeTab) >= 0
        if (!isNavList) {
            browserCursorActive = false
            _applyActiveTrack(-1, "", "", "")
            return
        }

        var list = activeTab === "playlist" ? plTrackList
                 : activeTab === "library"  ? libTrackList
                 : activeTab === "usb"      ? usbTrackList
                 : varlistTrackList
        var count = list ? list.count : 0
        if (count === 0) {
            browserCursorActive = false
            _applyActiveTrack(-1, "", "", "")
            return
        }

        var idx = -1
        if (activeTrackId) {
            if (activeTab === "library") {
                idx = libraryModel ? libraryModel.indexOfTrackId(activeTrackId) : -1
            } else if (activeTab === "usb") {
                idx = deviceLibraryManager ? deviceLibraryManager.indexOfTrack(activeTrackId) : -1
            } else {
                var arr = (activeTab === "playlist") ? sortedPlaylistTracks : currentListTracks
                for (var i = 0; i < arr.length; i++) {
                    if (arr[i].trackId === activeTrackId) { idx = i; break }
                }
            }
        }
        if (idx < 0) idx = 0

        browserCursorIndex = idx
        browserCursorActive = true
        syncActiveTrackFromCursor()
        if (list) list.positionViewAtIndex(idx, ListView.Contain)
    }

    function syncSidebarCursorToSelection() {
        var idx = -1
        if (activeTab === "playlist" && currentPlaylistId) {
            var plIdx = _playlistIndexForId(currentPlaylistId)
            if (plIdx >= 0) idx = sidebarPlaylistStartIndex + plIdx
        } else if (activeTab === "smartcoll" && currentSmartCollectionId) {
            for (var i = 0; i < smartCollections.length; i++) {
                if (smartCollections[i].id === currentSmartCollectionId) {
                    idx = sidebarTopNavCount + i; break
                }
            }
        }
        if (idx < 0) idx = sidebarIndexForTab(activeTab)
        if (idx < 0 && activeTab === "playlist") idx = 0
        if (idx >= 0) {
            sidebarCursorIndex = idx
            sidebarCursorActive = true
            _ensureSidebarVisible(idx)
        }
    }

    function moveCursor(rawDelta) {
        if (activeTab === "files") {
            if (!filteredFileTracks.length) return
            var current = fileCursorInFolder ? filteredFileTracks.indexOf(fileCursorName) : -1
            fileCursorFolder = libraryManager ? libraryManager.currentFolder : ""
            var next = Math.max(0, Math.min(filteredFileTracks.length - 1,
                current < 0 ? (rawDelta >= 0 ? 0 : filteredFileTracks.length - 1) : current + rawDelta))
            fileCursorName = filteredFileTracks[next]
            trackList.positionViewAtIndex(next, ListView.Contain)
            return
        }
        if (activeTab === "usb" && usbFocusArea !== "tracks") {
            moveUsbCursor(rawDelta)
            return
        }
        var isNavList = activeTab === "library" || activeTab === "playlist"
                     || activeTab === "usb"
                     || _varlistTabs.indexOf(activeTab) >= 0
        if (!isNavList) return
        var list = activeTab === "playlist" ? plTrackList
                 : activeTab === "library"  ? libTrackList
                 : activeTab === "usb"      ? usbTrackList
                 : varlistTrackList
        var count = list.count
        if (count === 0) { browserCursorActive = false; return }

        var absD = Math.abs(rawDelta)
        var steps = absD <= 1 ? 1 : (absD <= 3 ? absD * 2 : absD * 3)
        steps = Math.min(steps, 24)
        var delta = rawDelta >= 0 ? steps : -steps

        var newIdx
        if (!browserCursorActive) {
            newIdx = delta >= 0 ? 0 : count - 1
        } else {
            newIdx = Math.max(0, Math.min(count - 1, browserCursorIndex + delta))
        }
        browserCursorIndex = newIdx
        browserCursorActive = true
        syncActiveTrackFromCursor()
        list.positionViewAtIndex(newIdx, ListView.Contain)
    }

    function getCursorFilePath() {
        if (activeTab === "files") return fileCursorInFolder && filteredFileTracks.indexOf(fileCursorName) >= 0
            ? libraryManager.currentFolder + "/" + fileCursorName : ""
        if (!browserCursorActive || browserCursorIndex < 0) return ""
        if (activeTrackIndex !== browserCursorIndex) syncActiveTrackFromCursor()
        return activeTrackFilePath || ""
    }

    function aioLoadBarFilePath() {
        return activeTab === "files" ? getCursorFilePath() : activeTrackFilePath || ""
    }

    function getCursorTrackId() {
        if (activeTab === "files") return ""
        if (!browserCursorActive || browserCursorIndex < 0) return ""
        if (activeTrackIndex !== browserCursorIndex) syncActiveTrackFromCursor()
        return activeTrackId || ""
    }

    function selectNextPlaylist(direction) {
        if (visiblePlaylists.length === 0) return
        var curIdx = -1
        for (var i = 0; i < visiblePlaylists.length; i++) {
            if (visiblePlaylists[i].id === currentPlaylistId) { curIdx = i; break }
        }
        var newIdx = curIdx + direction
        if (newIdx < 0) newIdx = visiblePlaylists.length - 1
        if (newIdx >= visiblePlaylists.length) newIdx = 0
        var pl = visiblePlaylists[newIdx]
        currentPlaylistId   = pl.id
        currentPlaylistName = pl.name
        activeTab           = "playlist"
        loadPlaylistTracks()
        syncSidebarCursorToSelection()
    }

    // ── Sidebar cursor ─────────────────────────────────────────────────────

    function moveSidebarCursor(delta) {
        var count = sidebarTotalCount()
        if (count === 0) { sidebarCursorActive = false; return }
        var newIdx
        if (!sidebarCursorActive) {
            newIdx = delta >= 0 ? 0 : count - 1
        } else {
            newIdx = Math.max(0, Math.min(count - 1, sidebarCursorIndex + delta))
        }
        sidebarCursorIndex = newIdx
        sidebarCursorActive = true
        _ensureSidebarVisible(newIdx)
    }

    function _ensureSidebarVisible(index) {
        var entry = sidebarEntryAt(index)
        if (!entry || !entry.item || (workspaceMode && entry.type === "nav" && isWorkspaceUtility(entry.tab))) return
        var item = entry.item
        var itemY  = item.y
        var itemH  = item.height
        var viewY  = sidebarFlickable.contentY
        var viewH  = sidebarFlickable.height
        if (itemY < viewY)
            sidebarFlickable.contentY = Math.max(0, itemY - 4)
        else if (itemY + itemH > viewY + viewH)
            sidebarFlickable.contentY = itemY + itemH - viewH + 4
    }

    function selectSidebarItem() {
        if (!sidebarCursorActive || sidebarCursorIndex < 0) return
        var entry = sidebarEntryAt(sidebarCursorIndex)
        if (!entry) return
        if (entry.type === "nav") {
            if (workspaceMode && isWorkspaceUtility(entry.tab)) {
                openWorkspaceUtility(entry.tab)
                return
            }
            activeTab = entry.tab
            if (entry.tab === "library") librarySubTab = "allSongs"
            focusedPanel = "sidebar"
            forceActiveFocus()
            return
        }
        if (entry.type === "smartcoll") {
            var sc = entry.data
            if (sc) {
                currentSmartCollectionId   = sc.id
                currentSmartCollectionName = sc.name
                activeTab = "smartcoll"
                loadSmartCollectionTracks(sc.id)
            }
            focusedPanel = "sidebar"
            forceActiveFocus()
            return
        }
        var pl = entry.data
        if (pl && pl.hasChildren) {
            toggleExpanded(pl.id)
        } else if (pl) {
            currentPlaylistId   = pl.id
            currentPlaylistName = pl.name
            activeTab           = "playlist"
            loadPlaylistTracks()
        }
        focusedPanel = "sidebar"
        forceActiveFocus()
    }

    function expandSidebarItem() {
        if (!sidebarCursorActive || sidebarCursorIndex < 0) return
        var entry = sidebarEntryAt(sidebarCursorIndex)
        if (!entry || entry.type !== "playlist") return
        var pl = entry.data
        if (pl && pl.hasChildren && !expandedPlaylists[pl.id])
            toggleExpanded(pl.id)
    }

    function collapseSidebarItem() {
        if (!sidebarCursorActive || sidebarCursorIndex < 0) return
        var entry = sidebarEntryAt(sidebarCursorIndex)
        if (!entry || entry.type !== "playlist") return
        var pl = entry.data
        if (!pl) return
        if (expandedPlaylists[pl.id]) {
            toggleExpanded(pl.id)
        } else if (pl.parentId) {
            var parentIdx = _playlistIndexForId(pl.parentId)
            if (parentIdx >= 0) {
                sidebarCursorIndex = sidebarPlaylistStartIndex + parentIdx
                sidebarCursorActive = true
                _ensureSidebarVisible(sidebarCursorIndex)
            }
        }
    }

    // ── Panel focus management ─────────────────────────────────────────────

    function cyclePanel(direction) {
        var panels = ["tracks", "sidebar", "search"]
        var idx = panels.indexOf(focusedPanel)
        if (idx < 0) idx = 0
        idx = (idx + direction + panels.length) % panels.length
        setFocusedPanel(panels[idx])
    }

    function setFocusedPanel(panel) {
        focusedPanel = panel
        if (panel === "search") {
            if (activeTab === "usb" && usbSearchField.visible)
                usbSearchField.forceActiveFocus()
            else
                searchField.forceActiveFocus()
        } else {
            forceActiveFocus()
            if (panel === "sidebar") {
                if (!sidebarCursorActive) syncSidebarCursorToSelection()
            } else if (panel === "tracks") {
                ensureActiveTrackForCurrentTab()
            }
        }
    }

    Component.onCompleted: {
        if (typeof settingsManager !== "undefined" && settingsManager) {
            drivesWidth = Math.max(204, Math.min(460, Number(settingsManager.getUiState("libraryDrivesWidth", "250")) || 250))
            workspaceTreeWidth = Math.max(154, Math.min(360, Number(settingsManager.getUiState("libraryTreeWidth", "216")) || 216))
            workspaceInspectorWidth = Math.max(168, Math.min(340, Number(settingsManager.getUiState("libraryInspectorWidth", "214")) || 214))
            workspaceInspectorVisible = settingsManager.getUiState("libraryInspectorVisible", "true") !== "false"
            restoreColumns()
            aioViewMode = settingsManager.getUiState("libraryAioViewMode", "normal") === "compact"
                ? "compact" : "normal"
            tableZoom = Math.max(0.85, Math.min(1.5, Number(settingsManager.getUiState("libraryTableZoom", "1")) || 1))
            const density = settingsManager.getUiState("libraryWorkspaceViewMode", "compact")
            workspaceViewMode = ["compact", "standard", "normal"].includes(density) ? density : "compact"
            workspaceTreeVisible = settingsManager.getUiState("libraryTreeVisible", "true") !== "false"
            titleFraction = Math.max(0.2, Math.min(0.8, Number(settingsManager.getUiState("libraryTitleFraction", "0.52")) || 0.52))
            try {
                const slots = JSON.parse(settingsManager.getUiState("playlistBank", "[]"))
                if (Array.isArray(slots) && slots.length === 4)
                    playlistBank = slots
            } catch (error) {
                console.warn("Unable to restore playlist bank", error)
            }
        }
        loadPlaylists()
        loadAllTags()
        loadSmartCollections()
        loadFavorites()
        loadCrate()
        loadQueue()
        if (libraryDb) {
            var vm = libraryDb.getSetting("library_view_mode", viewMode)
            if (vm === "compact" || vm === "normal") viewMode = vm
        }
        // Restore All Tracks sort (default: title A→Z)
        if (libraryDb && libraryModel) {
            var sf = libraryDb.getSetting("allTracks_sf", "title")
            var sa = libraryDb.getSetting("allTracks_sa", "1") === "1"
            libraryModel.setSort(sf, sa)
        }
        syncSidebarCursorToSelection()
        ensureActiveTrackForCurrentTab()
        refreshReferenceKeys()
    }

    Connections { target: deckA; function onTrackMetadataChanged() { libraryRoot.refreshReferenceKeys() } }
    Connections { target: deckB; function onTrackMetadataChanged() { libraryRoot.refreshReferenceKeys() } }
    Connections { target: deckC; function onTrackMetadataChanged() { libraryRoot.refreshReferenceKeys() } }
    Connections { target: deckD; function onTrackMetadataChanged() { libraryRoot.refreshReferenceKeys() } }

    Connections {
        target: typeof deviceLibraryManager !== "undefined" ? deviceLibraryManager : null
        function onDeckLoadReady(deckLetter, request) {
            var deck = deckLetter === "A" ? deckA
                     : deckLetter === "B" ? deckB
                     : deckLetter === "C" ? deckC
                     : deckLetter === "D" ? deckD : null
            if (deck) {
                deck.loadExternalTrack(request)
                if (libraryRoot.touchMode && libraryRoot.activeTab === "usb" && window)
                    window.activeMainTab = "performance"
            }
        }
        function onAudioRestoreFinished(trackId, success, message) {
            if (usbAudioRepair.trackId !== trackId || !usbAudioRepair.busy)
                return
            usbAudioRepair.busy = false
            if (success) {
                usbAudioRepair.close()
                libraryRoot._showPlaylistFileResult(qsTr("USB-Track repariert"), message, false)
            } else {
                usbAudioRepair.errorMessage = message
            }
        }
        function onCurrentTracksChanged() {
            ++libraryRoot.workspaceExternalRevision
            if (libraryRoot.activeTab === "usb") {
                Qt.callLater(function() {
                    if (libraryRoot.activeTab === "usb")
                        libraryRoot.ensureActiveTrackForCurrentTab()
                })
            }
            function onTrackRowsLoadingChanged() {
                if (!deviceLibraryManager.trackRowsLoading && libraryRoot.pendingWorkspaceBrowseRestore) {
                    const restore = libraryRoot.pendingWorkspaceBrowseRestore
                    libraryRoot.pendingWorkspaceBrowseRestore = null
                    Qt.callLater(restore)
                }
            }
            function onDevicesChanged() { Qt.callLater(libraryRoot.openWorkspaceUsbIfReady) }
            function onDeviceRemoved(deviceId) {
                if (libraryRoot.workspaceMode && libraryRoot.activeTab === "usb"
                        && libraryRoot.workspaceExternalSourceId === deviceId
                        && libraryRoot.usbBrowseMode !== "source" && !libraryRoot.pendingWorkspaceBrowseRestore)
                    libraryRoot.rememberWorkspaceBrowse()
            }
        }
    }

    onViewModeChanged: {
        if (libraryDb && (viewMode === "compact" || viewMode === "normal"))
            libraryDb.setSetting("library_view_mode", viewMode)
    }

    Timer {
        running: libraryRoot.visible && libraryRoot.workspaceMode
        interval: 500
        onTriggered: if (libraryDb) libraryDb.scanMissingFilesIfDue()
    }

    Timer {
        id: statusRefresh
        interval: 80
        onTriggered: {
            switch (libraryRoot.activeTab) {
            case "playlist": libraryRoot.loadPlaylistTracks(); break
            case "favorites": libraryRoot.loadFavorites(); break
            case "history": libraryRoot.loadHistory(libraryRoot.historyPeriod); break
            case "crate": libraryRoot.loadCrate(); break
            case "queue": libraryRoot.loadQueue(); break
            case "smartcoll": libraryRoot.loadSmartCollectionTracks(libraryRoot.currentSmartCollectionId); break
            }
        }
    }

    Connections {
        target: libraryDb
        function onPlaylistsChanged() {
            libraryRoot.loadPlaylists()
            if (libraryRoot.activeTab !== "playlist")
                return
            const selected = libraryRoot.allPlaylists.find(entry => entry.id === libraryRoot.currentPlaylistId)
            if (!selected) {
                libraryRoot.currentPlaylistId = ""
                libraryRoot.currentPlaylistName = ""
                libraryRoot.activeTab = "library"
                return
            }
            libraryRoot.currentPlaylistName = selected.name
            libraryRoot.loadPlaylistTracks()
        }
        function onAnalysisUpdated(trackId) { statusRefresh.restart() }
        function onCollectionHealthChanged() { statusRefresh.restart() }
        function onFavoritesChanged() {
            if (libraryRoot.activeTab === "favorites") libraryRoot.loadFavorites()
        }
        function onCrateChanged() {
            if (libraryRoot.activeTab === "crate") libraryRoot.loadCrate()
        }
        function onQueueChanged() {
            if (libraryRoot.activeTab === "queue") libraryRoot.loadQueue()
        }
        function onHistoryChanged() {
            if (libraryRoot.activeTab === "history")
                libraryRoot.loadHistory(libraryRoot.historyPeriod)
        }
        function onTagsChanged() {
            libraryRoot.loadAllTags()
        }
        function onSmartCollectionsChanged() {
            libraryRoot.loadSmartCollections()
            if (libraryRoot.activeTab === "smartcoll")
                libraryRoot.loadSmartCollectionTracks(libraryRoot.currentSmartCollectionId)
        }
        function onTrackMetaChanged(trackId) {
            var tab = libraryRoot.activeTab
            if      (tab === "history")   libraryRoot.loadHistory()
            else if (tab === "smartcoll") libraryRoot.loadSmartCollectionTracks(libraryRoot.currentSmartCollectionId)
            // Always keep badge tabs current (these are cheap queries).
            libraryRoot.loadFavorites()
            libraryRoot.loadCrate()
            libraryRoot.loadQueue()
        }
    }

    Connections {
        target: libraryModel
        ignoreUnknownSignals: true
        function onSortChanged() {
            if (libraryDb && libraryModel) {
                libraryDb.setSetting("allTracks_sf", libraryModel.sortField)
                libraryDb.setSetting("allTracks_sa", libraryModel.sortAscending ? "1" : "0")
            }
        }
        function onCountChanged() {
            if (libraryRoot.activeTab === "library") {
                libraryRoot.ensureActiveTrackForCurrentTab()
                ++libraryRoot.workspaceCollectionRevision
            }
        }
        function onDataChanged(topLeft, bottomRight) {
            const row = libraryRoot.browserCursorIndex
            if (libraryRoot.workspaceMode && libraryRoot.activeTab === "library"
                    && row >= topLeft.row && row <= bottomRight.row) {
                libraryRoot.syncActiveTrackFromCursor()
                ++libraryRoot.workspaceCollectionRevision
            }
        }
    }

    // ── MIDI browser navigation ────────────────────────────────────────────
    Connections {
        target: parameterStore
        function onParameterChanged(id, value) {
            // Dual-screen mode: the select wheel and library buttons drive the screen used last.
            if (id.indexOf("library_") === 0 && window && window.isActiveScreen === false)
                return
            if (!libraryRoot.visible) {
                if (id === "library_browse" && value !== 0
                        && (!window || !window.sourcePageActive)) {
                    if (!waveformZoomController)
                        return
                    var steps = Math.max(1, Math.round(Math.abs(value)))
                    for (var step = 0; step < steps; ++step) {
                        if (value > 0)
                            waveformZoomController.zoomIn()
                        else
                            waveformZoomController.zoomOut()
                    }
                }
                return
            }
            if (id === "library_browse") {
                if (value !== 0) {
                    if (libraryRoot.activeTab === "usb") {
                        if (libraryRoot.usbFocusArea === "tracks")
                            libraryRoot.moveCursor(value)
                        else
                            libraryRoot.moveUsbCursor(value)
                    } else if (libraryRoot.touchMode) {
                        libraryRoot.aioMoveBrowseVertical(value)
                    } else if (libraryRoot.focusedPanel === "sidebar") {
                        libraryRoot.moveSidebarCursor(value)
                    } else {
                        libraryRoot.moveCursor(value)
                    }
                }
            } else if (/^library_load_deck_[abcd]$/.test(id)) {
                if (value > 0)
                    libraryRoot.confirmLibrarySelection(id.slice(-1).toUpperCase())
            } else if (id === "library_playlist_next") {
                if (value > 0) libraryRoot.selectNextPlaylist(1)
            } else if (id === "library_playlist_prev") {
                if (value > 0) libraryRoot.selectNextPlaylist(-1)
            } else if (id === "library_back") {
                if (value > 0) libraryRoot.navigateBrowserBack()
            } else if (id === "library_expand") {
                if (value > 0) {
                    if (libraryRoot.activeTab === "usb")
                        libraryRoot.activateUsbCursor()
                    else if (libraryRoot.touchMode)
                        libraryRoot.aioBrowseCursorRight()
                    else if (libraryRoot.focusedPanel === "sidebar")
                        libraryRoot.activateSidebarCursor()
                    else if (libraryRoot.currentPlaylistId)
                        libraryRoot.toggleExpanded(libraryRoot.currentPlaylistId)
                }
            } else if (id === "library_collapse") {
                if (value > 0) libraryRoot.navigateBrowserBack()
            }
        }
    }

    // ── Keyboard navigation ────────────────────────────────────────────────
    Keys.onPressed: (event) => {
        // Tab / Shift+Tab cycle focus between panels
        if (event.key === Qt.Key_Tab) {
            cyclePanel(1); event.accepted = true; return
        }
        if (event.key === Qt.Key_Backtab) {
            cyclePanel(-1); event.accepted = true; return
        }

        if (activeTab === "usb") {
            if (event.key === Qt.Key_Up) {
                moveCursor(-1); event.accepted = true; return
            }
            if (event.key === Qt.Key_Down) {
                moveCursor(1); event.accepted = true; return
            }
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                if (usbFocusArea !== "tracks")
                    activateUsbCursor()
                else if (workspaceMode && event.modifiers === Qt.NoModifier)
                    loadWorkspaceTrack(getCursorFilePath(), getCursorTrackId())
                else
                    confirmLibrarySelection("A")
                event.accepted = true; return
            }
            if (event.key === Qt.Key_Right && usbFocusArea === "primary") {
                activateUsbCursor(); event.accepted = true; return
            }
            if (event.key === Qt.Key_Left || event.key === Qt.Key_Escape) {
                usbNavigateBack(); event.accepted = true; return
            }
        }

        if (touchMode) {
            if (event.key === Qt.Key_Up) {
                aioMoveBrowseVertical(-1); event.accepted = true; return
            }
            if (event.key === Qt.Key_Down) {
                aioMoveBrowseVertical(1); event.accepted = true; return
            }
            if (event.key === Qt.Key_Right) {
                aioBrowseCursorRight(); event.accepted = true; return
            }
            if (event.key === Qt.Key_Left) {
                aioBrowseCursorLeft(); event.accepted = true; return
            }
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                if (aioFocusZone === "tracks" && (event.modifiers & (Qt.ShiftModifier | Qt.ControlModifier | Qt.AltModifier))) {
                    loadCursorTrackToDeck(deckLetterForModifiers(event.modifiers))
                } else {
                    aioBrowseCursorActivate()
                }
                event.accepted = true; return
            }
            if (event.key === Qt.Key_P && aioFocusZone === "tracks") {
                togglePreview(getCursorFilePath()); event.accepted = true; return
            }
            if (event.key === Qt.Key_Escape) {
                if (aioBrowseDrilled || aioFocusZone !== "nav")
                    aioBrowseCursorLeft()
                else
                    browserCursorActive = false
                event.accepted = true; return
            }
            return
        }

        if (focusedPanel === "tracks") {
            if (event.key === Qt.Key_Up) {
                moveCursor(-1); event.accepted = true
            } else if (event.key === Qt.Key_Down) {
                moveCursor(1); event.accepted = true
            } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                if (workspaceMode && event.modifiers === Qt.NoModifier)
                    loadWorkspaceTrack(getCursorFilePath(), getCursorTrackId())
                else
                    loadCursorTrackToDeck(deckLetterForModifiers(event.modifiers))
                event.accepted = true
            } else if (event.key === Qt.Key_P) {
                togglePreview(getCursorFilePath()); event.accepted = true
            } else if (event.key === Qt.Key_Left || event.key === Qt.Key_Escape) {
                navigateBrowserBack(); event.accepted = true
            }
        } else if (focusedPanel === "sidebar") {
            if (event.key === Qt.Key_Up) {
                moveSidebarCursor(-1); event.accepted = true
            } else if (event.key === Qt.Key_Down) {
                moveSidebarCursor(1); event.accepted = true
            } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                activateSidebarCursor(); event.accepted = true
            } else if (event.key === Qt.Key_Right) {
                activateSidebarCursor(); event.accepted = true
            } else if (event.key === Qt.Key_Left) {
                navigateBrowserBack(); event.accepted = true
            } else if (event.key === Qt.Key_Escape) {
                sidebarCursorActive = false
                focusedPanel = "tracks"
                event.accepted = true
            }
        }
    }

    component AioViewToggle: Design.Button {
        id: viewToggle
        readonly property bool compactRows: libraryRoot.aioViewMode === "compact"
        Layout.preferredWidth: 82
        Layout.preferredHeight: 32
        labelSize: 11
        text: compactRows ? qsTr("Compact") : qsTr("Large")
        emphasized: compactRows
        Accessible.name: compactRows ? qsTr("Switch to large track view")
                                     : qsTr("Switch to compact track view")
        ToolTip.visible: hovered
        ToolTip.text: Accessible.name
        onClicked: {
            libraryRoot.closeAllSwipes()
            libraryRoot.aioViewMode = compactRows ? "normal" : "compact"
            libraryRoot.saveWorkspacePanelSetting("libraryAioViewMode", libraryRoot.aioViewMode)
        }
    }

    component TrackPreviewCell: Rectangle {
        id: previewCell
        objectName: "libraryTrackPreview"
        required property string trackPath
        required property string trackId
        required property real duration
        required property bool analyzed
        property bool largeTouchPreview: false
        readonly property var player: typeof libraryPreview !== "undefined" ? libraryPreview : null
        readonly property var cueDb: typeof libraryDb !== "undefined" && !libraryRoot.isExternalTrack(trackId)
            ? libraryDb : null
        readonly property bool playing: !!player && player.playing && player.currentPath === trackPath
        property int waveformRevision: 0
        property int cueRevision: 0
        readonly property var cues: {
            const revision = cueRevision
            if (!visible || !cueDb || !trackId || duration <= 0)
                return []
            const hotCues = cueDb.cuePointsForTrack(trackId)
            const mainCue = cueDb.mainCuePointForTrack(trackId)
            const markers = []
            if (mainCue >= 0 && mainCue <= duration)
                markers.push({ positionSec: mainCue, color: Design.UiTheme.cue })
            for (const cue of hotCues) {
                if (cue.positionSec >= 0 && cue.positionSec <= duration)
                    markers.push(cue)
            }
            return markers
        }
        property real token: 0
        color: "transparent"
        radius: largeTouchPreview ? Design.UiTheme.radiusSmall : 0
        border.width: largeTouchPreview ? 1 : 0
        border.color: playing ? Design.UiTheme.focus : Design.UiTheme.borderSubtle
        clip: true

        function endPreview() {
            if (player && token > 0)
                player.endMomentaryPreview(token)
            token = 0
        }

        onTrackPathChanged: endPreview()
        onVisibleChanged: if (!visible) endPreview()
        Component.onDestruction: endPreview()

        Connections {
            target: previewCell.cueDb
            function onTrackCuesChanged(trackId) {
                if (trackId === previewCell.trackId)
                    ++previewCell.cueRevision
            }
            function onAnalysisUpdated(trackId) {
                if (trackId === previewCell.trackId)
                    ++previewCell.waveformRevision
            }
        }

        Image {
            id: previewImage
            anchors.fill: parent
            anchors.margins: previewCell.largeTouchPreview ? 5 : 2
            asynchronous: true
            cache: false
            sourceSize.width: 384
            source: previewCell.visible && previewCell.trackPath
                ? "image://trackpreview/" + encodeURIComponent(previewCell.trackPath)
                    + "/" + (previewCell.analyzed ? "1" : "0") + "-" + previewCell.waveformRevision : ""
            visible: status === Image.Ready && implicitWidth > 1
        }

        Text {
            anchors.centerIn: parent
            visible: !previewImage.visible && !!previewCell.trackPath && !previewCell.analyzed
            text: qsTr("Not analyzed")
            color: Design.UiTheme.textMuted
            font.pixelSize: window.sp(11)
        }

        Item {
            anchors.fill: previewImage
            Repeater {
                model: previewCell.cues
                delegate: Rectangle {
                    required property var modelData
                    objectName: "libraryPreviewCue"
                    x: Math.max(0, Math.min(parent.width - width,
                        parent.width * modelData.positionSec / previewCell.duration))
                    width: 1
                    height: parent.height
                    color: modelData.color || Design.UiTheme.cue
                }
            }
            // Only the labels move to avoid collisions. The thin lines above
            // always retain their exact track positions.
            Repeater {
                model: {
                    if (previewImage.height < 12 || !previewCell.cues.length)
                        return []
                    const hot = previewCell.cues.filter(cue => cue.index !== undefined)
                        .sort((a, b) => a.positionSec - b.positionSec || a.index - b.index)
                    const available = Math.floor(previewImage.width)
                    const step = Math.min(13, Math.floor(available / Math.max(1, hot.length)))
                    if (step < 10)
                        return []
                    let next = 0
                    return hot.map((cue, i) => {
                        const anchor = Math.round(available * cue.positionSec / previewCell.duration)
                        const left = Math.max(next, Math.min(anchor + 1, available - (hot.length - i) * step))
                        next = left + step
                        return { left: left, size: step - 1, cue: cue }
                    })
                }
                delegate: Rectangle {
                    id: cueBadge
                    required property var modelData
                    x: modelData.left
                    width: modelData.size
                    height: width
                    radius: 2
                    color: modelData.cue.color || Design.UiTheme.cue
                    Text {
                        anchors.centerIn: parent
                        text: Number(cueBadge.modelData.cue.index) + 1
                        color: cueBadge.color.r * 0.299 + cueBadge.color.g * 0.587
                            + cueBadge.color.b * 0.114 < 0.55 ? "white" : "black"
                        font.family: Design.UiTheme.uiFontFamily
                        font.pixelSize: 9
                        font.bold: true
                    }
                }
            }
        }

        Rectangle {
            visible: previewCell.playing
            x: previewImage.x + Math.min(previewImage.width - width,
                previewImage.width * (previewCell.playing ? previewCell.player.progress : 0))
            width: 1
            y: previewImage.y
            height: previewImage.height
            color: Design.UiTheme.playhead
        }

        MouseArea {
            anchors.fill: parent
            enabled: !!previewCell.player && !!previewCell.trackPath
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            preventStealing: !previewCell.largeTouchPreview
            Accessible.name: qsTr("Preview from this position")
            onPressed: mouse => {
                const position = (mouse.x - previewImage.x) / Math.max(1, previewImage.width)
                previewCell.token = previewCell.player.beginMomentaryPreview(previewCell.trackPath,
                    Math.max(0, Math.min(1, position)))
            }
            onReleased: previewCell.endPreview()
            onCanceled: previewCell.endPreview()
        }
    }

    Menu {
        id: columnMenu
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Instantiator {
            model: libraryRoot.defaultColumnOrder
            delegate: MenuItem {
                required property string modelData
                text: libraryRoot.columnSpecs[modelData].label
                checkable: true
                checked: !libraryRoot.hiddenColumns.includes(modelData)
                enabled: libraryRoot.visibleColumns.length > 1 || !checked
                onTriggered: libraryRoot.toggleColumn(modelData)
            }
            onObjectAdded: (index, object) => columnMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => columnMenu.removeItem(object)
        }
        MenuSeparator {}
        MenuItem { text: qsTr("Reset columns"); onTriggered: libraryRoot.resetColumns() }
        MenuSeparator {}
        MenuItem { text: qsTr("Row and text size"); enabled: false }
        Instantiator {
            model: [
                { label: qsTr("Small"), zoom: 0.9 }, { label: qsTr("Default"), zoom: 1.0 },
                { label: qsTr("Large"), zoom: 1.15 }, { label: qsTr("Extra large"), zoom: 1.3 }]
            delegate: MenuItem {
                required property var modelData
                text: modelData.label + "  ·  " + Math.round(modelData.zoom * 100) + "%"
                checkable: true
                checked: Math.abs(libraryRoot.tableZoom - modelData.zoom) < 0.01
                onTriggered: libraryRoot.setTableZoom(modelData.zoom)
            }
            onObjectAdded: (index, object) => columnMenu.addItem(object)
            onObjectRemoved: (index, object) => columnMenu.removeItem(object)
        }
    }

    component WorkspaceColumnHeader: Item {
        id: columnHeader
        property bool playlist: false
        property bool usb: false
        property string movingColumn: ""
        property string dropColumn: ""
        readonly property real viewportWidth: libraryRoot.tableViewportWidth(width)
        onWidthChanged: if (visible) libraryRoot.tableViewWidth = width
        Component.onCompleted: if (visible) libraryRoot.tableViewWidth = width
        readonly property real maxOffset: Math.max(0, libraryRoot.totalColumnWidth - viewportWidth)
        readonly property var sortModel: usb
            ? (typeof deviceLibraryManager !== "undefined" ? deviceLibraryManager : null) : libraryModel
        readonly property string sortKey: playlist ? libraryRoot.playlistSortField
            : (sortModel ? sortModel.sortField : "")
        readonly property bool ascending: playlist ? libraryRoot.playlistSortAscending
            : (sortModel ? sortModel.sortAscending : true)

        function scrollTo(offset) {
            libraryRoot.columnOffset = Math.max(0, Math.min(maxOffset, offset))
        }

        // A right click anywhere on the bar, also in the empty space next to the column titles, opens the
        // menu that shows and hides columns. The column cells above handle their own clicks first.
        MouseArea {
            objectName: "columnHeaderBackground"
            anchors.fill: parent
            acceptedButtons: Qt.RightButton
            onPressed: libraryRoot.openColumnMenu()
        }

        onMaxOffsetChanged: if (visible) scrollTo(libraryRoot.columnOffset)
        onVisibleChanged: if (visible) {
            libraryRoot.tableViewWidth = width
            scrollTo(libraryRoot.columnOffset)
        }

        Item {
            x: 16
            width: columnHeader.viewportWidth
            height: parent.height - (columnHeader.maxOffset > 0 ? 9 : 0)
            clip: true

            Row {
                id: columnStrip
                x: -libraryRoot.columnOffset
                height: parent.height

                Repeater {
                    objectName: "libraryVisibleColumnHeaders"
                    model: libraryRoot.visibleColumns
                    delegate: Rectangle {
                        id: cell
                        required property string modelData
                        readonly property string field: !libraryRoot.columnSpecs[modelData].sort || (columnHeader.usb && modelData === "playCount")
                            ? "" : columnHeader.playlist ? modelData : libraryRoot.columnSpecs[modelData].sort || ""
                        readonly property bool sorted: field !== "" && columnHeader.sortKey === field
                        width: libraryRoot.columnWidth(modelData)
                        height: columnStrip.height
                        color: columnHeader.dropColumn === modelData || headerMouse.containsMouse
                            ? Design.UiTheme.controlHover : libraryRoot.bgHeader

                        Loader {
                            anchors.centerIn: parent
                            active: cell.modelData === "artwork"
                            width: Design.UiTheme.iconSmall
                            height: width
                            sourceComponent: Design.UiIcon { kind: "music"; ink: libraryRoot.textSecond }
                        }

                        Text {
                            id: headerLabel
                            visible: cell.modelData !== "artwork"
                            anchors.fill: parent
                            anchors.leftMargin: 6
                            anchors.rightMargin: cell.sorted ? Design.UiTheme.space7 : 8
                            horizontalAlignment: libraryRoot.numericColumn(cell.modelData) ? Text.AlignRight : Text.AlignLeft
                            verticalAlignment: Text.AlignVCenter
                            text: libraryRoot.columnSpecs[cell.modelData].label
                            font.family: Design.UiTheme.uiFontFamily
                            font.pixelSize: Design.UiTheme.fontMetadata
                            font.weight: Font.Medium
                            color: cell.sorted ? Design.UiTheme.textPrimary : Design.UiTheme.textMuted
                            elide: Text.ElideRight
                        }

                        Design.UiIcon {
                            visible: cell.sorted
                            anchors.right: parent.right
                            anchors.rightMargin: Design.UiTheme.space3
                            anchors.verticalCenter: parent.verticalCenter
                            width: Design.UiTheme.iconSmall
                            height: width
                            kind: "chevronDown"
                            rotation: columnHeader.ascending ? 180 : 0
                            ink: Design.UiTheme.textPrimary
                        }

                        MouseArea {
                            id: headerMouse
                            anchors.fill: parent
                            anchors.rightMargin: 6
                            hoverEnabled: true
                            ToolTip.visible: containsMouse && !pressed && (cell.modelData === "artwork" || headerLabel.truncated)
                            ToolTip.text: libraryRoot.columnSpecs[cell.modelData].label
                            ToolTip.delay: 450
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            property real pressX: 0

                            function columnUnder(mouseX) {
                                const x = mapToItem(columnStrip, mouseX, 0).x
                                let right = 0
                                for (const key of libraryRoot.visibleColumns) {
                                    right += libraryRoot.columnWidth(key)
                                    if (x < right)
                                        return key
                                }
                                return libraryRoot.visibleColumns[libraryRoot.visibleColumns.length - 1]
                            }

                            onPressed: mouse => { pressX = mapToItem(columnHeader, mouse.x, 0).x }
                            onPositionChanged: mouse => {
                                if (pressed && (pressedButtons & Qt.LeftButton)
                                        && (columnHeader.movingColumn !== ""
                                            || Math.abs(mapToItem(columnHeader, mouse.x, 0).x - pressX) > 6)) {
                                    columnHeader.movingColumn = cell.modelData
                                    columnHeader.dropColumn = columnUnder(mouse.x)
                                }
                            }
                            onReleased: mouse => {
                                const target = columnHeader.dropColumn
                                columnHeader.dropColumn = ""
                                if (columnHeader.movingColumn) {
                                    columnHeader.movingColumn = ""
                                    if (target) libraryRoot.moveColumn(cell.modelData, target)
                                    return
                                }
                                if (!containsMouse)
                                    return
                                if (mouse.button === Qt.RightButton)
                                    libraryRoot.openColumnMenu()
                                else if (cell.field) {
                                    if (columnHeader.playlist) libraryRoot.togglePlaylistSort(cell.field)
                                    else if (columnHeader.sortModel) columnHeader.sortModel.toggleSort(cell.field)
                                }
                            }
                            onCanceled: {
                                columnHeader.movingColumn = ""
                                columnHeader.dropColumn = ""
                            }
                        }

                        MouseArea {
                            anchors.right: parent.right
                            width: 6
                            height: parent.height
                            cursorShape: Qt.SplitHCursor
                            hoverEnabled: true
                            property real startX
                            property real startWidth
                            onPressed: mouse => {
                                startX = mapToItem(columnHeader, mouse.x, 0).x
                                startWidth = cell.width
                            }
                            onPositionChanged: mouse => {
                                if (!pressed)
                                    return
                                const delta = mapToItem(columnHeader, mouse.x, 0).x - startX
                                const width = Math.round(Math.max(cell.modelData === "artwork" ? 36 : 54,
                                    Math.min(560, startWidth + delta)))
                                libraryRoot.columnWidths = Object.assign({}, libraryRoot.columnWidths, { [cell.modelData]: width })
                            }
                            onReleased: libraryRoot.saveColumns()
                            Rectangle {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 1
                                height: parent.height - 8
                                color: parent.containsMouse || parent.pressed ? libraryRoot.accentBlue : libraryRoot.borderSub
                            }
                        }
                    }
                }
            }
        }

        ScrollBar {
            id: columnScroll
            x: 6
            anchors.bottom: parent.bottom
            width: columnHeader.viewportWidth
            height: 9
            orientation: Qt.Horizontal
            visible: columnHeader.maxOffset > 0
            active: visible
            size: Math.min(1, width / Math.max(1, libraryRoot.totalColumnWidth))
            position: libraryRoot.columnOffset / Math.max(1, libraryRoot.totalColumnWidth)
            onPositionChanged: if (pressed) columnHeader.scrollTo(position * libraryRoot.totalColumnWidth)
        }

        WheelHandler {
            acceptedModifiers: Qt.ShiftModifier
            onWheel: event => {
                columnHeader.scrollTo(libraryRoot.columnOffset - (event.angleDelta.x || event.angleDelta.y) / 2)
            }
        }
    }

    // ── Inline component: sortable column header cell ──────────────────────
    component SortHeader: Rectangle {
        id: sh
        required property string field
        required property string label
        property bool centerAlign: false
        property bool isLast: false
        property bool playlistMode: false

        readonly property string activeSortField: playlistMode
            ? libraryRoot.playlistSortField
            : (libraryModel ? libraryModel.sortField : "")
        readonly property bool activeSortAscending: playlistMode
            ? libraryRoot.playlistSortAscending
            : (libraryModel ? libraryModel.sortAscending : true)

        height: parent.height
        color: "transparent"

        Row {
            anchors.verticalCenter: parent.verticalCenter
            anchors.horizontalCenter: sh.centerAlign ? parent.horizontalCenter : undefined
            anchors.left: sh.centerAlign ? undefined : parent.left
            spacing: 4
            Text {
                text: sh.label
                color: sh.activeSortField === sh.field
                       ? libraryRoot.textPrimary : libraryRoot.textSecond
                font.pixelSize: window.sp(10); font.bold: true
                anchors.verticalCenter: parent.verticalCenter
            }
            Design.UiIcon {
                visible: sh.activeSortField === sh.field
                kind: "chevronDown"
                rotation: sh.activeSortAscending ? 180 : 0
                width: Design.UiTheme.iconSmall
                height: width
                ink: Design.UiTheme.textPrimary
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        Rectangle {
            anchors.bottom: parent.bottom; anchors.left: parent.left
            width: sh.isLast ? parent.width : parent.width - 2
            height: 2; color: libraryRoot.accentBlue
            visible: sh.activeSortField === sh.field
        }
        MouseArea {
            anchors.fill: parent; cursorShape: Qt.PointingHandCursor
            onClicked: {
                if (sh.playlistMode)
                    libraryRoot.togglePlaylistSort(sh.field)
                else if (libraryModel)
                    libraryModel.toggleSort(sh.field)
            }
        }
    }

    // Small flat toggle/button used by AutomixBar.
    component AutomixStripButton: Rectangle {
        id: stripBtn
        property string label: ""
        property bool checked: false
        property color accent: libraryRoot.accentBlue
        signal clicked()
        implicitWidth: stripLbl.implicitWidth + 16
        implicitHeight: 22
        Layout.alignment: Qt.AlignVCenter
        radius: 0
        opacity: enabled ? 1.0 : 0.4
        color: checked ? Qt.rgba(accent.r, accent.g, accent.b, 0.25)
                       : stripMa.containsMouse ? Design.UiTheme.panelRaised : "transparent"
        border.color: checked || stripMa.containsMouse ? accent : libraryRoot.borderSub
        border.width: 1
        Text {
            id: stripLbl
            anchors.centerIn: parent
            text: stripBtn.label
            color: stripBtn.checked ? libraryRoot.accentBlueLt : libraryRoot.textDim
            font.pixelSize: window.sp(9)
            font.bold: stripBtn.checked
        }
        MouseArea {
            id: stripMa
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: stripBtn.clicked()
        }
    }

    // ── Automix control strip (Queue tab) ──────────────────────────────────
    component AutomixBar: Rectangle {
        id: automixBar
        readonly property var ctl: typeof automix !== "undefined" ? automix : null
        readonly property bool active: ctl !== null && ctl.enabled
        readonly property bool mixing: active && ctl.state === "mixing"
        visible: ctl !== null && libraryRoot.activeTab === "queue"
        height: visible ? 34 : 0
        color: active ? Design.UiTheme.blueDim : Design.UiTheme.panelInset
        clip: true
        objectName: "automixBar"

        Rectangle {
            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
            height: 1; color: libraryRoot.borderMain
        }
        // Transition progress underline
        Rectangle {
            anchors.bottom: parent.bottom; anchors.left: parent.left
            height: 2
            width: automixBar.mixing ? parent.width * Math.max(0, Math.min(1, automixBar.ctl.mixProgress)) : 0
            color: libraryRoot.accentBlue
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            spacing: 6

            AutomixStripButton {
                objectName: "automixToggle"
                label: automixBar.active ? "AUTOMIX AN" : "AUTOMIX"
                checked: automixBar.active
                onClicked: if (automixBar.ctl) automixBar.ctl.enabled = !automixBar.ctl.enabled
            }

            Text {
                Layout.alignment: Qt.AlignVCenter
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                elide: Text.ElideRight
                color: automixBar.active ? libraryRoot.accentBlueLt : libraryRoot.textDim
                font.pixelSize: window.sp(9)
                text: {
                    var c = automixBar.ctl
                    if (!c) return ""
                    if (!c.enabled)
                        return "Plays the queue automatically with beat sync and phrase transitions"
                    var parts = [c.statusText]
                    if (c.nextTitle.length > 0)
                        parts.push("Next: " + c.nextTitle + (c.nextArtist.length > 0 ? " – " + c.nextArtist : ""))
                    if (c.state === "playing" && c.secondsToMix > 0)
                        parts.push("Mix in " + Math.ceil(c.secondsToMix) + " s")
                    if (c.planText.length > 0)
                        parts.push(c.planText)
                    return parts.join("  ·  ")
                }
            }

            Text {
                Layout.alignment: Qt.AlignVCenter
                text: "BARS"
                color: libraryRoot.textDim
                font.pixelSize: window.sp(8)
                font.letterSpacing: 0.8
            }
            Repeater {
                model: [8, 16, 32]
                AutomixStripButton {
                    required property int modelData
                    label: String(modelData)
                    checked: automixBar.ctl !== null && automixBar.ctl.transitionBars === modelData
                    onClicked: if (automixBar.ctl) automixBar.ctl.transitionBars = modelData
                }
            }

            AutomixStripButton {
                objectName: "automixMixNow"
                label: "▶ Mix now"
                enabled: automixBar.active && automixBar.ctl.state === "playing"
                onClicked: if (automixBar.ctl) automixBar.ctl.mixNow()
            }
            AutomixStripButton {
                objectName: "automixSkip"
                label: "⏭ Skip"
                enabled: automixBar.active && automixBar.ctl.nextTitle.length > 0 && !automixBar.mixing
                onClicked: if (automixBar.ctl) automixBar.ctl.skipNext()
            }
        }
    }

    // ── AIO quick-load bar (tap deck without swipe) ─────────────────────────
    component AioLoadBar: Rectangle {
        id: aioBar
        property bool fullTrackView: true
        readonly property string sourcePath: libraryRoot.aioLoadBarFilePath()
        readonly property string sourceTrackId: libraryRoot.activeTab === "files" ? "" : libraryRoot.activeTrackId
        readonly property bool usbEntry: libraryRoot.isExternalTrack(sourceTrackId)
        visible: libraryRoot.touchMode && fullTrackView
                 && (sourcePath.length > 0 || usbEntry)
        height: visible ? 52 : 0
        color: Design.UiTheme.panelInset
        clip: true

        Rectangle {
            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
            height: 1; color: libraryRoot.borderMain
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            spacing: 8

            Text {
                Layout.alignment: Qt.AlignVCenter
                text: "LOAD"
                color: libraryRoot.textDim
                font.pixelSize: window.sp(9)
                font.bold: true
                font.letterSpacing: 1.0
            }

            Rectangle {
                Layout.preferredWidth: 44
                Layout.preferredHeight: 44
                Layout.alignment: Qt.AlignVCenter
                radius: 0
                color: previewBtnMa.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.greenDim
                border.color: aioBar.sourcePath.length > 0
                              && typeof libraryPreview !== "undefined" && libraryPreview
                              && libraryPreview.playing
                              && libraryPreview.currentPath === aioBar.sourcePath
                              ? libraryRoot.accentKeyMatch : libraryRoot.borderSub
                border.width: 1
                Text {
                    anchors.centerIn: parent
                    text: "♪"
                    color: libraryRoot.accentKeyMatch
                    font.pixelSize: window.sp(14)
                    font.bold: true
                }
                MouseArea {
                    id: previewBtnMa
                    anchors.fill: parent
                    enabled: aioBar.sourcePath.length > 0
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: libraryRoot.togglePreview(aioBar.sourcePath)
                }
            }

            Repeater {
                model: libraryRoot.loadTargets
                Rectangle {
                    required property var modelData
                    Layout.preferredWidth: 48
                    Layout.preferredHeight: 44
                    Layout.alignment: Qt.AlignVCenter
                    radius: 0
                    color: deckLoadMa.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.blueDim
                    border.color: libraryRoot.borderMain
                    border.width: 1
                    Text {
                        anchors.centerIn: parent
                        text: (modelData.remote ? "SEND " : "LOAD ") + modelData.name
                        color: libraryRoot.accentBlueLt
                        font.pixelSize: window.sp(11)
                        font.bold: true
                    }
                    MouseArea {
                        id: deckLoadMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: libraryRoot.loadToTarget(modelData, aioBar.sourcePath,
                                                            aioBar.sourceTrackId)
                    }
                }
            }

            Text {
                Layout.alignment: Qt.AlignVCenter
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: {
                    var p = aioBar.sourcePath
                    if (!p) return aioBar.usbEntry ? "Check USB file" : ""
                    var parts = p.split("/")
                    return parts.length ? parts[parts.length - 1] : p
                }
                color: libraryRoot.textSecond
                font.pixelSize: window.sp(10)
                elide: Text.ElideMiddle
                horizontalAlignment: Text.AlignRight
            }
        }
    }

    // ── Preview transport (AIO + desktop) ─────────────────────────────────────
    component PreviewControlBar: Rectangle {
        id: previewBar
        readonly property var previewPlayer:
            typeof libraryPreview !== "undefined" ? libraryPreview : null
        visible: !libraryRoot.workspaceMode && previewPlayer && previewPlayer.playing
        height: visible ? (libraryRoot.touchMode ? 58 : 50) : 0
        color: Design.UiTheme.panelInset
        clip: true

        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 1
            color: libraryRoot.borderMain
        }

        function basename(path) {
            if (!path)
                return ""
            var parts = path.split("/")
            return parts.length ? parts[parts.length - 1] : path
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: libraryRoot.touchMode ? 10 : 8
            anchors.rightMargin: libraryRoot.touchMode ? 10 : 8
            spacing: libraryRoot.touchMode ? 10 : 8

            Rectangle {
                Layout.preferredWidth: libraryRoot.touchMode ? 44 : 36
                Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
                radius: 0
                color: stopMa.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                border.color: stopMa.containsMouse ? libraryRoot.accentRed : libraryRoot.borderMain
                border.width: 1

                Text {
                    anchors.centerIn: parent
                    text: "■"
                    color: libraryRoot.accentRed
                    font.pixelSize: window.sp(libraryRoot.touchMode ? 14 : 11)
                }
                MouseArea {
                    id: stopMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (previewBar.previewPlayer)
                            previewBar.previewPlayer.stop()
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Text {
                    Layout.fillWidth: true
                    text: previewBar.basename(previewBar.previewPlayer
                                               ? previewBar.previewPlayer.currentPath : "")
                    color: libraryRoot.textSecond
                    font.pixelSize: window.sp(9)
                    elide: Text.ElideMiddle
                    maximumLineCount: 1
                }

                Slider {
                    id: previewSeek
                    Layout.fillWidth: true
                    Layout.preferredHeight: libraryRoot.touchMode ? 28 : 22
                    from: 0
                    to: 1
                    live: true
                    value: previewBar.previewPlayer ? previewBar.previewPlayer.progress : 0

                    onPressedChanged: {
                        if (!pressed && previewBar.previewPlayer)
                            previewBar.previewPlayer.seekProgress(value)
                    }
                    onMoved: {
                        if (pressed && previewBar.previewPlayer)
                            previewBar.previewPlayer.seekProgress(value)
                    }

                    Connections {
                        target: previewBar.previewPlayer
                        enabled: previewBar.previewPlayer !== null
                        function onPositionChanged() {
                            if (!previewSeek.pressed && previewBar.previewPlayer)
                                previewSeek.value = previewBar.previewPlayer.progress
                        }
                        function onPlayingChanged() {
                            if (previewBar.previewPlayer && !previewBar.previewPlayer.playing)
                                previewSeek.value = 0
                        }
                    }
                }
            }

            Text {
                text: libraryRoot.formatPreviewTime(previewBar.previewPlayer
                                                      ? previewBar.previewPlayer.positionSec : 0)
                      + " / " + libraryRoot.formatPreviewTime(previewBar.previewPlayer
                                                               ? previewBar.previewPlayer.durationSec : 0)
                color: libraryRoot.textPrimary
                font.pixelSize: window.sp(libraryRoot.touchMode ? 11 : 10)
                font.family: Design.UiTheme.numericFontFamily
                Layout.preferredWidth: libraryRoot.touchMode ? 96 : 84
                horizontalAlignment: Text.AlignRight
            }
        }
    }

    component AioNavTile: Design.NavigationTile {
        id: aioTile
        required property int navIndex
        property int tileBadge: -1
        property color tileAccent: libraryRoot.accentBlueLt

        width: libraryRoot.aioNavPanelW
        height: width
        onActiveFocusChanged: if (activeFocus) categoryScroll.revealTile(navIndex)

        Rectangle {
            visible: aioTile.tileBadge > 0
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: Design.UiTheme.space1
            width: badgeLbl.implicitWidth + Design.UiTheme.space2
            height: Design.UiTheme.px(12)
            radius: Design.UiTheme.space1
            color: Design.UiTheme.surfaceRaised
            Text {
                id: badgeLbl
                anchors.centerIn: parent
                text: aioTile.tileBadge > 99 ? "99+" : String(aioTile.tileBadge)
                color: aioTile.tileAccent
                font.pixelSize: Design.UiTheme.px(8)
                font.weight: Font.DemiBold
                font.family: Design.UiTheme.numericFontFamily
            }
        }
    }

    // ── AIO split-browse picker (artists/albums/keys in library pane) ─────────
    component AioBrowsePicker: Rectangle {
        id: browsePicker
        property string categoryLabel: ""
        property var entries: []
        property string focusKey: ""

        color: libraryRoot.bgSidebar
        clip: true

        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 2
            color: "transparent"
            visible: false
            z: 2
        }

        Rectangle {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 1
            color: libraryRoot.borderMain
        }

        Text {
            id: browsePickerHdr
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: 8
            height: 22
            text: browsePicker.categoryLabel
            color: libraryRoot.textSecond
            font.pixelSize: window.sp(9)
            font.bold: true
            font.letterSpacing: 0.8
            verticalAlignment: Text.AlignVCenter
        }

        ListView {
            id: browsePickerList
            anchors.top: browsePickerHdr.bottom
            anchors.topMargin: 4
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.rightMargin: 1
            anchors.bottom: parent.bottom
            clip: true
            model: browsePicker.entries
            currentIndex: libraryRoot.aioBrowseFocusIndex
            highlightRangeMode: ListView.ApplyRange
            preferredHighlightBegin: 40
            preferredHighlightEnd: 120
            ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }

            delegate: Rectangle {
                id: browseRow
                required property var modelData
                required property int index
                readonly property string rowName: modelData.name || modelData.label || ""
                width: browsePickerList.width
                height: rowFocused ? 52 : 40
                color: rowFocused ? libraryRoot.bgRowActive : libraryRoot.bgBase

                readonly property bool rowFocused: libraryRoot.aioFocusZone === "picker"
                    && index === libraryRoot.aioBrowseFocusIndex

                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: rowFocused ? 3 : 0
                    color: Design.UiTheme.browserSelectionAccent
                }

                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 10
                    anchors.rightMargin: 6
                    spacing: rowFocused ? 2 : 0

                    Text {
                        width: parent.width
                        text: browseRow.rowName || "?"
                        color: rowFocused ? libraryRoot.textPrimary : libraryRoot.textSecond
                        font.pixelSize: window.sp(rowFocused ? 11 : 10)
                        font.bold: rowFocused
                        elide: Text.ElideRight
                        maximumLineCount: rowFocused ? 2 : 1
                    }
                    Text {
                        width: parent.width
                        visible: modelData.trackCount > 0
                        text: modelData.trackCount + (modelData.trackCount === 1 ? " track" : " tracks")
                        color: rowFocused ? libraryRoot.accentBlueLt : libraryRoot.textDim
                        font.pixelSize: window.sp(8)
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    id: rowMa
                    anchors.fill: parent
                    onClicked: libraryRoot.aioActivateBrowsePickerEntry(index)
                }
            }
        }
    }

    // ── Inline component: track row (shared between library + playlist) ────
    component UsbRecoveryLabel: Text {
        required property string detail
        objectName: "usbPathRecoveryLabel"
        visible: detail.length > 0
        text: qsTr("USB-Pfad rekonstruiert")
        color: Design.UiTheme.warning
        font.pixelSize: window.sp(10)
        elide: Text.ElideRight
        Accessible.name: text
        Accessible.description: detail
    }

    component TrackSwipeAction: Design.Button {
        id: action
        required property string glyph
        property color iconColor: labelColor
        height: parent.height - 2 * Design.UiTheme.space1
        anchors.verticalCenter: parent.verticalCenter
        variant: "outline"
        hoverEnabled: true
        focusPolicy: Qt.ClickFocus
        leftPadding: Design.UiTheme.space1
        rightPadding: leftPadding
        ToolTip.visible: hovered
        ToolTip.delay: 450
        ToolTip.text: Accessible.name

        contentItem: Item {
            Column {
                anchors.centerIn: parent
                width: parent.width
                spacing: Design.UiTheme.dividerWidth
                Design.UiIcon {
                    anchors.horizontalCenter: parent.horizontalCenter
                    kind: action.glyph
                    ink: action.enabled ? action.iconColor : libraryRoot.textMuted
                    width: Design.UiTheme.iconSmall
                    height: width
                }
                Text {
                    width: parent.width
                    text: action.text
                    color: action.labelColor
                    font.family: Design.UiTheme.uiFontFamily
                    font.pixelSize: Design.UiTheme.fontLabel
                    font.weight: Font.Medium
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                }
            }
        }
    }

    component TrackRow: Item {
        id: tr
        objectName: "libraryTrackRow"
        property int    rowIndex: 0
        property string rowTrackId: ""
        property string rowTitle: ""
        property string rowArtist: ""
        property string rowAlbum: ""
        property string rowGenre: ""
        property string rowComment: ""
        property real   rowDurationSec: 0
        property real   rowBpm: 0
        property string rowKey: ""
        property int    rowBitrateKbps: 0
        property bool   rowIsAnalyzed: false
        property string rowStatus: ""
        readonly property string statusText: rowLoadIssue ? rowLoadIssue : rowStatus === "missing" ? qsTr("Audio file not found")
            : rowStatus === "stale" ? qsTr("Analysis outdated · re-analyze track")
            : rowStatus === "current" ? qsTr("Analysis up to date")
            : rowStatus === "unanalyzed" ? qsTr("Not analyzed yet") : ""
        property string rowFilePath: ""
        property string rowArtworkUrl: ""
        property string rowLoadIssue: ""
        property string rowUsbPathRecovery: ""
        property string rowUsbExpectedPath: ""
        property string rowColor:   ""
        property int    rowRating:  0
        property bool   rowIsHistory: false
        property double rowPlayedAt: 0
        property int    rowPlayEventIndex: 0
        property int    rowTrackPlayCount: 0
        property real viewWidth: parent ? parent.width : 0
        property bool isPlaylistTrack: false
        property string playlistId: ""
        property string rowSourceTab: "library"
        property real swipeX: 0
        property bool swipeActive: false
        property bool swipeGestureDone: false
        property bool swipeLocked: false
        property bool scrollLocked: false
        property real swipeStartX: 0
        property real swipeRestX: 0
        property real swipeDetentX: 0
        property real swipeOverdrag: 0
        property bool pressedWhileOpen: false
        readonly property real swipeDetent: Design.UiTheme.px(24)
        readonly property real swipeLoadDistance: Design.UiTheme.px(56)
        readonly property bool canQuickLoad: !!rowFilePath || libraryRoot.isExternalTrack(rowTrackId)

        function displayColumn(key) {
            switch (key) {
            case "title": return rowTitle
            case "artist": return rowArtist
            case "album": return rowAlbum
            case "genre": return rowGenre
            case "durationSec": return rowDurationSec > 0 ? libraryRoot.formatPreviewTime(rowDurationSec) : ""
            case "bpm": return rowBpm > 0 ? rowBpm.toFixed(1) : ""
            case "key": return rowKey
            case "rating": return rowRating > 0 ? "★".repeat(Math.min(5, rowRating)) : ""
            case "bitrateKbps": return rowBitrateKbps > 0 ? rowBitrateKbps + " kbps" : ""
            case "playCount": return rowSourceTab === "usb" ? "" : String(rowTrackPlayCount)
            case "comment": return rowComment
            case "filePath": return rowFilePath
            default: return ""
            }
        }

        function updateSwipe(dx, dy) {
            if (scrollLocked) return false
            if (!swipeLocked) {
                if (Math.max(Math.abs(dx), Math.abs(dy)) < 8) return false
                if (Math.abs(dy) > Math.abs(dx)) {
                    scrollLocked = true
                    return false
                }
                if (Math.abs(dx) <= Math.abs(dy) * 1.25) return false
                swipeLocked = true
            }
            swipeActive = true
            const travel = swipeStartX + dx
            const direction = travel >= 0 ? 1 : -1
            const limit = direction > 0 ? deckActionW : miscActionW
            // Hold the row at the open menu before showing resisted overtravel.
            if (limit === 0 || Math.abs(travel) < limit)
                swipeDetentX = 0
            else if (Math.sign(swipeDetentX) !== direction)
                swipeDetentX = travel
            const overdrag = canQuickLoad && limit > 0
                ? Math.max(0, Math.abs(travel) - Math.max(limit, Math.abs(swipeDetentX)) - swipeDetent) : 0
            swipeOverdrag = direction * overdrag
            swipeX = direction * Math.min(Math.abs(travel),
                limit + Math.min(swipeDetent, overdrag * 0.45))
            return true
        }

        function settleSwipe() {
            const quickDeck = Math.abs(swipeOverdrag) >= swipeLoadDistance
                ? (libraryRoot.singleLoadEngine !== "" ? libraryRoot.singleLoadEngine
                                                       : (swipeOverdrag > 0 ? "B" : "A")) : ""
            swipeActive = false
            swipeLocked = false
            swipeOverdrag = 0
            if (quickDeck) {
                closeSwipe()
            } else if (deckActionW > 0 && swipeX >= deckActionW * 0.30) {
                swipeRestX = deckActionW
                swipeX = swipeRestX
            } else if (miscActionW > 0 && swipeX <= -miscActionW * 0.30) {
                swipeRestX = -miscActionW
                swipeX = swipeRestX
            } else {
                closeSwipe()
            }
            return quickDeck
        }

        Behavior on swipeX {
            enabled: !tr.swipeActive
            NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
        }

        readonly property bool touchMode: !libraryRoot.workspaceMode && window.allInOneMode
        readonly property bool largeTouchRow: touchMode && libraryRoot.trackViewMode === "normal"
        readonly property bool swipeOpen: swipeRestX !== 0
        readonly property int keyMatch: libraryRoot.keyMatchLevel(tr.rowKey)
        readonly property bool previewActive: typeof libraryPreview !== "undefined" && libraryPreview
                                              && libraryPreview.playing
                                              && libraryPreview.currentPath === tr.rowFilePath
        readonly property bool hasLocalSwipeActions: rowSourceTab !== "usb"
        readonly property int deckActionW: touchMode
            ? Math.max(Design.UiTheme.px(192), 4 * Design.UiTheme.touchTarget + 3 * Design.UiTheme.space1) : 0
        readonly property int miscActionW: touchMode
            ? Math.max(Design.UiTheme.px(hasLocalSwipeActions ? 174 : 96),
                       hasLocalSwipeActions ? 3 * Design.UiTheme.touchTarget + 2 * Design.UiTheme.space1
                                            : Design.UiTheme.touchTarget) : 0
        readonly property real slideX: tr.touchMode ? (-tr.deckActionW + tr.swipeX) : 0
        property string rowCoverUrl: ""

        function refreshCoverUrl() {
            if (tr.rowArtworkUrl) {
                tr.rowCoverUrl = tr.rowArtworkUrl
                return
            }
            loadEmbeddedCover()
        }

        function loadEmbeddedCover() {
            if (typeof libraryCover === "undefined" || !libraryCover || !tr.rowFilePath) {
                tr.rowCoverUrl = ""
                return
            }
            tr.rowCoverUrl = libraryCover.urlForPath(tr.rowFilePath, tr.rowTrackId)
            libraryCover.preload(tr.rowFilePath, tr.rowTrackId)
        }

        function closeSwipe() {
            tr.swipeActive = false
            tr.swipeLocked = false
            tr.scrollLocked = true
            tr.swipeRestX = 0
            tr.swipeDetentX = 0
            tr.swipeOverdrag = 0
            tr.swipeX = 0
            if (libraryRoot.openSwipeRowIndex === tr.rowIndex)
                libraryRoot.openSwipeRowIndex = -1
        }

        readonly property bool isCursorRow: libraryRoot.focusedPanel === "tracks"
                                           && (libraryRoot.activeTab !== "usb" || libraryRoot.usbFocusArea === "tracks")
                                           && libraryRoot.browserCursorActive
                                           && libraryRoot.browserCursorIndex === rowIndex
                                           && libraryRoot.aioCursorTracksActive
                                           && (isPlaylistTrack
                                               ? libraryRoot.activeTab === "playlist"
                                               : libraryRoot.activeTab === rowSourceTab)

        readonly property bool rowSelected: isCursorRow
        readonly property color artBgColor: "#263342"

        height: libraryRoot.trackRowHeight()
        width: viewWidth > 0 ? viewWidth : (parent ? parent.width : 0)
        clip: true

        Rectangle {
            anchors.fill: parent
            color: Design.UiTheme.panelInset
        }

        Connections {
            target: libraryRoot
            function onOpenSwipeRowIndexChanged() {
                if (libraryRoot.openSwipeRowIndex !== tr.rowIndex && (tr.swipeOpen || tr.swipeActive))
                    tr.closeSwipe()
            }
        }
        Connections {
            target: typeof libraryCover !== "undefined" ? libraryCover : null
            function onCoverReady(path, trackId, imageUrl) {
                if (path === tr.rowFilePath && tr.rowFilePath
                        && (!tr.rowArtworkUrl || tr.rowCoverUrl !== tr.rowArtworkUrl))
                    tr.rowCoverUrl = imageUrl
            }
        }
        Component.onCompleted: tr.refreshCoverUrl()
        onRowFilePathChanged: {
            tr.closeSwipe()
            tr.refreshCoverUrl()
        }
        onRowArtworkUrlChanged: tr.refreshCoverUrl()
        onRowTrackIdChanged: {
            tr.closeSwipe()
            tr.refreshCoverUrl()
        }
        onRowIndexChanged: if (tr.swipeOpen || tr.swipeActive) tr.closeSwipe()
        onTouchModeChanged: if (!touchMode) tr.closeSwipe()

        Row {
            id: slideRow
            height: parent.height
            x: tr.slideX

            Row {
                width: tr.deckActionW
                height: parent.height
                spacing: Design.UiTheme.space1
                visible: width > 0

                Repeater {
                    model: tr.swipeX > 0 ? libraryRoot.loadTargets : []
                    TrackSwipeAction {
                        required property int index
                        required property var modelData
                        width: (tr.deckActionW - (libraryRoot.loadTargets.length - 1) * Design.UiTheme.space1)
                               / libraryRoot.loadTargets.length
                        glyph: modelData.remote ? "sync" : "load"
                        text: qsTr("Deck %1").arg(modelData.name)
                        Accessible.name: modelData.remote ? qsTr("Send to linked Deck %1").arg(modelData.name)
                                                          : qsTr("Load on Deck %1").arg(modelData.name)
                        iconColor: Design.UiTheme.deckColor(modelData.name)
                        enabled: tr.canQuickLoad && (!modelData.remote || tr.hasLocalSwipeActions || (tr.rowTrackId || "").startsWith("link:"))
                        onClicked: libraryRoot.loadToTarget(modelData, tr.rowFilePath, tr.rowTrackId)
                    }
                }
            }

            Rectangle {
                id: trContent
                width: tr.viewWidth > 0 ? tr.viewWidth : tr.width
                height: parent.height
                color: tr.rowSelected ? libraryRoot.bgRowActive
                    : libraryRoot.workspaceMode && trMouse.containsMouse ? libraryRoot.bgRowHover
                    : tr.rowIndex % 2 ? libraryRoot.bgRowOdd : libraryRoot.bgRowEven
                opacity: trDragPayload.dragging ? 0.4 : 1.0

        Rectangle {
            anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
            width: tr.rowColor !== "" ? 3 : 2
            color: tr.rowSelected
                 ? (libraryRoot.workspaceMode ? Design.UiTheme.textSecondary : Design.UiTheme.browserSelectionAccent)
                 : tr.rowColor !== "" ? tr.rowColor
                 : libraryRoot.accentBlue
            visible: tr.rowSelected || tr.rowColor !== ""
        }
        
        // Drop zone indicators for playlist track reordering
        Rectangle {
            anchors.left: parent.left; anchors.right: parent.right
            anchors.top: parent.top
            height: 2; color: libraryRoot.accentGreen
            visible: tr.isPlaylistTrack && trDropArea.containsDrag && trDropArea.dropPosition === 0
        }
        
        Rectangle {
            anchors.left: parent.left; anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 2; color: libraryRoot.accentGreen
            visible: tr.isPlaylistTrack && trDropArea.containsDrag && trDropArea.dropPosition === 1
        }

        Loader {
            x: 16
            width: libraryRoot.tableViewportWidth(tr.viewWidth)
            height: parent.height
            active: libraryRoot.workspaceColumnTable
            z: 3
            clip: true
            sourceComponent: Item {
                Row {
                    x: -libraryRoot.columnOffset
                    Repeater {
                        model: libraryRoot.visibleColumns
                        delegate: Item {
                            id: trackCell
                            required property string modelData
                            width: libraryRoot.columnWidth(modelData)
                            height: tr.height

                            Loader {
                                anchors.centerIn: parent
                                active: trackCell.modelData === "artwork"
                                sourceComponent: Rectangle {
                                    width: 24
                                    height: 24
                                    clip: true
                                    radius: libraryRoot.workspaceMode ? Design.UiTheme.compactRadius : 0
                                    color: libraryRoot.workspaceMode ? Design.UiTheme.surfaceRaised : tr.artBgColor
                                    Text {
                                        anchors.centerIn: parent
                                        text: (tr.rowTitle || tr.rowArtist || "?").charAt(0).toUpperCase()
                                        color: libraryRoot.workspaceMode ? Design.UiTheme.textMuted : libraryRoot.textSecond
                                        visible: cellArtwork.status !== Image.Ready
                                        font.pixelSize: 10
                                    }
                                    Image {
                                        id: cellArtwork
                                        anchors.fill: parent
                                        source: tr.rowCoverUrl
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                        visible: status === Image.Ready
                                    }
                                }
                            }

                            Loader {
                                anchors.fill: parent
                                anchors.margins: 3
                                active: trackCell.modelData === "waveform"
                                    && trackCell.x + trackCell.width > libraryRoot.columnOffset
                                    && trackCell.x < libraryRoot.columnOffset + libraryRoot.tableViewportWidth(tr.viewWidth)
                                sourceComponent: TrackPreviewCell {
                                    trackPath: tr.rowFilePath
                                    trackId: tr.rowTrackId
                                    duration: tr.rowDurationSec
                                    analyzed: tr.rowIsAnalyzed
                                }
                            }

                            Rectangle {
                                // Camelot key chip: tinted in the wheel colour of the key.
                                readonly property bool keyChip: trackCell.modelData === "key"
                                    && !!libraryRoot.parseCamelotKey(tr.rowKey)
                                visible: keyChip
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.left: parent.left
                                anchors.leftMargin: 6
                                width: cellText.contentWidth + 12
                                height: Math.round(20 * libraryRoot.tableZoom)
                                radius: 4
                                color: Qt.alpha(Design.UiTheme.camelotColor(tr.rowKey), 0.16)
                                border.width: tr.keyMatch > 0 ? 1 : 0
                                border.color: Qt.alpha(Design.UiTheme.camelotColor(tr.rowKey), tr.keyMatch === 2 ? 0.9 : 0.5)
                            }
                            Text {
                                id: cellText
                                anchors.fill: parent
                                anchors.leftMargin: trackCell.modelData === "key" ? 12 : 6
                                anchors.rightMargin: 8
                                horizontalAlignment: libraryRoot.numericColumn(trackCell.modelData) ? Text.AlignRight : Text.AlignLeft
                                visible: trackCell.modelData !== "artwork" && trackCell.modelData !== "waveform"
                                text: tr.displayColumn(trackCell.modelData) || "—"
                                textFormat: Text.PlainText
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                                color: trackCell.modelData === "title" ? libraryRoot.textPrimary
                                    : trackCell.modelData === "key" ? (libraryRoot.parseCamelotKey(tr.rowKey)
                                        ? Design.UiTheme.camelotColor(tr.rowKey) : libraryRoot.keyMatchColor(tr.rowKey))
                                    : trackCell.modelData === "rating" ? Design.UiTheme.cue : libraryRoot.textSecond
                                font.pixelSize: libraryRoot.tableFont(12)
                                font.weight: trackCell.modelData === "title" || trackCell.modelData === "key" ? Font.Medium : Font.Normal
                                Component.onCompleted: {
                                    if (libraryRoot.numericColumn(trackCell.modelData))
                                        Design.UiTheme.applyNumericFontMetrics(cellText)
                                }
                            }
                        }
                    }
                }
            }
        }

        // ── Compact layout ────────────────────────────────────────────────────
        Row {
            visible: libraryRoot.trackViewMode === "compact" && !libraryRoot.workspaceColumnTable
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left; anchors.leftMargin: 6

            Item {
                width: libraryRoot.colStatus
                height: 26
                anchors.verticalCenter: parent.verticalCenter
                Rectangle {
                    anchors.centerIn: parent
                    width: 24; height: 24; radius: 0
                    color: tr.artBgColor; clip: true
                    Image {
                        id: trCoverCompact
                        anchors.fill: parent
                        source: tr.rowCoverUrl
                        onStatusChanged: if (status === Image.Error && tr.rowArtworkUrl && tr.rowCoverUrl === tr.rowArtworkUrl)
                                             tr.loadEmbeddedCover()
                        fillMode: Image.PreserveAspectCrop
                        visible: status === Image.Ready && tr.rowCoverUrl !== ""
                        asynchronous: true
                        cache: false
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: trCoverCompact.status !== Image.Ready || tr.rowCoverUrl === ""
                        text: (tr.rowTitle || tr.rowArtist || "?").charAt(0).toUpperCase()
                        color: Qt.rgba(1, 1, 1, 0.55)
                        font.pixelSize: window.sp(9); font.bold: true
                    }
                    StemCacheBadge {
                        anchors.right: parent.right; anchors.bottom: parent.bottom
                        filePath: tr.rowFilePath
                        z: 3
                    }
                }
            }
            RowLayout {
                width: libraryRoot.colTitle(tr.viewWidth)
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4
                Text {
                    Layout.fillWidth: true
                    text: tr.rowTitle || "—"
                    color: libraryRoot.textPrimary
                    font.pixelSize: window.sp(12)
                    elide: Text.ElideRight
                }
                UsbRecoveryLabel {
                    detail: tr.rowUsbPathRecovery
                    Layout.maximumWidth: parent.width * 0.55
                }
            }
            Text {
                width: libraryRoot.colArtist(tr.viewWidth)
                anchors.verticalCenter: parent.verticalCenter
                text: tr.rowIsHistory
                      ? ((tr.rowArtist || "—") + (tr.rowPlayedAt > 0 ? "  ·  " + libraryRoot.formatHistoryDate(tr.rowPlayedAt) : ""))
                      : (tr.rowArtist || "—")
                color: libraryRoot.textSecond
                font.pixelSize: window.sp(12)
                elide: Text.ElideRight
            }
            Text {
                width: libraryRoot.colTime
                anchors.verticalCenter: parent.verticalCenter
                text: tr.rowIsHistory && tr.rowPlayedAt > 0
                      ? libraryRoot.formatHistoryTime(tr.rowPlayedAt)
                      : tr.rowDurationSec > 0
                      ? libraryRoot.formatPreviewTime(tr.rowDurationSec)
                      : "—"
                color: tr.rowIsHistory ? libraryRoot.accentBlueLt
                    : (tr.rowDurationSec > 0 ? libraryRoot.textMeta : libraryRoot.textDim)
                font.pixelSize: window.sp(12); font.family: Design.UiTheme.numericFontFamily
                horizontalAlignment: Text.AlignHCenter
            }
            Text {
                width: libraryRoot.colBpm
                anchors.verticalCenter: parent.verticalCenter
                text: tr.rowBpm > 0 ? tr.rowBpm.toFixed(1) : "—"
                color: tr.rowBpm > 0 ? libraryRoot.textPrimary : libraryRoot.textDim
                font.pixelSize: window.sp(12); font.family: Design.UiTheme.numericFontFamily
                horizontalAlignment: Text.AlignHCenter
            }
            Text {
                width: libraryRoot.colKey
                anchors.verticalCenter: parent.verticalCenter
                text: tr.rowKey || "—"
                color: libraryRoot.keyMatchColor(tr.rowKey)
                font.pixelSize: window.sp(12); font.family: Design.UiTheme.numericFontFamily
                font.bold: tr.keyMatch === 2
                horizontalAlignment: Text.AlignHCenter
            }
            Text {
                width: libraryRoot.bitrateColumnWidth(tr.viewWidth)
                visible: width > 0
                anchors.verticalCenter: parent.verticalCenter
                text: tr.rowBitrateKbps > 0 ? tr.rowBitrateKbps.toString() : "—"
                color: tr.rowBitrateKbps > 0 ? libraryRoot.textSecond : libraryRoot.textDim
                font.pixelSize: window.sp(10); font.family: Design.UiTheme.numericFontFamily
                horizontalAlignment: Text.AlignHCenter
            }
            Row {
                visible: tr.rowRating > 0
                width: 44
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                Repeater {
                    model: 5
                    Rectangle {
                        width: 5; height: 5; radius: 0
                        anchors.verticalCenter: parent.verticalCenter
                        color: (index < tr.rowRating) ? Design.UiTheme.cue : Design.UiTheme.knobTrack
                    }
                }
            }
        }

        // ── Normal layout ─────────────────────────────────────────────────────
        Item {
            objectName: "libraryLargeTrackDetails"
            visible: libraryRoot.trackViewMode === "normal"
            anchors.fill: parent
            anchors.rightMargin: trTrailingActions.width > 0
                ? trTrailingActions.width + trTrailingActions.anchors.rightMargin : 0

            // Cover art
            Rectangle {
                id: trArtBox
                anchors.left: parent.left; anchors.leftMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                width: tr.touchMode ? 52 : 44
                height: tr.touchMode ? 52 : 44
                radius: 0
                color: tr.artBgColor
                clip: true

                Image {
                    id: trCoverImage
                    anchors.fill: parent
                    source: tr.rowCoverUrl
                    onStatusChanged: if (status === Image.Error && tr.rowArtworkUrl && tr.rowCoverUrl === tr.rowArtworkUrl)
                                         tr.loadEmbeddedCover()
                    fillMode: Image.PreserveAspectCrop
                    visible: status === Image.Ready && tr.rowCoverUrl !== ""
                    asynchronous: true
                    cache: false
                }

                Text {
                    anchors.centerIn: parent
                    visible: trCoverImage.status !== Image.Ready || tr.rowCoverUrl === ""
                    text: (tr.rowTitle || tr.rowArtist || "?").charAt(0).toUpperCase()
                    color: Qt.rgba(1, 1, 1, 0.60)
                    font.pixelSize: window.sp(tr.touchMode ? 19 : 17); font.bold: true
                }
                StemCacheBadge {
                    anchors.right: parent.right; anchors.bottom: parent.bottom
                    anchors.margins: 3
                    filePath: tr.rowFilePath
                    z: 3
                }
            }

            // Title + Artist column
            Column {
                anchors.left: trArtBox.right; anchors.leftMargin: 12
                anchors.right: tr.touchMode ? trTouchMeta.left : trInfoCol.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: tr.rowIsHistory ? 3 : 5

                RowLayout {
                    width: parent.width
                    spacing: 4
                    Text {
                        Layout.fillWidth: true
                        text: tr.rowTitle || "—"
                        color: libraryRoot.textPrimary
                        font.pixelSize: window.sp(tr.touchMode ? 15 : 13); font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                    UsbRecoveryLabel {
                        detail: tr.rowUsbPathRecovery
                        Layout.maximumWidth: parent.width * 0.55
                    }
                }
                Text {
                    width: parent.width
                    visible: tr.rowIsHistory
                    text: libraryRoot.formatHistoryStamp(tr.rowPlayedAt)
                    color: libraryRoot.accentBlueLt
                    font.pixelSize: window.sp(9)
                    elide: Text.ElideRight
                }
                Text {
                    width: parent.width
                    text: (tr.rowArtist || "—")
                          + (tr.rowAlbum ? "  ·  " + tr.rowAlbum : "")
                    color: libraryRoot.textSecond
                    font.pixelSize: window.sp(tr.largeTouchRow ? 12 : 11)
                    elide: Text.ElideRight
                }
                Row {
                    visible: tr.touchMode
                    spacing: 10
                    Text {
                        text: tr.rowBpm > 0 ? tr.rowBpm.toFixed(1) + " BPM" : "— BPM"
                        color: tr.rowBpm > 0 ? libraryRoot.textPrimary : libraryRoot.textDim
                        font.pixelSize: window.sp(10); font.family: Design.UiTheme.numericFontFamily
                    }
                    Text {
                        text: tr.rowKey || "—"
                        color: libraryRoot.keyMatchColor(tr.rowKey)
                        font.bold: tr.keyMatch === 2
                        font.pixelSize: window.sp(10); font.family: Design.UiTheme.numericFontFamily
                    }
                }
            }

            // Right meta (touch: duration only; desktop: full info column)
            Column {
                id: trTouchMeta
                visible: tr.touchMode
                width: Design.UiTheme.px(48)
                anchors.right: parent.right; anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4

                Text {
                    anchors.right: parent.right
                    text: tr.rowDurationSec > 0
                          ? (Math.floor(tr.rowDurationSec / 60) + ":" + ("0" + (tr.rowDurationSec % 60)).slice(-2))
                          : "—"
                    color: tr.rowDurationSec > 0 ? libraryRoot.textMeta : libraryRoot.textDim
                    font.pixelSize: window.sp(12); font.family: Design.UiTheme.numericFontFamily
                }
            }

            // Right info column (desktop)
            Column {
                id: trInfoCol
                visible: !tr.touchMode
                anchors.right: parent.right; anchors.rightMargin: 14
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6

                Text {
                    anchors.right: parent.right
                    text: tr.rowIsHistory && tr.rowPlayedAt > 0
                          ? libraryRoot.formatHistoryTime(tr.rowPlayedAt)
                          : tr.rowDurationSec > 0
                          ? (Math.floor(tr.rowDurationSec / 60) + ":" + ("0" + (tr.rowDurationSec % 60)).slice(-2))
                          : "—"
                    color: tr.rowIsHistory ? libraryRoot.accentBlueLt
                        : (tr.rowDurationSec > 0 ? libraryRoot.textMeta : libraryRoot.textDim)
                    font.pixelSize: window.sp(12); font.family: Design.UiTheme.numericFontFamily
                }

                Text {
                    anchors.right: parent.right
                    visible: tr.rowIsHistory && tr.rowTrackPlayCount > 0
                    text: "Play #" + tr.rowTrackPlayCount
                    color: libraryRoot.textMeta
                    font.pixelSize: window.sp(9)
                    font.family: Design.UiTheme.numericFontFamily
                }

                Row {
                    anchors.right: parent.right
                    spacing: 8

                    Text {
                        text: tr.rowBpm > 0 ? tr.rowBpm.toFixed(1) : "—"
                        color: tr.rowBpm > 0 ? libraryRoot.textPrimary : libraryRoot.textDim
                        font.pixelSize: window.sp(10); font.family: Design.UiTheme.numericFontFamily
                    }
                    Text {
                        text: tr.rowKey || "—"
                        color: libraryRoot.keyMatchColor(tr.rowKey)
                        font.bold: tr.keyMatch === 2
                        font.pixelSize: window.sp(10); font.family: Design.UiTheme.numericFontFamily
                    }
                }
                Row {
                    anchors.right: parent.right
                    spacing: 2
                    visible: tr.rowRating > 0
                    Repeater {
                        model: 5
                        Rectangle {
                            width: 6; height: 6; radius: 0
                            color: (index < tr.rowRating) ? Design.UiTheme.cue : Design.UiTheme.knobTrack
                        }
                    }
                }
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
            height: 1; color: libraryRoot.borderSub
            anchors.leftMargin: 6
        }

        Item {
            id: trDragPayload
            anchors.fill: parent
            property bool dragging: false
            Drag.active:           false
            Drag.dragType:         Drag.Automatic
            Drag.supportedActions: Qt.CopyAction | (tr.isPlaylistTrack ? Qt.MoveAction : Qt.IgnoredAction)
            Drag.keys: tr.isPlaylistTrack
                ? ["playlist-track-reorder", "text/uri-list", "application/x-brockdj-track-id"]
                : ["text/uri-list", "application/x-brockdj-track-id"]
            Drag.hotSpot.x: tr.width / 2
            Drag.hotSpot.y: tr.height / 2
            Drag.mimeData: {
                const data = {
                    "application/x-brockdj-track-path": tr.rowFilePath,
                    "application/x-brockdj-track-id": tr.rowTrackId,
                    "text/uri-list": "file://" + tr.rowFilePath,
                    "text/plain": tr.rowFilePath
                }
                if (tr.isPlaylistTrack) {
                    data["playlist-track-reorder"] = "1"
                    data["playlist-track-id"] = tr.rowTrackId
                    data["playlist-id"] = tr.playlistId
                    data["playlist-track-index"] = String(tr.rowIndex)
                }
                return data
            }
        }

        DropArea {
            id: trDropArea
            anchors.fill: parent
            keys: ["playlist-track-reorder"]
            enabled: tr.isPlaylistTrack && !tr.touchMode
            property int dropPosition: 0

            onEntered: (drag) => {
                if (tr.isPlaylistTrack) {
                    var dragIndex = parseInt(drag.getDataAsString("playlist-track-index") || "-1")
                    if (dragIndex >= 0 && dragIndex !== tr.rowIndex)
                        trDropArea.dropPosition = drag.y < height / 2 ? 0 : 1
                }
            }

            onDropped: {
                if (tr.isPlaylistTrack && libraryDb) {
                    var dragIndex = parseInt(drop.getDataAsString("playlist-track-index") || "-1")
                    var dragTrackId = drop.getDataAsString("playlist-track-id")
                    var playlistId = tr.playlistId

                    if (dragIndex >= 0 && dragIndex !== tr.rowIndex && dragTrackId && playlistId
                            && dragTrackId !== tr.rowTrackId && drop.getDataAsString("playlist-id") === playlistId) {
                        var newPosition = trDropArea.dropPosition === 0 ? tr.rowIndex : tr.rowIndex + 1
                        libraryDb.setPlaylistTrackPosition(playlistId, dragTrackId, newPosition)
                        libraryRoot.loadPlaylistTracks()
                    }
                }
            }
        }

        Design.StatusDot {
            id: trackStatusDot
            objectName: "libraryTrackStatusDot"
            x: libraryRoot.workspaceColumnTable ? 5 : 3
            anchors.verticalCenter: parent.verticalCenter
            z: 5
            visible: tr.statusText.length > 0
            ink: tr.rowStatus === "missing" ? Design.UiTheme.error
                : tr.rowStatus === "stale" ? Design.UiTheme.warning
                : tr.rowStatus === "current" ? Design.UiTheme.green : Design.UiTheme.textMuted
            description: tr.statusText
            HoverHandler { id: statusHover; margin: 3 }
            ToolTip.visible: statusHover.hovered
            ToolTip.delay: 300
            ToolTip.text: tr.statusText
        }

        MouseArea {
            id: trMouse
            anchors.fill: parent
            ToolTip.visible: (containsMouse || (pressed && tr.rowUsbPathRecovery.length > 0))
                             && !tr.swipeActive && !tr.scrollLocked && ToolTip.text.length > 0
            ToolTip.delay: tr.rowUsbPathRecovery.length > 0 ? 350 : 0
            ToolTip.text: tr.rowLoadIssue || tr.rowUsbPathRecovery
            hoverEnabled: !tr.touchMode
            preventStealing: tr.swipeLocked || playlistDragArmed
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: tr.touchMode
                         ? (tr.swipeActive ? Qt.ClosedHandCursor : Qt.OpenHandCursor)
                         : (trDragPayload.dragging ? Qt.DragMoveCursor : Qt.PointingHandCursor)
            property real pressX: 0
            property real pressY: 0
            property bool rightDragging: false
            property bool playlistDragArmed: false

            onPressed: (mouse) => {
                playlistDragArmed = false
                if (libraryRoot.openSwipeRowIndex !== tr.rowIndex)
                    libraryRoot.closeAllSwipes()
                if (tr.swipeOpen && !tr.touchMode)
                    tr.closeSwipe()
                tr.swipeGestureDone = false
                tr.swipeLocked = false
                tr.scrollLocked = false
                tr.swipeStartX = tr.swipeRestX
                tr.swipeDetentX = tr.swipeRestX
                tr.pressedWhileOpen = tr.swipeOpen

                libraryRoot.setActiveTrackFromRow(
                    tr.rowIndex,
                    tr.rowTrackId,
                    tr.rowFilePath,
                    tr.isPlaylistTrack ? "playlist" : tr.rowSourceTab)
                libraryRoot.focusedPanel = "tracks"
                libraryRoot.forceActiveFocus()

                var point = mapToItem(tr, mouse.x, mouse.y)
                pressX = point.x
                pressY = point.y
                if (mouse.button === Qt.RightButton) {
                    rightDragging = false
                    trDragPayload.dragging = false
                } else if (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.ControlModifier)) {
                    libraryRoot.ctxTrackId  = tr.rowTrackId
                    libraryRoot.ctxFilePath = tr.rowFilePath
                    libraryRoot.ctxTitle    = tr.rowTitle
                    libraryRoot.ctxTrackAnalyzed = tr.rowIsAnalyzed
                    libraryRoot.ctxUsbNeedsRepair = !!(tr.rowLoadIssue || tr.rowUsbPathRecovery)
                    libraryRoot.ctxUsbExpectedPath = tr.rowUsbExpectedPath
                    libraryRoot.ctxUsbIssue = tr.rowLoadIssue || tr.rowUsbPathRecovery
                    libraryRoot._popupMenuAt(libraryRoot.workspaceMode ? workspaceTrackMenu : trackContextMenu)
                } else {
                    trDragPayload.dragging = false
                }
            }
            onPressAndHold: (mouse) => {
                if (tr.touchMode && mouse.button === Qt.LeftButton && tr.rowTrackId
                        && !libraryRoot.isExternalTrack(tr.rowTrackId) && !tr.swipeActive && !tr.scrollLocked)
                    playlistDragArmed = true
            }
            onPositionChanged: (mouse) => {
                if (!pressed) return
                var point = mapToItem(tr, mouse.x, mouse.y)
                var dx = point.x - pressX
                var dy = point.y - pressY
                var moved = Math.abs(dx) + Math.abs(dy) >= 8

                // AIO: horizontal swipe reveals deck/misc actions; yield to vertical scroll.
                const swipeInput = tr.touchMode && (pressedButtons & Qt.LeftButton) && !playlistDragArmed
                if (swipeInput && !trDragPayload.dragging) {
                    if (tr.updateSwipe(dx, dy)) {
                        libraryRoot.openSwipeRowIndex = tr.rowIndex
                        mouse.accepted = true
                    }
                    return
                }

                if (!swipeInput && !trDragPayload.dragging && moved && !tr.swipeActive) {
                    trDragPayload.dragging = true
                    if (mouse.buttons & Qt.RightButton) rightDragging = true
                    trDragPayload.Drag.active = true
                }
            }
            onReleased: (mouse) => {
                playlistDragArmed = false
                if (tr.swipeActive) {
                    const quickDeck = tr.settleSwipe()
                    tr.swipeGestureDone = true
                    trDragPayload.Drag.active = false
                    trDragPayload.dragging = false
                    rightDragging = false
                    mouse.accepted = true
                    if (quickDeck)
                        libraryRoot.loadTrackToDeck(quickDeck, tr.rowFilePath, tr.rowTrackId)
                    return
                }
                if (trDragPayload.dragging) {
                    trDragPayload.Drag.drop()
                } else if (mouse.button === Qt.RightButton && !rightDragging) {
                    libraryRoot.ctxTrackId  = tr.rowTrackId
                    libraryRoot.ctxFilePath = tr.rowFilePath
                    libraryRoot.ctxTitle    = tr.rowTitle
                    libraryRoot.ctxTrackAnalyzed = tr.rowIsAnalyzed
                    libraryRoot.ctxUsbNeedsRepair = !!(tr.rowLoadIssue || tr.rowUsbPathRecovery)
                    libraryRoot.ctxUsbExpectedPath = tr.rowUsbExpectedPath
                    libraryRoot.ctxUsbIssue = tr.rowLoadIssue || tr.rowUsbPathRecovery
                    libraryRoot._popupMenuAt(libraryRoot.workspaceMode ? workspaceTrackMenu : trackContextMenu)
                }
                trDragPayload.Drag.active = false
                trDragPayload.dragging = false
                rightDragging = false
            }
            onCanceled: {
                playlistDragArmed = false
                tr.closeSwipe()
                trDragPayload.Drag.active = false
                trDragPayload.dragging = false
                rightDragging = false
            }
            onClicked: (mouse) => {
                if (tr.swipeGestureDone) {
                    tr.swipeGestureDone = false
                    mouse.accepted = true
                    return
                }
                if (mouse.button === Qt.LeftButton && !(mouse.modifiers & Qt.ControlModifier)) {
                    if (tr.touchMode && tr.pressedWhileOpen) {
                        tr.closeSwipe()
                        mouse.accepted = true
                        return
                    }
                    libraryRoot.focusedPanel = "tracks"
                    libraryRoot.forceActiveFocus()
                }
            }
            onDoubleClicked: (mouse) => {
                if (mouse.button === Qt.LeftButton && !tr.swipeGestureDone
                        && !tr.scrollLocked && !tr.pressedWhileOpen) {
                    if (libraryRoot.workspaceMode)
                        libraryRoot.loadWorkspaceTrack(tr.rowFilePath, tr.rowTrackId)
                    else
                        libraryRoot.loadTrackToDeck("A", tr.rowFilePath, tr.rowTrackId)
                    mouse.accepted = true
                }
            }
        }

            Row {
                id: trTrailingActions
                objectName: "libraryTrackTrailingActions"
                readonly property bool showPreview: !!tr.rowFilePath && !libraryRoot.workspaceColumnTable
                    && tr.viewWidth >= (tr.largeTouchRow ? 440 : 520)
                readonly property bool showQueue: !!tr.rowFilePath && !!tr.rowTrackId && !libraryRoot.workspaceMode
                    && tr.rowSourceTab !== "usb" && tr.viewWidth >= (tr.largeTouchRow ? 320 : 520)
                readonly property real previewWidth: tr.largeTouchRow
                    ? Math.max(100, Math.min(196, Math.round(tr.viewWidth * 0.19)))
                    : libraryRoot.widePreview ? 116 : 68
                readonly property real queueWidth: tr.largeTouchRow ? Design.UiTheme.touchTarget : 28
                width: (showPreview ? previewWidth : 0) + (showQueue ? queueWidth : 0)
                    + (showPreview && showQueue ? spacing : 0)
                anchors.right: parent.right
                anchors.rightMargin: tr.largeTouchRow && width > 0 ? 10 : 0
                anchors.verticalCenter: parent.verticalCenter
                spacing: tr.largeTouchRow ? 8 : 3
                z: 4
                visible: width > 0 && tr.swipeX === 0

                TrackPreviewCell {
                    visible: trTrailingActions.showPreview
                    width: trTrailingActions.previewWidth
                    height: Math.min(tr.largeTouchRow ? trTrailingActions.queueWidth
                                      : libraryRoot.widePreview ? 34 : 24, tr.height - 4)
                    anchors.verticalCenter: parent.verticalCenter
                    largeTouchPreview: tr.largeTouchRow
                    trackPath: tr.rowFilePath
                    trackId: tr.rowTrackId
                    duration: tr.rowDurationSec
                    analyzed: tr.rowIsAnalyzed
                }

                Design.IconButton {
                    visible: trTrailingActions.showQueue
                    width: trTrailingActions.queueWidth
                    height: Math.min(tr.largeTouchRow ? width : 24, tr.height - 4)
                    anchors.verticalCenter: parent.verticalCenter
                    density: tr.largeTouchRow ? "standard" : "compact"
                    glyph: "plus"
                    variant: "outline"
                    Accessible.name: qsTr("Add to queue")
                    ToolTip.visible: hovered
                    ToolTip.text: Accessible.name
                    onClicked: {
                        if (libraryDb)
                            libraryDb.enqueueTrack(tr.rowTrackId)
                        libraryRoot.loadQueue()
                    }
                }
            }

            } // trContent

            Loader {
                width: tr.miscActionW
                height: parent.height
                visible: width > 0
                active: tr.swipeX < 0

                sourceComponent: Row {
                    spacing: Design.UiTheme.space1

                    TrackSwipeAction {
                        width: parent.width
                        visible: !tr.hasLocalSwipeActions
                        enabled: tr.canQuickLoad
                        glyph: "load"
                        iconColor: Design.UiTheme.deckA
                        text: qsTr("Deck 1")
                        Accessible.name: qsTr("Load on Deck 1")
                        onClicked: libraryRoot.loadTrackToDeck("A", tr.rowFilePath, tr.rowTrackId)
                    }

                    TrackSwipeAction {
                        objectName: "trackSwipeFavorite"
                        width: (tr.miscActionW - 2 * Design.UiTheme.space1) / 3
                        visible: tr.hasLocalSwipeActions
                        enabled: !!libraryDb && !!tr.rowTrackId
                        glyph: "heart"
                        iconColor: Design.UiTheme.cue
                        text: qsTr("Favorite")
                        Accessible.name: qsTr("Toggle favorite")
                        onClicked: {
                            if (libraryDb.isFavorite(tr.rowTrackId))
                                libraryDb.removeFromFavorites(tr.rowTrackId)
                            else
                                libraryDb.addToFavorites(tr.rowTrackId)
                            libraryRoot.loadFavorites()
                            tr.closeSwipe()
                        }
                    }

                    TrackSwipeAction {
                        objectName: "trackSwipeCrate"
                        width: (tr.miscActionW - 2 * Design.UiTheme.space1) / 3
                        visible: tr.hasLocalSwipeActions
                        enabled: !!libraryDb && !!tr.rowTrackId
                        glyph: "crate"
                        iconColor: libraryRoot.accentGreen
                        text: qsTr("Crate")
                        Accessible.name: qsTr("Add to Prepare Crate")
                        onClicked: {
                            libraryDb.addToPrepareCrate(tr.rowTrackId)
                            libraryRoot.loadCrate()
                            tr.closeSwipe()
                        }
                    }

                    TrackSwipeAction {
                        objectName: "trackSwipeQueue"
                        width: (tr.miscActionW - 2 * Design.UiTheme.space1) / 3
                        visible: tr.hasLocalSwipeActions
                        enabled: !!libraryDb && !!tr.rowTrackId
                        glyph: "queue"
                        iconColor: libraryRoot.accentBlueLt
                        text: qsTr("Queue")
                        Accessible.name: qsTr("Add to play queue")
                        onClicked: {
                            libraryDb.enqueueTrack(tr.rowTrackId)
                            libraryRoot.loadQueue()
                            tr.closeSwipe()
                        }
                    }
                }
            }
        } // slideRow

        Loader {
            id: quickLoadHint
            objectName: "trackSwipeQuickLoadHint"
            readonly property bool towardDeckTwo: tr.swipeOverdrag > 0
            readonly property string shown: libraryRoot.singleLoadLetter !== "" ? libraryRoot.singleLoadLetter
                : libraryRoot.shownLetters[towardDeckTwo ? 1 : 0]
            readonly property bool armed: Math.abs(tr.swipeOverdrag) >= tr.swipeLoadDistance
            readonly property color accent: Design.UiTheme.deckColor(shown)
            active: tr.swipeActive && tr.swipeOverdrag !== 0
            width: active ? Math.min(tr.width, Math.abs(tr.swipeX)) : 0
            height: tr.height
            x: towardDeckTwo ? 0 : tr.width - width
            z: 6

            sourceComponent: Rectangle {
                color: quickLoadHint.armed ? Design.UiTheme.deckTint(quickLoadHint.shown)
                                          : Design.UiTheme.surfaceRaised
                border.color: quickLoadHint.armed ? quickLoadHint.accent : Design.UiTheme.borderSubtle
                Column {
                    anchors.centerIn: parent
                    width: parent.width - 2 * Design.UiTheme.space2
                    spacing: Design.UiTheme.dividerWidth
                    Text {
                        width: parent.width
                        text: qsTr("Deck %1").arg(quickLoadHint.shown)
                        color: quickLoadHint.accent
                        font.family: Design.UiTheme.uiFontFamily
                        font.pixelSize: Design.UiTheme.fontBody
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        text: quickLoadHint.armed ? qsTr("Release to load") : qsTr("Keep swiping to load")
                        color: Design.UiTheme.textPrimary
                        font.family: Design.UiTheme.uiFontFamily
                        font.pixelSize: Design.UiTheme.fontLabel
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                    }
                }
            }
        }

    } // TrackRow

    // ── Inline component: sidebar nav button ──────────────────────────────
    component NavButton: Rectangle {
        id: navBtn
        required property string tabKey
        required property string btnIcon
        required property string btnLabel
        property string vectorIcon: ""
        property bool selected: libraryRoot.activeTab === tabKey
        property int badgeCount: -1
        property var customAction: null
        property var onContextMenu: null
         property int cursorIndex: -1

         readonly property bool isCursor: libraryRoot.focusedPanel === "sidebar"
                              && libraryRoot.sidebarCursorActive
                              && libraryRoot.sidebarCursorIndex === cursorIndex

        width: parent ? parent.width : 0; height: libraryRoot.workspaceMode ? 30 : 44
        color: isCursor || (libraryRoot.workspaceMode && selected) ? libraryRoot.sidebarSel
            : libraryRoot.workspaceMode && navMa.containsMouse ? libraryRoot.bgRowHover : "transparent"
        Behavior on color { ColorAnimation { duration: 120 } }

        Rectangle {
            anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
            width: 2; color: Design.UiTheme.browserSelectionAccent
            visible: navBtn.isCursor
        }

        Row {
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left; anchors.leftMargin: 14
            spacing: 10

            Rectangle {
                width: 22; height: 24; radius: 0
                color: "transparent"
                anchors.verticalCenter: parent.verticalCenter

                Text {
                    visible: !navBtn.vectorIcon
                    anchors.centerIn: parent
                    text: navBtn.btnIcon
                    color: libraryRoot.activeTab === navBtn.tabKey
                           ? libraryRoot.accentBlueLt : libraryRoot.textSecond
                    font.pixelSize: window.sp(11)
                }
                Design.UiIcon {
                    anchors.centerIn: parent
                    visible: !!navBtn.vectorIcon
                    kind: navBtn.vectorIcon
                    width: 16; height: width
                    ink: navBtn.selected ? (libraryRoot.workspaceMode ? Design.UiTheme.textPrimary : libraryRoot.accentBlueLt) : libraryRoot.textSecond
                }
            }

            Text {
                text: navBtn.btnLabel
                color: navBtn.selected
                       ? libraryRoot.textPrimary : libraryRoot.textNav
                textFormat: Text.PlainText
                width: Math.max(0, navBtn.width - 56 - (navBtn.badgeCount > 0 ? navBadgeRect.width : 0))
                elide: Text.ElideRight
                font.pixelSize: window.sp(12)
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        Rectangle {
            id: navBadgeRect
            visible: navBtn.badgeCount > 0
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: parent.right; anchors.rightMargin: 10
            width: Math.max(24, navBadgeLabel.implicitWidth + 10); height: 20; radius: 0
            color: "transparent"

            Text {
                id: navBadgeLabel
                anchors.centerIn: parent
                text: navBtn.badgeCount > 0 ? navBtn.badgeCount : ""
                color: libraryRoot.activeTab === navBtn.tabKey
                       ? (libraryRoot.workspaceMode ? Design.UiTheme.textSecondary : libraryRoot.accentBlueLt)
                       : (libraryRoot.workspaceMode ? Design.UiTheme.textMuted : libraryRoot.textDim)
                font.pixelSize: window.sp(10)
            }
        }

        MouseArea {
            id: navMa; anchors.fill: parent; hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: Qt.PointingHandCursor
            property real pressX: 0
            property real pressY: 0
            onPressed: (mouse) => { pressX = mouse.x; pressY = mouse.y }
            onClicked: (mouse) => {
                if (mouse.button === Qt.RightButton) {
                    if (navBtn.onContextMenu) navBtn.onContextMenu(mouse)
                    return
                }
                libraryRoot.activeTab = navBtn.tabKey
                if (navBtn.customAction) navBtn.customAction()
                libraryRoot.sidebarCursorIndex = navBtn.cursorIndex
                libraryRoot.sidebarCursorActive = true
                libraryRoot.focusedPanel = "sidebar"
                libraryRoot.forceActiveFocus()
            }
        }
    }

    // ── Inline component: sort pill button (normal view sort bar) ────────────
    component SortPill: Design.Button {
        id: pill
        required property string label
        required property bool   isActive
        required property bool   ascending
        signal tapped()

        density: "compact"
        variant: "segment"
        emphasized: isActive
        showActiveMarker: false
        touchTarget: false
        height: libraryRoot.touchMode ? 36 : implicitHeight
        labelSize: Design.UiTheme.fontBody
        text: label
        contentItem: Row {
            spacing: Design.UiTheme.space2
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: pill.label
                font.family: Design.UiTheme.uiFontFamily
                font.pixelSize: pill.labelSize
                font.weight: pill.isActive ? Font.DemiBold : Font.Medium
                color: pill.labelColor
            }
            Design.UiIcon {
                anchors.verticalCenter: parent.verticalCenter
                visible: pill.isActive
                kind: "chevronDown"
                rotation: pill.ascending ? 180 : 0
                width: Design.UiTheme.iconSmall
                height: width
                ink: pill.labelColor
            }
        }
        Accessible.name: isActive ? (ascending ? qsTr("%1, ascending").arg(label)
                                              : qsTr("%1, descending").arg(label)) : label
        onClicked: tapped()

    }

    function saveWorkspacePanelSetting(key, value) {
        if (typeof settingsManager !== "undefined" && settingsManager)
            settingsManager.setUiState(key, String(value))
    }

    component WorkspaceResizeHandle: MouseArea {
        id: resizeHandle
        required property bool inspector
        property bool drives: false
        property real startX
        property real startWidth
        width: 7
        z: 12
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: inspector ? parent.left : undefined
        anchors.right: inspector ? undefined : parent.right
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.SplitHCursor
        Accessible.name: drives ? qsTr("Drives width") : inspector ? qsTr("Track details width") : qsTr("Source tree width")

        onPressed: mouse => {
            startX = mapToItem(libraryRoot, mouse.x, mouse.y).x
            startWidth = parent.width
        }
        onPositionChanged: mouse => {
            if (!pressed)
                return
            const delta = mapToItem(libraryRoot, mouse.x, mouse.y).x - startX
            if (drives)
                libraryRoot.drivesWidth = Math.round(Math.max(204, Math.min(libraryRoot.drivesLimit, startWidth + delta)))
            else if (inspector)
                libraryRoot.workspaceInspectorWidth = Math.round(Math.max(168,
                    Math.min(libraryRoot.workspaceInspectorLimit, startWidth - delta)))
            else
                libraryRoot.workspaceTreeWidth = Math.round(Math.max(154,
                    Math.min(libraryRoot.workspaceTreeLimit, startWidth + delta)))
        }
        onReleased: saveWidth()
        onCanceled: saveWidth()

        function saveWidth() {
            if (drives)
                libraryRoot.saveWorkspacePanelSetting("libraryDrivesWidth", libraryRoot.drivesWidth)
            else if (inspector)
                libraryRoot.saveWorkspacePanelSetting("libraryInspectorWidth", libraryRoot.workspaceInspectorWidth)
            else
                libraryRoot.saveWorkspacePanelSetting("libraryTreeWidth", libraryRoot.workspaceTreeWidth)
        }

        Rectangle {
            anchors.centerIn: parent
            width: 2
            height: parent.height
            visible: resizeHandle.containsMouse || resizeHandle.pressed
            color: libraryRoot.accentBlue
        }
    }

    // ── Layout ─────────────────────────────────────────────────────────────
    RowLayout {
        anchors.fill: parent
        spacing: 0

        Design.LibrarySourceRail {
            id: sourceRail
            visible: libraryRoot.workspaceMode
            browser: libraryRoot
        }

        Rectangle {
            objectName: "workspaceDrives"
            visible: libraryRoot.workspaceMode && libraryRoot.drivesOpen
            Layout.preferredWidth: Math.min(libraryRoot.drivesWidth, libraryRoot.drivesLimit)
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            WorkspaceResizeHandle { objectName: "drivesResize"; inspector: false; drives: true }
            Layout.fillHeight: true
            color: Design.UiTheme.navigationSurface
            Rectangle {
                anchors.right: parent.right
                width: 1
                height: parent.height
                color: libraryRoot.borderSub
            }
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 8
                spacing: 4
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Drives") + "  ·  " + libraryRoot.workspaceUsbDevices.length
                        font.weight: Font.DemiBold
                        font.pixelSize: 13
                        color: libraryRoot.textPrimary
                    }
                    Design.IconButton {
                        glyph: "sync"
                        variant: "ghost"
                        density: "compact"
                        Accessible.name: qsTr("Refresh drives")
                        ToolTip.visible: hovered
                        ToolTip.text: Accessible.name
                        onClicked: deviceLibraryManager.rescanNow()
                    }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    model: libraryRoot.workspaceUsbDevices
                    ScrollBar.vertical: Design.UiScrollBar {}
                    Text {
                        visible: parent.count === 0
                        width: parent.width
                        text: qsTr("No USB drive connected")
                        color: libraryRoot.textSecond
                        font.pixelSize: 12
                        wrapMode: Text.WordWrap
                    }
                    delegate: ColumnLayout {
                        id: driveRow
                        required property var modelData
                        readonly property var drive: modelData
                        readonly property bool active: libraryRoot.workspacePhysicalSourceId === drive.id
                        readonly property bool expanded: libraryRoot.openDrives[drive.id] ?? active
                        property var folders: ({})
                        readonly property var playlists: expanded && drive.libraryAvailable
                            ? deviceLibraryManager.playlistsForDevice(drive.id) : []
                        readonly property bool blank: drive.ready && drive.libraryType === "genericUsb"
                        readonly property bool writable: drive.ready && !drive.volumeReadOnly
                            && !drive.operationPending && !drive.scanning && !drive.recoveryRequired
                        width: ListView.view.width - 6
                        spacing: 4
                        ItemDelegate {
                            objectName: "driveRow_" + driveRow.drive.libraryType
                            Layout.fillWidth: true
                            implicitHeight: 48
                            padding: 6
                            Accessible.name: driveRow.drive.name + " " + formatLabel.text
                            ToolTip.visible: hovered && !!driveRow.drive.mountPath
                            ToolTip.text: driveRow.drive.mountPath || ""
                            onClicked: {
                                const state = Object.assign({}, libraryRoot.openDrives)
                                state[driveRow.drive.id] = !driveRow.expanded
                                libraryRoot.openDrives = state
                            }
                            background: Rectangle {
                                radius: Design.UiTheme.controlRadius
                                color: libraryRoot.workspacePhysicalSourceId === driveRow.drive.id
                                    ? Design.UiTheme.blueDim : parent.hovered || parent.down
                                    ? Design.UiTheme.panelRaised : "transparent"
                                border.width: parent.visualFocus ? 1 : 0
                                border.color: Design.UiTheme.focus
                            }
                            contentItem: RowLayout {
                                spacing: 5
                                Design.UiIcon {
                                    kind: driveRow.expanded ? "chevronDown" : "chevronRight"
                                    implicitWidth: 18
                                }
                                ColumnLayout {
                                    spacing: 2
                                    Text {
                                        Layout.fillWidth: true
                                        text: driveRow.drive.name
                                        textFormat: Text.PlainText
                                        color: libraryRoot.textPrimary
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideMiddle
                                    }
                                    Text {
                                        id: formatLabel
                                        Layout.fillWidth: true
                                        text: !driveRow.drive.ready ? qsTr("Not mounted")
                                            : driveRow.drive.libraryType === "brockLink" ? qsTr("BROCKDJ Link player")
                                            : driveRow.drive.libraryType === "engineDj" ? "Engine DJ"
                                            : driveRow.drive.hasEngine ? "rekordbox + Engine DJ"
                                            : driveRow.drive.libraryType === "rekordboxDeviceLibraryPlus" ? "rekordbox · OneLibrary"
                                            : driveRow.drive.libraryType === "rekordboxLegacy" ? "rekordbox · Legacy"
                                            : qsTr("USB · %1").arg(driveRow.drive.fileSystemType || "")
                                        color: libraryRoot.textSecond
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                        }
                        ColumnLayout {
                            visible: driveRow.expanded
                            Layout.fillWidth: true
                            Layout.leftMargin: 8
                            spacing: 4
                            Text {
                                Layout.fillWidth: true
                                text: driveRow.drive.libraryAvailable && !driveRow.drive.operationPending
                                    ? (driveRow.drive.trackCount === 1 ? qsTr("1 Track") : qsTr("%1 Tracks").arg(driveRow.drive.trackCount))
                                        + "  ·  " + (driveRow.drive.playlistCount === 1 ? qsTr("1 Playlist")
                                            : qsTr("%1 Playlists").arg(driveRow.drive.playlistCount))
                                    : driveRow.drive.status || ""
                                textFormat: Text.PlainText
                                color: libraryRoot.textSecond
                                wrapMode: Text.Wrap
                                font.pixelSize: 11
                            }
                            Design.Button {
                                Layout.fillWidth: true
                                objectName: "driveBrowseLibrary"
                                visible: driveRow.drive.libraryAvailable
                                density: "compact"
                                text: qsTr("All Tracks")
                                checked: driveRow.active && libraryRoot.usbBrowseMode === "tracks"
                                onClicked: {
                                    if (libraryRoot.openWorkspaceProvider(driveRow.drive.id))
                                        libraryRoot.openUsbAllTracks()
                                }
                            }
                            Text {
                                visible: driveRow.drive.libraryAvailable
                                text: driveRow.playlists.length ? qsTr("Playlists") : qsTr("No playlists")
                                color: libraryRoot.textSecond
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                                Layout.topMargin: 3
                            }
                            ListView {
                                id: driveLists
                                visible: count > 0
                                Layout.fillWidth: true
                                Layout.preferredHeight: Math.min(count * 30, Math.max(90, libraryRoot.height * 0.4))
                                // A squeezed list would run under the eject button below it.
                                Layout.minimumHeight: Math.min(count * 30, 90)
                                model: libraryRoot.buildWorkspaceUsbTree(driveRow.playlists, driveRow.folders)
                                clip: true
                                interactive: contentHeight > height
                                ScrollBar.vertical: Design.UiScrollBar {}
                                delegate: ItemDelegate {
                                    id: driveList
                                    required property var modelData
                                    readonly property var entry: modelData.entry
                                    readonly property bool selected: driveRow.active
                                        && libraryRoot.usbBrowseMode === "playlistTracks"
                                        && libraryRoot.usbPreviewPlaylistId === entry.id
                                    objectName: "drivePlaylist"
                                    width: driveLists.width - 6
                                    height: 30
                                    topPadding: 0
                                    bottomPadding: 0
                                    leftPadding: 5 + Math.min(6, entry.depth) * 12
                                    rightPadding: 6
                                    Accessible.name: entry.name
                                    ToolTip.visible: hovered && driveTitle.truncated
                                    ToolTip.text: entry.name
                                    background: Rectangle {
                                        radius: Design.UiTheme.compactRadius
                                        color: driveList.selected ? Design.UiTheme.blueDim
                                            : driveList.hovered || driveList.down ? Design.UiTheme.panelRaised : "transparent"
                                        border.width: driveList.visualFocus ? 1 : 0
                                        border.color: Design.UiTheme.focus
                                    }
                                    contentItem: RowLayout {
                                        spacing: 6
                                        Design.UiIcon {
                                            kind: driveList.entry.folder
                                                ? (driveRow.folders[driveList.entry.id] ? "chevronDown" : "chevronRight") : "playlist"
                                            ink: driveList.selected ? libraryRoot.accentBlue : libraryRoot.textSecond
                                        }
                                        Text {
                                            id: driveTitle
                                            Layout.fillWidth: true
                                            text: driveList.entry.name
                                            textFormat: Text.PlainText
                                            color: libraryRoot.textPrimary
                                            elide: Text.ElideRight
                                            font.pixelSize: 12
                                        }
                                        Text {
                                            visible: !driveList.entry.folder
                                            text: driveList.entry.trackCount
                                            color: libraryRoot.textSecond
                                            font.pixelSize: 11
                                        }
                                    }
                                    onClicked: {
                                        const item = entry
                                        if (item.folder) {
                                            const state = Object.assign({}, driveRow.folders)
                                            state[item.id] = !state[item.id]
                                            driveRow.folders = state
                                        } else if (libraryRoot.openWorkspaceProvider(driveRow.drive.id)) {
                                            libraryRoot.openUsbPlaylistTracks(item, "source")
                                        }
                                    }
                                }
                            }
                            Design.Button {
                                Layout.fillWidth: true
                                objectName: "driveCreateLibrary"
                                visible: driveRow.writable && driveRow.blank
                                enabled: !!libraryDb && !libraryDb.healthBusy
                                text: qsTr("Create library…")
                                density: "compact"
                                onClicked: {
                                    rbUsbExportDialog.playlistId = ""
                                    rbUsbExportDialog.trackId = ""
                                    rbUsbExportDialog.selectionName = driveRow.drive.name
                                    rbUsbExportDialog.deviceId = driveRow.drive.id
                                    rbUsbExportDialog.open()
                                }
                            }
                            Design.Button {
                                Layout.fillWidth: true
                                visible: driveRow.writable && libraryRoot.workspaceCanExport
                                    && (driveRow.blank || driveRow.drive.libraryAvailable)
                                enabled: !!libraryDb && !libraryDb.healthBusy
                                text: qsTr("Export playlist…")
                                density: "compact"
                                onClicked: {
                                    libraryRoot.openRbUsbExport()
                                    rbUsbExportDialog.deviceId = driveRow.drive.id
                                }
                            }
                            Design.UsbDeviceAction {
                                Layout.fillWidth: true
                                device: driveRow.drive
                                text: pending ? "…" : canMount ? qsTr("Mount") : qsTr("Hold to eject")
                                onMountRequested: deviceLibraryManager.mountDevice(deviceId)
                                onEjectRequested: deviceLibraryManager.ejectDevice(deviceId)
                            }
                        }
                    }
                }
                Design.Button {
                    Layout.fillWidth: true
                    variant: "ghost"
                    text: qsTr("Manage devices…")
                    onClicked: window.openLibrarySourceView()
                }
            }
        }

        Rectangle {
            objectName: "workspaceExternalSidebar"
            visible: libraryRoot.workspaceMode && libraryRoot.activeTab === "usb" && libraryRoot.workspaceTreeVisible
                     && (!libraryRoot.drivesOpen || libraryRoot.workspaceLocalRbActive)
            Layout.preferredWidth: libraryRoot.sidebarW
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            Layout.fillHeight: true
            color: libraryRoot.bgSidebar
            border.color: libraryRoot.borderMain

            WorkspaceResizeHandle { inspector: false }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 8
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    text: libraryRoot.workspaceSourceLabel
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    font.bold: true
                }
                Design.UsbDeviceAction {
                    id: workspaceDeviceAction
                    Layout.fillWidth: true
                    device: libraryRoot.workspaceActiveProvider || ({})
                    onMountRequested: deviceLibraryManager.mountDevice(deviceId)
                    onEjectRequested: deviceLibraryManager.ejectDevice(deviceId)
                }
                ColumnLayout {
                    visible: !!(workspaceDeviceAction.device && workspaceDeviceAction.device.locked)
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: workspaceDeviceAction.device.status || ""
                        wrapMode: Text.WordWrap
                    }
                    TextField {
                        id: workspaceRbPassphrase
                        Layout.fillWidth: true
                        placeholderText: qsTr("SQLCipher passphrase")
                        echoMode: TextInput.Password
                        onAccepted: if (workspaceRbUnlock.enabled) workspaceRbUnlock.clicked()
                    }
                    CheckBox {
                        id: workspaceRbRemember
                        visible: deviceLibraryManager && deviceLibraryManager.localRbCanRemember
                        text: qsTr("Remember on this computer")
                    }
                    Design.Button {
                        id: workspaceRbUnlock
                        Layout.fillWidth: true
                        text: qsTr("Unlock library")
                        enabled: workspaceRbPassphrase.length > 0
                        onClicked: {
                            deviceLibraryManager.unlockLocalRb(workspaceRbPassphrase.text,
                                workspaceRbRemember.visible && workspaceRbRemember.checked)
                            workspaceRbPassphrase.clear()
                        }
                    }
                    onVisibleChanged: if (!visible) workspaceRbPassphrase.clear()
                }
                Design.Button {
                    Layout.fillWidth: true
                    text: qsTr("All Tracks")
                    enabled: libraryRoot.workspaceProviderReady
                    checked: libraryRoot.usbBrowseMode === "tracks"
                    onClicked: libraryRoot.openUsbAllTracks()
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Playlists")
                    color: libraryRoot.textSecond
                    font.pixelSize: window.sp(11)
                    font.bold: true
                }
                ListView {
                    id: workspaceUsbTreeView
                    objectName: "workspaceUsbTree"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: libraryRoot.workspaceUsbTree
                    ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                    delegate: ItemDelegate {
                        id: usbTreeRow
                        required property var modelData
                        readonly property var entry: modelData.entry
                        readonly property int displayedDepth: Math.min(modelData.guides.length, 6)
                        readonly property bool expanded: entry.folder && libraryRoot.workspaceUsbFolderOpen(entry)
                        readonly property bool selected: !entry.folder && libraryRoot.usbPreviewPlaylistId === entry.id
                        readonly property real step: Math.max(11, window.sp(14))
                        width: ListView.view.width - 8
                        height: Math.max(30, window.sp(30))
                        padding: 0
                        text: entry.name
                        Accessible.name: libraryRoot.workspaceUsbTrail(entry)
                        highlighted: selected
                        ToolTip.visible: hovered && treeLabel.truncated
                        ToolTip.text: Accessible.name
                        ToolTip.delay: 450
                        onClicked: {
                            if (entry.folder)
                                libraryRoot.toggleWorkspaceUsbFolder(entry.id)
                            else
                                libraryRoot.openUsbPlaylistTracks(entry, "source")
                        }
                        background: Rectangle {
                            color: usbTreeRow.selected ? Design.UiTheme.blueDim
                                : usbTreeRow.hovered ? Design.UiTheme.panelRaised : "transparent"
                            Rectangle {
                                visible: usbTreeRow.selected
                                width: 2
                                height: parent.height
                                color: libraryRoot.accentBlue
                            }
                        }
                        contentItem: Item {
                            Repeater {
                                model: usbTreeRow.displayedDepth
                                Item {
                                    required property int index
                                    readonly property bool branch: index === usbTreeRow.displayedDepth - 1
                                    readonly property int guideIndex: usbTreeRow.modelData.guides.length
                                        - usbTreeRow.displayedDepth + index
                                    x: 9 + index * usbTreeRow.step
                                    width: usbTreeRow.step
                                    height: parent.height
                                    Rectangle {
                                        width: 1
                                        height: branch && usbTreeRow.modelData.last ? parent.height / 2 : parent.height
                                        visible: branch || usbTreeRow.modelData.guides[guideIndex]
                                        color: libraryRoot.borderMain
                                    }
                                    Rectangle {
                                        visible: branch
                                        y: parent.height / 2
                                        width: parent.width - 2
                                        height: 1
                                        color: libraryRoot.borderMain
                                    }
                                }
                            }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 4 + usbTreeRow.displayedDepth * usbTreeRow.step
                                anchors.rightMargin: 5
                                spacing: 4
                                Design.UiIcon {
                                    visible: usbTreeRow.entry.folder
                                    Layout.preferredWidth: 18
                                    Layout.preferredHeight: 18
                                    kind: usbTreeRow.expanded ? "chevronDown" : "chevronRight"
                                    ink: libraryRoot.textPrimary
                                }
                                Text {
                                    text: usbTreeRow.entry.folder ? "▰" : "≡"
                                    color: usbTreeRow.entry.folder ? Design.UiTheme.orange : libraryRoot.accentBlue
                                }
                                Text {
                                    id: treeLabel
                                    Layout.fillWidth: true
                                    text: usbTreeRow.entry.name
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    font.pixelSize: window.sp(11)
                                    font.weight: usbTreeRow.entry.folder ? Font.DemiBold : Font.Normal
                                    color: usbTreeRow.selected ? libraryRoot.textPrimary : libraryRoot.textSecond
                                }
                                Text {
                                    visible: !usbTreeRow.entry.folder
                                    text: usbTreeRow.entry.trackCount
                                    font.pixelSize: window.sp(9)
                                    color: libraryRoot.textDim
                                }
                            }
                        }
                    }
                    Label {
                        anchors.centerIn: parent
                        width: Math.max(0, parent.width - 12)
                        visible: workspaceUsbTreeView.count === 0
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        text: qsTr("No USB playlists")
                        color: libraryRoot.textDim
                    }
                }
            }
        }

        // ════════════════════════════════════════════════════════════════════
        // SIDEBAR
        // ════════════════════════════════════════════════════════════════════
        Rectangle {
            objectName: "workspaceCollectionSidebar"
            Layout.preferredWidth: libraryRoot.sidebarW
            Layout.minimumWidth: libraryRoot.touchMode ? 0 : libraryRoot.sidebarW
            Layout.maximumWidth: libraryRoot.touchMode ? 0 : libraryRoot.sidebarW
            Layout.fillHeight: true
            visible: !libraryRoot.touchMode && libraryRoot.workspaceCollectionActive
                     && (!libraryRoot.workspaceMode || libraryRoot.workspaceTreeVisible)
            color: libraryRoot.bgSidebar
            clip: true

            Rectangle {
                anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom
                width: 1; color: libraryRoot.borderMain; z: 2
            }

            WorkspaceResizeHandle { inspector: false; visible: libraryRoot.workspaceMode }

            // Focus indicator — top accent line when sidebar is focused
            Rectangle {
                anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
                anchors.rightMargin: 1
                height: 1; color: libraryRoot.borderHigh
                visible: libraryRoot.focusedPanel === "sidebar"
                z: 10
            }

            Flickable {
                id: sidebarFlickable
                anchors.fill: parent
                anchors.rightMargin: 1
                contentHeight: sidebarColumn.implicitHeight
                clip: true
                ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }

                Column {
                    id: sidebarColumn
                    width: parent.width

                    Item { width: parent.width; height: libraryRoot.workspaceMode ? 2 : 8 }

                    // ── SAMMLUNG ─────────────────────────────────────────────
                    Rectangle {
                        visible: !libraryRoot.workspaceMode
                        width: parent.width; height: 30
                        color: "transparent"
                        Rectangle {
                            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                            height: 1; color: libraryRoot.borderSub
                        }
                        Text {
                            anchors.left: parent.left; anchors.leftMargin: 14
                            anchors.bottom: parent.bottom; anchors.bottomMargin: 4
                            text: "COLLECTION"
                            color: libraryRoot.textDim
                            font.pixelSize: window.sp(9); font.bold: true; font.letterSpacing: 1.3
                        }
                    }

                    NavButton {
                        id: navAllTracks
                        tabKey: "library"
                        btnIcon: "♫"
                        vectorIcon: libraryRoot.workspaceMode ? "music" : ""
                        btnLabel: "All Tracks"
                        badgeCount: libraryModel ? libraryModel.count : 0
                        customAction: function() { libraryRoot.librarySubTab = "allSongs" }
                        cursorIndex: 0
                    }

                    Item { width: parent.width; height: 4; visible: !libraryRoot.workspaceMode }

                    // ── TOOLS ─────────────────────────────────────────────────
                    Item {
                        visible: !libraryRoot.workspaceMode
                        width: parent.width; height: 26
                        Rectangle {
                            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                            height: 1; color: libraryRoot.borderSub
                        }
                        Text {
                            anchors.left: parent.left; anchors.leftMargin: 14
                            anchors.bottom: parent.bottom; anchors.bottomMargin: 4
                            text: "TOOLS"
                            color: libraryRoot.textDim
                            font.pixelSize: window.sp(9); font.bold: true; font.letterSpacing: 1.3
                        }
                    }

                    NavButton {
                        id: navFavorites
                        tabKey: "favorites"
                        btnIcon: "★"
                        vectorIcon: libraryRoot.workspaceMode ? "heart" : ""
                        btnLabel: "Favorites"
                        badgeCount: libraryRoot.favoriteTracks.length > 0 ? libraryRoot.favoriteTracks.length : -1
                        cursorIndex: 1
                    }
                    NavButton {
                        id: navHistory
                        tabKey: "history"
                        btnIcon: "⏱"
                        vectorIcon: libraryRoot.workspaceMode ? "history" : ""
                        btnLabel: "History"
                        cursorIndex: 2
                    }
                    NavButton {
                        id: navCrate
                        tabKey: "crate"
                        btnIcon: "⊞"
                        vectorIcon: libraryRoot.workspaceMode ? "crate" : ""
                        btnLabel: "Prepare Crate"
                        badgeCount: libraryRoot.prepareCrateTracks.length > 0 ? libraryRoot.prepareCrateTracks.length : -1
                        cursorIndex: 3
                    }
                    NavButton {
                        id: navQueue
                        tabKey: "queue"
                        btnIcon: "►"
                        vectorIcon: libraryRoot.workspaceMode ? "queue" : ""
                        btnLabel: "Queue"
                        badgeCount: libraryRoot.queueTracks.length > 0 ? libraryRoot.queueTracks.length : -1
                        cursorIndex: 4
                    }

                    Item { width: parent.width; height: 4 }

                    // ── PLAYLISTS ─────────────────────────────────────────────
                    Rectangle {
                        objectName: "libraryPlaylistHeading"
                        width: parent.width; height: 32
                        color: "transparent"

                        Rectangle {
                            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                            height: 1; color: libraryRoot.borderSub
                        }
                        Text {
                            anchors.left: parent.left; anchors.leftMargin: 14
                            anchors.bottom: parent.bottom; anchors.bottomMargin: 5
                            text: "PLAYLISTS"
                            color: libraryRoot.textDim
                            font.pixelSize: window.sp(9); font.bold: true; font.letterSpacing: 1.3
                        }

                        Design.IconButton {
                            objectName: "libraryAddPlaylist"
                            glyph: "plus"
                            density: "compact"
                            Accessible.name: qsTr("Create playlist")
                            ToolTip.visible: hovered
                            ToolTip.text: Accessible.name
                            anchors.right: parent.right; anchors.rightMargin: 10
                            anchors.bottom: parent.bottom; anchors.bottomMargin: 4
                            width: 22; height: 22
                            onClicked: createPlaylistMenu.popup()
                            Menu {
                                id: createPlaylistMenu
                                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                                MenuItem {
                                    text: qsTr("New playlist")
                                    onTriggered: libraryRoot.openCreatePlaylist("", "")
                                }
                                MenuItem {
                                    text: qsTr("New smart playlist")
                                    onTriggered: createSmartCollDialog.open()
                                }
                            }
                        }

                        Design.IconButton {
                            objectName: "libraryImportPlaylist"
                            anchors.right: parent.right; anchors.rightMargin: 36
                            anchors.bottom: parent.bottom; anchors.bottomMargin: 4
                            width: 22; height: 22
                            glyph: "load"
                            density: "compact"
                            Accessible.name: qsTr("Import playlist")
                            onClicked: {
                                importPlaylistFileDialog.parentId = ""
                                importPlaylistFileDialog.open()
                            }
                            ToolTip.visible: hovered
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Import playlist (M3U, M3U8, PLS, XSPF or RB XML)")
                        }
                    }

                    Repeater {
                        id: smartCollRepeater
                        model: libraryRoot.smartCollections
                        NavButton {
                            required property var modelData
                            required property int index
                            objectName: "librarySmartPlaylistRow"
                            tabKey: "smartcoll"
                            btnIcon: ""
                            vectorIcon: "smartPlaylist"
                            btnLabel: modelData.name
                            cursorIndex: libraryRoot.sidebarTopNavCount + index
                            selected: libraryRoot.activeTab === "smartcoll"
                                && libraryRoot.currentSmartCollectionId === modelData.id
                            customAction: function() {
                                libraryRoot.currentSmartCollectionId = modelData.id
                                libraryRoot.currentSmartCollectionName = modelData.name
                                libraryRoot.loadSmartCollectionTracks(modelData.id)
                            }
                            onContextMenu: function(mouse) {
                                smartCollContextMenu.targetId = modelData.id
                                smartCollContextMenu.targetName = modelData.name
                                smartCollContextMenu.targetData = modelData
                                libraryRoot._popupMenuAt(smartCollContextMenu)
                            }
                        }
                    }

                    Text {
                        visible: libraryRoot.workspaceMode && smartCollRepeater.count === 0
                            && sidebarPlaylistRepeater.count === 0
                        width: parent.width
                        leftPadding: 17; rightPadding: 14; topPadding: 8; bottomPadding: 8
                        text: qsTr("No playlists yet. Use + to create one.")
                        wrapMode: Text.Wrap
                        color: Design.UiTheme.textMuted
                        font.pixelSize: 12
                    }

                    // ── Playlist tree ────────────────────────────────────────
                    Repeater {
                        id: sidebarPlaylistRepeater
                        model: libraryRoot.visiblePlaylists

                        Rectangle {
                            id: plRow
                            objectName: "libraryPlaylistRow"
                            required property var modelData
                            required property int index

                            property string dropZone: ""

                            readonly property int sidebarIndex: libraryRoot.sidebarPlaylistStartIndex + index

                            readonly property bool isSelected:
                                libraryRoot.activeTab === "playlist" &&
                                libraryRoot.currentPlaylistId === modelData.id

                            readonly property bool isSidebarCursor:
                                libraryRoot.focusedPanel === "sidebar" &&
                                libraryRoot.sidebarCursorActive &&
                                libraryRoot.sidebarCursorIndex === sidebarIndex

                            width: parent.width; height: libraryRoot.workspaceMode ? 32 : 40
                            color: isSidebarCursor || (libraryRoot.workspaceMode && isSelected) ? libraryRoot.sidebarSel
                                 : dropZone === "into" || (libraryRoot.workspaceMode && plMouse.containsMouse)
                                   ? libraryRoot.bgSidebarHv : "transparent"

                            Behavior on color { ColorAnimation { duration: 100 } }
                            opacity: plMouse.drag.active ? 0.45 : 1.0

                            // Selection accent (blue)
                            Rectangle {
                                anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                                width: 2; color: Design.UiTheme.browserSelectionAccent
                                visible: isSidebarCursor || (libraryRoot.workspaceMode && plRow.isSelected)
                            }
                            Rectangle {
                                anchors { left: parent.left; right: parent.right; top: parent.top }
                                height: 2; color: libraryRoot.accentGreen
                                visible: plRow.dropZone === "before"; z: 5
                            }
                            Rectangle {
                                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                                height: 2; color: libraryRoot.accentGreen
                                visible: plRow.dropZone === "after"; z: 5
                            }

                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.left: parent.left
                                anchors.leftMargin: (libraryRoot.workspaceMode ? 17 : 14) + modelData.depth * 14
                                spacing: libraryRoot.workspaceMode ? 13 : 5
                                Design.UiIcon {
                                    visible: modelData.hasChildren
                                    kind: libraryRoot.expandedPlaylists[modelData.id] ? "chevronDown" : "chevronRight"
                                    width: 18; height: width
                                    ink: libraryRoot.textPrimary
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Item {
                                    visible: !modelData.hasChildren && modelData.depth > 0
                                    width: 11; height: 1
                                }
                                Design.UiIcon {
                                    objectName: "libraryRegularPlaylistIcon"
                                    kind: "playlist"
                                    ink: isSelected ? (libraryRoot.workspaceMode ? Design.UiTheme.textPrimary : libraryRoot.accentBlue) : libraryRoot.textSecond
                                    width: 16; height: width
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text {
                                    text: modelData.name
                                    color: isSelected ? libraryRoot.textPrimary : libraryRoot.textNav
                                    font.pixelSize: window.sp(12); elide: Text.ElideRight
                                    width: Math.max(0, libraryRoot.sidebarW - 78 - modelData.depth * 14)
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }

                            Rectangle {
                                visible: modelData.trackCount > 0
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.right: parent.right; anchors.rightMargin: 10
                                width: Math.max(22, plBadge.implicitWidth + 10); height: 20; radius: 0
                                color: "transparent"
                                Text {
                                    id: plBadge; anchors.centerIn: parent
                                    text: modelData.trackCount
                                    color: libraryRoot.textDim; font.pixelSize: window.sp(10)
                                }
                            }

                            Item {
                                id: plDrag
                                x: 0; y: 0
                                width: parent.width; height: parent.height
                                property string dragPlaylistId:       modelData.id
                                property string dragPlaylistParentId: modelData.parentId || ""

                                Drag.active:    plMouse.drag.active
                                Drag.dragType:  Drag.Internal
                                Drag.keys:      ["playlist-reorder"]
                                Drag.hotSpot.x: width  / 2
                                Drag.hotSpot.y: height / 2
                            }

                            MouseArea {
                                id: plMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: drag.active ? Qt.DragMoveCursor : Qt.PointingHandCursor
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                drag.target:    plDrag
                                drag.threshold: 8
                                drag.axis:      Drag.XAndYAxis

                                onReleased: {
                                    if (plDrag.Drag.active) plDrag.Drag.drop()
                                    plDrag.x = 0; plDrag.y = 0
                                }
                                onCanceled: { plDrag.x = 0; plDrag.y = 0 }

                                onPressed: (mouse) => {
                                    if (libraryRoot._isContextClick(mouse)) {
                                        libraryRoot.openPlaylistActions(modelData.id, modelData.name, modelData.parentId || "")
                                        return
                                    }
                                }
                                onClicked: (mouse) => {
                                    var arrowX = 14 + modelData.depth * 14
                                    if (modelData.hasChildren && mouse.x >= arrowX - 6 && mouse.x < arrowX + 23) {
                                        libraryRoot.toggleExpanded(modelData.id)
                                        // Sync sidebar cursor to this item
                                        libraryRoot.sidebarCursorIndex = plRow.sidebarIndex
                                        libraryRoot.sidebarCursorActive = true
                                        libraryRoot.focusedPanel = "sidebar"
                                        libraryRoot.forceActiveFocus()
                                        return
                                    }
                                    if (modelData.hasChildren && !libraryRoot.expandedPlaylists[modelData.id])
                                        libraryRoot.toggleExpanded(modelData.id)
                                    libraryRoot.currentPlaylistId   = modelData.id
                                    libraryRoot.currentPlaylistName = modelData.name
                                    libraryRoot.activeTab           = "playlist"
                                    libraryRoot.loadPlaylistTracks()
                                    // Clicking a playlist: keep sidebar focus for keyboard navigation
                                    libraryRoot.sidebarCursorIndex = plRow.sidebarIndex
                                    libraryRoot.sidebarCursorActive = true
                                    libraryRoot.focusedPanel = "sidebar"
                                    libraryRoot.forceActiveFocus()
                                }
                            }

                            DropArea {
                                id: plDropArea
                                objectName: "playlistTrackDropTarget"
                                anchors.fill: parent
                                keys: ["playlist-reorder", "application/x-brockdj-track-id"]

                                function trackToAdd(event) {
                                    if (event.formats.indexOf("application/x-brockdj-track-id") === -1)
                                        return ""
                                    const trackId = event.getDataAsString("application/x-brockdj-track-id")
                                    return libraryRoot.isExternalTrack(trackId)
                                        || event.getDataAsString("playlist-id") === modelData.id ? "" : trackId
                                }

                                function zoneFor(dy) {
                                    return dy < height * 0.3 ? "before"
                                         : dy > height * 0.7 ? "after"
                                         : "into"
                                }

                                onEntered: (drag) => {
                                    if (drag.formats.indexOf("application/x-brockdj-track-id") !== -1) {
                                        drag.accepted = !!libraryDb && !!trackToAdd(drag)
                                        if (drag.accepted)
                                            plRow.dropZone = "into"
                                        return
                                    }
                                    if (!drag.source || drag.source.dragPlaylistId === modelData.id) return
                                    plRow.dropZone = zoneFor(drag.y)
                                }
                                onPositionChanged: (drag) => {
                                    if (drag.formats.indexOf("application/x-brockdj-track-id") !== -1)
                                        return
                                    if (!drag.source || drag.source.dragPlaylistId === modelData.id) return
                                    plRow.dropZone = zoneFor(drag.y)
                                }
                                onExited: { plRow.dropZone = "" }

                                onDropped: (drop) => {
                                    var zone      = plRow.dropZone
                                    var targetId  = modelData.id
                                    var tParentId = modelData.parentId || ""
                                    plRow.dropZone = ""
                                    if (drop.formats.indexOf("application/x-brockdj-track-id") !== -1) {
                                        const trackId = trackToAdd(drop)
                                        if (trackId && libraryDb) {
                                            drop.accept(Qt.CopyAction)
                                            Qt.callLater(() => libraryDb && libraryDb.addTrackToPlaylist(targetId, trackId))
                                        }
                                        return
                                    }
                                    if (!drop.source || !libraryDb) return
                                    var dragId = drop.source.dragPlaylistId
                                    if (!dragId || dragId === targetId) return

                                    var db   = libraryDb
                                    var root = libraryRoot

                                    Qt.callLater(function() {
                                        if (!db || !root) return
                                        if (zone === "into") {
                                            db.setPlaylistParent(dragId, targetId)
                                            var ex = Object.assign({}, root.expandedPlaylists)
                                            ex[targetId] = true
                                            root.expandedPlaylists = ex
                                        } else {
                                            db.setPlaylistParent(dragId, tParentId)
                                            var siblings = root.allPlaylists
                                                .filter(function(p) { return (p.parentId || "") === tParentId })
                                                .sort(function(a, b) { return a.sortOrder - b.sortOrder })
                                            var reordered = siblings.slice()
                                            for (var ri = reordered.length - 1; ri >= 0; ri--) {
                                                if (reordered[ri].id === dragId) { reordered.splice(ri, 1); break }
                                            }
                                            var tPos = -1
                                            for (var ti = 0; ti < reordered.length; ti++) {
                                                if (reordered[ti].id === targetId) { tPos = ti; break }
                                            }
                                            if (tPos < 0) return
                                            reordered.splice(zone === "before" ? tPos : tPos + 1, 0, { id: dragId })
                                            for (var si = 0; si < reordered.length; si++)
                                                db.setPlaylistSortOrder(reordered[si].id, si)
                                        }
                                    })
                                }
                            }
                        }
                    }

                    Rectangle {
                        visible: !libraryRoot.workspaceMode
                        width: parent.width; height: 1
                        color: libraryRoot.borderSub
                    }
                    NavButton {
                        id: navFiles
                        visible: !libraryRoot.workspaceMode
                        objectName: "libraryNavFiles"
                        tabKey: "files"
                        btnIcon: ""
                        vectorIcon: "folder"
                        btnLabel: qsTr("Files")
                        cursorIndex: libraryRoot.sidebarPlaylistStartIndex + libraryRoot.visiblePlaylists.length
                    }
                    NavButton {
                        id: navStreaming
                        visible: !libraryRoot.workspaceMode
                        objectName: "libraryNavStreaming"
                        tabKey: "streaming"
                        btnIcon: ""
                        vectorIcon: "streaming"
                        btnLabel: qsTr("Streaming")
                        cursorIndex: navFiles.cursorIndex + 1
                    }
                    NavButton {
                        id: navHealth
                        visible: !libraryRoot.workspaceMode
                        objectName: "libraryNavHealth"
                        tabKey: "health"
                        btnIcon: ""
                        vectorIcon: "collectionCheck"
                        btnLabel: qsTr("Check collection")
                        cursorIndex: navFiles.cursorIndex + 2
                    }
                    Item { width: parent.width; height: 12 }
                }
            }
        }

        // ════════════════════════════════════════════════════════════════════
        // AIO NAV PANEL (permanent left tile column)
        // ════════════════════════════════════════════════════════════════════
        Rectangle {
            objectName: "aioLibraryCategoryRail"
            Layout.preferredWidth: libraryRoot.aioNavPanelW
            Layout.minimumWidth: libraryRoot.touchMode ? libraryRoot.aioNavPanelW : 0
            Layout.maximumWidth: libraryRoot.touchMode ? libraryRoot.aioNavPanelW : 0
            Layout.fillHeight: true
            visible: libraryRoot.touchMode
            color: Design.UiTheme.navigationSurface
            clip: true

            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 1
                color: libraryRoot.borderMain
                z: 2
            }

            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 2
                color: libraryRoot.accentGreen
                visible: libraryRoot.activeTab === "usb"
                         ? libraryRoot.usbFocusArea === "source"
                         : libraryRoot.aioCursorNavActive
                z: 3
            }

            Flickable {
                id: categoryScroll
                objectName: "aioLibraryCategoryScroll"
                anchors.fill: parent
                clip: true
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds
                contentWidth: width
                contentHeight: libraryRoot.activeTab === "usb" ? usbCategories.height : localCategories.height

                function revealTile(index) {
                    const side = libraryRoot.aioNavPanelW
                    if (!visible || side <= 0 || height <= 0)
                        return
                    const start = index * side
                    const end = start + side
                    if (start < contentY)
                        contentY = start
                    else if (end > contentY + height)
                        contentY = Math.min(end - height, Math.max(0, contentHeight - height))
                }

                onContentHeightChanged: contentY = Math.min(contentY, Math.max(0, contentHeight - height))

                Connections {
                    target: libraryRoot
                    function onAioNavCursorIndexChanged() {
                        if (libraryRoot.activeTab !== "usb")
                            categoryScroll.revealTile(libraryRoot.aioNavCursorIndex)
                    }
                    function onUsbSourceCursorIndexChanged() {
                        if (libraryRoot.activeTab === "usb")
                            categoryScroll.revealTile(libraryRoot.usbSourceCursorIndex)
                    }
                }

                Column {
                    id: localCategories
                    width: categoryScroll.width
                    visible: libraryRoot.activeTab !== "usb"

                    AioNavTile {
                        objectName: "aioLibraryArtistTile"
                        navIndex: 0
                        iconKind: "artist"; text: qsTr("Artist")
                        tileBadge: libraryRoot.aioArtistList.length > 0
                                   ? libraryRoot.aioArtistList.length : -1
                        checked: libraryRoot.aioBrowseScreen === "artist"
                        cursorHighlighted: libraryRoot.aioCursorNavActive && libraryRoot.aioNavCursorIndex === 0
                        onClicked: { libraryRoot.aioNavCursorIndex = 0; libraryRoot.aioEnterBrowse("artist") }
                    }
                    AioNavTile {
                        objectName: "aioLibraryAlbumTile"
                        navIndex: 1
                        iconKind: "album"; text: qsTr("Album")
                        tileBadge: libraryRoot.aioAlbumList.length > 0
                                   ? libraryRoot.aioAlbumList.length : -1
                        checked: libraryRoot.aioBrowseScreen === "album"
                        cursorHighlighted: libraryRoot.aioCursorNavActive && libraryRoot.aioNavCursorIndex === 1
                        onClicked: { libraryRoot.aioNavCursorIndex = 1; libraryRoot.aioEnterBrowse("album") }
                    }
                    AioNavTile {
                        objectName: "aioLibraryTracksTile"
                        navIndex: 2
                        iconKind: "list"; text: qsTr("All Tracks")
                        tileBadge: libraryModel ? libraryModel.count : -1
                        checked: libraryRoot.aioBrowseScreen === "home"
                                  && libraryRoot.activeTab === "library"
                        cursorHighlighted: libraryRoot.aioCursorNavActive && libraryRoot.aioNavCursorIndex === 2
                        onClicked: { libraryRoot.aioNavCursorIndex = 2; libraryRoot.aioOpenAllTracks() }
                    }
                    AioNavTile {
                        objectName: "aioLibraryKeyTile"
                        navIndex: 3
                        iconKind: "musicalKey"; text: qsTr("Key")
                        tileBadge: libraryRoot.aioKeyList.length > 0
                                   ? libraryRoot.aioKeyList.length : -1
                        checked: libraryRoot.aioBrowseScreen === "key"
                        cursorHighlighted: libraryRoot.aioCursorNavActive && libraryRoot.aioNavCursorIndex === 3
                        onClicked: { libraryRoot.aioNavCursorIndex = 3; libraryRoot.aioEnterBrowse("key") }
                    }
                    AioNavTile {
                        objectName: "aioLibraryPlaylistTile"
                        navIndex: 4
                        iconKind: "library"; text: qsTr("Playlist")
                        tileBadge: libraryRoot.allPlaylists.length
                        checked: libraryRoot.aioBrowseScreen === "playlist"
                        cursorHighlighted: libraryRoot.aioCursorNavActive && libraryRoot.aioNavCursorIndex === 4
                        onClicked: { libraryRoot.aioNavCursorIndex = 4; libraryRoot.aioEnterBrowse("playlist") }
                    }
                    AioNavTile {
                        objectName: "aioLibraryHistoryTile"
                        navIndex: 5
                        iconKind: "history"; text: qsTr("History")
                        checked: libraryRoot.aioBrowseScreen === "history"
                        cursorHighlighted: libraryRoot.aioCursorNavActive && libraryRoot.aioNavCursorIndex === 5
                        onClicked: { libraryRoot.aioNavCursorIndex = 5; libraryRoot.aioEnterBrowse("history") }
                    }
                    AioNavTile {
                        objectName: "aioLibraryMatchingTile"
                        navIndex: 6
                        iconKind: "sync"; text: qsTr("Matching")
                        tileAccent: libraryRoot.accentGreen
                        checked: libraryRoot.aioBrowseScreen === "matching"
                        cursorHighlighted: libraryRoot.aioCursorNavActive && libraryRoot.aioNavCursorIndex === 6
                        onClicked: { libraryRoot.aioNavCursorIndex = 6; libraryRoot.aioEnterBrowse("matching") }
                    }
                    AioNavTile {
                        objectName: "aioLibraryFolderTile"
                        navIndex: 7
                        iconKind: "folder"; text: qsTr("Folder")
                        checked: libraryRoot.aioBrowseScreen === "folder"
                        cursorHighlighted: libraryRoot.aioCursorNavActive && libraryRoot.aioNavCursorIndex === 7
                        onClicked: { libraryRoot.aioNavCursorIndex = 7; libraryRoot.aioEnterBrowse("folder") }
                    }
                }

                Column {
                    id: usbCategories
                    width: categoryScroll.width
                    visible: libraryRoot.activeTab === "usb"

                    AioNavTile {
                        navIndex: 0
                        iconKind: "list"
                        text: qsTr("All Tracks")
                        tileBadge: deviceLibraryManager
                                   ? deviceLibraryManager.trackCount : -1
                        checked: libraryRoot.usbBrowseMode === "tracks"
                        cursorHighlighted: libraryRoot.usbFocusArea === "source"
                                    && libraryRoot.usbSourceCursorIndex === 0
                        onClicked: libraryRoot.selectUsbSource(0)
                    }

                    AioNavTile {
                        navIndex: 1
                        iconKind: "library"
                        text: qsTr("Playlist")
                        tileBadge: libraryRoot.usbAllPlaylists.length
                        checked: libraryRoot.usbBrowseMode === "playlists"
                                    || libraryRoot.usbBrowseMode === "playlistTracks"
                        cursorHighlighted: libraryRoot.usbFocusArea === "source"
                                    && libraryRoot.usbSourceCursorIndex === 1
                        onClicked: libraryRoot.selectUsbSource(1)
                    }
                }
            }
        }

        // ════════════════════════════════════════════════════════════════════
        // MAIN CONTENT
        // ════════════════════════════════════════════════════════════════════
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                visible: !libraryRoot.workspaceMode || libraryRoot.bankPlaylist !== null
                    || libraryRoot.playlistBank.some(slot => !!slot)
                Layout.leftMargin: libraryRoot.workspaceMode ? 8 : 0
                Layout.rightMargin: Layout.leftMargin
                Layout.topMargin: libraryRoot.workspaceMode ? 4 : 0
                spacing: 4
                Repeater {
                    model: 4
                    Button {
                        id: bankButton
                        required property int index
                        background: Rectangle {
                            color: bankButton.down || bankButton.hovered
                                ? libraryRoot.bgRowHover : libraryRoot.bgToolbar
                            border.color: bankButton.visualFocus ? Design.UiTheme.focus : libraryRoot.borderSub
                        }
                        readonly property var slot: libraryRoot.playlistBank[index]
                        readonly property bool available: libraryRoot.bankSlotAvailable(slot)
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        Layout.preferredHeight: 26
                        contentItem: Text {
                            text: bankButton.text
                            color: bankButton.enabled ? libraryRoot.textPrimary : libraryRoot.textDim
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        text: slot ? slot.name + (available ? "" : " (offline)") : "Bank " + (index + 1)
                        enabled: available || libraryRoot.bankPlaylist !== null
                        onClicked: libraryRoot.openPlaylistBank(index)
                        onPressAndHold: libraryRoot.storePlaylistBank(index)
                        ToolTip.visible: hovered
                        ToolTip.text: libraryRoot.bankPlaylist
                            ? "Hold to save the current playlist here" : "Open saved playlist"
                    }
                }
            }

            // ── Toolbar ────────────────────────────────────────────────────
            Rectangle {
                id: desktopToolbar
                Layout.fillWidth: true
                Layout.minimumHeight: libraryRoot.activeTab === "usb" ? 0 : libraryRoot.toolbarH
                Layout.preferredHeight: libraryRoot.activeTab === "usb" ? 0 : libraryRoot.toolbarH
                Layout.maximumHeight: libraryRoot.activeTab === "usb" ? 0 : libraryRoot.toolbarH
                visible: libraryRoot.activeTab !== "usb"
                color: libraryRoot.bgToolbar
                readonly property bool narrow: libraryRoot.workspaceMode && width < 660

                Rectangle {
                    anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                    height: 1; color: libraryRoot.borderMain
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: libraryRoot.touchMode ? 10 : 14
                    anchors.rightMargin: libraryRoot.touchMode ? 10 : 12
                    spacing: libraryRoot.touchMode ? 10 : 8

                    // ── Browse back (drill-down) ───────────────────────────
                    Rectangle {
                        Layout.preferredWidth: libraryRoot.touchMode
                                               && (libraryRoot.activeTab === "usb"
                                                   ? libraryRoot.usbFocusArea !== "source"
                                                   : (libraryRoot.aioBrowseDrilled
                                                      || libraryRoot.aioFocusZone !== "nav")) ? 40 : 0
                        Layout.preferredHeight: libraryRoot.touchMode ? 40 : 0
                        Layout.alignment: Qt.AlignVCenter
                        visible: libraryRoot.touchMode
                                 && (libraryRoot.activeTab === "usb"
                                     ? libraryRoot.usbFocusArea !== "source"
                                     : (libraryRoot.aioBrowseDrilled
                                        || libraryRoot.aioFocusZone !== "nav"))
                        radius: 0
                        color: aioBackMa.pressed ? Design.UiTheme.panelRaised : Design.UiTheme.blueDim
                        border.color: libraryRoot.borderMain
                        border.width: 1
                        Text {
                            anchors.centerIn: parent
                            text: "◀"
                            color: libraryRoot.accentBlueLt
                            font.pixelSize: window.sp(14)
                            font.bold: true
                        }
                        MouseArea {
                            id: aioBackMa
                            anchors.fill: parent
                            onClicked: {
                                if (libraryRoot.activeTab === "usb")
                                    libraryRoot.usbNavigateBack()
                                else
                                    libraryRoot.aioBrowseCursorLeft()
                            }
                        }
                    }

                    // ── Tab icon + title ───────────────────────────────────
                    Row {
                        id: libraryToolbarTitle
                        visible: !desktopToolbar.narrow
                        Layout.alignment: Qt.AlignVCenter
                        Layout.preferredWidth: libraryRoot.workspaceMode ? libraryToolbarLabel.implicitWidth : implicitWidth
                        Layout.minimumWidth: libraryRoot.workspaceMode ? 64 : implicitWidth
                        Layout.maximumWidth: libraryRoot.workspaceMode ? 176 : implicitWidth
                        clip: true
                        spacing: libraryRoot.workspaceMode ? 0 : 7

                        Rectangle {
                            visible: !libraryRoot.workspaceMode
                            width: libraryRoot.touchMode ? 28 : 22
                            height: libraryRoot.touchMode ? 28 : 22
                            radius: 0
                            color: "transparent"
                            anchors.verticalCenter: parent.verticalCenter

                            Text {
                                anchors.centerIn: parent
                                text: libraryRoot.activeTab === "library"    ? "♫"
                                    : libraryRoot.activeTab === "playlist"   ? "☰"
                                    : libraryRoot.activeTab === "favorites"  ? "★"
                                    : libraryRoot.activeTab === "history"    ? "⏱"
                                    : libraryRoot.activeTab === "crate"      ? "⊞"
                                    : libraryRoot.activeTab === "queue"      ? "►"
                                    : libraryRoot.activeTab === "smartcoll"  ? "◈"
                                    : libraryRoot.activeTab === "files"      ? "≡"
                                    : libraryRoot.activeTab === "streaming"  ? "◎"
                                    : libraryRoot.activeTab === "health"     ? "✚"
                                    : "⊕"
                                color: libraryRoot.accentBlueLt
                                font.pixelSize: window.sp(libraryRoot.touchMode ? 12 : 10)
                            }
                        }

                        Text {
                            id: libraryToolbarLabel
                            width: libraryRoot.workspaceMode ? libraryToolbarTitle.width : implicitWidth
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                            text: libraryRoot.touchMode
                                  ? libraryRoot.aioScreenTitle()
                                  : (libraryRoot.activeTab === "library"    ? (libraryRoot.workspaceMode ? qsTr("Collection") : "Library")
                                    : libraryRoot.activeTab === "playlist"   ? libraryRoot.currentPlaylistName
                                    : libraryRoot.activeTab === "favorites"  ? "Favorites"
                                    : libraryRoot.activeTab === "history"    ? "History"
                                    : libraryRoot.activeTab === "crate"      ? "Prepare Crate"
                                    : libraryRoot.activeTab === "queue"      ? "Queue"
                                    : libraryRoot.activeTab === "smartcoll"  ? libraryRoot.currentSmartCollectionName
                                    : libraryRoot.activeTab === "files"      ? "File Browser"
                                    : libraryRoot.activeTab === "streaming"  ? "Streaming"
                                    : libraryRoot.activeTab === "health"     ? "Check collection"
                                    : "USB")
                            color: libraryRoot.textPrimary
                            font.pixelSize: window.sp(libraryRoot.touchMode ? 15 : 14)
                            font.weight: Font.Medium
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    // ── Divider ────────────────────────────────────────────
                    Rectangle {
                        width: 1; height: 16; color: libraryRoot.borderMain
                        Layout.alignment: Qt.AlignVCenter
                        visible: !desktopToolbar.narrow && (libraryRoot.activeTab === "library" || libraryRoot.activeTab === "playlist")
                    }

                    // ── Analyse button (combined with progress fill) ────────
                    Rectangle {
                        id: analyzeBtn
                        objectName: "libraryAnalyzeSplitButton"
                        Layout.preferredWidth: libraryRoot.touchMode ? 186 : 164
                        Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
                        Layout.alignment: Qt.AlignVCenter
                        radius: libraryRoot.workspaceMode ? Design.UiTheme.controlRadius : 0
                        clip: true
                        color: analyzeHover.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                        border.color: libraryAnalyzer && libraryAnalyzer.running
                                      ? libraryRoot.accentBlue : libraryRoot.borderSub
                        border.width: 1
                        visible: !desktopToolbar.narrow && (libraryRoot.activeTab === "library" || libraryRoot.activeTab === "playlist")

                        Behavior on border.color { ColorAnimation { duration: 200 } }

                        // Determinate progress fill for the complete queue,
                        // including the live percentage of the current track.
                        Rectangle {
                            anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                            anchors.margins: analyzeBtn.border.width
                            width: Math.max(0, parent.width - 2 * analyzeBtn.border.width)
                                   * (libraryAnalyzer ? libraryAnalyzer.progress : 0)
                            color: Design.UiTheme.blueDim
                            visible: libraryAnalyzer && libraryAnalyzer.running
                            Behavior on width { NumberAnimation { duration: 180; easing.type: Easing.OutQuad } }
                        }

                        Rectangle {
                            objectName: "libraryAnalyzeProgressTrack"
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: analyzeBtn.border.width
                            height: 2
                            color: Design.UiTheme.knobTrack
                            visible: libraryAnalyzer && libraryAnalyzer.running

                            Rectangle {
                                height: parent.height
                                width: parent.width * (libraryAnalyzer ? libraryAnalyzer.progress : 0)
                                color: libraryRoot.accentBlueLt
                                Behavior on width { NumberAnimation { duration: 120; easing.type: Easing.OutQuad } }
                            }
                        }

                        Row {
                            anchors.horizontalCenter: analyzeHover.horizontalCenter
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 6

                            Design.UiIcon {
                                kind: libraryAnalyzer && libraryAnalyzer.running ? "close" : "analysis"
                                width: Design.UiTheme.iconSmall; height: width
                                ink: libraryAnalyzer && libraryAnalyzer.running
                                     ? libraryRoot.accentRed : Design.UiTheme.textMuted
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                text: libraryAnalyzer && libraryAnalyzer.running ? qsTr("Stop") : qsTr("Analyze all")
                                color: libraryRoot.textPrimary
                                font.pixelSize: window.sp(10); font.weight: Font.Medium
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                visible: libraryAnalyzer !== null && libraryAnalyzer !== undefined
                                         && libraryAnalyzer.running && libraryAnalyzer.total > 0
                                text: Math.round((libraryAnalyzer ? libraryAnalyzer.progress : 0) * 100)
                                      + "%  " + Math.min(libraryAnalyzer ? libraryAnalyzer.total : 0,
                                                           (libraryAnalyzer ? libraryAnalyzer.completed : 0) + 1)
                                      + "/" + (libraryAnalyzer ? libraryAnalyzer.total : 0)
                                color: libraryRoot.textSecond
                                font.pixelSize: window.sp(9); font.family: Design.UiTheme.numericFontFamily
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }

                        MouseArea {
                            id: analyzeHover
                            objectName: "libraryAnalyzeMissing"
                            anchors.left: parent.left
                            anchors.right: analyzeOptions.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                if (!libraryAnalyzer) return
                                if (libraryAnalyzer.running) libraryAnalyzer.cancel()
                                else libraryRoot.startAnalyzeCurrentView()
                            }
                        }
                        Rectangle {
                            objectName: "libraryAnalyzeDivider"
                            anchors.left: analyzeOptions.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.topMargin: analyzeBtn.border.width
                            anchors.bottomMargin: analyzeBtn.border.width + (libraryRoot.analysisJob && libraryRoot.analysisJob.running ? 2 : 0)
                            width: 1
                            color: analyzeBtn.border.color
                        }
                        Button {
                            id: analyzeOptions
                            objectName: "libraryAnalyzeOptions"
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: libraryRoot.touchMode ? 40 : 30
                            text: "▾"
                            contentItem: Design.UiIcon {
                                kind: "chevronDown"
                                width: Design.UiTheme.iconSmall
                                height: width
                                ink: !analyzeOptions.enabled ? libraryRoot.textDim
                                    : analyzeOptions.hovered || analyzeOptions.activeFocus ? Design.UiTheme.textPrimary
                                    : libraryRoot.textSecond
                            }
                            background: null
                            Accessible.name: qsTr("Analysis options")
                            enabled: !!libraryRoot.analysisJob && !libraryRoot.analysisJob.running
                            onClicked: analyzeOptionsMenu.open()

                            LibraryMenu {
                                id: analyzeOptionsMenu
                                objectName: "libraryAnalyzeOptionsMenu"
                                y: analyzeOptions.height
                                x: analyzeOptions.width - width
                                Design.MenuEntry {
                                    text: qsTr("Only unanalyzed tracks")
                                    onTriggered: libraryRoot.startAnalyzeCurrentView(false)
                                }
                                Design.MenuEntry {
                                    text: qsTr("Re-analyze everything")
                                    onTriggered: libraryRoot.startAnalyzeCurrentView(true)
                                }
                            }
                        }
                    }

                    Design.Button {
                        visible: libraryRoot.workspaceColumnTable && !desktopToolbar.narrow
                        text: qsTr("View")
                        density: "compact"
                        labelSize: 11
                        variant: "outline"
                        Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
                        Layout.alignment: Qt.AlignVCenter
                        onClicked: libraryRoot.openColumnMenu()
                    }

                    StemPreanalysisButton { visible: !libraryRoot.workspaceMode && ctl !== null
                        && libraryRoot.activeTab !== "streaming" && libraryRoot.activeTab !== "health" }

                    Design.Button {
                        visible: libraryRoot.workspaceMode && workspaceTools.actions.length > 0
                        text: qsTr("Actions")
                        density: "compact"
                        labelSize: 11
                        variant: "outline"
                        Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
                        Layout.alignment: Qt.AlignVCenter
                        onClicked: libraryRoot._popupMenuAt(workspaceTools)
                    }

                    Item { Layout.fillWidth: true }

                    AioViewToggle {
                        objectName: "aioLibraryViewToggle"
                        visible: libraryRoot.touchMode && (libraryRoot.activeTab === "library"
                            || libraryRoot.activeTab === "playlist" || libraryRoot._varlistTabs.includes(libraryRoot.activeTab))
                    }

                    // ── View mode toggle ───────────────────────────────────
                    Rectangle {
                        Layout.preferredWidth: libraryRoot.touchMode ? 72 : 54
                        Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
                        Layout.alignment: Qt.AlignVCenter
                        radius: 0
                        color: Design.UiTheme.panelInset
                        border.color: libraryRoot.borderSub; border.width: 1
                        clip: true
                        visible: !libraryRoot.touchMode && !libraryRoot.workspaceMode

                        Row {
                            anchors.fill: parent
                            anchors.margins: parent.border.width

                            Rectangle {
                                width: parent.width / 2; height: parent.height
                                color: libraryRoot.trackViewMode === "compact" ? Design.UiTheme.blueDim : "transparent"
                                Behavior on color { ColorAnimation { duration: 120 } }

                                Text {
                                    anchors.centerIn: parent; text: "≡"
                                    color: libraryRoot.trackViewMode === "compact" ? libraryRoot.accentBlueLt : libraryRoot.textSecond
                                    font.pixelSize: window.sp(12)
                                }
                                MouseArea {
                                    anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                                    onClicked: libraryRoot.viewMode = "compact"
                                }
                            }

                            Rectangle {
                                width: parent.width / 2; height: parent.height
                                color: libraryRoot.trackViewMode === "normal" ? Design.UiTheme.blueDim : "transparent"
                                Behavior on color { ColorAnimation { duration: 120 } }

                                Text {
                                    anchors.centerIn: parent; text: "▤"
                                    color: libraryRoot.trackViewMode === "normal" ? libraryRoot.accentBlueLt : libraryRoot.textSecond
                                    font.pixelSize: window.sp(12)
                                }
                                MouseArea {
                                    anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                                    onClicked: libraryRoot.viewMode = "normal"
                                }
                            }
                        }
                    }

                    // ── Search field ───────────────────────────────────────
                    Design.ControlFrame {
                        Layout.fillWidth: libraryRoot.workspaceMode
                        Layout.minimumWidth: libraryRoot.workspaceMode ? 78 : 0
                        Layout.maximumWidth: libraryRoot.workspaceMode ? 320 : Infinity
                        Layout.preferredWidth: libraryRoot.touchMode
                                                   ? Math.min(360, Math.max(200, parent.width * 0.45))
                                                   : Math.min(260, Math.max(150, parent.width * 0.28))
                        Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
                        Layout.alignment: Qt.AlignVCenter
                        color: libraryRoot.bgBase
                        focused: searchField.activeFocus
                        border.color: searchField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub
                        border.width: 1

                        Design.UiIcon {
                            anchors.left: parent.left
                            anchors.leftMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            kind: "search"
                            width: Design.UiTheme.iconSmall
                            height: width
                            ink: searchField.activeFocus ? Design.UiTheme.focus : libraryRoot.textMeta
                        }

                        // Placeholder text
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left; anchors.leftMargin: 27
                            text: "Search tracks…"
                            color: libraryRoot.textDim
                            font.pixelSize: window.sp(12)
                            visible: !searchField.activeFocus && searchField.text.length === 0
                        }

                        // Clear button
                        Rectangle {
                            anchors.right: parent.right; anchors.rightMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            width: libraryRoot.touchMode ? 40 : 20
                            height: parent.height
                            z: 2
                            radius: 0
                            color: clearHover.containsMouse ? Design.UiTheme.panelRaised : "transparent"
                            visible: searchField.text.length > 0
                            Behavior on color { ColorAnimation { duration: 100 } }

                            Design.UiIcon {
                                anchors.centerIn: parent
                                kind: "close"
                                width: Design.UiTheme.iconSmall
                                height: width
                                ink: libraryRoot.textMeta
                            }
                            MouseArea {
                                id: clearHover; anchors.fill: parent
                                hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                onClicked: libraryRoot.searchText = ""
                            }
                        }

                        TextField {
                            id: searchField
                            anchors.fill: parent
                            selectByMouse: true; color: libraryRoot.textPrimary
                            Accessible.name: qsTr("Search tracks")
                            placeholderText: ""; font.pixelSize: window.sp(12)
                            leftPadding: 27
                            rightPadding: searchField.text.length > 0 ? (libraryRoot.touchMode ? 48 : 30) : 8
                            topPadding: 0; bottomPadding: 0
                            onTextEdited: libraryRoot.searchText = text
                            text: libraryRoot.searchText
                            ToolTip.visible: hovered && text.length === 0
                            ToolTip.delay: 800
                            ToolTip.text: "artist:  title:=  bpm:120-128  ~bpm:124  key:8A  ~key:8A  ~deck\n"
                                        + "added:<7d  rating:>=4  color:rot  tag:  is:duplicate  is:missing  health:noinfo\n"
                                        + "-exclude   a | b  or   \"exact phrase\""
                            background: Item {}

                            onActiveFocusChanged: {
                                if (activeFocus)
                                    libraryRoot.focusedPanel = "search"
                                else if (libraryRoot.focusedPanel === "search")
                                    libraryRoot.focusedPanel = "tracks"
                            }
                            Keys.onEscapePressed: {
                                focus = false
                                libraryRoot.forceActiveFocus()
                            }
                            Keys.onTabPressed: (event) => {
                                focus = false
                                libraryRoot.cyclePanel(1)
                                event.accepted = true
                            }
                            Keys.onBacktabPressed: (event) => {
                                focus = false
                                libraryRoot.cyclePanel(-1)
                                event.accepted = true
                            }
                        }
                    }

                    // ── Filter button (library tab) ────────────────────────
                    Design.IconButton {
                        Layout.preferredWidth: libraryRoot.touchMode ? 44 : 30
                        Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
                        Layout.alignment: Qt.AlignVCenter
                        density: "compact"
                        glyph: "filter"
                        variant: "outline"
                        emphasized: libraryRoot.filterPanelOpen || libraryRoot.filtersActive
                        Accessible.name: qsTr("Track filters")
                        ToolTip.visible: hovered
                        ToolTip.text: Accessible.name
                        visible: libraryRoot.activeTab === "library"
                        onClicked: libraryRoot.filterPanelOpen = !libraryRoot.filterPanelOpen
                    }

                    // ── Smart collection edit (smartcoll tab) ─────────────
                    Rectangle {
                        Layout.preferredWidth: 30
                        Layout.preferredHeight: 26
                        Layout.alignment: Qt.AlignVCenter
                        radius: 0
                        color: scEditMa.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                        border.color: libraryRoot.borderSub; border.width: 1
                        visible: libraryRoot.activeTab === "smartcoll"
                                 && libraryRoot.currentSmartCollectionId !== ""

                        Text {
                            anchors.centerIn: parent; text: "✎"
                            color: libraryRoot.textSecond; font.pixelSize: window.sp(11)
                        }
                        MouseArea {
                            id: scEditMa; anchors.fill: parent; hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                var sc = libraryRoot.smartCollections.find(function(s) {
                                    return s.id === libraryRoot.currentSmartCollectionId
                                })
                                if (sc) libraryRoot.openSmartCollEditor(sc)
                            }
                        }
                    }

                    Rectangle {
                        Layout.preferredWidth: 30
                        Layout.preferredHeight: 26
                        Layout.alignment: Qt.AlignVCenter
                        radius: 0
                        color: scRefreshMa.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                        border.color: libraryRoot.borderSub; border.width: 1
                        visible: libraryRoot.activeTab === "smartcoll"
                                 && libraryRoot.currentSmartCollectionId !== ""

                        Text {
                            anchors.centerIn: parent; text: "↻"
                            color: libraryRoot.textSecond; font.pixelSize: window.sp(13)
                        }
                        MouseArea {
                            id: scRefreshMa; anchors.fill: parent; hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: libraryRoot.loadSmartCollectionTracks(libraryRoot.currentSmartCollectionId)
                        }
                    }
                }
            }

            Rectangle {
                id: analysisStatus
                objectName: "libraryAnalysisStatus"
                Layout.fillWidth: true
                implicitHeight: analysisStatusContent.implicitHeight + 2 * Design.UiTheme.space2
                visible: libraryRoot.analysisJob !== null
                    && (libraryRoot.analysisJob.running || (libraryRoot.analysisJob.lastResult || "").length > 0)
                color: Design.UiTheme.panelInset

                RowLayout {
                    id: analysisStatusContent
                    anchors.fill: parent
                    anchors.leftMargin: Design.UiTheme.space4
                    anchors.rightMargin: Design.UiTheme.space4
                    anchors.topMargin: Design.UiTheme.space2
                    anchors.bottomMargin: Design.UiTheme.space2
                    spacing: Design.UiTheme.space4

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: Design.UiTheme.space1

                        Text {
                            id: analysisStageLabel
                            objectName: "libraryAnalysisStage"
                            Layout.fillWidth: true
                            readonly property var job: libraryRoot.analysisJob
                            text: !job ? "" : job.running
                                ? (job.currentStage || qsTr("Preparing analysis")) : (job.lastResult || "")
                            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                            maximumLineCount: 2
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                            color: libraryRoot.textPrimary
                            font.pixelSize: window.sp(11)
                        }

                        Text {
                            id: analysisDetailLabel
                            objectName: "libraryAnalysisDetail"
                            Layout.fillWidth: true
                            readonly property var job: libraryRoot.analysisJob
                            visible: !!job && job.running && text.length > 0
                            text: !job || !job.running ? "" : [job.currentTitle,
                                job.beatResult || qsTr("Selected · %1").arg(job.currentEngine || libraryRoot.selectedBeatEngineLabel)]
                                .filter(value => !!value).join(" · ")
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                            color: libraryRoot.textSecond
                            font.pixelSize: window.sp(10)
                        }
                    }

                    Text {
                        visible: !!libraryRoot.analysisJob && libraryRoot.analysisJob.running
                        text: visible ? qsTr("%1/%2 · %3%")
                            .arg(Math.min(libraryRoot.analysisJob.completed + 1, libraryRoot.analysisJob.total))
                            .arg(libraryRoot.analysisJob.total)
                            .arg(Math.round(libraryRoot.analysisJob.progress * 100)) : ""
                        color: libraryRoot.textSecond
                        font.family: Design.UiTheme.numericFontFamily
                        font.pixelSize: window.sp(10)
                    }

                    Design.Button {
                        variant: "ghost"
                        text: qsTr("Close")
                        visible: !!libraryRoot.analysisJob && !libraryRoot.analysisJob.running
                            && (libraryRoot.analysisJob.lastResult || "").length > 0
                        onClicked: libraryRoot.analysisJob.clearLastResult()
                    }
                }

                HoverHandler { id: analysisStatusHover }
                ToolTip.visible: analysisStatusHover.hovered
                    && (analysisStageLabel.truncated || analysisDetailLabel.truncated)
                ToolTip.delay: 400
                ToolTip.text: [analysisStageLabel.text, analysisDetailLabel.text]
                    .filter(value => !!value).join("\n")
            }

            // ── Filter panel (library) ─────────────────────────────────────
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: libraryRoot.filterPanelOpen && libraryRoot.activeTab === "library" ? 34 : 0
                visible: libraryRoot.filterPanelOpen && libraryRoot.activeTab === "library"
                color: Design.UiTheme.panel
                clip: true

                Rectangle {
                    anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                    height: 1; color: libraryRoot.borderMain
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14; anchors.rightMargin: 12
                    spacing: 8

                    Text {
                        text: "BPM"
                        color: libraryRoot.textSecond
                        font.pixelSize: window.sp(10)
                    }

                    Rectangle {
                        Layout.preferredWidth: 52; Layout.preferredHeight: 24
                        radius: 0; color: Design.UiTheme.panelInset
                        border.color: filterBpmMinField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub
                        border.width: 1
                        TextField {
                            id: filterBpmMinField
                            anchors.fill: parent
                            color: libraryRoot.textPrimary
                            font.pixelSize: window.sp(10)
                            placeholderText: "min"
                            horizontalAlignment: Text.AlignHCenter
                            background: Item {}
                            text: libraryModel && libraryModel.filterBpmMin > 0
                                  ? String(libraryModel.filterBpmMin) : ""
                            onEditingFinished: {
                                if (libraryModel && (!libraryRoot.workspaceMode || visible))
                                    libraryModel.setFilterBpmMin(parseFloat(text) || 0)
                            }
                        }
                    }

                    Text { text: "–"; color: libraryRoot.textDim; font.pixelSize: window.sp(10) }

                    Rectangle {
                        Layout.preferredWidth: 52; Layout.preferredHeight: 24
                        radius: 0; color: Design.UiTheme.panelInset
                        border.color: filterBpmMaxField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub
                        border.width: 1
                        TextField {
                            id: filterBpmMaxField
                            anchors.fill: parent
                            color: libraryRoot.textPrimary
                            font.pixelSize: window.sp(10)
                            placeholderText: "max"
                            horizontalAlignment: Text.AlignHCenter
                            background: Item {}
                            text: libraryModel && libraryModel.filterBpmMax > 0
                                  ? String(libraryModel.filterBpmMax) : ""
                            onEditingFinished: {
                                if (libraryModel)
                                    libraryModel.setFilterBpmMax(parseFloat(text) || 0)
                            }
                        }
                    }

                    Text {
                        text: "Key"
                        color: libraryRoot.textSecond
                        font.pixelSize: window.sp(10)
                        Layout.leftMargin: 6
                    }

                    Rectangle {
                        Layout.preferredWidth: 56; Layout.preferredHeight: 24
                        radius: 0; color: Design.UiTheme.panelInset
                        border.color: filterKeyField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub
                        border.width: 1
                        TextField {
                            id: filterKeyField
                            anchors.fill: parent
                            color: libraryRoot.accentKey
                            font.pixelSize: window.sp(10)
                            placeholderText: "e.g. Am"
                            leftPadding: 6
                            background: Item {}
                            text: libraryModel ? libraryModel.filterKey : ""
                            onEditingFinished: {
                                if (libraryModel) libraryModel.setFilterKey(text.trim())
                            }
                        }
                    }

                    Text {
                        text: "Genre"
                        color: libraryRoot.textSecond
                        font.pixelSize: window.sp(10)
                    }

                    Rectangle {
                        Layout.preferredWidth: 90; Layout.preferredHeight: 24
                        radius: 0; color: Design.UiTheme.panelInset
                        border.color: filterGenreField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub
                        border.width: 1
                        TextField {
                            id: filterGenreField
                            anchors.fill: parent
                            color: libraryRoot.textPrimary
                            font.pixelSize: window.sp(10)
                            placeholderText: "genre"
                            leftPadding: 6
                            background: Item {}
                            text: libraryModel ? libraryModel.filterGenre : ""
                            onEditingFinished: {
                                if (libraryModel) libraryModel.setFilterGenre(text.trim())
                            }
                        }
                    }

                    Text {
                        text: "★ min"
                        color: libraryRoot.textSecond
                        font.pixelSize: window.sp(10)
                    }

                    Rectangle {
                        Layout.preferredWidth: 36; Layout.preferredHeight: 24
                        radius: 0; color: Design.UiTheme.panelInset
                        border.color: filterRatingField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub
                        border.width: 1
                        TextField {
                            id: filterRatingField
                            anchors.fill: parent
                            color: Design.UiTheme.cue
                            font.pixelSize: window.sp(10)
                            placeholderText: "0"
                            horizontalAlignment: Text.AlignHCenter
                            background: Item {}
                            text: libraryModel && libraryModel.filterRatingMin > 0
                                  ? String(libraryModel.filterRatingMin) : ""
                            onEditingFinished: {
                                if (libraryModel)
                                    libraryModel.setFilterRatingMin(parseInt(text) || 0)
                            }
                        }
                    }

                    Item { Layout.fillWidth: true }

                    Rectangle {
                        Layout.preferredWidth: 64; Layout.preferredHeight: 24
                        radius: 0
                        color: clearFiltersMa.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                        border.color: libraryRoot.borderSub; border.width: 1
                        visible: libraryRoot.filtersActive

                        Text {
                            anchors.centerIn: parent
                            text: "Reset"
                            color: libraryRoot.textMeta
                            font.pixelSize: window.sp(10)
                        }
                        MouseArea {
                            id: clearFiltersMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                if (libraryModel) libraryModel.clearFilters()
                                filterBpmMinField.text = ""
                                filterBpmMaxField.text = ""
                                filterKeyField.text = ""
                                filterGenreField.text = ""
                                filterRatingField.text = ""
                            }
                        }
                    }
                }
            }

            // ── View area ──────────────────────────────────────────────────
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                // Focus indicator — top accent line when track list is focused
                Rectangle {
                    anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
                    height: libraryRoot.workspaceMode ? 1 : 2
                    color: libraryRoot.workspaceMode ? Design.UiTheme.borderStrong : libraryRoot.accentGreen
                    visible: libraryRoot.aioCursorTracksActive
                             && libraryRoot.focusedPanel === "tracks"
                    z: 200
                }

                // ════════════════════════════════════════════════
                // A) DB LIBRARY VIEW
                // ════════════════════════════════════════════════
                Rectangle {
                    id: libraryDbView
                    anchors.fill: parent
                    color: libraryRoot.bgBase
                    visible: libraryRoot.activeTab === "library"

                    onVisibleChanged: {
                        if (libraryModel)
                            libraryModel.setFilterText(visible ? libraryRoot.searchText : "")
                    }
                    Connections {
                        target: libraryRoot
                        function onSearchTextChanged() {
                            if (libraryDbView.visible && libraryModel)
                                libraryModel.setFilterText(libraryRoot.searchText)
                        }
                    }

                    Row {
                        anchors.fill: parent
                        spacing: 0

                        AioBrowsePicker {
                            id: libBrowsePicker
                            width: libraryRoot.aioLibSplitBrowse && !libraryRoot.aioBrowseDrilled
                                   ? Math.round(libraryDbView.width * 0.34) : 0
                            height: parent.height
                            visible: width > 0
                            categoryLabel: libraryRoot.aioBrowsePickerTitle()
                            entries: libraryRoot.aioBrowsePickerItems()
                            focusKey: libraryRoot.aioBrowseFocusKey
                        }

                        Item {
                            id: libTrackPane
                            width: parent.width - libBrowsePicker.width
                            height: parent.height

                    // ── Column headers ─────────────────────────────────────
                    Rectangle {
                        id: libHeader
                        anchors.top: libTrackPane.top
                        anchors.left: libTrackPane.left
                        anchors.right: libTrackPane.right
                        height: libraryRoot.trackViewMode === "normal" ? 0 : libraryRoot.hdrH
                        visible: libraryRoot.trackViewMode === "compact"
                                && (!libraryRoot.aioLibSplitBrowse || libraryRoot.aioBrowseDrilled)
                        color: libraryRoot.bgHeader

                        Rectangle {
                            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                            height: 1; color: libraryRoot.borderMain
                        }

                        WorkspaceColumnHeader {
                            anchors.fill: parent
                            visible: libraryRoot.workspaceColumnTable
                            playlist: false
                        }

                        Row {
                            visible: !libraryRoot.workspaceColumnTable
                            anchors.fill: parent; anchors.leftMargin: 6

                            Item {
                                width: libraryRoot.colStatus; height: parent.height
                                Text { anchors.centerIn: parent; text: "●"; color: libraryRoot.textDim; font.pixelSize: window.sp(8) }
                            }

                            // TITEL — resizable
                            Item {
                                id: titleHeaderCell
                                width: libraryRoot.colTitle(libTrackPane.width)
                                height: parent.height

                                SortHeader { width: parent.width; height: parent.height; field: "title"; label: "TITLE" }

                                // Resize handle on right edge
                                Rectangle {
                                    id: titleResizeHandle
                                    anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom
                                    width: 6; color: "transparent"

                                    Rectangle {
                                        anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom
                                        width: 1
                                        color: resizeMa.containsMouse || resizeMa.pressed ? Design.UiTheme.borderHover : libraryRoot.borderSub
                                    }

                                    MouseArea {
                                        id: resizeMa; anchors.fill: parent
                                        hoverEnabled: true; cursorShape: Qt.SizeHorCursor
                                        property real startX: 0
                                        property real startFrac: 0
                                        onPressed: (mouse) => {
                                            startX = mapToItem(libraryDbView, mouse.x, 0).x
                                            startFrac = libraryRoot.titleFraction
                                        }
                                        onPositionChanged: (mouse) => {
                                            if (!pressed) return
                                            var dx = mapToItem(libraryDbView, mouse.x, 0).x - startX
                                            var fw = libraryRoot.flexWidth(libTrackPane.width)
                                            if (fw <= 0) return
                                            var newFrac = startFrac + dx / fw
                                            libraryRoot.titleFraction = Math.max(0.2, Math.min(0.8, newFrac))
                                        }
                                        onReleased: libraryRoot.saveWorkspacePanelSetting("libraryTitleFraction", libraryRoot.titleFraction)
                                    }
                                }
                            }

                            SortHeader { width: libraryRoot.colArtist(libTrackPane.width); height: parent.height; field: "artist"; label: "ARTIST" }
                            SortHeader { width: libraryRoot.colTime;  height: parent.height; field: "time";    label: "TIME";    centerAlign: true }
                            SortHeader { width: libraryRoot.colBpm;   height: parent.height; field: "bpm";     label: "BPM";     centerAlign: true }
                            SortHeader { width: libraryRoot.colKey;   height: parent.height; field: "key";     label: "KEY";     centerAlign: true }
                            SortHeader { width: libraryRoot.bitrateColumnWidth(libTrackPane.width); visible: width > 0; height: parent.height; field: "kbps";    label: "KBPS";    centerAlign: true; isLast: true }
                        }
                    }

                    // ── Normal-view sort bar ───────────────────────────────
                    Rectangle {
                        id: libSortBar
                        anchors.top: libHeader.bottom
                        anchors.left: libTrackPane.left
                        anchors.right: libTrackPane.right
                        height: libraryRoot.trackViewMode === "normal" ? (libraryRoot.touchMode ? 44 : 30) : 0
                        visible: libraryRoot.trackViewMode === "normal"
                                || (libraryRoot.aioLibSplitBrowse && !libraryRoot.aioBrowseDrilled
                                    && libraryRoot.aioBrowseFocusKey.length > 0)
                        color: libraryRoot.bgHeader
                        clip: true

                        Rectangle {
                            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                            height: 1; color: libraryRoot.borderMain
                        }

                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left; anchors.leftMargin: 10
                            spacing: 5

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Sort")
                                color: Design.UiTheme.textMuted
                                font.pixelSize: Design.UiTheme.fontMetadata
                            }
                            Rectangle {
                                width: 1; height: 12; color: libraryRoot.borderMain
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            SortPill {
                                label: "Title"; ascending: libraryModel ? libraryModel.sortAscending : true
                                isActive: libraryModel ? libraryModel.sortField === "title" : false
                                onTapped: if (libraryModel) libraryModel.toggleSort("title")
                            }
                            SortPill {
                                label: "Artist"; ascending: libraryModel ? libraryModel.sortAscending : true
                                isActive: libraryModel ? libraryModel.sortField === "artist" : false
                                onTapped: if (libraryModel) libraryModel.toggleSort("artist")
                            }
                            SortPill {
                                label: "Duration"; ascending: libraryModel ? libraryModel.sortAscending : true
                                isActive: libraryModel ? libraryModel.sortField === "time" : false
                                onTapped: if (libraryModel) libraryModel.toggleSort("time")
                            }
                            SortPill {
                                label: "BPM"; ascending: libraryModel ? libraryModel.sortAscending : true
                                isActive: libraryModel ? libraryModel.sortField === "bpm" : false
                                onTapped: if (libraryModel) libraryModel.toggleSort("bpm")
                            }
                            SortPill {
                                label: "Key"; ascending: libraryModel ? libraryModel.sortAscending : true
                                isActive: libraryModel ? libraryModel.sortField === "key" : false
                                onTapped: if (libraryModel) libraryModel.toggleSort("key")
                            }
                        }
                    }

                    AioLoadBar {
                        id: libAioLoadBar
                        fullTrackView: !libraryRoot.aioLibSplitBrowse
                                       || libraryRoot.aioBrowseDrilled
                        anchors.top: libSortBar.bottom
                        anchors.left: libTrackPane.left
                        anchors.right: libTrackPane.right
                    }

                    // ── Track list ─────────────────────────────────────────
                    ListView {
                        id: libTrackList
                        anchors.top: libAioLoadBar.bottom
                        anchors.left: libTrackPane.left
                        anchors.right: libTrackPane.right
                        anchors.bottom: libTrackPane.bottom
                        anchors.bottomMargin: libraryRoot.previewBarReserve
                        clip: true
                        model: libraryModel ? libraryModel : null
                        ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                        onMovementStarted: libraryRoot.closeAllSwipes()
                        onFlickStarted: libraryRoot.closeAllSwipes()

                        delegate: TrackRow {
                            required property int    index
                            required property string trackId
                            required property string title
                            required property string artist
                            required property int    durationSec
                            required property real   bpm
                            required property string key
                            required property int    bitrateKbps
                            required property bool   isAnalyzed
                            required property string libraryStatus
                            required property string filePath
                            required property string trackColor
                            required property int    rating
                            required property string album
                            required property string genre
                            required property string comment
                            required property int    playCount
                            rowIndex: index
                            rowTrackId: trackId
                            rowTitle: title
                            rowArtist: artist
                            rowAlbum: album
                            rowGenre: genre
                            rowComment: comment
                            rowTrackPlayCount: playCount
                            rowDurationSec: durationSec
                            rowBpm: bpm
                            rowKey: key
                            rowBitrateKbps: bitrateKbps
                            rowIsAnalyzed: isAnalyzed
                            rowStatus: libraryStatus
                            rowFilePath: filePath
                            rowColor: trackColor
                            rowRating: rating
                            width: ListView.view.width
                            viewWidth: ListView.view.width
                        }

                        // Empty state
                        Column {
                            anchors.centerIn: parent
                            visible: libTrackList.count === 0
                            spacing: 10
                            Design.UiIcon {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 32; height: 32
                                kind: libraryRoot.searchText.length > 0 || libraryRoot.filtersActive ? "search" : "music"
                                ink: libraryRoot.textMuted
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                font.weight: Font.Medium
                                text: libraryRoot.aioLibSplitBrowse && !libraryRoot.aioBrowseDrilled
                                      && libraryRoot.aioBrowseFocusKey.length === 0
                                      ? "Choose artist"
                                      : (libraryRoot.aioLibSplitBrowse && !libraryRoot.aioBrowseDrilled
                                         ? "No results"
                                         : searchText.length > 0 || filtersActive ? "No matching tracks" : "Library is empty")
                                color: libraryRoot.textDim; font.pixelSize: window.sp(12)
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                visible: !(libraryRoot.aioLibSplitBrowse && !libraryRoot.aioBrowseDrilled
                                           && libraryRoot.aioBrowseFocusKey.length === 0)
                                text: libraryRoot.searchText.length > 0 || libraryRoot.filtersActive
                                      ? "Change the search or clear filters to see more tracks"
                                      : "Choose a source to browse your music"
                                color: libraryRoot.textDim; font.pixelSize: window.sp(10)
                            }
                            Design.Button {
                                anchors.horizontalCenter: parent.horizontalCenter
                                visible: libraryRoot.workspaceMode
                                    && (libraryRoot.searchText.length > 0 || libraryRoot.filtersActive)
                                variant: "outline"
                                text: qsTr("Clear search and filters")
                                onClicked: {
                                    libraryRoot.searchText = ""
                                    if (libraryModel) libraryModel.clearFilters()
                                }
                            }
                        }
                    }
                        } // libTrackPane
                    } // Row
                }

                // ════════════════════════════════════════════════
                // B) PLAYLIST VIEW
                // ════════════════════════════════════════════════
                Rectangle {
                    id: playlistView
                    anchors.fill: parent
                    color: libraryRoot.bgBase
                    visible: libraryRoot.activeTab === "playlist"

                    Row {
                        anchors.fill: parent
                        spacing: 0

                        AioBrowsePicker {
                            id: plBrowsePicker
                            width: libraryRoot.aioPlaylistSplitBrowse && !libraryRoot.aioBrowseDrilled
                                   ? Math.round(playlistView.width * 0.34) : 0
                            height: parent.height
                            visible: width > 0
                            categoryLabel: libraryRoot.aioBrowsePickerTitle()
                            entries: libraryRoot.aioBrowsePickerItems()
                            focusKey: libraryRoot.aioBrowseFocusKey
                        }

                        Item {
                            id: plTrackPane
                            width: parent.width - plBrowsePicker.width
                            height: parent.height

                    // ── Column headers ────────────────────────────────────
                    Rectangle {
                        id: plHeader
                        anchors.top: plTrackPane.top
                        anchors.left: plTrackPane.left
                        anchors.right: plTrackPane.right
                        height: libraryRoot.trackViewMode === "normal" ? 0 : libraryRoot.hdrH
                        visible: libraryRoot.trackViewMode === "compact"
                                && (!libraryRoot.aioPlaylistSplitBrowse || libraryRoot.aioBrowseDrilled)
                        color: libraryRoot.bgHeader

                        Rectangle {
                            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                            height: 1; color: libraryRoot.borderMain
                        }

                        WorkspaceColumnHeader {
                            anchors.fill: parent
                            visible: libraryRoot.workspaceColumnTable
                            playlist: true
                        }

                        Row {
                            visible: !libraryRoot.workspaceColumnTable
                            anchors.fill: parent; anchors.leftMargin: 6

                            Item {
                                width: libraryRoot.colStatus; height: parent.height
                                Text { anchors.centerIn: parent; text: "●"; color: libraryRoot.textDim; font.pixelSize: window.sp(8) }
                            }

                            Item {
                                width: libraryRoot.colTitle(playlistView.width); height: parent.height
                                SortHeader { width: parent.width; height: parent.height; field: "title"; label: "TITLE"; playlistMode: true }
                                Rectangle {
                                    anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom
                                    width: 6; color: "transparent"
                                    Rectangle {
                                        anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom
                                        width: 1
                                        color: plResizeMa.containsMouse || plResizeMa.pressed ? Design.UiTheme.borderHover : libraryRoot.borderSub
                                    }
                                    MouseArea {
                                        id: plResizeMa; anchors.fill: parent
                                        hoverEnabled: true; cursorShape: Qt.SizeHorCursor
                                        property real startX: 0; property real startFrac: 0
                                        onPressed: (mouse) => { startX = mapToItem(playlistView, mouse.x, 0).x; startFrac = libraryRoot.titleFraction }
                                        onPositionChanged: (mouse) => {
                                            if (!pressed) return
                                            var dx = mapToItem(playlistView, mouse.x, 0).x - startX
                                            var fw = libraryRoot.flexWidth(playlistView.width)
                                            if (fw > 0) libraryRoot.titleFraction = Math.max(0.2, Math.min(0.8, startFrac + dx / fw))
                                        }
                                        onReleased: libraryRoot.saveWorkspacePanelSetting("libraryTitleFraction", libraryRoot.titleFraction)
                                    }
                                }
                            }

                            SortHeader { width: libraryRoot.colArtist(playlistView.width); height: parent.height; field: "artist";      label: "ARTIST"; playlistMode: true }
                            SortHeader { width: libraryRoot.colTime;  height: parent.height; field: "durationSec"; label: "TIME";       centerAlign: true; playlistMode: true }
                            SortHeader { width: libraryRoot.colBpm;   height: parent.height; field: "bpm";         label: "BPM";        centerAlign: true; playlistMode: true }
                            SortHeader { width: libraryRoot.colKey;   height: parent.height; field: "key";         label: "KEY";        centerAlign: true; playlistMode: true }
                            SortHeader { width: libraryRoot.bitrateColumnWidth(plHeader.width); visible: width > 0; height: parent.height; field: "bitrateKbps"; label: "KBPS";       centerAlign: true; isLast: true; playlistMode: true }
                        }
                    }

                    // ── Normal-view sort bar ───────────────────────────────
                    Rectangle {
                        id: plSortBar
                        anchors.top: plHeader.bottom
                        anchors.left: plTrackPane.left
                        anchors.right: plTrackPane.right
                        height: libraryRoot.trackViewMode === "normal" ? (libraryRoot.touchMode ? 44 : 30) : 0
                        visible: libraryRoot.trackViewMode === "normal"
                                || (libraryRoot.aioPlaylistSplitBrowse && !libraryRoot.aioBrowseDrilled
                                    && libraryRoot.aioBrowseFocusKey.length > 0)
                        color: libraryRoot.bgHeader
                        clip: true

                        Rectangle {
                            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                            height: 1; color: libraryRoot.borderMain
                        }

                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left; anchors.leftMargin: 10
                            spacing: 5

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Sort")
                                color: Design.UiTheme.textMuted
                                font.pixelSize: Design.UiTheme.fontMetadata
                            }
                            Rectangle {
                                width: 1; height: 12; color: libraryRoot.borderMain
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            SortPill {
                                label: "Title"; ascending: libraryRoot.playlistSortAscending
                                isActive: libraryRoot.playlistSortField === "title"
                                onTapped: libraryRoot.togglePlaylistSort("title")
                            }
                            SortPill {
                                label: "Artist"; ascending: libraryRoot.playlistSortAscending
                                isActive: libraryRoot.playlistSortField === "artist"
                                onTapped: libraryRoot.togglePlaylistSort("artist")
                            }
                            SortPill {
                                label: "Duration"; ascending: libraryRoot.playlistSortAscending
                                isActive: libraryRoot.playlistSortField === "durationSec"
                                onTapped: libraryRoot.togglePlaylistSort("durationSec")
                            }
                            SortPill {
                                label: "BPM"; ascending: libraryRoot.playlistSortAscending
                                isActive: libraryRoot.playlistSortField === "bpm"
                                onTapped: libraryRoot.togglePlaylistSort("bpm")
                            }
                            SortPill {
                                label: "Key"; ascending: libraryRoot.playlistSortAscending
                                isActive: libraryRoot.playlistSortField === "key"
                                onTapped: libraryRoot.togglePlaylistSort("key")
                            }
                        }
                    }

                    AioLoadBar {
                        id: plAioLoadBar
                        fullTrackView: !libraryRoot.aioPlaylistSplitBrowse
                                       || libraryRoot.aioBrowseDrilled
                        anchors.top: plSortBar.bottom
                        anchors.left: plTrackPane.left
                        anchors.right: plTrackPane.right
                    }

                    ListView {
                        id: plTrackList
                        anchors.top: plAioLoadBar.bottom
                        anchors.left: plTrackPane.left
                        anchors.right: plTrackPane.right
                        anchors.bottom: plTrackPane.bottom
                        anchors.bottomMargin: libraryRoot.previewBarReserve
                        clip: true
                        model: libraryRoot.sortedPlaylistTracks
                        ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                        onMovementStarted: libraryRoot.closeAllSwipes()
                        onFlickStarted: libraryRoot.closeAllSwipes()

                        delegate: TrackRow {
                            required property var    modelData
                            required property int    index
                            readonly property string trackId:    modelData.trackId    ?? ""
                            readonly property string title:      modelData.title      ?? ""
                            readonly property string artist:     modelData.artist     ?? ""
                            readonly property int    durationSec: modelData.durationSec ?? 0
                            readonly property real   bpm:        modelData.bpm        ?? 0
                            readonly property string key:        modelData.key        ?? ""
                            readonly property int    bitrateKbps: modelData.bitrateKbps ?? 0
                            readonly property bool   isAnalyzed: modelData.isAnalyzed ?? false
                            readonly property string filePath:   modelData.filePath   ?? ""
                            readonly property string trackColor: modelData.color      ?? ""
                            readonly property int    trackRating: modelData.rating    ?? 0
                            rowIndex: index
                            rowTrackId: trackId
                            rowTitle: title
                            rowArtist: artist
                            rowAlbum: modelData.album || ""
                            rowGenre: modelData.genre || ""
                            rowComment: modelData.comment || ""
                            rowTrackPlayCount: modelData.playCount || 0
                            rowDurationSec: durationSec
                            rowBpm: bpm
                            rowKey: key
                            rowBitrateKbps: bitrateKbps
                            rowIsAnalyzed: isAnalyzed
                            rowStatus: modelData.libraryStatus || ""
                            rowFilePath: filePath
                            rowColor: trackColor
                            rowRating: trackRating
                            width: ListView.view.width
                            viewWidth: ListView.view.width
                            isPlaylistTrack: true
                            playlistId: libraryRoot.currentPlaylistId
                        }

                        // Empty state
                        Column {
                            anchors.centerIn: parent
                            visible: plTrackList.count === 0
                            spacing: 10
                            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "☰"; color: libraryRoot.textMuted; font.pixelSize: window.sp(42) }
                            Text { anchors.horizontalCenter: parent.horizontalCenter
                                text: libraryRoot.aioPlaylistSplitBrowse && libraryRoot.currentPlaylistId === ""
                                      ? "Choose a playlist on the left"
                                      : "Playlist is empty"
                                color: libraryRoot.textDim; font.pixelSize: window.sp(12) }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: 'Rechtsklick auf einen Track → "Add to playlist"'
                                color: libraryRoot.textDim; font.pixelSize: window.sp(10)
                            }
                        }
                    }
                        } // plTrackPane
                    } // Row
                }

                // ════════════════════════════════════════════════
                // C) VARLIST VIEW  (Favorites / History / Crate / Queue / Smart Collection)
                // ════════════════════════════════════════════════
                Rectangle {
                    id: varlistView
                    anchors.fill: parent
                    color: libraryRoot.bgBase
                    visible: libraryRoot._varlistTabs.indexOf(libraryRoot.activeTab) >= 0

                    // ── Column header (compact mode) ───────────────────────
                    Rectangle {
                        id: varlistHeader
                        anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
                        height: libraryRoot.hdrH
                        color: libraryRoot.bgHeader
                        visible: libraryRoot.trackViewMode === "compact"
                        Rectangle {
                            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                            height: 1; color: libraryRoot.borderMain
                        }
                        Row {
                            anchors.fill: parent; anchors.leftMargin: 6
                            Item { width: libraryRoot.colStatus; height: parent.height
                                Text { anchors.centerIn: parent; text: "●"; color: libraryRoot.textDim; font.pixelSize: window.sp(8) } }
                            Text {
                                width: libraryRoot.colTitle(varlistView.width)
                                anchors.verticalCenter: parent.verticalCenter
                                text: libraryRoot.activeTab === "history" ? "TITLE" : "TITLE"; color: libraryRoot.textDim
                                font.pixelSize: window.sp(9); font.bold: true; font.letterSpacing: 0.8
                            }
                            Text {
                                width: libraryRoot.colArtist(varlistView.width)
                                anchors.verticalCenter: parent.verticalCenter
                                text: "ARTIST"; color: libraryRoot.textDim
                                font.pixelSize: window.sp(9); font.bold: true; font.letterSpacing: 0.8
                            }
                            Text { width: libraryRoot.colTime; anchors.verticalCenter: parent.verticalCenter
                                text: libraryRoot.activeTab === "history" ? "PLAYED" : "TIME"; color: libraryRoot.textDim; font.pixelSize: window.sp(9); font.bold: true; horizontalAlignment: Text.AlignHCenter }
                            Text { width: libraryRoot.colBpm; anchors.verticalCenter: parent.verticalCenter
                                text: "BPM"; color: libraryRoot.textDim; font.pixelSize: window.sp(9); font.bold: true; horizontalAlignment: Text.AlignHCenter }
                            Text { width: libraryRoot.colKey; anchors.verticalCenter: parent.verticalCenter
                                text: "KEY"; color: libraryRoot.textDim; font.pixelSize: window.sp(9); font.bold: true; horizontalAlignment: Text.AlignHCenter }
                        }
                    }

                    // ── Action bar (period selector / action buttons) ───────
                    Rectangle {
                        id: varlistActionBar
                        anchors.top: varlistHeader.visible ? varlistHeader.bottom : parent.top
                        anchors.left: parent.left; anchors.right: parent.right
                        height: 30
                        color: Design.UiTheme.panelInset
                        visible: libraryRoot.activeTab === "history" ||
                                 libraryRoot.activeTab === "crate"   ||
                                 libraryRoot.activeTab === "queue"   ||
                                 libraryRoot.activeTab === "favorites"
                        Rectangle {
                            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                            height: 1; color: libraryRoot.borderMain
                        }

                        // ── History: period tabs ────────────────────────────
                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left; anchors.leftMargin: 10
                            spacing: 4
                            visible: libraryRoot.activeTab === "history"

                            Repeater {
                                model: [
                                    { key: "today", label: "Today" },
                                    { key: "week",  label: "Week" },
                                    { key: "month", label: "Month" },
                                    { key: "all",   label: "All"  }
                                ]
                                Rectangle {
                                    required property var modelData
                                    width: periodLbl.implicitWidth + 16; height: 20; radius: 0
                                    color: libraryRoot.historyPeriod === modelData.key ? Design.UiTheme.blueDim : Design.UiTheme.panelInset
                                    border.color: libraryRoot.historyPeriod === modelData.key ? libraryRoot.accentBlue : libraryRoot.borderSub
                                    border.width: 1
                                    Behavior on color { ColorAnimation { duration: 100 } }
                                    Text {
                                        id: periodLbl
                                        anchors.centerIn: parent
                                        text: modelData.label
                                        color: libraryRoot.historyPeriod === modelData.key ? libraryRoot.accentBlueLt : libraryRoot.textDim
                                        font.pixelSize: window.sp(10)
                                    }
                                    MouseArea {
                                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                                        onClicked: libraryRoot.loadHistory(modelData.key)
                                    }
                                }
                            }
                        }

                        // ── Count label ─────────────────────────────────────
                        Text {
                            anchors.right: varlistActionsRight.left; anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            text: libraryRoot.currentListTracks.length
                                  + (libraryRoot.activeTab === "history"
                                     ? (libraryRoot.currentListTracks.length === 1 ? " play" : " plays")
                                     : (libraryRoot.currentListTracks.length === 1 ? " track" : " tracks"))
                            color: libraryRoot.textDim; font.pixelSize: window.sp(9)
                        }

                        // ── Right-side action buttons ───────────────────────
                        Row {
                            id: varlistActionsRight
                            anchors.right: parent.right; anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 6

                            // Save Crate as Playlist
                            Rectangle {
                                width: implicitWidth + 16; height: 20; radius: 0
                                implicitWidth: saveCrateLbl.implicitWidth
                                color: saveCrateMa.containsMouse ? Design.UiTheme.blueDim : "transparent"
                                border.color: saveCrateMa.containsMouse ? libraryRoot.accentBlue : libraryRoot.borderSub; border.width: 1
                                visible: libraryRoot.activeTab === "crate" && libraryRoot.prepareCrateTracks.length > 0
                                Text { id: saveCrateLbl; anchors.centerIn: parent
                                    text: "→ Playlist"; color: libraryRoot.accentBlue; font.pixelSize: window.sp(9) }
                                MouseArea { id: saveCrateMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                    onClicked: saveCrateDialog.open() }
                            }

                            // Clear Crate
                            Rectangle {
                                width: implicitWidth + 16; height: 20; radius: 0
                                implicitWidth: clearCrateLbl.implicitWidth
                                color: clearCrateMa.containsMouse ? Design.UiTheme.panelRaised : "transparent"
                                border.color: clearCrateMa.containsMouse ? libraryRoot.accentRed : libraryRoot.borderSub; border.width: 1
                                visible: libraryRoot.activeTab === "crate" && libraryRoot.prepareCrateTracks.length > 0
                                Text { id: clearCrateLbl; anchors.centerIn: parent
                                    text: "✕ Clear"; color: libraryRoot.accentRed; font.pixelSize: window.sp(9) }
                                MouseArea { id: clearCrateMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                    onClicked: { if (libraryDb) { libraryDb.clearPrepareCrate(); libraryRoot.loadCrate() } } }
                            }

                            // Clear Queue
                            Rectangle {
                                width: implicitWidth + 16; height: 20; radius: 0
                                implicitWidth: clearQueueLbl.implicitWidth
                                color: clearQueueMa.containsMouse ? Design.UiTheme.panelRaised : "transparent"
                                border.color: clearQueueMa.containsMouse ? libraryRoot.accentRed : libraryRoot.borderSub; border.width: 1
                                visible: libraryRoot.activeTab === "queue" && libraryRoot.queueTracks.length > 0
                                Text { id: clearQueueLbl; anchors.centerIn: parent
                                    text: "✕ Clear"; color: libraryRoot.accentRed; font.pixelSize: window.sp(9) }
                                MouseArea { id: clearQueueMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                    onClicked: { if (libraryDb) { libraryDb.clearQueue(); libraryRoot.loadQueue() } } }
                            }
                        }
                    }

                    AutomixBar {
                        id: varAutomixBar
                        anchors.top: varlistActionBar.visible ? varlistActionBar.bottom
                                   : varlistHeader.visible ? varlistHeader.bottom : parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                    }

                    AioLoadBar {
                        id: varAioLoadBar
                        anchors.top: varAutomixBar.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                    }

                    ListView {
                        id: varlistTrackList
                        anchors.top: varAioLoadBar.bottom
                        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                        anchors.bottomMargin: libraryRoot.previewBarReserve
                        clip: true
                        model: libraryRoot.currentListTracks
                        ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                        onMovementStarted: libraryRoot.closeAllSwipes()
                        onFlickStarted: libraryRoot.closeAllSwipes()

                        delegate: TrackRow {
                            required property var  modelData
                            required property int  index
                            rowIndex:       index
                            rowTrackId:     modelData.trackId  || ""
                            rowTitle:       modelData.title    || ""
                            rowArtist:      modelData.artist   || ""
                            rowDurationSec: modelData.durationSec || 0
                            rowBpm:         modelData.bpm      || 0
                            rowKey:         modelData.key      || ""
                            rowBitrateKbps: modelData.bitrateKbps || 0
                            rowIsAnalyzed:  modelData.isAnalyzed  || false
                            rowStatus: modelData.libraryStatus || ""
                            rowFilePath:    modelData.filePath || ""
                            rowColor:       modelData.color    || ""
                            rowRating:      modelData.rating   || 0
                            rowIsHistory:   libraryRoot.activeTab === "history"
                            rowPlayedAt:    modelData.playedAt || modelData.lastPlayed || 0
                            rowPlayEventIndex: modelData.playEventIndex || 0
                            rowTrackPlayCount: modelData.playCountAtTrack || modelData.playCount || 0
                            rowSourceTab:   libraryRoot.activeTab
                            width: ListView.view.width
                            viewWidth: ListView.view.width
                        }

                        Column {
                            anchors.centerIn: parent
                            visible: varlistTrackList.count === 0
                            spacing: 10
                            Text { anchors.horizontalCenter: parent.horizontalCenter
                                text: libraryRoot.activeTab === "favorites" ? "★"
                                    : libraryRoot.activeTab === "history"   ? "⏱"
                                    : libraryRoot.activeTab === "crate"     ? "⊞"
                                    : libraryRoot.activeTab === "queue"     ? "►" : "◈"
                                color: libraryRoot.textMuted; font.pixelSize: window.sp(42) }
                            Text { anchors.horizontalCenter: parent.horizontalCenter
                                text: libraryRoot.activeTab === "favorites" ? "No favorites yet"
                                    : libraryRoot.activeTab === "history"   ? "No play history"
                                    : libraryRoot.activeTab === "crate"     ? "Prepare crate is empty"
                                    : libraryRoot.activeTab === "queue"     ? "Queue is empty"
                                    : "No tracks match"
                                color: libraryRoot.textDim; font.pixelSize: window.sp(12) }
                        }
                    }
                }

                // ════════════════════════════════════════════════
                // D) FILE BROWSER
                // ════════════════════════════════════════════════
                Rectangle {
                    anchors.fill: parent; color: libraryRoot.bgBase
                    visible: libraryRoot.activeTab === "files"

                    RowLayout {
                        anchors.fill: parent; spacing: 0

                        Rectangle {
                            Layout.preferredWidth: 200; Layout.fillHeight: true
                            color: libraryRoot.bgSidebar

                            Rectangle {
                                anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom
                                width: 1; color: libraryRoot.borderMain
                            }

                            Rectangle {
                                id: folderPaneHdr
                                anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
                                height: libraryRoot.hdrH; color: libraryRoot.bgHeader

                                Rectangle {
                                    anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                                    height: 1; color: libraryRoot.borderMain
                                }
                                Row {
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left; anchors.leftMargin: 10; spacing: 6

                                    Text { text: "FOLDERS"; color: libraryRoot.textSecond; font.pixelSize: window.sp(10); font.bold: true; anchors.verticalCenter: parent.verticalCenter }

                                    Rectangle {
                                        visible: libraryManager ? libraryManager.canNavigateUp : false
                                        width: 20; height: 16; radius: 0
                                        color: upMouse.containsMouse ? Design.UiTheme.panelRaised : "transparent"
                                        anchors.verticalCenter: parent.verticalCenter
                                        Text { anchors.centerIn: parent; text: "↑"; color: libraryRoot.textSecond; font.pixelSize: window.sp(11) }
                                        MouseArea {
                                            id: upMouse; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                            onClicked: if (libraryManager) libraryManager.navigateUp()
                                        }
                                    }
                                    Text {
                                        text: libraryManager ? (libraryManager.currentFolder.split("/").pop() || "/") : ""
                                        color: libraryRoot.textDim; font.pixelSize: window.sp(9)
                                        elide: Text.ElideLeft; width: 110; anchors.verticalCenter: parent.verticalCenter
                                    }
                                }
                            }

                            ListView {
                                anchors.top: folderPaneHdr.bottom; anchors.left: parent.left
                                anchors.right: parent.right; anchors.bottom: parent.bottom
                                clip: true; model: libraryManager ? libraryManager.folders : []
                                ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }

                                delegate: Rectangle {
                                    required property string modelData; required property int index
                                    width: ListView.view.width; height: libraryRoot.rowH
                                    color: "transparent"
                                    Rectangle { anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom; width: 2; color: libraryRoot.accentBlue; visible: false }
                                    Row {
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.left: parent.left; anchors.leftMargin: 10; spacing: 7
                                        Design.UiIcon { kind: "folder"; width: Design.UiTheme.iconSmall; height: width; anchors.verticalCenter: parent.verticalCenter }
                                        Text { text: modelData; color: libraryRoot.textSecond; font.pixelSize: window.sp(11); elide: Text.ElideRight; width: 155; anchors.verticalCenter: parent.verticalCenter }
                                    }
                                    Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; height: 1; color: libraryRoot.borderSub }
                                    MouseArea {
                                        id: folderMouse; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                        onClicked: if (libraryManager) libraryManager.enterFolder(modelData)
                                    }
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0

                            Rectangle {
                                Layout.fillWidth: true; Layout.preferredHeight: libraryRoot.hdrH
                                color: libraryRoot.bgHeader
                                Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; height: 1; color: libraryRoot.borderMain }
                                Text { anchors.verticalCenter: parent.verticalCenter; anchors.left: parent.left; anchors.leftMargin: 10; text: "TRACKS"; color: libraryRoot.textSecond; font.pixelSize: window.sp(10); font.bold: true }
                            }

                            AioLoadBar {
                                objectName: "folderAioLoadBar"
                                Layout.fillWidth: true
                                Layout.preferredHeight: height
                                Layout.maximumHeight: height
                            }

                            ListView {
                                id: trackList
                                Layout.fillWidth: true; Layout.fillHeight: true
                                clip: true; model: libraryRoot.filteredFileTracks
                                ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }

                                delegate: Rectangle {
                                    id: trackDelegate
                                    required property string modelData; required property int index
                                    width: ListView.view.width; height: libraryRoot.rowH
                                    color: libraryRoot.focusedPanel === "tracks" && libraryRoot.fileCursorInFolder && libraryRoot.fileCursorName === modelData ? libraryRoot.bgRowActive : libraryRoot.bgBase
                                    opacity: dragArea.drag.active ? 0.4 : 1.0

                                    Rectangle { anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom; width: 2; color: Design.UiTheme.browserSelectionAccent; visible: libraryRoot.focusedPanel === "tracks" && libraryRoot.fileCursorInFolder && libraryRoot.fileCursorName === modelData }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.left: parent.left; anchors.leftMargin: 12
                                        anchors.right: fileStemBadge.visible ? fileStemBadge.left : parent.right
                                        anchors.rightMargin: 8
                                        text: trackDelegate.modelData; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); elide: Text.ElideRight
                                    }
                                    StemCacheBadge {
                                        id: fileStemBadge
                                        anchors.right: parent.right; anchors.rightMargin: 8
                                        anchors.verticalCenter: parent.verticalCenter
                                        filePath: (libraryManager ? libraryManager.currentFolder : "") + "/" + trackDelegate.modelData
                                    }
                                    Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; height: 1; color: libraryRoot.borderSub }

                                    Item {
                                        id: dragPayload; anchors.fill: parent
                                        Drag.active: dragArea.drag.active
                                        Drag.dragType: Drag.Automatic; Drag.supportedActions: Qt.CopyAction
                                        Drag.hotSpot.x: trackDelegate.width / 2; Drag.hotSpot.y: trackDelegate.height / 2
                                        Drag.mimeData: ({
                                            "application/x-brockdj-track-path": (libraryManager ? libraryManager.currentFolder : "") + "/" + trackDelegate.modelData,
                                            "text/uri-list": "file://" + (libraryManager ? libraryManager.currentFolder : "") + "/" + trackDelegate.modelData,
                                            "text/plain": (libraryManager ? libraryManager.currentFolder : "") + "/" + trackDelegate.modelData
                                        })
                                    }
                                    MouseArea {
                                        id: dragArea; anchors.fill: parent; hoverEnabled: true
                                        cursorShape: drag.active ? Qt.DragMoveCursor : Qt.PointingHandCursor
                                        drag.target: dragPayload; drag.axis: Drag.XAndYAxis; drag.threshold: 6
                                        onPressed: {
                                            libraryRoot.fileCursorName = modelData
                                            libraryRoot.fileCursorFolder = libraryManager ? libraryManager.currentFolder : ""
                                            libraryRoot.focusedPanel = "tracks"
                                            libraryRoot.forceActiveFocus()
                                        }
                                        onDoubleClicked: if (libraryRoot.workspaceMode)
                                            libraryRoot.loadWorkspaceTrack(libraryRoot.getCursorFilePath(), "")
                                        onReleased: { dragPayload.Drag.drop(); dragPayload.x = 0; dragPayload.y = 0 }
                                    }
                                }

                                Text {
                                    anchors.centerIn: parent; visible: trackList.count === 0
                                    text: libraryRoot.searchText.trim().length ? "No matching files" : "No audio files in the selected folder"
                                    color: libraryRoot.textDim; font.pixelSize: window.sp(12)
                                }
                            }
                        }
                    }
                }

                // ════════════════════════════════════════════════
                // D) DEVICE LIBRARY (read-only Rekordbox / generic USB)
                // ════════════════════════════════════════════════
                Rectangle {
                    id: usbDeviceView
                    anchors.fill: parent
                    color: libraryRoot.bgBase
                    visible: libraryRoot.activeTab === "usb"

                    onVisibleChanged: {
                        if (visible && deviceLibraryManager)
                            deviceLibraryManager.setFilterText(libraryRoot.searchText)
                    }
                    Connections {
                        target: libraryRoot
                        function onSearchTextChanged() {
                            if (usbDeviceView.visible && deviceLibraryManager)
                                deviceLibraryManager.setFilterText(libraryRoot.searchText)
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        spacing: 0

                        Rectangle {
                            Layout.preferredWidth: libraryRoot.touchMode ? 0 : 255
                            Layout.minimumWidth: libraryRoot.touchMode ? 0 : 255
                            Layout.maximumWidth: libraryRoot.touchMode ? 0 : 255
                            Layout.fillHeight: true
                            visible: !libraryRoot.touchMode && !libraryRoot.workspaceMode
                            color: libraryRoot.bgSidebar
                            border.color: libraryRoot.borderMain

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: parent.border.width
                                spacing: 0

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 48
                                    color: libraryRoot.bgHeader
                                    Column {
                                        anchors.left: parent.left; anchors.leftMargin: 12
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: 3
                                        Text {
                                            text: deviceLibraryManager && deviceLibraryManager.selectedDeviceId === "local-rb"
                                                  ? qsTr("Local RB Library") : "USB LIBRARY"
                                            color: libraryRoot.textSecond
                                            font.pixelSize: window.sp(9); font.bold: true
                                        }
                                        Text {
                                            text: deviceLibraryManager ? deviceLibraryManager.selectedDeviceName : "No device"
                                            color: libraryRoot.textPrimary
                                            font.pixelSize: window.sp(11); font.bold: true
                                            width: 220; elide: Text.ElideRight
                                        }
                                    }
                                }

                                ListView {
                                    id: usbDevices
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 0
                                    visible: false
                                    clip: true
                                    model: deviceLibraryManager ? deviceLibraryManager.devices : []
                                    delegate: Rectangle {
                                        required property var modelData
                                        required property int index
                                        // Colour the device was given in the exporting library
                                        // software. Used only for the small indicator dot and
                                        // the selection bar — the row itself keeps the standard
                                        // sidebar colours so the list stays calm.
                                        readonly property color deviceAccent: modelData.color
                                            ? modelData.color : libraryRoot.accentBlue
                                        readonly property bool isSelected: deviceLibraryManager
                                            && deviceLibraryManager.selectedDeviceId === modelData.id
                                        width: ListView.view.width; height: 54
                                        color: "transparent"
                                        Rectangle {
                                            anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                                            width: 0; color: deviceAccent
                                            visible: false
                                        }
                                        // The device's own colour, shown as a small dot rather
                                        // than by tinting anything larger.
                                        Rectangle {
                                            id: usbDeviceDot
                                            anchors.left: parent.left; anchors.leftMargin: 13
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: 7; height: 7; radius: 0
                                            visible: modelData.color
                                            color: deviceAccent
                                        }
                                        Column {
                                            anchors.left: usbDeviceDot.visible ? usbDeviceDot.right : parent.left
                                            anchors.leftMargin: usbDeviceDot.visible ? 8 : 13
                                            anchors.right: usbDeviceAction.visible ? usbDeviceAction.left : parent.right
                                            anchors.rightMargin: 8
                                            anchors.verticalCenter: parent.verticalCenter; spacing: 3
                                            Text { text: modelData.name; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); elide: Text.ElideRight; width: parent.width }
                                            Row {
                                                spacing: 7
                                                // Both names matter: the one assigned in the
                                                // exporting software is on the line above, the
                                                // volume label the operating system reports goes
                                                // here — but only when it adds information.
                                                Text {
                                                    visible: modelData.volumeLabel
                                                             && modelData.volumeLabel !== modelData.name
                                                    text: modelData.volumeLabel
                                                    color: libraryRoot.textMeta
                                                    font.pixelSize: window.sp(8)
                                                    elide: Text.ElideRight
                                                    width: visible ? Math.min(implicitWidth, 80) : 0
                                                }
                                                Rectangle {
                                                    width: usbBadge.implicitWidth + 10; height: 15; radius: 0
                                                    color: modelData.badge === "REKORDBOX" ? libraryRoot.bgRowActive : libraryRoot.bgRowEven
                                                    border.color: modelData.badge === "REKORDBOX" ? libraryRoot.accentBlue : libraryRoot.borderHigh
                                                    Text { id: usbBadge; anchors.centerIn: parent; text: modelData.badge; color: modelData.badge === "REKORDBOX" ? libraryRoot.accentBlueLt : libraryRoot.textMeta; font.pixelSize: window.sp(8); font.bold: true }
                                                }
                                                Text { text: modelData.operationPending ? modelData.status : modelData.scanning ? "Scanning library…" : (modelData.trackCount > 0 ? modelData.trackCount + " tracks" : modelData.status); color: libraryRoot.textDim; font.pixelSize: window.sp(8); elide: Text.ElideRight; width: 94 }
                                            }
                                        }
                                        UsbDeviceAction {
                                            id: usbDeviceAction
                                            anchors.right: parent.right
                                            anchors.rightMargin: 8
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: 62
                                            height: 28
                                            device: modelData
                                            onMountRequested: deviceLibraryManager.mountDevice(modelData.id)
                                            onEjectRequested: deviceLibraryManager.ejectDevice(modelData.id)
                                        }
                                        MouseArea {
                                            id: usbDeviceMouse
                                            anchors.left: parent.left; anchors.top: parent.top
                                            anchors.bottom: parent.bottom
                                            anchors.right: usbDeviceAction.visible ? usbDeviceAction.left : parent.right
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                libraryRoot.resetUsbNavigation()
                                                deviceLibraryManager.chooseDevice(modelData.id)
                                            }
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 0
                                    visible: false
                                    color: libraryRoot.borderMain
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 38
                                    visible: deviceLibraryManager && deviceLibraryManager.selectedDeviceReady
                                    color: libraryRoot.usbFocusArea === "source"
                                           && libraryRoot.usbSourceCursorIndex === 0
                                           ? libraryRoot.sidebarSel
                                           : "transparent"
                                    Rectangle {
                                        anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                                        width: 2; color: Design.UiTheme.browserSelectionAccent
                                        visible: libraryRoot.usbFocusArea === "source"
                                                 && libraryRoot.usbSourceCursorIndex === 0
                                    }
                                    Text {
                                        anchors.left: parent.left; anchors.leftMargin: 16
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "♫  All Tracks"
                                        color: libraryRoot.textSecond
                                        font.pixelSize: window.sp(10)
                                        font.bold: true
                                    }
                                    MouseArea {
                                        id: usbAllTracksMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: libraryRoot.selectUsbSource(0)
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 38
                                    visible: deviceLibraryManager && deviceLibraryManager.selectedDeviceReady
                                    color: libraryRoot.usbFocusArea === "source"
                                           && libraryRoot.usbSourceCursorIndex === 1
                                           ? libraryRoot.sidebarSel
                                           : "transparent"
                                    Rectangle {
                                        anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                                        width: 2; color: Design.UiTheme.browserSelectionAccent
                                        visible: libraryRoot.usbFocusArea === "source"
                                                 && libraryRoot.usbSourceCursorIndex === 1
                                    }
                                    Text {
                                        anchors.left: parent.left; anchors.leftMargin: 16
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "▸  Playlists"
                                        color: libraryRoot.textSecond
                                        font.pixelSize: window.sp(10)
                                        font.bold: true
                                    }
                                    MouseArea {
                                        id: usbPlaylistRootMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: libraryRoot.selectUsbSource(1)
                                    }
                                }

                                ListView {
                                    id: usbPlaylists
                                    Layout.fillWidth: true; Layout.fillHeight: true
                                    visible: false
                                    clip: true
                                    model: deviceLibraryManager ? deviceLibraryManager.currentPlaylists : []
                                    delegate: Rectangle {
                                        required property var modelData
                                        width: ListView.view.width; height: 34
                                        color: "transparent"
                                        Text {
                                            anchors.left: parent.left; anchors.leftMargin: 12 + modelData.depth * 14
                                            anchors.right: usbPlaylistCount.left; anchors.verticalCenter: parent.verticalCenter
                                            text: (modelData.folder ? "▾  " : "♫  ") + modelData.name
                                            color: modelData.folder ? libraryRoot.textNav : libraryRoot.textSecond
                                            font.pixelSize: window.sp(10); font.bold: modelData.folder; elide: Text.ElideRight
                                        }
                                        Text { id: usbPlaylistCount; anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter; text: modelData.folder ? "" : modelData.trackCount; color: libraryRoot.textDim; font.pixelSize: window.sp(9) }
                                        MouseArea { id: usbPlaylistMouse; anchors.fill: parent; enabled: false }
                                    }
                                    ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                                }

                                Item {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    visible: true
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
                            TextField {
                                id: usbSearchField
                                objectName: "usbTrackSearch"
                                Layout.fillWidth: true
                                Layout.preferredHeight: libraryRoot.touchMode ? 40 : 32
                                visible: libraryRoot.usbTrackViewVisible
                                placeholderText: qsTr("Search source tracks")
                                text: libraryRoot.searchText
                                selectByMouse: true
                                onTextEdited: libraryRoot.searchText = text
                                onActiveFocusChanged: if (activeFocus) libraryRoot.focusedPanel = "search"
                            }
                            Rectangle {
                                Layout.fillWidth: true; Layout.preferredHeight: libraryRoot.hdrH
                                visible: libraryRoot.usbTrackViewVisible
                                color: libraryRoot.bgHeader
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    Text {
                                        Layout.fillWidth: true
                                        text: libraryRoot.usbBrowseMode === "playlistTracks"
                                            ? (libraryRoot.workspaceMode && libraryRoot.usbPreviewPlaylist
                                                ? libraryRoot.workspaceUsbTrail(libraryRoot.usbPreviewPlaylist)
                                                : (deviceLibraryManager ? deviceLibraryManager.selectedViewName : qsTr("Playlist")))
                                            : qsTr("All Tracks")
                                        textFormat: Text.PlainText
                                        elide: Text.ElideLeft
                                        color: libraryRoot.textPrimary
                                        font.pixelSize: window.sp(11)
                                        font.bold: true
                                    }
                                    Text {
                                        Layout.maximumWidth: parent.width * 0.35
                                        text: deviceLibraryManager ? deviceLibraryManager.statusMessage : ""
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        color: libraryRoot.textDim
                                        font.pixelSize: window.sp(9)
                                    }
                                    AioViewToggle {
                                        objectName: "aioUsbLibraryViewToggle"
                                        visible: libraryRoot.touchMode
                                    }
                                    Design.Button {
                                        objectName: "rbUsbImportButton"
                                        visible: !!libraryRoot.rbUsbImportDevice
                                        enabled: libraryRoot.canImportRbUsb
                                        text: qsTr("Import RB USB")
                                        density: "compact"
                                        onClicked: libraryRoot.openRbUsbImport()
                                    }
                                    Design.Button {
                                        visible: libraryRoot.workspaceColumnTable
                                        text: qsTr("Columns")
                                        density: "compact"
                                        labelSize: 11
                                        onClicked: libraryRoot.openColumnMenu()
                                    }
                                    Design.Button {
                                        visible: libraryRoot.workspaceMode
                                        text: qsTr("Density")
                                        density: "compact"
                                        labelSize: 11
                                        onClicked: libraryRoot._popupMenuAt(workspaceDensityMenu)
                                    }
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true; Layout.preferredHeight: libraryRoot.workspaceColumnTable ? libraryRoot.hdrH : 30
                                visible: libraryRoot.usbTrackViewVisible
                                color: libraryRoot.bgHeader
                                WorkspaceColumnHeader {
                                    anchors.fill: parent
                                    visible: libraryRoot.workspaceColumnTable
                                    usb: true
                                }
                                Row {
                                    visible: !libraryRoot.workspaceColumnTable
                                    anchors.left: parent.left; anchors.leftMargin: 10; anchors.verticalCenter: parent.verticalCenter; spacing: 5
                                    Text { anchors.verticalCenter: parent.verticalCenter; text: qsTr("Sort"); color: Design.UiTheme.textMuted; font.pixelSize: Design.UiTheme.fontMetadata }
                                    SortPill { label: "Title"; ascending: deviceLibraryManager ? deviceLibraryManager.sortAscending : true; isActive: deviceLibraryManager && deviceLibraryManager.sortField === "title"; onTapped: deviceLibraryManager.toggleSort("title") }
                                    SortPill { label: "Artist"; ascending: deviceLibraryManager ? deviceLibraryManager.sortAscending : true; isActive: deviceLibraryManager && deviceLibraryManager.sortField === "artist"; onTapped: deviceLibraryManager.toggleSort("artist") }
                                    SortPill { label: "Album"; ascending: deviceLibraryManager ? deviceLibraryManager.sortAscending : true; isActive: deviceLibraryManager && deviceLibraryManager.sortField === "album"; onTapped: deviceLibraryManager.toggleSort("album") }
                                    SortPill { label: "Genre"; ascending: deviceLibraryManager ? deviceLibraryManager.sortAscending : true; isActive: deviceLibraryManager && deviceLibraryManager.sortField === "genre"; onTapped: deviceLibraryManager.toggleSort("genre") }
                                    SortPill { label: "BPM"; ascending: deviceLibraryManager ? deviceLibraryManager.sortAscending : true; isActive: deviceLibraryManager && deviceLibraryManager.sortField === "bpm"; onTapped: deviceLibraryManager.toggleSort("bpm") }
                                    SortPill { label: "Key"; ascending: deviceLibraryManager ? deviceLibraryManager.sortAscending : true; isActive: deviceLibraryManager && deviceLibraryManager.sortField === "key"; onTapped: deviceLibraryManager.toggleSort("key") }
                                }
                            }
                            AioLoadBar {
                                Layout.fillWidth: true
                                Layout.preferredHeight: height
                                Layout.maximumHeight: height
                                fullTrackView: libraryRoot.usbTrackViewVisible
                            }
                            ListView {
                                id: usbTrackList
                                Layout.fillWidth: true; Layout.fillHeight: true
                                visible: libraryRoot.usbTrackViewVisible
                                clip: true
                                model: deviceLibraryManager ? deviceLibraryManager.trackModel : null
                                delegate: TrackRow {
                                    required property var trackRow
                                    readonly property var modelData: trackRow
                                    required property int index
                                    rowIndex: index
                                    rowTrackId: modelData.trackId || ""
                                    rowTitle: modelData.title || ""
                                    rowArtist: modelData.artist || ""
                                    rowAlbum: modelData.album || ""
                                    rowGenre: modelData.genre || ""
                                    rowComment: modelData.comment || ""
                                    rowDurationSec: modelData.durationSec || 0
                                    rowBpm: modelData.bpm || 0
                                    rowKey: modelData.key || ""
                                    rowBitrateKbps: modelData.bitrateKbps || 0
                                    rowIsAnalyzed: modelData.isAnalyzed || false
                                    rowFilePath: modelData.filePath || ""
                                    rowArtworkUrl: modelData.artworkUrl || ""
                                    rowLoadIssue: modelData.loadIssue || ""
                                    rowStatus: rowLoadIssue ? "missing" : ""
                                    rowUsbPathRecovery: modelData.usbPathRecovery || ""
                                    rowUsbExpectedPath: modelData.expectedAudioPath || ""
                                    rowColor: modelData.trackColor || ""
                                    rowRating: modelData.rating || 0
                                    rowSourceTab: "usb"
                                    width: ListView.view.width; viewWidth: ListView.view.width
                                }
                                ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                                Column {
                                    anchors.centerIn: parent; spacing: 8
                                    visible: usbTrackList.count === 0
                                    Text {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: deviceLibraryManager && (deviceLibraryManager.busy || deviceLibraryManager.trackRowsLoading) ? qsTr("Loading tracks…")
                                            : libraryRoot.searchText.trim().length ? qsTr("No matching tracks")
                                            : (deviceLibraryManager ? deviceLibraryManager.statusMessage : "No device")
                                        color: libraryRoot.textDim; font.pixelSize: window.sp(12)
                                    }
                                    BusyIndicator { anchors.horizontalCenter: parent.horizontalCenter; running: deviceLibraryManager ? deviceLibraryManager.busy || deviceLibraryManager.trackRowsLoading : false; visible: running; width: 28; height: 28 }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true; Layout.fillHeight: true
                                visible: libraryRoot.usbBrowseMode === "source"
                                color: Design.UiTheme.panelInset
                                Column {
                                    anchors.centerIn: parent
                                    spacing: 10
                                    Text {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: "USB"
                                        color: libraryRoot.textDim
                                        font.pixelSize: window.sp(12)
                                        font.bold: true
                                        font.letterSpacing: 1.6
                                    }
                                    Text {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: libraryRoot.workspaceMode && !libraryRoot.workspaceProviderReady
                                            ? qsTr("Library unavailable") : qsTr("No tracks selected")
                                        color: libraryRoot.textPrimary
                                        font.pixelSize: window.sp(17); font.bold: true
                                        font.letterSpacing: 1.2
                                    }
                                    Text {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: libraryRoot.workspaceMode && !libraryRoot.workspaceProviderReady
                                            ? qsTr("Reconnect the device or choose another library from Source.")
                                            : qsTr("Select All Tracks or a playlist.")
                                        color: libraryRoot.textSecond
                                        font.pixelSize: window.sp(10)
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true; Layout.fillHeight: true
                                spacing: 0
                                visible: libraryRoot.usbBrowseMode === "playlists"

                                Rectangle {
                                    Layout.preferredWidth: Math.max(260, parent.width * 0.4)
                                    Layout.fillHeight: true
                                    color: libraryRoot.bgSidebar
                                    border.color: libraryRoot.borderMain

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: parent.border.width
                                        spacing: 0
                                        Rectangle {
                                            Layout.fillWidth: true; Layout.preferredHeight: libraryRoot.hdrH
                                            color: libraryRoot.bgHeader
                                            Text {
                                                anchors.left: parent.left; anchors.leftMargin: 12
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: libraryRoot.usbPlaylistLevelLabel()
                                                color: libraryRoot.textSecond
                                                font.pixelSize: window.sp(10); font.bold: true
                                                elide: Text.ElideRight
                                                width: parent.width - 24
                                            }
                                        }
                                        ListView {
                                            id: usbPrimaryList
                                            Layout.fillWidth: true; Layout.fillHeight: true
                                            clip: true
                                            model: libraryRoot.usbPrimaryPlaylists
                                            delegate: Rectangle {
                                                required property var modelData
                                                required property int index
                                                readonly property bool focused: libraryRoot.usbFocusArea === "primary"
                                                                             && libraryRoot.usbPrimaryCursorIndex === index
                                                width: ListView.view.width; height: 38
                                                color: focused ? libraryRoot.sidebarSel
                                                               : "transparent"
                                                Rectangle {
                                                    anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                                                    width: 2; color: Design.UiTheme.browserSelectionAccent; visible: parent.focused
                                                }
                                                Text {
                                                    anchors.left: parent.left; anchors.leftMargin: 14
                                                    anchors.right: usbPrimaryCount.left; anchors.rightMargin: 8
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: (modelData.folder ? "▸  " : "♫  ") + modelData.name
                                                    color: libraryRoot.textSecond
                                                    font.pixelSize: window.sp(10); font.bold: modelData.folder
                                                    elide: Text.ElideRight
                                                }
                                                Text {
                                                    id: usbPrimaryCount
                                                    anchors.right: parent.right; anchors.rightMargin: 10
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: modelData.folder ? "" : modelData.trackCount
                                                    color: libraryRoot.textDim; font.pixelSize: window.sp(9)
                                                }
                                                MouseArea {
                                                    id: usbPrimaryMouse
                                                    anchors.fill: parent; hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: libraryRoot.selectUsbPlaylistEntry(index)
                                                }
                                            }
                                            ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                                            Text {
                                                anchors.centerIn: parent
                                                visible: usbPrimaryList.count === 0
                                                text: "No playlists"
                                                color: libraryRoot.textDim; font.pixelSize: window.sp(11)
                                            }
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.preferredWidth: 1; Layout.fillHeight: true
                                    color: libraryRoot.borderMain
                                }

                                Rectangle {
                                    Layout.fillWidth: true; Layout.fillHeight: true
                                    color: libraryRoot.bgBase
                                    ColumnLayout {
                                        anchors.fill: parent
                                        spacing: 0
                                        Rectangle {
                                            Layout.fillWidth: true; Layout.preferredHeight: libraryRoot.hdrH
                                            color: libraryRoot.bgHeader
                                            Text {
                                                anchors.left: parent.left; anchors.leftMargin: 12
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: libraryRoot.usbPreviewFolder
                                                      ? libraryRoot.usbPreviewFolder.name
                                                      : (libraryRoot.usbPreviewPlaylist
                                                         ? libraryRoot.usbPreviewPlaylist.name
                                                         : "PLAYLIST PREVIEW")
                                                color: libraryRoot.textSecond
                                                font.pixelSize: window.sp(10); font.bold: true
                                            }
                                            Text {
                                                anchors.right: parent.right; anchors.rightMargin: 12
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: libraryRoot.usbPreviewFolder
                                                      ? libraryRoot.usbPreviewFolderEntries.length + " entries"
                                                      : (libraryRoot.usbPreviewPlaylist
                                                         ? (deviceLibraryManager
                                                           ? (deviceLibraryManager.trackCount === 1 ? qsTr("1 Track") : qsTr("%1 Tracks").arg(deviceLibraryManager.trackCount))
                                                           : "")
                                                         : "")
                                                color: libraryRoot.textDim
                                                font.pixelSize: window.sp(9)
                                            }
                                        }
                                        ListView {
                                            id: usbPlaylistFolderPreview
                                            Layout.fillWidth: true; Layout.fillHeight: true
                                            visible: libraryRoot.usbPreviewFolder !== null
                                            clip: true
                                            model: libraryRoot.usbPreviewFolderEntries
                                            delegate: Rectangle {
                                                required property var modelData
                                                required property int index
                                                width: ListView.view.width; height: 34
                                                color: index % 2 === 0
                                                       ? libraryRoot.bgRowEven : libraryRoot.bgRowOdd
                                                Rectangle {
                                                    anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                                                    width: 2; color: libraryRoot.accentBlue
                                                }
                                                Text {
                                                    anchors.left: parent.left; anchors.leftMargin: 14
                                                    anchors.right: usbFolderPreviewCount.left; anchors.rightMargin: 8
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: (modelData.folder ? "▸  " : "♫  ") + modelData.name
                                                    color: modelData.folder
                                                           ? libraryRoot.textNav : libraryRoot.textSecond
                                                    font.pixelSize: window.sp(10)
                                                    font.bold: modelData.folder
                                                    elide: Text.ElideRight
                                                }
                                                Text {
                                                    id: usbFolderPreviewCount
                                                    anchors.right: parent.right; anchors.rightMargin: 10
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: modelData.folder ? "" : modelData.trackCount
                                                    color: libraryRoot.textDim; font.pixelSize: window.sp(9)
                                                }
                                            }
                                            ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                                        }
                                        ListView {
                                            id: usbPlaylistPreviewTracks
                                            Layout.fillWidth: true; Layout.fillHeight: true
                                            visible: libraryRoot.usbPreviewPlaylist !== null
                                            clip: true
                                            model: deviceLibraryManager ? deviceLibraryManager.trackModel : null
                                            delegate: Rectangle {
                                                required property var trackRow
                                                readonly property var modelData: trackRow
                                                required property int index
                                                width: ListView.view.width; height: 34
                                                color: index % 2 === 0
                                                       ? libraryRoot.bgRowEven : libraryRoot.bgRowOdd
                                                Rectangle {
                                                    anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                                                    width: 2; color: modelData.trackColor || libraryRoot.accentBlue
                                                }
                                                Text {
                                                    anchors.left: parent.left; anchors.leftMargin: 14
                                                    anchors.right: usbPreviewArtist.left; anchors.rightMargin: 12
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: modelData.title || "Untitled"
                                                    color: libraryRoot.textPrimary
                                                    font.pixelSize: window.sp(10)
                                                    elide: Text.ElideRight
                                                }
                                                Text {
                                                    id: usbPreviewArtist
                                                    anchors.right: parent.right; anchors.rightMargin: 10
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: modelData.artist || ""
                                                    color: libraryRoot.textMeta; font.pixelSize: window.sp(9)
                                                    elide: Text.ElideRight
                                                    width: Math.min(150, implicitWidth)
                                                }
                                            }
                                            ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }
                                        }
                                        Item {
                                            Layout.fillWidth: true; Layout.fillHeight: true
                                            visible: (!usbPlaylistFolderPreview.visible
                                                      && !usbPlaylistPreviewTracks.visible)
                                                     || (usbPlaylistFolderPreview.visible
                                                         && usbPlaylistFolderPreview.count === 0)
                                                     || (usbPlaylistPreviewTracks.visible
                                                         && usbPlaylistPreviewTracks.count === 0)
                                            Column {
                                                anchors.centerIn: parent
                                                spacing: 8
                                                Text {
                                                    anchors.horizontalCenter: parent.horizontalCenter
                                                    text: libraryRoot.usbPreviewFolder
                                                          ? "No entries in this folder"
                                                          : (libraryRoot.usbPreviewPlaylist
                                                             ? "This playlist is empty"
                                                             : "Choose a playlist or folder to preview")
                                                    color: libraryRoot.textMeta; font.pixelSize: window.sp(11)
                                                }
                                                Text {
                                                    anchors.horizontalCenter: parent.horizontalCenter
                                                    visible: libraryRoot.usbPreviewPlaylist !== null
                                                    text: "Press LOAD to open the full track view"
                                                    color: libraryRoot.textDim; font.pixelSize: window.sp(9)
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // ════════════════════════════════════════════════
                // D2) COLLECTION HEALTH
                // ════════════════════════════════════════════════
                Design.CollectionHealthView {
                    id: collectionHealthView
                    objectName: "collectionHealthView"
                    anchors.fill: parent
                    visible: libraryRoot.activeTab === "health"
                    database: typeof libraryDb !== "undefined" ? libraryDb : null
                    analyzer: typeof libraryAnalyzer !== "undefined" ? libraryAnalyzer : null
                    appWindow: window
                    onShowRequested: query => libraryRoot.showHealthQuery(query)
                }

                // ════════════════════════════════════════════════
                // E) PLACEHOLDER (Streaming)
                // ════════════════════════════════════════════════
                Rectangle {
                    anchors.fill: parent; color: libraryRoot.bgBase
                    visible: libraryRoot.activeTab !== "files" && libraryRoot.activeTab !== "library"
                             && libraryRoot.activeTab !== "playlist" && libraryRoot.activeTab !== "usb"
                             && libraryRoot.activeTab !== "health"
                             && libraryRoot._varlistTabs.indexOf(libraryRoot.activeTab) < 0

                    Column {
                        anchors.centerIn: parent; spacing: 12
                        Text { anchors.horizontalCenter: parent.horizontalCenter; text: libraryRoot.activeTab === "streaming" ? "◉" : "⎘"; color: libraryRoot.textMuted; font.pixelSize: window.sp(44) }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: (libraryRoot.activeTab.charAt(0).toUpperCase() + libraryRoot.activeTab.slice(1)) + " — Coming soon"
                            color: libraryRoot.textDim; font.pixelSize: window.sp(12)
                        }
                    }
                }
            }
        }
        Rectangle {
            id: workspaceInspector
            objectName: "workspaceTrackInspector"
            visible: libraryRoot.workspaceInspectorAvailable && libraryRoot.workspaceInspectorVisible
            Layout.fillHeight: true
            Layout.preferredWidth: Math.min(libraryRoot.workspaceInspectorWidth, libraryRoot.workspaceInspectorLimit)
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            color: Design.UiTheme.inspectorSurface
            border.color: libraryRoot.borderMain
            readonly property var track: libraryRoot.workspaceTrack
            readonly property string trackPath: track.filePath || ""
            readonly property string trackId: track.trackId || ""
            readonly property bool hasSelection: !!trackPath || !!trackId
            readonly property string explicitArtwork: track.artworkUrl || ""
            property string embeddedArtwork: ""
            property bool explicitArtworkFailed: false
            readonly property var coverService: typeof libraryCover !== "undefined" ? libraryCover : null

            onTrackPathChanged: {
                embeddedArtwork = ""
                refreshCover()
            }
            onTrackIdChanged: explicitArtworkFailed = false
            onExplicitArtworkChanged: explicitArtworkFailed = false
            onVisibleChanged: refreshCover()

            function refreshCover() {
                coverDelay.stop()
                if (!visible || !trackPath || !coverService)
                    return
                // Key embedded artwork by the actual file, including after a track is relinked.
                embeddedArtwork = coverService.urlForPath(trackPath, "")
                if (!embeddedArtwork)
                    coverDelay.restart()
            }

            Timer {
                id: coverDelay
                interval: 80
                onTriggered: if (workspaceInspector.visible && workspaceInspector.trackPath)
                    workspaceInspector.coverService.preload(workspaceInspector.trackPath, "")
            }

            Connections {
                target: workspaceInspector.coverService
                function onCoverReady(path, trackId, url) {
                    if (workspaceInspector.visible && !trackId && path === workspaceInspector.trackPath)
                        workspaceInspector.embeddedArtwork = url
                }
            }

            WorkspaceResizeHandle { inspector: true }

            ScrollView {
                id: detailsScroll
                anchors.fill: parent
                anchors.margins: 12
                contentWidth: availableWidth
                clip: true

                ColumnLayout {
                    width: detailsScroll.availableWidth
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Design.UiTheme.space3
                        Design.UiIcon {
                            kind: "disc"
                            ink: Design.UiTheme.productAccent
                            Layout.preferredWidth: Design.UiTheme.iconSmall
                            Layout.preferredHeight: Design.UiTheme.iconSmall
                        }
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("Track details")
                            color: libraryRoot.textPrimary
                            font.family: Design.UiTheme.uiFontFamily
                            font.pixelSize: Design.UiTheme.fontBody
                            font.weight: Font.DemiBold
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.maximumWidth: 220
                            Layout.preferredHeight: Math.min(width, 220)
                            visible: workspaceInspector.hasSelection && detailCover.status === Image.Ready
                            radius: Design.UiTheme.compactRadius
                            color: Design.UiTheme.inspectorInset
                            clip: true

                            Design.UiIcon {
                                anchors.centerIn: parent
                                visible: detailCover.status !== Image.Ready
                                kind: "album"
                                ink: libraryRoot.textDim
                            }
                            Image {
                                id: detailCover
                                objectName: "workspaceInspectorCover"
                                anchors.fill: parent
                                anchors.margins: 1
                                source: !workspaceInspector.visible ? "" : workspaceInspector.explicitArtwork
                                    && !workspaceInspector.explicitArtworkFailed
                                    ? workspaceInspector.explicitArtwork : workspaceInspector.embeddedArtwork
                                visible: status === Image.Ready
                                sourceSize: Qt.size(320, 320)
                                asynchronous: true
                                fillMode: Image.PreserveAspectCrop
                                onStatusChanged: {
                                    if (status === Image.Error && source.toString() === workspaceInspector.explicitArtwork)
                                        workspaceInspector.explicitArtworkFailed = true
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 3
                            Text {
                                objectName: "workspaceInspectorTitle"
                                Layout.fillWidth: true
                                text: workspaceInspector.track.title
                                      || workspaceInspector.trackPath.split("/").pop() || qsTr("Select a track")
                                color: libraryRoot.textPrimary
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                maximumLineCount: 3
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: text.length > 0
                                text: [workspaceInspector.track.artist, workspaceInspector.track.album].filter(Boolean).join(" · ")
                                color: libraryRoot.textSecond
                                font.pixelSize: 12
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                maximumLineCount: 3
                                elide: Text.ElideRight
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        visible: workspaceInspector.hasSelection
                        spacing: 4
                        Design.Button {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: qsTr("Load")
                            labelSize: 11
                            variant: "primary"
                            enabled: !!workspaceInspector.trackPath || libraryRoot.isExternalTrack(workspaceInspector.trackId)
                            onClicked: libraryRoot.loadWorkspaceTrack(workspaceInspector.trackPath, workspaceInspector.trackId)
                        }
                        Design.Button {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: qsTr("Preview")
                            labelSize: 11
                            enabled: !!workspaceInspector.trackPath
                            onClicked: libraryRoot.togglePreview(workspaceInspector.trackPath)
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        visible: workspaceInspector.hasSelection
                        color: Design.UiTheme.borderSubtle
                    }
                    // Library entries of local tracks can be edited here. USB and file entries stay read-only.
                    TrackEditorPanel {
                        id: trackEditor
                        Layout.fillWidth: true
                        visible: workspaceInspector.hasSelection && active
                            && !libraryRoot.isExternalTrack(workspaceInspector.trackId)
                        db: typeof libraryDb !== "undefined" ? libraryDb : null
                        trackId: workspaceInspector.trackId
                        track: workspaceInspector.track
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        visible: trackEditor.visible
                        color: Design.UiTheme.borderSubtle
                    }
                    Repeater {
                        model: [
                            { label: "BPM", value: workspaceInspector.track.bpm > 0
                                ? Number(workspaceInspector.track.bpm).toFixed(1) : "" },
                            { label: qsTr("Key"), value: workspaceInspector.track.key },
                            { label: qsTr("Length"), value: workspaceInspector.track.durationSec > 0
                                ? libraryRoot.formatPreviewTime(workspaceInspector.track.durationSec) : "" },
                            { label: qsTr("Genre"), edited: true, value: workspaceInspector.track.genre },
                            { label: qsTr("Album"), edited: true, value: workspaceInspector.track.album },
                            { label: qsTr("Rating"), edited: true, value: workspaceInspector.track.rating > 0
                                ? "★".repeat(Math.min(5, workspaceInspector.track.rating)) : "" },
                            { label: qsTr("Bitrate"), value: workspaceInspector.track.bitrateKbps > 0
                                ? workspaceInspector.track.bitrateKbps + " kbps" : "" },
                            { label: qsTr("Plays"), value: workspaceInspector.track.playCount > 0
                                ? workspaceInspector.track.playCount : "" },
                            { label: qsTr("Last played"), value: workspaceInspector.track.lastPlayed > 0
                                ? libraryRoot.formatHistoryDate(workspaceInspector.track.lastPlayed) : "" },
                            { label: qsTr("Added"), value: workspaceInspector.track.dateAdded > 0
                                ? libraryRoot.formatHistoryDate(workspaceInspector.track.dateAdded) : "" },
                            { label: qsTr("Comment"), edited: true, value: workspaceInspector.track.comment },
                            { label: qsTr("File"), value: workspaceInspector.track.usbPathRecovery || workspaceInspector.track.loadIssue }
                        ].filter(field => !!field.value && !(trackEditor.visible && field.edited))
                        RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                Layout.alignment: Qt.AlignTop
                                text: modelData.label
                                color: Design.UiTheme.textMuted
                                font.pixelSize: 12
                            }
                            Text {
                                Layout.fillWidth: true
                                text: String(modelData.value)
                                horizontalAlignment: Text.AlignRight
                                color: modelData.label === qsTr("Key") ? Design.UiTheme.camelotColor(modelData.value) : libraryRoot.textPrimary
                                font.pixelSize: 12
                                font.family: Design.UiTheme.numericFontFamily
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }
            }
        }

    }

    // ════════════════════════════════════════════════════════════════════════
    // CONTEXT MENUS
    // ════════════════════════════════════════════════════════════════════════

    // Track right-click menu
    component LibraryMenu: Design.UiMenu {}

    component WorkspaceActionMenu: LibraryMenu {
        id: actionMenu
        property var actions: []
        width: Math.min(256, Math.max(160, libraryRoot.width - 16))
        height: Math.min(implicitHeight, window.height - 16)
        Instantiator {
            model: actionMenu.actions
            delegate: Design.MenuEntry {
                required property var modelData
                readonly property bool divider: modelData.separator === true
                text: divider ? "" : modelData.label
                enabled: !divider && modelData.enabled !== false
                hoverEnabled: !divider
                glyph: modelData.glyph || ""
                reserveGlyph: actionMenu.actions.some(a => !!a.glyph)
                destructive: modelData.destructive === true
                shortcutLabel: modelData.shortcutLabel || ""
                implicitHeight: divider ? Design.UiTheme.px(9) : Design.UiTheme.menuRowHeight
                background: Rectangle {
                    radius: Design.UiTheme.px(4)
                    color: parent.divider ? "transparent" : parent.down ? Design.UiTheme.controlPressed
                        : parent.enabled && (parent.highlighted || parent.hovered) ? Design.UiTheme.controlHover : "transparent"
                    Rectangle {
                        visible: parent.parent.divider
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left; anchors.right: parent.right
                        anchors.leftMargin: Design.UiTheme.space2; anchors.rightMargin: Design.UiTheme.space2
                        height: 1
                        color: Design.UiTheme.borderSubtle
                    }
                }
                onTriggered: if (!divider) modelData.handler()
            }
            onObjectAdded: (index, object) => actionMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => actionMenu.removeItem(object)
        }
    }

    WorkspaceActionMenu {
        id: workspaceTools
        actions: {
            if (!libraryRoot.workspaceMode)
                return []
            const items = []
            if (desktopToolbar.narrow && (libraryRoot.activeTab === "library" || libraryRoot.activeTab === "playlist")
                    && libraryRoot.analysisJob) {
                items.push({ label: libraryRoot.analysisJob.running ? qsTr("Stop analysis") : qsTr("Only unanalyzed tracks"),
                    handler: () => libraryRoot.analysisJob.running
                        ? libraryRoot.analysisJob.cancel() : libraryRoot.startAnalyzeCurrentView(false) })
                if (!libraryRoot.analysisJob.running)
                    items.push({ label: qsTr("Re-analyze everything"),
                        handler: () => libraryRoot.startAnalyzeCurrentView(true) })
            }
            if (desktopToolbar.narrow && libraryRoot.workspaceColumnTable)
                items.push({ label: qsTr("Columns…"), handler: () => libraryRoot.openColumnMenu() })
            if (libraryRoot.workspaceCanImport)
                items.push({ label: qsTr("Import playlist or RB XML…"), handler: () => libraryRoot.openWorkspaceImport() })
            if (libraryRoot.workspaceCanExport) {
                if (libraryRoot.usbExporterAvailable)
                    items.push({ label: qsTr("Export to USB…"), handler: () => libraryRoot.openRbUsbExport() })
                items.push({ label: qsTr("Export playlist…"), handler: () => libraryRoot.openWorkspacePlaylistExport() })
                items.push({ label: qsTr("Export playlist as RB XML…"), handler: () => libraryRoot.openRbPlaylistExport() })
            }
            items.push({ label: qsTr("Row density: %1").arg(libraryRoot.workspaceViewMode === "normal"
                ? qsTr("Comfortable") : libraryRoot.workspaceViewMode === "standard" ? qsTr("Standard") : qsTr("Compact")),
                handler: () => libraryRoot._popupMenuAt(workspaceDensityMenu) })
            const ctl = libraryRoot.stemsController
            if (ctl && libraryRoot.activeTab !== "streaming" && libraryRoot.activeTab !== "health") {
                items.push({
                    label: ctl.preanalysisRunning ? qsTr("Stop stems analysis") : qsTr("Prepare stems"),
                    handler: () => {
                        if (ctl.preanalysisRunning)
                            ctl.cancelPreanalysis()
                        else
                            libraryRoot.startStemPreanalysisCurrentView()
                    }
                })
            }
            if (libraryRoot.activeTab === "playlist" && libraryRoot.currentPlaylistId)
                items.push({ label: qsTr("Manage playlist…"), handler: () => libraryRoot.openCurrentPlaylistActions() })
            return items
        }
    }

    WorkspaceActionMenu {
        id: workspaceDensityMenu
        actions: [
            { label: qsTr("Compact"), handler: () => libraryRoot.setWorkspaceViewMode("compact") },
            { label: qsTr("Standard"), handler: () => libraryRoot.setWorkspaceViewMode("standard") },
            { label: qsTr("Comfortable"), handler: () => libraryRoot.setWorkspaceViewMode("normal") }
        ]
    }

    WorkspaceActionMenu {
        id: workspaceTrackMenu
        objectName: "workspaceTrackContextMenu"
        readonly property bool usb: libraryRoot.isExternalTrack(libraryRoot.ctxTrackId)
        actions: {
            const items = []
            const divider = () => { if (items.length && !items[items.length - 1].separator) items.push({ separator: true }) }
            if (libraryRoot.ctxFilePath || usb)
                items.push({ label: qsTr("Load to Deck A"), glyph: "load", handler: () => loadContextTrack.triggered() })
            if (libraryRoot.workspaceDualDeck && (libraryRoot.ctxFilePath || usb))
                items.push({ label: qsTr("Load to Deck B"), glyph: "load", handler: () =>
                    libraryRoot.loadWorkspaceTrack(libraryRoot.ctxFilePath, libraryRoot.ctxTrackId, "B") })
            // Players of other BROCKDJ instances on the network.
            if ((libraryRoot.ctxFilePath && !usb) || libraryRoot.ctxTrackId.startsWith("link:")) {
                const remotes = libraryRoot.loadTargets.filter(t => !!t.remote)
                remotes.forEach(t => items.push({ label: qsTr("Send to linked Deck %1").arg(t.name), glyph: "sync",
                    handler: () => libraryRoot.loadToTarget(t, libraryRoot.ctxFilePath, libraryRoot.ctxTrackId) }))
                if (remotes.length > 1)
                    items.push({ label: qsTr("Send to all linked decks"), glyph: "sync",
                        handler: () => libraryRoot.loadToAllRemotes(libraryRoot.ctxFilePath, libraryRoot.ctxTrackId) })
            }
            if (libraryRoot.ctxFilePath) {
                items.push({ label: qsTr("Preview in headphones"), glyph: "audio", handler: () => previewContextTrack.triggered() })
            }
            if (usb) {
                if (libraryRoot.ctxTrackId.startsWith("rekordbox:") && libraryRoot.ctxUsbNeedsRepair)
                    items.push({ label: qsTr("Repair USB track…"), glyph: "refresh", handler: () => libraryRoot.openUsbAudioRepair() })
                items.push({ label: qsTr("File paths and status…"), glyph: "list", handler: () => libraryRoot.showUsbTrackPaths() })
                return items
            }
            if (!libraryRoot.ctxTrackId)
                return items
            if (libraryRoot.ctxFilePath) {
                divider()
                items.push({ label: analyzeContextTrack.text, glyph: "analysis", handler: () => analyzeContextTrack.triggered() })
                if (libraryRoot.offerSmallAnalysis)
                    items.push({ label: analyzeContextSmall.text, glyph: "analysis", handler: () => analyzeContextSmall.triggered() })
                items.push({ label: qsTr("Relink audio file…"), glyph: "refresh", handler: () => relinkContextTrack.triggered() })
            }
            divider()
            items.push({ label: qsTr("Add to playlist…"), glyph: "playlist", handler: () => libraryRoot._popupMenuAt(workspacePlaylistActions) })
            if (libraryRoot.canExportContextTrack)
                items.push({ label: singleTrackUsbExport.text, glyph: "usb", enabled: singleTrackUsbExport.enabled,
                    handler: () => libraryRoot.openRbUsbTrackExport() })
            if (libraryRoot.activeTab === "playlist" && libraryRoot.currentPlaylistId)
                items.push({ label: qsTr("Remove from playlist"), glyph: "minus", handler: () => removeContextFromPlaylist.triggered() })
            items.push({ label: ctxFavoriteItem.isFav ? qsTr("Remove from favorites") : qsTr("Add to favorites"),
                glyph: "heart", handler: () => ctxFavoriteItem.triggered() })
            items.push({ label: qsTr("Edit notes…"), glyph: "list", handler: () => notesContextTrack.triggered() })
            divider()
            items.push({ label: qsTr("More actions…"), handler: () => libraryRoot._popupMenuAt(workspaceTrackMoreMenu) })
            return items
        }
    }

    WorkspaceActionMenu {
        id: workspacePlaylistActions
        actions: libraryRoot.visiblePlaylists.map(entry => ({
            label: "  ".repeat(Math.min(6, entry.depth)) + entry.name,
            handler: () => libraryDb.addTrackToPlaylist(entry.id, libraryRoot.ctxTrackId)
        })).concat([{ separator: true }, { label: qsTr("New playlist…"), glyph: "plus", handler: () => newContextPlaylist.triggered() }])
    }

    WorkspaceActionMenu {
        id: workspaceTrackMoreMenu
        actions: {
            const items = [
                { label: qsTr("Set rating…"), glyph: "heart", handler: () => libraryRoot._popupMenuAt(ctxRatingMenu) },
                { label: qsTr("Set color…"), glyph: "disc", handler: () => libraryRoot._popupMenuAt(ctxColorMenu) },
                { separator: true },
                { label: libraryRoot.activeTab === "crate" ? qsTr("Remove from crate") : qsTr("Add to Prepare Crate"),
                    glyph: "crate", handler: () => ctxCrateAction.triggered() },
                { label: libraryRoot.activeTab === "queue" ? qsTr("Remove from queue") : qsTr("Add to queue"),
                    glyph: "queue", handler: () => ctxQueueAction.triggered() }
            ]
            if (ctxStemsAction.enabled)
                items.push({ label: qsTr("Analyze stems"), glyph: "analysis", handler: () => ctxStemsAction.triggered() })
            if (libraryRoot.activeTab === "library" && libraryRoot.activeHealthCheck)
                items.push({ label: ctxIgnoreHealth.text, handler: () => ctxIgnoreHealth.triggered() })
            items.push({ separator: true })
            items.push({ label: qsTr("Remove from collection…"), glyph: "close", destructive: true,
                handler: () => ctxRemoveFromLibrary.triggered() })
            return items
        }
    }

    LibraryMenu {
        id: trackContextMenu
        readonly property bool externalTrack: libraryRoot.isExternalTrack(libraryRoot.ctxTrackId)
        background: Design.PopupFrame { implicitWidth: 260; color: Design.UiTheme.popupSurface; border.color: Design.UiTheme.borderStrong; border.width: 1 }

        MenuItem {
            id: singleTrackUsbExport
            text: qsTr("Export track to USB…")
            visible: libraryRoot.canExportContextTrack
            enabled: visible && !libraryDb.healthBusy
            onTriggered: libraryRoot.openRbUsbTrackExport()
        }
        MenuItem {
            text: "Load to selected sampler slot"
            enabled: typeof sampler !== "undefined" && !!sampler
            onTriggered: {
                if (window && window.openSamplerEditor) {
                    window.openSamplerEditor(sampler.selectedSlot, libraryRoot.ctxFilePath)
                }
            }
        }
        MenuItem {
            id: previewContextTrack
            text: "Preview track"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: { libraryRoot.togglePreview(libraryRoot.ctxFilePath) }
        }
        Design.UiMenuSeparator {
            contentItem: Rectangle { height: 1; color: libraryRoot.borderSub }
        }
        MenuItem {
            id: loadContextTrack
            text: libraryRoot.workspaceMode ? qsTr("Load to player") : "Load to Deck A"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: { libraryRoot.loadTrackToDeck("A", libraryRoot.ctxFilePath, libraryRoot.ctxTrackId, !libraryRoot.workspaceMode) }
        }
        Repeater {
            model: trackContextMenu.externalTrack && !libraryRoot.ctxTrackId.startsWith("link:") ? [] : libraryRoot.loadTargets.filter(t => !!t.remote)
            delegate: MenuItem {
                required property var modelData
                text: qsTr("Send to linked Deck %1").arg(modelData.name)
                contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
                background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
                onTriggered: libraryRoot.loadToTarget(modelData, libraryRoot.ctxFilePath, libraryRoot.ctxTrackId)
            }
        }
        MenuItem {
            text: qsTr("Send to all linked decks")
            visible: libraryRoot.remoteLoadTargets.length > 1
                     && (!trackContextMenu.externalTrack || libraryRoot.ctxTrackId.startsWith("link:"))
            height: visible ? implicitHeight : 0
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: libraryRoot.loadToAllRemotes(libraryRoot.ctxFilePath, libraryRoot.ctxTrackId)
        }
        MenuItem {
            text: "Load to Deck B"
            visible: !libraryRoot.workspaceMode
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: { libraryRoot.loadTrackToDeck("B", libraryRoot.ctxFilePath, libraryRoot.ctxTrackId, true) }
        }
        MenuItem {
            text: "Load to Deck C"
            visible: !libraryRoot.workspaceMode
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: { libraryRoot.loadTrackToDeck("C", libraryRoot.ctxFilePath, libraryRoot.ctxTrackId, true) }
        }
        MenuItem {
            text: "Load to Deck D"
            visible: !libraryRoot.workspaceMode
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: { libraryRoot.loadTrackToDeck("D", libraryRoot.ctxFilePath, libraryRoot.ctxTrackId, true) }
        }
        Design.UiMenuSeparator {
            contentItem: Rectangle { height: 1; color: libraryRoot.borderSub }
        }
        MenuItem {
            id: relinkContextTrack
            text: qsTr("Relink audio file…")
            visible: !trackContextMenu.externalTrack && !!libraryRoot.ctxTrackId && !!libraryRoot.ctxFilePath
            onTriggered: {
                relinkTrackDialog.trackId = libraryRoot.ctxTrackId
                relinkTrackDialog.oldPath = libraryRoot.ctxFilePath
                relinkTrackDialog.open()
            }
        }
        MenuItem {
            text: qsTr("Repair USB track…")
            visible: libraryRoot.ctxTrackId.startsWith("rekordbox:") && libraryRoot.ctxUsbNeedsRepair
            onTriggered: libraryRoot.openUsbAudioRepair()
        }
        MenuItem {
            id: analyzeContextTrack
            text: (libraryRoot.ctxTrackAnalyzed ? qsTr("Re-analyze · %1")
                                                : qsTr("Analyze with %1")).arg(libraryRoot.selectedBeatEngineLabel)
            visible: !trackContextMenu.externalTrack
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: libraryRoot.analyzeContextWith("")
        }
        MenuItem {
            id: analyzeContextSmall
            text: libraryRoot.ctxTrackAnalyzed ? qsTr("Re-analyze · Beat This! Small")
                                                : qsTr("Analyze with Beat This! Small")
            visible: !trackContextMenu.externalTrack && libraryRoot.offerSmallAnalysis
                && !!libraryRoot.ctxTrackId && !!libraryRoot.ctxFilePath
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: libraryRoot.analyzeContextWith("small")
        }
        MenuItem {
            id: ctxStemsAction
            objectName: "stemPreanalysisTrackAction"
            text: "Stems Preanalysis"
            enabled: libraryRoot.stemsController && libraryRoot.stemsController.available
                     && libraryRoot.ctxFilePath.length > 0
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: libraryRoot.stemsController.preanalyzeTrack(libraryRoot.ctxFilePath, libraryRoot.ctxTitle)
        }
        Design.UiMenuSeparator {
            contentItem: Rectangle { height: 1; color: libraryRoot.borderSub }
        }
        LibraryMenu {
            id: addToPlaylistMenu
            title: "Add to playlist"
            visible: !trackContextMenu.externalTrack
            background: Design.PopupFrame { implicitWidth: 220; color: Design.UiTheme.popupSurface; border.color: Design.UiTheme.borderStrong; border.width: 1 }

            // Show ALL playlists (top-level and sub-crates) with depth indent.
            Repeater {
                model: libraryRoot.visiblePlaylists   // uses existing tree-order list
                MenuItem {
                    required property var modelData
                    text: (modelData.depth > 0 ? "  └ " : "") + modelData.name
                    contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
                    background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
                    onTriggered: {
                        if (libraryDb)
                            libraryDb.addTrackToPlaylist(modelData.id, libraryRoot.ctxTrackId)
                    }
                }
            }

            Design.UiMenuSeparator {
                contentItem: Rectangle { height: 1; color: libraryRoot.borderSub }
                visible: libraryRoot.allPlaylists.length > 0
            }

            MenuItem {
                id: newContextPlaylist
                text: "New playlist…"
                contentItem: Text { text: parent.text; color: libraryRoot.accentBlue; font.pixelSize: window.sp(11); leftPadding: 12 }
                background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
                onTriggered: {
                    createPlaylistDialog.parentId = ""
                    createPlaylistDialog.pendingTrackId = libraryRoot.ctxTrackId
                    createPlaylistDialog.open()
                }
            }
        }
        MenuItem {
            id: removeContextFromPlaylist
            text: "Remove from playlist"
            visible: libraryRoot.activeTab === "playlist" && libraryRoot.currentPlaylistId !== ""
            contentItem: Text { text: parent.text; color: libraryRoot.accentRed; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                if (libraryDb && libraryRoot.ctxTrackId)
                    libraryDb.removeTrackFromPlaylist(libraryRoot.currentPlaylistId, libraryRoot.ctxTrackId)
            }
        }
        MenuItem {
            id: ctxIgnoreHealth
            objectName: "trackContextIgnoreHealth"
            text: "Mark as OK (" + libraryRoot.activeHealthCheck + ")"
            visible: !trackContextMenu.externalTrack && libraryRoot.activeTab === "library"
                     && libraryRoot.activeHealthCheck !== ""
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                if (libraryDb && libraryRoot.ctxTrackId)
                    libraryDb.setHealthIssueIgnored(libraryRoot.ctxTrackId, libraryRoot.activeHealthCheck, true)
            }
        }
        MenuItem {
            id: notesContextTrack
            text: "Edit notes…"
            visible: !trackContextMenu.externalTrack
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                libraryRoot.notesPanelTrackId = libraryRoot.ctxTrackId
                libraryRoot.notesPanelTitle   = libraryRoot.ctxTitle
                libraryRoot.notesPanelOpen    = true
            }
        }
        Design.UiMenuSeparator { contentItem: Rectangle { height: 1; color: libraryRoot.borderSub } }

        // ── Rating submenu ──────────────────────────────────────────────
        LibraryMenu {
            id: ctxRatingMenu
            title: "Set rating"
            visible: !trackContextMenu.externalTrack
            background: Design.PopupFrame { implicitWidth: 160; color: Design.UiTheme.popupSurface; border.color: Design.UiTheme.borderStrong; border.width: 1 }

            Repeater {
                model: [
                    { stars: 0, label: "— None" },
                    { stars: 1, label: "★ 1" },
                    { stars: 2, label: "★★ 2" },
                    { stars: 3, label: "★★★ 3" },
                    { stars: 4, label: "★★★★ 4" },
                    { stars: 5, label: "★★★★★ 5" }
                ]
                MenuItem {
                    required property var modelData
                    text: modelData.label
                    contentItem: Text { text: parent.text; color: Design.UiTheme.cue; font.pixelSize: window.sp(11); leftPadding: 12 }
                    background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
                    onTriggered: {
                        if (libraryDb && libraryRoot.ctxTrackId)
                            libraryDb.setTrackRating(libraryRoot.ctxTrackId, modelData.stars)
                    }
                }
            }
        }

        // ── Color picker submenu ────────────────────────────────────────
        LibraryMenu {
            id: ctxColorMenu
            title: qsTr("Set color")
            visible: !trackContextMenu.externalTrack
            background: Design.PopupFrame { implicitWidth: 160; color: Design.UiTheme.popupSurface; border.color: Design.UiTheme.borderStrong; border.width: 1 }

            Repeater {
                model: [
                    { hex: "",        label: "— None"   },
                    { hex: "#e84040", label: "● Rot"     },
                    { hex: "#e87830", label: "● Orange"  },
                    { hex: "#e8c030", label: "● Yellow"    },
                    { hex: "#40c040", label: "● Green"    },
                    { hex: "#4090e8", label: "● Blue"    },
                    { hex: "#a040e8", label: "● Purple"    },
                    { hex: "#e040a0", label: "● Pink"    }
                ]
                MenuItem {
                    required property var modelData
                    text: modelData.label
                    contentItem: Text { text: parent.text; color: modelData.hex || libraryRoot.textSecond; font.pixelSize: window.sp(11); leftPadding: 12 }
                    background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
                    onTriggered: {
                        if (libraryDb && libraryRoot.ctxTrackId)
                            libraryDb.setTrackColor(libraryRoot.ctxTrackId, modelData.hex)
                    }
                }
            }
        }

        Design.UiMenuSeparator { contentItem: Rectangle { height: 1; color: libraryRoot.borderSub } }

        // ── Favorites / Crate / Queue (tab-sensitive) ───────────────────
        MenuItem {
            id: ctxFavoriteItem
            visible: !trackContextMenu.externalTrack
            readonly property bool isFav: libraryDb ? libraryDb.isFavorite(libraryRoot.ctxTrackId) : false
            text: isFav ? "★ Remove from favorites" : "★ Add to favorites"
            contentItem: Text { text: parent.text; color: Design.UiTheme.cue; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                if (!libraryDb || !libraryRoot.ctxTrackId) return
                if (ctxFavoriteItem.isFav)
                    libraryDb.removeFromFavorites(libraryRoot.ctxTrackId)
                else
                    libraryDb.addToFavorites(libraryRoot.ctxTrackId)
                libraryRoot.loadFavorites()
            }
        }
        MenuItem {
            visible: !trackContextMenu.externalTrack
            id: ctxCrateAction
            text: libraryRoot.activeTab === "crate" ? "⊞ Remove from crate" : "⊞ Add to Prepare Crate"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                if (!libraryDb || !libraryRoot.ctxTrackId) return
                if (libraryRoot.activeTab === "crate")
                    libraryDb.removeFromPrepareCrate(libraryRoot.ctxTrackId)
                else
                    libraryDb.addToPrepareCrate(libraryRoot.ctxTrackId)
                libraryRoot.loadCrate()
            }
        }
        MenuItem {
            visible: !trackContextMenu.externalTrack
            id: ctxQueueAction
            text: libraryRoot.activeTab === "queue" ? "► Remove from queue" : "► Add to queue"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                if (!libraryDb || !libraryRoot.ctxTrackId) return
                if (libraryRoot.activeTab === "queue")
                    libraryDb.dequeueTrack(libraryRoot.ctxTrackId)
                else
                    libraryDb.enqueueTrack(libraryRoot.ctxTrackId)
                libraryRoot.loadQueue()
            }
        }
        Design.UiMenuSeparator { contentItem: Rectangle { height: 1; color: libraryRoot.borderSub } }
        MenuItem {
            id: ctxRemoveFromLibrary
            text: "Remove from Library"
            visible: !trackContextMenu.externalTrack
            contentItem: Text { text: parent.text; color: libraryRoot.accentRed; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                removeFromLibraryPopup.trackId    = libraryRoot.ctxTrackId
                removeFromLibraryPopup.trackTitle = libraryRoot.ctxTitle
                removeFromLibraryPopup.open()
            }
        }
    }

    // Smart collection context menu
    LibraryMenu {
        id: smartCollContextMenu
        property string targetId: ""
        property string targetName: ""
        property var targetData: null

        background: Design.PopupFrame { implicitWidth: 220; color: Design.UiTheme.popupSurface; border.color: Design.UiTheme.borderStrong; border.width: 1 }

        MenuItem {
            text: "Edit…"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: libraryRoot.openSmartCollEditor(smartCollContextMenu.targetData)
        }
        MenuItem {
            text: "Refresh"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                if (libraryRoot.activeTab === "smartcoll"
                        && libraryRoot.currentSmartCollectionId === smartCollContextMenu.targetId)
                    libraryRoot.loadSmartCollectionTracks(smartCollContextMenu.targetId)
            }
        }
        Design.UiMenuSeparator { contentItem: Rectangle { height: 1; color: libraryRoot.borderSub } }
        MenuItem {
            text: "Delete"
            contentItem: Text { text: parent.text; color: libraryRoot.accentRed; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                if (libraryDb && smartCollContextMenu.targetId) {
                    libraryDb.deleteSmartCollection(smartCollContextMenu.targetId)
                    if (libraryRoot.currentSmartCollectionId === smartCollContextMenu.targetId) {
                        libraryRoot.currentSmartCollectionId = ""
                        libraryRoot.currentSmartCollectionName = ""
                        libraryRoot.smartCollectionTracks = []
                        libraryRoot.activeTab = "library"
                    }
                    libraryRoot.loadSmartCollections()
                }
            }
        }
    }

    // Playlist sidebar right-click menu
    LibraryMenu {
        id: playlistContextMenu
        property string targetId:       ""
        property string targetName:     ""
        property string targetParentId: ""

        background: Design.PopupFrame { implicitWidth: 200; color: Design.UiTheme.popupSurface; border.color: Design.UiTheme.borderStrong; border.width: 1 }

        MenuItem {
            text: "Rename"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                renamePlaylistDialog.playlistId = playlistContextMenu.targetId
                renamePlaylistDialog.currentName = playlistContextMenu.targetName
                renamePlaylistDialog.open()
            }
        }
        MenuItem {
            text: "Create sub-crate"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                createPlaylistDialog.parentId = playlistContextMenu.targetId
                createPlaylistDialog.pendingTrackId = ""
                createPlaylistDialog.open()
                libraryRoot.expandedPlaylists = Object.assign({}, libraryRoot.expandedPlaylists,
                    { [playlistContextMenu.targetId]: true })
            }
        }
        MenuItem {
            text: "Export…"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: libraryRoot.openPlaylistExport(playlistContextMenu.targetId, playlistContextMenu.targetName)
        }
        MenuItem {
            text: qsTr("Export to USB…")
            visible: libraryRoot.usbExporterAvailable
            height: visible ? implicitHeight : 0
            enabled: !!libraryDb && !libraryDb.healthBusy
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: libraryRoot.openRbUsbExport(playlistContextMenu.targetId, playlistContextMenu.targetName)
        }
        MenuItem {
            text: qsTr("Export as RB XML…")
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: libraryRoot.openRbPlaylistExport(playlistContextMenu.targetId, playlistContextMenu.targetName)
        }
        MenuItem {
            text: "Import here…"
            contentItem: Text { text: parent.text; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                importPlaylistFileDialog.parentId = playlistContextMenu.targetId
                importPlaylistFileDialog.open()
            }
        }
        Design.UiMenuSeparator { contentItem: Rectangle { height: 1; color: libraryRoot.borderSub } }
        MenuItem {
            text: "Delete"
            contentItem: Text { text: parent.text; color: libraryRoot.accentRed; font.pixelSize: window.sp(11); leftPadding: 12 }
            background: Rectangle { radius: Design.UiTheme.px(4); color: parent.highlighted ? Design.UiTheme.controlHover : "transparent" }
            onTriggered: {
                deleteConfirmPopup.playlistId   = playlistContextMenu.targetId
                deleteConfirmPopup.playlistName = playlistContextMenu.targetName
                deleteConfirmPopup.open()
            }
        }
    }

    // ════════════════════════════════════════════════════════════════════════
    // DIALOGS
    // ════════════════════════════════════════════════════════════════════════

    function _playlistFileBaseName(name) {
        var cleaned = String(name || "").replace(/[\\/:*?"<>|]+/g, "_").trim()
        return cleaned.length > 0 ? cleaned : "Playlist"
    }

    function _showPlaylistFileResult(title, message, isError) {
        playlistFileResultPopup.title = title
        playlistFileResultPopup.message = message
        playlistFileResultPopup.isError = isError
        playlistFileResultPopup.open()
    }

    FileDialog {
        id: relinkTrackDialog
        property string trackId: ""
        property string oldPath: ""
        title: qsTr("Choose a replacement file for the same track")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("Audio files (*.wav *.aiff *.aif *.flac *.mp3 *.ogg *.opus *.m4a *.aac)"),
                      qsTr("All files (*)")]
        onAccepted: {
            if (!libraryDb || !libraryDb.relinkTrackFile(trackId, oldPath, selectedFile.toString()))
                libraryRoot._showPlaylistFileResult(qsTr("Relinking not started"),
                    qsTr("The collection is unavailable or is already being checked."), true)
        }
    }

    function showUsbTrackPaths() {
        const expected = qsTr("Expected path on the USB drive\n%1").arg(ctxUsbExpectedPath || qsTr("Unknown"))
        const found = qsTr("File found by BrockDJ\n%1").arg(ctxFilePath || qsTr("No file found"))
        _showPlaylistFileResult(ctxTitle, expected + "\n\n" + found
            + (ctxUsbIssue ? "\n\n" + ctxUsbIssue : ""), false)
    }

    function openUsbAudioRepair() {
        usbAudioRepair.trackId = ctxTrackId
        usbAudioRepair.trackTitle = ctxTitle
        usbAudioRepair.expectedPath = ctxUsbExpectedPath
        usbAudioRepair.errorMessage = ""
        autoRepairMode.checked = true
        usbAudioRepair.open()
    }

    Popup {
        id: usbAudioRepair
        property string trackId: ""
        property string trackTitle: ""
        property string expectedPath: ""
        property string errorMessage: ""
        property bool busy: false
        modal: true
        focus: true
        closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
        width: Math.min(460, parent.width - 24)
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        padding: 16
        onOpened: repairSubmit.forceActiveFocus()
        background: Design.PopupFrame { radius: Design.UiTheme.dialogRadius }
        contentItem: ColumnLayout {
            spacing: 8
            Label {
                Layout.fillWidth: true
                text: qsTr("Repair USB track")
                color: libraryRoot.textPrimary
                font.bold: true
            }
            Label {
                Layout.fillWidth: true
                text: usbAudioRepair.trackTitle
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: libraryRoot.textPrimary
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Expected file path on the RB USB drive")
                color: libraryRoot.textSecond
                wrapMode: Text.WordWrap
            }
            Label {
                Layout.fillWidth: true
                text: usbAudioRepair.expectedPath || qsTr("Path unknown")
                textFormat: Text.PlainText
                color: libraryRoot.accentBlue
                wrapMode: Text.WrapAnywhere
                maximumLineCount: 4
                elide: Text.ElideRight
            }
            ButtonGroup { id: repairMode }
            RadioButton {
                id: autoRepairMode
                objectName: "usbRepairAutomaticMode"
                ButtonGroup.group: repairMode
                text: qsTr("Search the USB drive automatically")
                checked: true
                enabled: !usbAudioRepair.busy
            }
            RadioButton {
                ButtonGroup.group: repairMode
                text: qsTr("Choose original file manually")
                enabled: !usbAudioRepair.busy
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("BrockDJ checks the audio file and copies it to the expected path of the RB USB library. The source file stays untouched.")
                color: libraryRoot.textSecond
                wrapMode: Text.WordWrap
            }
            Label {
                Layout.fillWidth: true
                visible: usbAudioRepair.errorMessage.length > 0
                text: usbAudioRepair.errorMessage
                textFormat: Text.PlainText
                color: libraryRoot.accentRed
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                BusyIndicator {
                    visible: usbAudioRepair.busy
                    running: visible
                    Layout.preferredWidth: 26
                    Layout.preferredHeight: 26
                }
                Button {
                    text: qsTr("Close")
                    enabled: !usbAudioRepair.busy
                    onClicked: usbAudioRepair.close()
                }
                Button {
                    id: repairSubmit
                    text: usbAudioRepair.busy ? qsTr("Checking…")
                        : autoRepairMode.checked ? qsTr("Repair automatically") : qsTr("Choose audio file…")
                    enabled: !usbAudioRepair.busy
                    Keys.onReturnPressed: clicked()
                    onClicked: {
                        usbAudioRepair.errorMessage = ""
                        if (autoRepairMode.checked) {
                            usbAudioRepair.busy = true
                            deviceLibraryManager.restoreAudioFilename(usbAudioRepair.trackId, "")
                        } else {
                            usbReplacementDialog.open()
                        }
                    }
                }
            }
        }
    }

    FileDialog {
        id: usbReplacementDialog
        title: qsTr("Choose the original file for USB export")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("Audiodateien (*.mp3 *.wav *.wave *.aif *.aiff *.aifc *.flac *.fla *.m4a *.mp4 *.ogg *.oga *.opus)"),
                      qsTr("All files (*)")]
        onAccepted: {
            usbAudioRepair.busy = true
            deviceLibraryManager.restoreAudioFilename(usbAudioRepair.trackId, selectedFile)
        }
    }

    Design.UiDialog {
        id: rbUsbExportDialog
        readonly property bool rbAvailable: !!libraryDb && libraryDb.rbUsbExportAvailable()
        readonly property bool createOnly: !playlistId && !trackId
        readonly property bool existing: !!target && target.libraryType !== "genericUsb"
        readonly property bool engine: existing ? target.libraryType === "engineDj" : !rbAvailable || usbFormat.currentIndex === 1
        property string playlistId: ""
        property string trackId: ""
        property string selectionName: ""
        property string deviceId: ""
        readonly property var targets: libraryRoot.workspaceUsbDevices.filter(device =>
            device.ready && !device.volumeReadOnly && !device.operationPending
            && !device.scanning && !device.recoveryRequired
            && (device.libraryType === "genericUsb" || (!createOnly && device.libraryAvailable
                && (device.libraryType === "engineDj" || (rbAvailable && device.libraryType === "rekordboxDeviceLibraryPlus")))))
        readonly property var target: targets.find(device => device.id === deviceId) || null
        title: createOnly ? qsTr("Create empty library") : trackId ? qsTr("Export track to USB") : qsTr("Export playlist to USB")
        modal: true
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(460, parent.width - 24)
        standardButtons: Dialog.Cancel
        contentItem: ColumnLayout {
            spacing: Design.UiTheme.space4
            Label {
                Layout.fillWidth: true
                color: Design.UiTheme.textPrimary
                font.weight: Font.DemiBold
                text: rbUsbExportDialog.selectionName
                textFormat: Text.PlainText
                elide: Text.ElideRight
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: rbUsbExportDialog.createOnly ? qsTr("An empty player library will be created. The drive is not formatted.")
                    : rbUsbExportDialog.existing
                      ? qsTr("Playlists with the same name are updated. Other playlists and existing audio files are kept.")
                      : qsTr("Create a new library with playlist and audio files.")
            }
            Design.ComboBox {
                id: usbFormat
                visible: !rbUsbExportDialog.existing
                Layout.fillWidth: true
                Accessible.name: qsTr("Player-Format")
                model: rbUsbExportDialog.rbAvailable
                    ? ["rekordbox · OneLibrary + Device Library", "Engine DJ · Database2"] : ["Engine DJ · Database2"]
            }
            Label {
                Layout.fillWidth: true
                visible: rbUsbExportDialog.engine
                wrapMode: Text.WordWrap
                text: qsTr("Engine DJ · Experimental. Check on the player before the gig. No precomputed waveforms.")
            }
            Label {
                Layout.fillWidth: true
                text: rbUsbExportDialog.existing ? (rbUsbExportDialog.engine ? "Engine DJ" : "rekordbox") : qsTr("Target drive")
                color: Design.UiTheme.textSecondary
            }
            Design.ComboBox {
                id: rbUsbTarget
                Layout.fillWidth: true
                model: rbUsbExportDialog.targets
                textRole: "name"
                valueRole: "id"
                currentIndex: rbUsbExportDialog.targets.findIndex(device => device.id === rbUsbExportDialog.deviceId)
                onActivated: rbUsbExportDialog.deviceId = currentValue
                Accessible.name: qsTr("Target drive")
            }
            Label {
                Layout.fillWidth: true
                visible: rbUsbExportDialog.targets.length === 0
                text: qsTr("No suitable writable drive found.")
                wrapMode: Text.WordWrap
            }
            Label {
                Layout.fillWidth: true
                visible: !!rbUsbExportDialog.target
                text: rbUsbExportDialog.target ? rbUsbExportDialog.target.mountPath : ""
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: Design.UiTheme.textSecondary
            }
            Design.Button {
                Layout.alignment: Qt.AlignRight
                text: rbUsbExportDialog.createOnly ? qsTr("Create library") : qsTr("Auf USB schreiben")
                variant: "primary"
                enabled: !!rbUsbExportDialog.target && !!libraryDb && !libraryDb.healthBusy && !deviceLibraryManager.usbWritesPending
                onClicked: {
                    const target = rbUsbExportDialog.target
                    if (!target)
                        return
                    rbUsbExportDialog.close()
                    const started = rbUsbExportDialog.createOnly
                        ? libraryDb.createPlayerUsb(target.mountPath, rbUsbExportDialog.engine)
                        : rbUsbExportDialog.engine
                        ? libraryDb.exportEngineUsb(rbUsbExportDialog.playlistId, rbUsbExportDialog.selectionName,
                                                    rbUsbExportDialog.trackId, target.mountPath)
                        : rbUsbExportDialog.trackId
                        ? libraryDb.exportRbUsbTrack(rbUsbExportDialog.trackId, target.mountPath)
                        : libraryDb.exportRbUsb(rbUsbExportDialog.playlistId, rbUsbExportDialog.selectionName, target.mountPath)
                    if (!started)
                        libraryRoot._showPlaylistFileResult(qsTr("Export failed"),
                            qsTr("USB export is currently unavailable."), true)
                    else if (libraryDb.healthBusy)
                        libraryRoot._showPlaylistFileResult(qsTr("USB export in progress"),
                            qsTr("BrockDJ is copying the songs and creating the player databases."), false)
                }
            }
        }
    }

    FolderDialog {
        id: rbUsbImportDialog
        property string deviceId: ""
        property string mountPath: ""
        title: qsTr("Choose a target folder for local copies from the RB USB drive")
        onAccepted: {
            const source = libraryRoot.workspaceUsbDevices.find(device => device.id === deviceId
                && device.mountPath === mountPath && device.ready && device.readEnabled
                && device.libraryAvailable && !device.recoveryRequired)
            if (!source || !libraryDb || !libraryDb.importRbUsb(source.mountPath, selectedFolder.toString()))
                libraryRoot._showPlaylistFileResult(qsTr("Import failed"),
                    qsTr("RB USB is unavailable or a library task is already running."), true)
        }
    }

    FileDialog {
        id: rbPlaylistExportDialog
        property string playlistId: ""
        property string playlistName: ""
        title: qsTr("Export RB playlist as XML")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "xml"
        nameFilters: [qsTr("RB XML (*.xml)")]
        onAccepted: {
            if (!libraryDb)
                return
            const error = libraryDb.exportRbPlaylistXml(playlistId, playlistName, selectedFile.toString())
            libraryRoot._showPlaylistFileResult(error ? qsTr("Export failed") : qsTr("RB XML saved"),
                error || qsTr("Open the XML file in RB and use its USB export."), !!error)
        }
    }

    FileDialog {
        id: exportPlaylistFileDialog
        property string playlistId: ""
        title: "Export playlist"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "m3u8"
        nameFilters: ["M3U8 (*.m3u8)", "M3U (*.m3u)", "PLS (*.pls)", "XSPF (*.xspf)"]
        onAccepted: {
            if (!libraryDb || !playlistId)
                return
            var error = libraryDb.exportPlaylistToFile(playlistId, selectedFile.toString())
            if (error)
                libraryRoot._showPlaylistFileResult("Export failed", error, true)
            else
                libraryRoot._showPlaylistFileResult("Playlist exportiert",
                    decodeURIComponent(selectedFile.toString().replace(/^file:\/\//, "")), false)
        }
    }

    FileDialog {
        id: importPlaylistFileDialog
        property string parentId: ""
        title: "Import playlist"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Playlists (*.m3u *.m3u8 *.pls *.xspf)", qsTr("RB XML (*.xml)"), "All files (*)"]
        onAccepted: {
            if (!libraryDb)
                return
            if (/\.xml$/i.test(selectedFile.toString())) {
                if (!libraryDb.importRekordboxXml(selectedFile.toString()))
                    libraryRoot._showPlaylistFileResult("Import failed",
                        "A library task is already running – please try again shortly.", true)
                return
            }
            var result = libraryDb.importPlaylistFile(selectedFile.toString(), parentId)
            if (!result.ok) {
                libraryRoot._showPlaylistFileResult("Import failed", result.error || "", true)
                return
            }
            var missing = result.missing || []
            var lines = [result.imported + " Tracks in \u201e" + result.name + "\u201c"]
            if (result.added > 0)
                lines.push(result.added + " newly added to the library")
            if (missing.length > 0) {
                lines.push(missing.length + " files not found:")
                for (var i = 0; i < Math.min(missing.length, 5); ++i)
                    lines.push("  " + missing[i])
                if (missing.length > 5)
                    lines.push("  \u2026")
            }
            libraryRoot._showPlaylistFileResult("Playlist importiert", lines.join("\n"), false)
            if (parentId)
                libraryRoot.expandedPlaylists = Object.assign({}, libraryRoot.expandedPlaylists, { [parentId]: true })
        }
    }

    function _rekordboxImportSummary(result) {
        var lines = [result.tracks + " Tracks gelesen: " + result.added + " neu, " + result.updated + " added"]
        if (result.cues > 0 || result.loops > 0)
            lines.push(result.cues + " Hot Cues, " + result.loops + " loops imported")
        if (result.grids > 0)
            lines.push(result.grids + " beatgrids imported (locked)")
        if (result.playlists > 0)
            lines.push(qsTr("%1 playlists/folders under “%2”").arg(result.playlists).arg(result.folderName))
        if (result.missingFiles > 0)
            lines.push(result.missingFiles + " files not found \u2013 \u201cCheck collection\u201d helps to find them")
        if (result.audioDirectory)
            lines.push(qsTr("Local audio files: %1").arg(result.audioDirectory))
        if (result.skipped > 0)
            lines.push(qsTr("%1 tracks without a matching audio file were skipped.").arg(result.skipped))
        if (result.withoutAnalysis > 0)
            lines.push(qsTr("No readable USB analysis was available for %1 tracks.").arg(result.withoutAnalysis))
        if (result.indexWarning)
            lines.push(result.indexWarning)
        if (result.writeRestriction)
            lines.push(result.writeRestriction)
        return lines.join("\n")
    }

    Connections {
        target: libraryDb
        ignoreUnknownSignals: true
        function onHealthTaskFinished(task, result) {
            if (task === "rbUsbExport") {
                if (result.ok && deviceLibraryManager)
                    deviceLibraryManager.refreshExport(result.mountPath)
                libraryRoot._showPlaylistFileResult(result.ok ? qsTr("USB export finished") : qsTr("Export failed"),
                    result.ok ? result.created ? qsTr("%1 library created.").arg(result.engine ? "Engine DJ" : "rekordbox")
                              : result.engine ? qsTr("Engine DJ · %1 tracks and one playlist exported.").arg(result.tracks)
                              : (result.tracks === 1
                        ? qsTr("One song and one playlist were exported for both player formats.")
                        : qsTr("%1 songs and the playlist were exported for both player formats.").arg(result.tracks))
                              : result.error, !result.ok)
                return
            }
            if (task === "relinkTrack") {
                if (result.ok && libraryRoot.activeTab === "playlist")
                    libraryRoot.loadPlaylistTracks()
                libraryRoot._showPlaylistFileResult(result.ok ? qsTr("Audio file relinked")
                    : qsTr("Relinking failed"), result.ok ? result.filePath : result.error, !result.ok)
                return
            }
            if (task !== "rekordbox" && task !== "rbUsb")
                return
            if (result.ok)
                libraryRoot._showPlaylistFileResult(task === "rbUsb" ? qsTr("RB USB imported") : qsTr("RB XML imported"),
                    libraryRoot._rekordboxImportSummary(result), false)
            else
                libraryRoot._showPlaylistFileResult("Import failed", result.error || "", true)
        }
    }

    Popup {
        id: playlistFileResultPopup
        property string title: ""
        property string message: ""
        property bool isError: false
        modal: true; focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: Math.min(400, parent.width - 24)
        x: (parent.width  - width)  / 2
        y: (parent.height - height) / 2
        padding: 16
        background: Design.PopupFrame {}

        contentItem: Column {
            spacing: 10
            Text {
                text: playlistFileResultPopup.title
                color: playlistFileResultPopup.isError ? libraryRoot.accentRed : libraryRoot.textPrimary
                font.pixelSize: window.sp(13); font.bold: true
            }
            Text {
                width: parent.width
                text: playlistFileResultPopup.message
                color: libraryRoot.textSecond
                font.pixelSize: window.sp(11)
                wrapMode: Text.WrapAnywhere
                maximumLineCount: 12
                elide: Text.ElideRight
            }
            Rectangle {
                anchors.right: parent.right
                width: 72; height: 26
                color: okResultHover.containsMouse ? Design.UiTheme.blueDim : Design.UiTheme.panelInset
                border.color: libraryRoot.borderSub; border.width: 1
                Text { anchors.centerIn: parent; text: "OK"; color: libraryRoot.textPrimary; font.pixelSize: window.sp(11) }
                MouseArea {
                    id: okResultHover; anchors.fill: parent
                    hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                    onClicked: playlistFileResultPopup.close()
                }
            }
        }
    }

    // Create playlist / sub-crate dialog
    Popup {
        id: createPlaylistDialog
        property string parentId:       ""
        property string pendingTrackId: ""

        modal: true; focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: Math.min(360, libraryRoot.width - 28)
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        padding: 16

        background: Rectangle {
            color: Design.UiTheme.panelRaised
            radius: Design.UiTheme.radiusSmall
            border.color: libraryRoot.borderMain
        }

        contentItem: ColumnLayout {
            spacing: 10
            Text {
                Layout.fillWidth: true
                text: createPlaylistDialog.parentId ? qsTr("Create sub-playlist") : qsTr("New playlist")
                color: libraryRoot.textPrimary
                font.pixelSize: 16
                font.weight: Font.DemiBold
            }
            TextField {
                id: newPlaylistField
                Layout.fillWidth: true
                placeholderText: qsTr("Playlist name")
                Accessible.name: placeholderText
                selectByMouse: true
                color: libraryRoot.textPrimary
                background: Rectangle {
                    color: Design.UiTheme.panelInset
                    border.color: newPlaylistField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub
                }
                onAccepted: createPlaylistDialog.doCreatePlaylist()
                onTextEdited: createError.visible = false
            }
            Text {
                id: createError
                Layout.fillWidth: true
                visible: false
                text: qsTr("Could not create playlist.")
                color: libraryRoot.accentRed
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 6
                Design.Button { text: qsTr("Cancel"); onClicked: createPlaylistDialog.close() }
                Design.Button {
                    text: qsTr("Create")
                    emphasized: true
                    enabled: newPlaylistField.text.trim().length > 0 && !!libraryDb
                    onClicked: createPlaylistDialog.doCreatePlaylist()
                }
            }
        }

        function doCreatePlaylist() {
            const name = newPlaylistField.text.trim()
            if (!name || !libraryDb)
                return
            const playlistId = libraryDb.createPlaylist(name, parentId)
            if (!playlistId) {
                createError.visible = true
                return
            }
            if (pendingTrackId)
                libraryDb.addTrackToPlaylist(playlistId, pendingTrackId)
            else if (libraryRoot.workspaceMode)
                libraryRoot.aioOpenPlaylist(playlistId, name)
            close()
        }

        onOpened: {
            newPlaylistField.clear()
            createError.visible = false
            newPlaylistField.forceActiveFocus()
        }
    }

    // Rename playlist dialog
    Popup {
        id: renamePlaylistDialog
        property string playlistId:   ""
        property string currentName:  ""

        modal: true; focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: 270; height: 104
        x: (parent.width  - width)  / 2
        y: (parent.height - height) / 2

        background: Design.PopupFrame {}

        Column {
            anchors.fill: parent; anchors.margins: 14; spacing: 8

            Text { text: "Rename playlist"; color: libraryRoot.textPrimary; font.pixelSize: window.sp(12); font.bold: true }

            Rectangle {
                width: parent.width; height: 26; radius: Design.UiTheme.controlRadius
                color: Design.UiTheme.panelInset; border.color: renameField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub; border.width: 1

                TextField {
                    id: renameField
                    anchors.fill: parent
                    color: libraryRoot.textPrimary
                    font.pixelSize: window.sp(11)
                    background: Item {}
                    leftPadding: 8
                    topPadding: 0
                    bottomPadding: 0
                    Keys.onReturnPressed: { doRename(); renamePlaylistDialog.close() }
                    Keys.onEscapePressed: renamePlaylistDialog.close()
                }
            }

            Row {
                anchors.right: parent.right; spacing: 6

                Rectangle {
                    width: 64; height: 24; radius: Design.UiTheme.compactRadius
                    color: cancelRename.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                    border.color: libraryRoot.borderSub; border.width: 1
                    Text { anchors.centerIn: parent; text: "Cancel"; color: libraryRoot.textSecond; font.pixelSize: window.sp(10) }
                    MouseArea {
                        id: cancelRename; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: renamePlaylistDialog.close()
                    }
                }
                Rectangle {
                    width: 64; height: 24; radius: Design.UiTheme.compactRadius
                    color: okRename.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.blueDim
                    Text { anchors.centerIn: parent; text: "Save"; color: libraryRoot.accentBlueLt; font.pixelSize: window.sp(10) }
                    MouseArea {
                        id: okRename; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: { doRename(); renamePlaylistDialog.close() }
                    }
                }
            }
        }

        function doRename() {
            var n = renameField.text.trim()
            if (!n || !libraryDb || !renamePlaylistDialog.playlistId) return
            libraryDb.renamePlaylist(renamePlaylistDialog.playlistId, n)
            if (libraryRoot.currentPlaylistId === renamePlaylistDialog.playlistId)
                libraryRoot.currentPlaylistName = n
        }

        onOpened: { renameField.text = currentName; renameField.forceActiveFocus(); renameField.selectAll() }
    }

    // Remove from Library confirmation popup
    Popup {
        id: removeFromLibraryPopup
        property string trackId:    ""
        property string trackTitle: ""

        modal: true; focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: 300; height: 120
        x: (parent.width  - width)  / 2
        y: (parent.height - height) / 2

        background: Design.PopupFrame {}

        Column {
            anchors.fill: parent; anchors.margins: 14; spacing: 10

            Text { text: "Remove from Library?"; color: libraryRoot.textPrimary; font.pixelSize: window.sp(12); font.bold: true }
            Text {
                width: parent.width
                text: '"' + removeFromLibraryPopup.trackTitle + '" will be removed from the library. The file will not be deleted.'
                color: libraryRoot.textSecond; font.pixelSize: window.sp(10); wrapMode: Text.Wrap
            }

            Row {
                anchors.right: parent.right; spacing: 6

                Rectangle {
                    width: 64; height: 24; radius: Design.UiTheme.compactRadius
                    color: cancelRmLib.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                    border.color: libraryRoot.borderSub; border.width: 1
                    Text { anchors.centerIn: parent; text: "Cancel"; color: libraryRoot.textSecond; font.pixelSize: window.sp(10) }
                    MouseArea {
                        id: cancelRmLib; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: removeFromLibraryPopup.close()
                    }
                }
                Rectangle {
                    width: 64; height: 24; radius: Design.UiTheme.compactRadius
                    color: okRmLib.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                    Text { anchors.centerIn: parent; text: "Remove"; color: libraryRoot.accentRed; font.pixelSize: window.sp(10) }
                    MouseArea {
                        id: okRmLib; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (libraryDb) libraryDb.removeTrackFromLibrary(removeFromLibraryPopup.trackId)
                            if (libraryRoot.activeTab === "playlist")
                                libraryRoot.loadPlaylistTracks()
                            removeFromLibraryPopup.close()
                        }
                    }
                }
            }
        }
    }

    // Smart playlist create / edit dialog
    Popup {
        id: createSmartCollDialog
        objectName: "smartPlaylistDialog"
        parent: Overlay.overlay
        property string editId: ""  // empty = create, set = edit existing
        property var pendingSc: null
        property var ruleModels: []
        property bool matchAny: false
        property int matchCount: -1
        readonly property real rulesViewHeight: Math.min(Math.max(rulesColumn.implicitHeight, 48), 280)
        readonly property real fixedChrome: 377

        readonly property var fieldDefs: [
            { id: "bpm",        label: qsTr("BPM"),          type: "number" },
            { id: "key",        label: qsTr("Key"),          type: "key" },
            { id: "genre",      label: qsTr("Genre"),        type: "text" },
            { id: "rating",     label: qsTr("Rating"),       type: "number", hint: qsTr("0–5") },
            { id: "energy",     label: qsTr("Energy"),       type: "number", hint: qsTr("1–10") },
            { id: "playCount",  label: qsTr("Play count"),   type: "number" },
            { id: "dateAdded",  label: qsTr("Date added"),   type: "date" },
            { id: "title",      label: qsTr("Title"),        type: "text" },
            { id: "artist",     label: qsTr("Artist"),       type: "text" },
            { id: "album",      label: qsTr("Album"),        type: "text" },
            { id: "isAnalyzed", label: qsTr("Analysis"),     type: "bool" }
        ]
        readonly property var opsByType: ({
            number: [
                { op: "gte", label: qsTr("is at least") }, { op: "lte", label: qsTr("is at most") },
                { op: "eq", label: qsTr("is") }, { op: "ne", label: qsTr("is not") },
                { op: "gt", label: qsTr("is greater than") }, { op: "lt", label: qsTr("is less than") }],
            text: [
                { op: "contains", label: qsTr("contains") }, { op: "not_contains", label: qsTr("does not contain") },
                { op: "eq", label: qsTr("is") }, { op: "ne", label: qsTr("is not") },
                { op: "is_empty", label: qsTr("is empty") }, { op: "is_not_empty", label: qsTr("is not empty") }],
            key: [
                { op: "eq", label: qsTr("is") }, { op: "ne", label: qsTr("is not") },
                { op: "is_empty", label: qsTr("is empty") }, { op: "is_not_empty", label: qsTr("is set") }],
            date: [{ op: "within_days", label: qsTr("was added in the last") }],
            bool: [{ op: "eq", label: qsTr("is analyzed") }, { op: "ne", label: qsTr("is not analyzed") }]
        })

        function fieldDef(id) {
            for (const f of fieldDefs)
                if (f.id === id) return f
            return fieldDefs[0]
        }
        function defaultRule() { return { field: "bpm", op: "gte", value: "" } }

        modal: true; focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0
        width: Math.min(620, parent.width - 32)
        height: Math.min(parent.height - 48,
                         fixedChrome + rulesViewHeight)
        x: (parent.width  - width)  / 2
        y: (parent.height - height) / 2

        background: Design.PopupFrame { radius: Design.UiTheme.dialogRadius }

        // Rows hold their own edits; collect them before the list is rebuilt.
        function collectRules() {
            const rules = []
            for (let i = 0; i < scRulesRepeater.count; ++i) {
                const item = scRulesRepeater.itemAt(i)
                if (item) rules.push(item.currentRule())
            }
            return rules
        }
        function addRule() {
            const rules = collectRules()
            const last = rules.length ? rules[rules.length - 1] : null
            rules.push(last ? { field: last.field, op: last.op, value: "" } : defaultRule())
            ruleModels = rules
        }
        function duplicateRule(idx) {
            const rules = collectRules()
            rules.splice(idx + 1, 0, Object.assign({}, rules[idx]))
            ruleModels = rules
        }
        function removeRule(idx) {
            const rules = collectRules()
            rules.splice(idx, 1)
            ruleModels = rules.length ? rules : [defaultRule()]
        }
        function buildRulesJson() {
            const rules = collectRules().filter(r => {
                const type = fieldDef(r.field).type
                const needsValue = r.op !== "is_empty" && r.op !== "is_not_empty" && type !== "bool"
                return !needsValue || String(r.value).trim().length > 0
            }).map(r => {
                const type = fieldDef(r.field).type
                const numeric = type === "number" || type === "date"
                return { field: r.field, op: r.op,
                         value: type === "bool" ? 1 : numeric ? Number(String(r.value).replace(",", ".")) : r.value }
            })
            if (matchAny && rules.length)
                rules.push({ match: "any" })
            return JSON.stringify(rules)
        }
        function refreshCount() {
            if (!libraryDb || !visible) { matchCount = -1; return }
            const json = buildRulesJson()
            const parsed = JSON.parse(json).filter(r => !r.match)
            matchCount = parsed.length === 0 ? -1 : libraryDb.evaluateSmartCollection(json).length
        }
        Timer { id: countTimer; interval: 250; onTriggered: createSmartCollDialog.refreshCount() }

        function doSave() {
            const n = scNameField.text.trim()
            if (!n || !libraryDb) return
            const rj = buildRulesJson()
            if (editId)
                libraryDb.updateSmartCollection(editId, n, rj)
            else
                libraryDb.createSmartCollection(n, rj)
            libraryRoot.loadSmartCollections()
        }

        onRuleModelsChanged: countTimer.restart()
        onMatchAnyChanged: countTimer.restart()
        onOpened: {
            matchCount = -1
            let rules = []
            let any = false
            if (pendingSc) {
                scNameField.text = pendingSc.name || ""
                try {
                    const parsed = JSON.parse(pendingSc.rulesJson || "[]")
                    any = parsed.some(r => r.match === "any")
                    rules = parsed.filter(r => !r.match)
                } catch (e) { rules = [] }
                pendingSc = null
            } else {
                scNameField.text = ""
            }
            matchAny = any
            ruleModels = rules.length ? rules : [defaultRule()]
            scNameField.forceActiveFocus()
        }
        onClosed: { editId = ""; ruleModels = []; pendingSc = null; matchCount = -1 }

        ColumnLayout {
            id: scDialogContent
            anchors.fill: parent
            spacing: 0

            // Header
            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: Design.UiTheme.space6
                Layout.bottomMargin: Design.UiTheme.space4
                spacing: 2
                Text {
                    text: createSmartCollDialog.editId ? qsTr("Edit smart playlist") : qsTr("New smart playlist")
                    color: Design.UiTheme.textPrimary
                    font.family: Design.UiTheme.uiFontFamily
                    font.pixelSize: Design.UiTheme.fontHeading
                    font.weight: Font.DemiBold
                }
                Text {
                    text: qsTr("A smart playlist fills itself with every track that matches your rules, and stays up to date as your library changes.")
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: Design.UiTheme.textMuted
                    font.family: Design.UiTheme.uiFontFamily
                    font.pixelSize: 12
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Design.UiTheme.borderSubtle }

            // Body
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: Design.UiTheme.space6
                spacing: Design.UiTheme.space4

                Text {
                    text: qsTr("Name")
                    color: Design.UiTheme.textSecondary
                    font.family: Design.UiTheme.uiFontFamily
                    font.pixelSize: 12
                    font.weight: Font.Medium
                }
                Design.TextInputField {
                    id: scNameField
                    Layout.fillWidth: true
                    placeholderText: qsTr("For example: Peak-time house")
                    Keys.onEscapePressed: createSmartCollDialog.close()
                }

                RowLayout {
                    Layout.topMargin: Design.UiTheme.space3
                    spacing: Design.UiTheme.space3
                    Text {
                        text: qsTr("Include tracks that match")
                        color: Design.UiTheme.textSecondary
                        font.family: Design.UiTheme.uiFontFamily
                        font.pixelSize: 12
                        font.weight: Font.Medium
                    }
                    Design.Button {
                        density: "compact"
                        variant: "outline"
                        emphasized: !createSmartCollDialog.matchAny
                        text: qsTr("all rules")
                        onClicked: createSmartCollDialog.matchAny = false
                    }
                    Design.Button {
                        density: "compact"
                        variant: "outline"
                        emphasized: createSmartCollDialog.matchAny
                        text: qsTr("any rule")
                        onClicked: createSmartCollDialog.matchAny = true
                    }
                }

                // Rule list
                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 48
                    Layout.preferredHeight: createSmartCollDialog.rulesViewHeight
                    contentHeight: rulesColumn.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: Design.UiScrollBar { policy: ScrollBar.AsNeeded }

                    ColumnLayout {
                        id: rulesColumn
                        width: parent.width - 8
                        spacing: Design.UiTheme.space3

                        Repeater {
                            id: scRulesRepeater
                            model: createSmartCollDialog.ruleModels

                            RowLayout {
                                id: ruleRow
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                spacing: Design.UiTheme.space3

                                readonly property var def: createSmartCollDialog.fieldDef(fieldBox.currentValue)
                                readonly property var ops: createSmartCollDialog.opsByType[def.type]
                                readonly property string opId: opBox.currentValue || ops[0].op
                                readonly property bool valueless: opId === "is_empty" || opId === "is_not_empty"
                                    || def.type === "bool"

                                function currentRule() {
                                    return { field: fieldBox.currentValue, op: opId,
                                             value: valueless ? ""
                                                 : def.type === "key" ? keyBox.currentText : valueField.text }
                                }

                                Text {
                                    Layout.preferredWidth: 18
                                    horizontalAlignment: Text.AlignRight
                                    text: ruleRow.index === 0 ? qsTr("If") : (createSmartCollDialog.matchAny ? qsTr("or") : qsTr("and"))
                                    color: Design.UiTheme.textMuted
                                    font.family: Design.UiTheme.uiFontFamily
                                    font.pixelSize: 12
                                }
                                Design.ComboBox {
                                    id: fieldBox
                                    density: "compact"
                                    Layout.preferredWidth: 130
                                    model: createSmartCollDialog.fieldDefs
                                    textRole: "label"
                                    valueRole: "id"
                                    currentIndex: Math.max(0, createSmartCollDialog.fieldDefs.findIndex(
                                        f => f.id === ruleRow.modelData.field))
                                    onActivated: { opBox.currentIndex = 0; countTimer.restart() }
                                }
                                Design.ComboBox {
                                    id: opBox
                                    density: "compact"
                                    Layout.preferredWidth: 150
                                    model: ruleRow.ops
                                    textRole: "label"
                                    valueRole: "op"
                                    currentIndex: Math.max(0, ruleRow.ops.findIndex(o => o.op === ruleRow.modelData.op))
                                    onActivated: countTimer.restart()
                                }
                                Design.ComboBox {
                                    // Camelot keys are picked, not typed.
                                    id: keyBox
                                    density: "compact"
                                    Layout.fillWidth: true
                                    visible: ruleRow.def.type === "key" && !ruleRow.valueless
                                    readonly property var keys: Array.from({ length: 24 },
                                        (_, i) => (Math.floor(i / 2) + 1) + (i % 2 ? "B" : "A"))
                                    model: keys
                                    currentIndex: Math.max(0, keys.indexOf(String(ruleRow.modelData.value)))
                                    onActivated: countTimer.restart()
                                    onCurrentTextChanged: if (visible) valueField.text = currentText
                                }
                                Design.TextInputField {
                                    id: valueField
                                    density: "compact"
                                    Layout.fillWidth: true
                                    visible: ruleRow.def.type !== "key" && !ruleRow.valueless
                                    text: ruleRow.modelData.value === undefined ? "" : String(ruleRow.modelData.value)
                                    placeholderText: ruleRow.def.type === "date" ? qsTr("days")
                                        : (ruleRow.def.hint || (ruleRow.def.type === "number" ? qsTr("number") : qsTr("text")))
                                    inputMethodHints: ruleRow.def.type === "number" || ruleRow.def.type === "date"
                                        ? Qt.ImhFormattedNumbersOnly : Qt.ImhNone
                                    onTextChanged: countTimer.restart()
                                }
                                Text {
                                    visible: ruleRow.def.type === "date" && !ruleRow.valueless
                                    text: qsTr("days")
                                    color: Design.UiTheme.textMuted
                                    font.family: Design.UiTheme.uiFontFamily
                                    font.pixelSize: 12
                                }
                                Item { Layout.fillWidth: true; visible: ruleRow.valueless }
                                Design.IconButton {
                                    glyph: "plus"
                                    density: "compact"
                                    variant: "ghost"
                                    Accessible.name: qsTr("Duplicate rule")
                                    ToolTip.visible: hovered
                                    ToolTip.text: Accessible.name
                                    onClicked: createSmartCollDialog.duplicateRule(ruleRow.index)
                                }
                                Design.IconButton {
                                    glyph: "close"
                                    density: "compact"
                                    variant: "ghost"
                                    enabled: createSmartCollDialog.ruleModels.length > 1
                                    Accessible.name: qsTr("Remove rule")
                                    ToolTip.visible: hovered
                                    ToolTip.text: Accessible.name
                                    onClicked: createSmartCollDialog.removeRule(ruleRow.index)
                                }
                            }
                        }
                    }
                }

                Design.Button {
                    density: "compact"
                    variant: "outline"
                    text: qsTr("Add rule")
                    onClicked: createSmartCollDialog.addRule()
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Design.UiTheme.borderSubtle }

            // Footer: live result count and actions
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: Design.UiTheme.space6
                Layout.topMargin: Design.UiTheme.space4
                Layout.bottomMargin: Design.UiTheme.space4
                spacing: Design.UiTheme.space4

                Text {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    color: createSmartCollDialog.matchCount === 0 ? Design.UiTheme.cue : Design.UiTheme.textSecondary
                    font.family: Design.UiTheme.uiFontFamily
                    font.pixelSize: 12
                    text: createSmartCollDialog.matchCount < 0
                        ? qsTr("Add at least one rule with a value to see matching tracks.")
                        : qsTr("%n track(s) match right now", "", createSmartCollDialog.matchCount)
                }
                Design.Button {
                    text: qsTr("Cancel")
                    variant: "outline"
                    onClicked: createSmartCollDialog.close()
                }
                Design.Button {
                    text: createSmartCollDialog.editId ? qsTr("Save changes") : qsTr("Create playlist")
                    variant: "primary"
                    enabled: scNameField.text.trim().length > 0 && createSmartCollDialog.matchCount >= 0
                    onClicked: { createSmartCollDialog.doSave(); createSmartCollDialog.close() }
                }
            }
        }
    }

    // Save Crate as Playlist dialog
    Popup {
        id: saveCrateDialog
        modal: true; focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: 270; height: 104
        x: (parent.width  - width)  / 2
        y: (parent.height - height) / 2
        background: Design.PopupFrame {}

        Column {
            anchors.fill: parent; anchors.margins: 14; spacing: 8

            Text { text: "Save crate as playlist"
                color: libraryRoot.textPrimary; font.pixelSize: window.sp(12); font.bold: true }

            Rectangle {
                width: parent.width; height: 26; radius: Design.UiTheme.controlRadius
                color: Design.UiTheme.panelInset
                border.color: saveCrateNameField.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub; border.width: 1

                TextField {
                    id: saveCrateNameField
                    anchors.fill: parent
                    color: libraryRoot.textPrimary; font.pixelSize: window.sp(11)
                    background: Item {}
                    leftPadding: 8; topPadding: 0; bottomPadding: 0
                    placeholderText: "Playlist name…"
                    Keys.onReturnPressed: { doSaveCrate(); saveCrateDialog.close() }
                    Keys.onEscapePressed: saveCrateDialog.close()
                }
            }

            Row {
                anchors.right: parent.right; spacing: 6

                Rectangle {
                    width: 64; height: 24; radius: Design.UiTheme.compactRadius
                    color: cancelSaveCrateMa.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                    border.color: libraryRoot.borderSub; border.width: 1
                    Text { anchors.centerIn: parent; text: "Cancel"; color: libraryRoot.textSecond; font.pixelSize: window.sp(10) }
                    MouseArea { id: cancelSaveCrateMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: saveCrateDialog.close() }
                }
                Rectangle {
                    width: 64; height: 24; radius: Design.UiTheme.compactRadius
                    color: okSaveCrateMa.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.blueDim
                    Text { anchors.centerIn: parent; text: "Save"; color: libraryRoot.accentBlueLt; font.pixelSize: window.sp(10) }
                    MouseArea { id: okSaveCrateMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: { doSaveCrate(); saveCrateDialog.close() } }
                }
            }
        }

        function doSaveCrate() {
            var n = saveCrateNameField.text.trim()
            if (!n || !libraryDb) return
            libraryDb.savePrepareCrateAsPlaylist(n)
        }

        onOpened: { saveCrateNameField.text = ""; saveCrateNameField.forceActiveFocus() }
    }

    // Delete confirmation popup
    Popup {
        id: deleteConfirmPopup
        property string playlistId:   ""
        property string playlistName: ""

        modal: true; focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: 270; height: 110
        x: (parent.width  - width)  / 2
        y: (parent.height - height) / 2

        background: Design.PopupFrame {}

        Column {
            anchors.fill: parent; anchors.margins: 14; spacing: 10

            Text { text: "Delete playlist?"; color: libraryRoot.textPrimary; font.pixelSize: window.sp(12); font.bold: true }
            Text {
                width: parent.width
                text: '"' + deleteConfirmPopup.playlistName + '" will be permanently deleted.'
                color: libraryRoot.textSecond; font.pixelSize: window.sp(10); wrapMode: Text.Wrap
            }

            Row {
                anchors.right: parent.right; spacing: 6

                Rectangle {
                    width: 64; height: 24; radius: Design.UiTheme.compactRadius
                    color: cancelDel.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                    border.color: libraryRoot.borderSub; border.width: 1
                    Text { anchors.centerIn: parent; text: "Cancel"; color: libraryRoot.textSecond; font.pixelSize: window.sp(10) }
                    MouseArea {
                        id: cancelDel; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: deleteConfirmPopup.close()
                    }
                }
                Rectangle {
                    width: 64; height: 24; radius: Design.UiTheme.compactRadius
                    color: okDel.containsMouse ? Design.UiTheme.panelRaised : Design.UiTheme.panelInset
                    Text { anchors.centerIn: parent; text: "Delete"; color: libraryRoot.accentRed; font.pixelSize: window.sp(10) }
                    MouseArea {
                        id: okDel; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (libraryDb) libraryDb.deletePlaylist(deleteConfirmPopup.playlistId)
                            if (libraryRoot.currentPlaylistId === deleteConfirmPopup.playlistId) {
                                libraryRoot.currentPlaylistId = ""
                                libraryRoot.currentPlaylistName = ""
                                libraryRoot.activeTab = "library"
                            }
                            deleteConfirmPopup.close()
                        }
                    }
                }
            }
        }
    }

    PreviewControlBar {
        id: globalPreviewBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        z: 280
    }

    // Track notes panel — slides up from the bottom of the content area
    Rectangle {
        id: notesPanel
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.bottomMargin: libraryRoot.previewBarReserve
        height: libraryRoot.notesPanelOpen ? 160 : 0
        clip: true
        color: Design.UiTheme.panel
        border.color: libraryRoot.borderSub; border.width: notesPanel.height > 0 ? 1 : 0
        z: 300

        Behavior on height { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }

        // Load notes when panel opens
        property string loadedNotes: ""
        onVisibleChanged: if (libraryRoot.notesPanelOpen) loadNotesForPanel()

        Connections {
            target: libraryRoot
            function onNotesPanelOpenChanged() {
                if (libraryRoot.notesPanelOpen) notesPanel.loadNotesForPanel()
            }
            function onNotesPanelTrackIdChanged() {
                if (libraryRoot.notesPanelOpen) notesPanel.loadNotesForPanel()
            }
        }

        function loadNotesForPanel() {
            if (!libraryDb || !libraryRoot.notesPanelTrackId) { loadedNotes = ""; return }
            var meta = libraryDb.getTrackMeta(libraryRoot.notesPanelTrackId)
            loadedNotes = meta ? (meta.notes || "") : ""
            notesEdit.text = loadedNotes
        }

        Column {
            anchors.fill: parent; anchors.margins: 10; spacing: 6
            visible: notesPanel.height > 20

            // Header row
            Item {
                width: parent.width
                height: 22

                Text {
                    text: "Notes — " + libraryRoot.notesPanelTitle
                    color: libraryRoot.textSecond; font.pixelSize: window.sp(10)
                    elide: Text.ElideRight
                    width: parent.width - 50
                    anchors.verticalCenter: parent.verticalCenter
                }

                Row {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6

                    Rectangle {
                        width: 52; height: 20; radius: 0
                        color: saveNotesMa.containsMouse ? Design.UiTheme.greenDim : "transparent"
                        border.color: saveNotesMa.containsMouse ? libraryRoot.accentGreen : libraryRoot.borderSub; border.width: 1
                        Text { anchors.centerIn: parent; text: "Save"; color: libraryRoot.accentGreen; font.pixelSize: window.sp(9) }
                        MouseArea {
                            id: saveNotesMa; anchors.fill: parent
                            hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                if (libraryDb && libraryRoot.notesPanelTrackId)
                                    libraryDb.setTrackNotes(libraryRoot.notesPanelTrackId, notesEdit.text)
                                libraryRoot.notesPanelOpen = false
                            }
                        }
                    }

                    Rectangle {
                        width: 20; height: 20; radius: 0
                        color: closeNotesMa.containsMouse ? Design.UiTheme.panelRaised : "transparent"
                        border.color: libraryRoot.borderSub; border.width: 1
                        Text { anchors.centerIn: parent; text: "×"; color: libraryRoot.textSecond; font.pixelSize: window.sp(12) }
                        MouseArea {
                            id: closeNotesMa; anchors.fill: parent
                            hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                            onClicked: libraryRoot.notesPanelOpen = false
                        }
                    }
                }
            }

            // Notes text area
            Rectangle {
                width: parent.width
                height: parent.height - 30
                color: Design.UiTheme.panelInset; radius: 0
                border.color: notesEdit.activeFocus ? libraryRoot.accentBlue : libraryRoot.borderSub; border.width: 1

                TextEdit {
                    id: notesEdit
                    anchors.fill: parent
                    anchors.margins: 4
                    color: libraryRoot.textPrimary
                    font.pixelSize: window.sp(11)
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                    Keys.onEscapePressed: libraryRoot.notesPanelOpen = false
                }
            }
        }
    }
}
