import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Dialogs as Dialogs
import DJSoftware
import "../components" as Kit

Item {
    id: settingsWindow
    implicitWidth: 800
    implicitHeight: 600
    property bool active: visible
    property bool categoriesOpen: false
    onCompactNavigationChanged: if (!compactNavigation) categoriesOpen = false
    readonly property bool compactNavigation: width < 760 || height < 530
    readonly property bool touchNavigation: compactNavigation
        || (!!Window.window && Window.window.allInOneMode === true)
    readonly property bool compactContent: width - (compactNavigation ? 0 : 209) < 600
    readonly property int formLabelWidth: compactContent ? 100 : 130
    readonly property int pageMargin: compactContent ? UiTheme.space5 : UiTheme.space7
    readonly property var activeAudio: settingsManager && settingsManager.activeAudioSetup
                                      ? settingsManager.activeAudioSetup : ({ open: false })
    function channelPair(channel) {
        return channel > 0 ? channel + "–" + (channel + 1) : "Off"
    }

    component CategoryEntry: ItemDelegate {
        id: entry
        required property var modelData
        text: modelData.label
        highlighted: modelData.page === settingsWindow.selectedCategory
        font.family: UiTheme.uiFontFamily
        font.pixelSize: 13
        leftPadding: 12
        rightPadding: 8

        contentItem: Text {
            text: entry.text
            color: entry.highlighted ? UiTheme.textPrimary : UiTheme.textSecondary
            font: entry.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: UiTheme.controlRadius
            color: UiTheme.controlFill("ghost", entry.enabled, entry.highlighted,
                                        entry.hovered, entry.down, UiTheme.productAccent)
            border.width: entry.visualFocus ? 1 : 0
            border.color: UiTheme.focus

            Rectangle {
                visible: entry.highlighted
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: 2
                height: parent.height - 12
                radius: 1
                color: UiTheme.productAccent
            }
        }
    }

    component ClockSwitch: Kit.UiSwitch {}

    component ClockLabel: Text {
        color: UiTheme.textPrimary
        font.family: UiTheme.uiFontFamily
        font.pixelSize: 12
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
    }

    component ClockStatus: Text {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: UiTheme.textDim
        font.family: UiTheme.uiFontFamily
        font.pixelSize: 11
    }


    Component.onCompleted: updateAudioSettingsActivity()
    onActiveChanged: {
        if (!active)
            categoriesOpen = false
        updateAudioSettingsActivity()
    }

    function updateAudioSettingsActivity() {
        if (active) {
            if (!audioSyncPending) {
                audioSyncPending = true
                audioSyncTimer.start()
            }
            audioDeviceListTimer.start()
        } else {
            audioSyncTimer.stop()
            audioDeviceListTimer.stop()
            audioSyncPending = false
        }
    }

    // Backend notifications refresh immediately; this periodic scan also
    // catches device changes from drivers that don't reliably send hotplug events.
    Connections {
        target: deckA
        function onAudioDeviceConfigurationChanged() {
            settingsWindow.refreshAudioDeviceLists()
        }
        function onAudioDeviceListChanged() {
            settingsWindow.refreshAudioDeviceLists()
        }
    }

    // ── Rotary / keyboard navigation ─────────────────────────────────────────
    // The encoder of the all-in-one unit sends library_browse (turn), library_expand / library_load_deck_*
    // (push) and library_back. The same moves work with the arrow keys, Enter and Escape:
    //   categories: turn = next / previous category, push = go into the page
    //   page:       turn = next / previous control, push = use it (switch, button) or edit it (list, slider, number)
    //   editing:    turn = change the value, push or back = leave the control again
    property string navZone: "categories"
    property var navEditing: null

    function navIsInPage(item) {
        const page = pageStack.children[pageStack.currentIndex]
        for (let p = item; p; p = p.parent)
            if (p === page) return true
        return false
    }
    function navUsable(item) {
        return !!item && item.visible && item.enabled && item.activeFocusOnTab === true && navIsInPage(item)
    }
    function navEnsureVisible(item) {
        for (let p = item.parent; p; p = p.parent) {
            if (p.contentItem !== undefined && p.contentY !== undefined && p.contentHeight !== undefined && p.height > 0) {
                const top = item.mapToItem(p.contentItem, 0, 0).y
                const bottom = top + item.height
                const margin = 24
                if (top - margin < p.contentY) p.contentY = Math.max(0, top - margin)
                else if (bottom + margin > p.contentY + p.height)
                    p.contentY = Math.min(Math.max(0, p.contentHeight - p.height), bottom + margin - p.height)
                return
            }
        }
    }
    function navFocusItem(item) {
        item.forceActiveFocus(Qt.TabFocusReason)
        navEnsureVisible(item)
    }
    function navMoveInPage(step) {
        const window = Window.window
        let current = window ? window.activeFocusItem : null
        if (!current || !navIsInPage(current)) {
            // Start at the first (or last) usable control of the page.
            const page = pageStack.children[pageStack.currentIndex]
            let item = page
            for (let guard = 0; guard < 400 && item; ++guard) {
                item = item.nextItemInFocusChain(true)
                if (navUsable(item)) { navFocusItem(item); return true }
            }
            return false
        }
        let item = current
        for (let guard = 0; guard < 400; ++guard) {
            item = item.nextItemInFocusChain(step > 0)
            if (!item || item === current) return false
            if (navUsable(item)) { navFocusItem(item); return true }
            if (!navIsInPage(item) && !item.visible) continue
            if (!navIsInPage(item)) return false      // left the page: stay on the last control
        }
        return false
    }
    function navAdjust(step) {
        const item = navEditing
        if (!item) return
        if (step > 0) { if (item.incrementCurrentIndex) item.incrementCurrentIndex(); else item.increase() }
        else { if (item.decrementCurrentIndex) item.decrementCurrentIndex(); else item.decrease() }
    }
    function navBrowse(steps) {
        if (!steps) return
        const direction = steps > 0 ? 1 : -1
        if (navEditing) { navAdjust(direction * Math.min(8, Math.abs(steps))); return }
        if (navZone === "categories") {
            const index = categories.findIndex(category => category.page === selectedCategory)
            const next = Math.max(0, Math.min(categories.length - 1, index + direction))
            selectedCategory = categories[next].page
            return
        }
        navMoveInPage(direction)
    }
    function navPress() {
        if (navEditing) { navEditing = null; return }
        if (navZone === "categories") {
            navZone = "content"
            navMoveInPage(1)
            return
        }
        const window = Window.window
        const item = window ? window.activeFocusItem : null
        if (!item || !navIsInPage(item)) { navMoveInPage(1); return }
        if (item.incrementCurrentIndex !== undefined || (item.increase !== undefined && item.decrease !== undefined))
            navEditing = item                        // list, slider, number: the next turns change the value
        else if (item.click !== undefined) item.click()
        else if (item.toggle !== undefined) item.toggle()
    }
    function navBack() {
        if (navEditing) { navEditing = null; return }
        if (navZone === "content") {
            navZone = "categories"
            settingsWindow.forceActiveFocus()
        }
    }
    onSelectedCategoryChanged: { navEditing = null }
    Connections {
        target: typeof parameterStore !== "undefined" && parameterStore ? parameterStore : null
        enabled: settingsWindow.visible && settingsWindow.active
        function onParameterChanged(id, value) {
            if (typeof window !== "undefined" && window && window.isActiveScreen === false) return
            if (id === "library_browse") settingsWindow.navBrowse(Math.round(value))
            else if (value > 0 && (id === "library_expand" || id.indexOf("library_load_deck_") === 0)) settingsWindow.navPress()
            else if (value > 0 && (id === "library_back" || id === "library_collapse")) settingsWindow.navBack()
        }
    }
    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_Down) { navBrowse(1); event.accepted = true }
        else if (event.key === Qt.Key_Up) { navBrowse(-1); event.accepted = true }
        else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) { navPress(); event.accepted = true }
        else if (event.key === Qt.Key_Escape) { navBack(); event.accepted = true }
    }

    // ── Navigation categories ────────────────────────────────────────────────
    property int selectedCategory: 0
    property int pendingAudioSampleRate: 44100
    property int pendingAudioBufferSize: 512
    property string pendingAudioDeviceType: ""
    property bool audioUiSyncing: false
    property bool audioSyncPending: false
    property bool audioOutputsAvailable: false
    property bool selectedAudioBackendHasOutputs: false
    property var audioBackendOutputSummary: []
    property var outputChannelPairsCache: ({})
    property var mappingEditorInstance: null

    readonly property var audioRoleDefinitions: [
        {
            key: "master",
            label: "Master",
            outputDeviceProperty: "pendingMasterOutputDevice",
            firstChannelProperty: "pendingMasterFirstChannel",
            channelPairsProperty: "masterChannelPairOptions"
        },
        {
            key: "headphones",
            label: "Headphones",
            outputDeviceProperty: "pendingHeadphonesOutputDevice",
            firstChannelProperty: "pendingHeadphonesFirstChannel",
            channelPairsProperty: "headphonesChannelPairOptions"
        },
        {
            key: "booth",
            label: "Booth",
            outputDeviceProperty: "pendingBoothOutputDevice",
            firstChannelProperty: "pendingBoothFirstChannel",
            channelPairsProperty: "boothChannelPairOptions"
        }
    ]

    component AudioRoleRow: RowLayout {
        id: audioRoleRow
        required property var modelData
        Layout.fillWidth: true
        spacing: UiTheme.space6

        property alias channelCombo: channelCombo

        Text {
            Layout.preferredWidth: settingsWindow.formLabelWidth
            text: audioRoleRow.modelData.label
            color: UiTheme.textSecondary
        }

        ComboBox {
            id: channelCombo
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.minimumHeight: UiTheme.touchTarget
            Accessible.name: audioRoleRow.modelData.label + " channels"
            placeholderText: "No channels"
            model: settingsWindow[audioRoleRow.modelData.channelPairsProperty]
            onActivated: index => {
                const role = audioRoleRow.modelData.key
                const options = settingsWindow[audioRoleRow.modelData.channelPairsProperty]
                if (index >= 0 && index < options.length)
                    settingsWindow.setRoleSelections(role, settingsWindow.pendingMasterOutputDevice,
                                                     settingsWindow.parseFirstChannel(options[index]))
            }
        }
    }

    Component.onDestruction: {
        if (settingsWindow.mappingEditorInstance) {
            settingsWindow.mappingEditorInstance.destroy()
            settingsWindow.mappingEditorInstance = null
        }
    }

    function showMappingEditor() {
        if (!mappingEditorInstance)
            mappingEditorInstance = mappingEditorFactory.createObject(null)
        if (!mappingEditorInstance)
            return
        mappingEditorInstance.show()
        mappingEditorInstance.raise()
        mappingEditorInstance.requestActivate()
    }

    property string pendingMasterOutputDevice: ""
    property int pendingMasterFirstChannel: 1

    property string pendingHeadphonesOutputDevice: ""
    property int pendingHeadphonesFirstChannel: -1

    property string pendingBoothOutputDevice: ""
    property int pendingBoothFirstChannel: -1

    property var audioDeviceTypeOptions: []
    property var audioOutputDeviceOptions: []
    property var masterChannelPairOptions: ["None", "1-2"]
    property var headphonesChannelPairOptions: ["None", "1-2"]
    property var boothChannelPairOptions: ["None", "1-2"]

    Timer {
        id: audioSyncTimer
        interval: 0
        repeat: false
        onTriggered: {
            settingsWindow.audioSyncPending = false
            settingsWindow.syncAudioSettings()
        }
    }

    // Keep checking while settings are open if a backend has not enumerated any
    // real outputs yet. Device types may become ready well after the panel opens.
    Timer {
        id: audioDeviceListTimer
        interval: settingsWindow.audioOutputsAvailable ? 5000 : 1500
        repeat: true
        onTriggered: {
            settingsWindow.reloadAudioDeviceLists()
        }
    }

    readonly property var categories: [
        { page: 0, label: "Audio & Monitoring", icon: "audio" },
        { page: 1, label: "Controllers", icon: "controller" },
        { page: 4, label: "Decks & Sync", icon: "sync" },
        { page: 6, label: "Recording", icon: "audio" },
        { page: 2, label: "Library", icon: "library" },
        { page: 11, label: qsTr("DJ Network"), icon: "controller" },
        { page: 12, label: qsTr("BROCKDJ Link"), icon: "sync" },
        { page: 10, label: "Workspace", icon: "library" },
        { page: 8, label: "Library Sources", icon: "library" },
        { page: 3, label: "Track Analysis", icon: "analysis" },
        { page: 7, label: "Stems", icon: "analysis" },
        { page: 5, label: "About & License", icon: "legal" }
    ]

    readonly property bool isJackDeviceSelected: String(pendingAudioDeviceType).toLowerCase().indexOf("jack") >= 0

    readonly property var sampleRateOptions: [
        { label: "44.1 kHz", value: 44100 },
        { label: "48 kHz", value: 48000 },
        { label: "88.2 kHz", value: 88200 },
        { label: "96 kHz", value: 96000 }
    ]

    readonly property var standardBufferSizeOptions: [
        { label: "64 samples", value: 64 },
        { label: "128 samples", value: 128 },
        { label: "256 samples (low latency)", value: 256 },
        { label: "512 samples (safe)", value: 512 },
        { label: "1024 samples", value: 1024 },
        { label: "2048 samples", value: 2048 },
        { label: "4096 samples", value: 4096 }
    ]

    readonly property var jackBufferSizeOptions: [
        { label: "64 frames/period", value: 64 },
        { label: "128 frames/period", value: 128 },
        { label: "256 frames/period", value: 256 },
        { label: "512 frames/period", value: 512 },
        { label: "1024 frames/period", value: 1024 },
        { label: "2048 frames/period", value: 2048 },
        { label: "4096 frames/period", value: 4096 }
    ]

    readonly property var bufferSizeOptions: isJackDeviceSelected
        ? jackBufferSizeOptions
        : standardBufferSizeOptions

    function indexForValue(options, value) {
        for (var i = 0; i < options.length; ++i) {
            if (options[i].value === value)
                return i
            if (options[i].minValue !== undefined && options[i].maxValue !== undefined
                    && value >= options[i].minValue && value <= options[i].maxValue)
                return i
        }
        return 0
    }

    function indexForText(options, value) {
        for (var i = 0; i < options.length; ++i) {
            if (String(options[i]).toLowerCase() === String(value).toLowerCase())
                return i
        }
        return -1
    }

    function firstRealOutput(options) {
        for (var i = 0; i < options.length; ++i) {
            if (String(options[i]).toLowerCase() !== "none")
                return String(options[i])
        }
        return "None"
    }

    function parseFirstChannel(pairText) {
        if (!pairText || String(pairText) === "None")
            return -1
        var parts = String(pairText).split("-")
        var first = parseInt(parts[0])
        return isNaN(first) ? -1 : first
    }

    function pairTextForFirstChannel(options, firstChannel) {
        if (firstChannel < 1)
            return "None"
        var desired = String(firstChannel) + "-" + String(firstChannel + 1)
        if (indexForText(options, desired) >= 0)
            return desired
        return options.length > 0 ? String(options[0]) : "None"
    }

    function outputPairCacheKey(outputDevice) {
        return String(pendingAudioDeviceType) + "|" + String(outputDevice)
    }

    function getOutputPairOptions(outputDevice) {
        var key = outputPairCacheKey(outputDevice)
        if (outputChannelPairsCache[key] !== undefined)
            return outputChannelPairsCache[key]

        var options = (deckA && deckA.getAvailableOutputChannelPairs)
            ? deckA.getAvailableOutputChannelPairs(pendingAudioDeviceType, outputDevice)
            : []
        if (!options || options.length === 0)
            options = ["None", "1-2"]

        outputChannelPairsCache[key] = options
        return options
    }

    function getRoleSelections(role) {
        var definition = roleDefinition(role)
        return {
            outputDevice: settingsWindow[definition.outputDeviceProperty],
            firstChannel: settingsWindow[definition.firstChannelProperty]
        }
    }

    function setRoleSelections(role, outputDevice, firstChannel) {
        var definition = roleDefinition(role)
        settingsWindow[definition.outputDeviceProperty] = outputDevice
        settingsWindow[definition.firstChannelProperty] = firstChannel
    }

    function roleDefinition(role) {
        for (var i = 0; i < audioRoleDefinitions.length; ++i) {
            if (audioRoleDefinitions[i].key === role)
                return audioRoleDefinitions[i]
        }
        throw new Error("Unknown audio output role: " + role)
    }

    function roleRow(role) {
        return audioRoleRepeater.itemAt(audioRoleDefinitions.indexOf(roleDefinition(role)))
    }

    function selectedRoleSelections(role) {
        var selections = getRoleSelections(role)
        var row = roleRow(role)
        if (!row)
            return selections

        selections.outputDevice = pendingMasterOutputDevice

        var definition = roleDefinition(role)
        var pairOptions = settingsWindow[definition.channelPairsProperty]
        if (row.channelCombo.currentIndex >= 0
                && row.channelCombo.currentIndex < pairOptions.length)
            selections.firstChannel = parseFirstChannel(pairOptions[row.channelCombo.currentIndex])
        return selections
    }

    function refreshRoleOutputAndPairs(role) {
        if (!deckA || !deckA.getAvailableAudioOutputDevices)
            return

        var selections = getRoleSelections(role)
        var outputOptions = audioOutputDeviceOptions
        if (!outputOptions || outputOptions.length === 0)
            outputOptions = ["None"]

        // Only override the saved device when the list actually has real devices.
        // If the list contains only "None" the device scan is still incomplete —
        // preserve the saved name so it is found on the next (500 ms) refresh.
        var listHasRealDevices = outputOptions.length > 1 ||
            (outputOptions.length === 1 && String(outputOptions[0]).toLowerCase() !== "none")
        if (listHasRealDevices && indexForText(outputOptions, selections.outputDevice) < 0)
            selections.outputDevice = firstRealOutput(outputOptions)

        setRoleSelections(role, selections.outputDevice, selections.firstChannel)

        audioUiSyncing = true
        if (role === "master")
            masterOutputCombo.currentIndex = Math.max(0, indexForText(outputOptions, selections.outputDevice))
        refreshRoleChannelPairs(role)
        audioUiSyncing = false
    }

    function refreshRoleChannelPairs(role) {
        if (!deckA || !deckA.getAvailableOutputChannelPairs)
            return

        var selections = getRoleSelections(role)
        selections.outputDevice = pendingMasterOutputDevice
        var pairOptions = getOutputPairOptions(selections.outputDevice)

        var pairText = pairTextForFirstChannel(pairOptions, selections.firstChannel)
        if (role === "master"
                && String(selections.outputDevice).toLowerCase() !== "none"
                && String(selections.outputDevice) !== ""
                && pairText === "None") {
            pairText = pairOptions.length > 1 ? String(pairOptions[1]) : "1-2"
        }
        var firstChannel = parseFirstChannel(pairText)
        setRoleSelections(role, selections.outputDevice, firstChannel)

        var definition = roleDefinition(role)
        audioUiSyncing = true
        settingsWindow[definition.channelPairsProperty] = pairOptions
        var row = roleRow(role)
        if (row)
            row.channelCombo.currentIndex = Math.max(0, indexForText(pairOptions, pairText))
        audioUiSyncing = false
    }

    function refreshOutputsForPendingType() {
        if (!deckA || !deckA.getAvailableAudioOutputDevices)
            return

        outputChannelPairsCache = ({})

        // Assigning a ComboBox model changes currentIndex synchronously. Guard
        // the assignment itself so index 0 ("None") cannot overwrite a saved
        // device before we restore the intended index below.
        audioUiSyncing = true
        audioOutputDeviceOptions = settingsManager && settingsManager.getAvailableAudioOutputDevices
            ? settingsManager.getAvailableAudioOutputDevices(pendingAudioDeviceType)
            : deckA.getAvailableAudioOutputDevices(pendingAudioDeviceType)
        if (!audioOutputDeviceOptions || audioOutputDeviceOptions.length === 0)
            audioOutputDeviceOptions = ["None"]

        refreshRoleOutputAndPairs("master")
        refreshRoleOutputAndPairs("headphones")
        refreshRoleOutputAndPairs("booth")
        audioUiSyncing = false
    }

    function refreshAudioDeviceLists() {
        if (!deckA || !deckA.getAvailableAudioDeviceTypes) {
            audioDeviceTypeOptions = pendingAudioDeviceType ? [pendingAudioDeviceType] : [""]
            audioOutputDeviceOptions = pendingMasterOutputDevice ? [pendingMasterOutputDevice] : ["None"]
            masterChannelPairOptions = ["None", "1-2"]
            headphonesChannelPairOptions = ["None", "1-2"]
            boothChannelPairOptions = ["None", "1-2"]
            audioOutputsAvailable = false
            selectedAudioBackendHasOutputs = false
            audioBackendOutputSummary = []
            updateAudioDeviceListRetry()
            return
        }

        // The model assignment can emit currentIndexChanged immediately.
        audioUiSyncing = true
        audioDeviceTypeOptions = deckA.getAvailableAudioDeviceTypes()
        if (!audioDeviceTypeOptions || audioDeviceTypeOptions.length === 0)
            audioDeviceTypeOptions = [""]
        if (!pendingAudioDeviceType || indexForText(audioDeviceTypeOptions, pendingAudioDeviceType) < 0) {
            var currentType = deckA.getCurrentAudioDeviceType ? deckA.getCurrentAudioDeviceType() : ""
            if (currentType && indexForText(audioDeviceTypeOptions, currentType) >= 0)
                pendingAudioDeviceType = currentType
            else
                pendingAudioDeviceType = audioDeviceTypeOptions[0]
        }

        audioDeviceTypeCombo.currentIndex = Math.max(0, indexForText(audioDeviceTypeOptions, pendingAudioDeviceType))
        audioUiSyncing = false

        refreshOutputsForPendingType()
        refreshAudioBackendStatus()
        updateAudioDeviceListRetry()
    }

    function refreshAudioBackendStatus() {
        audioOutputsAvailable = false
        selectedAudioBackendHasOutputs = false
        audioBackendOutputSummary = []
        if (!deckA || !deckA.getAvailableAudioOutputDevices)
            return

        var summaries = []
        for (var i = 0; i < audioDeviceTypeOptions.length; ++i) {
            var backend = audioDeviceTypeOptions[i]
            if (!backend)
                continue
            var discovered = deckA.getAvailableAudioOutputDevices(backend)
            var outputs = []
            if (discovered) {
                for (var j = 0; j < discovered.length; ++j) {
                    var output = String(discovered[j]).trim()
                    if (output && output.toLowerCase() !== "none")
                        outputs.push(output)
                }
            }
            if (outputs.length > 0) {
                audioOutputsAvailable = true
                if (backend === pendingAudioDeviceType)
                    selectedAudioBackendHasOutputs = true
                summaries.push(backend + ": " + outputs.join(", "))
            } else {
                summaries.push(backend + ": no outputs")
            }
        }
        audioBackendOutputSummary = summaries
    }

    function updateAudioDeviceListRetry() {
        if (!active)
            audioDeviceListTimer.stop()
        else
            audioDeviceListTimer.start()
    }

    function reloadAudioDeviceLists() {
        if (settingsManager && settingsManager.refreshAudioDeviceLists) {
            settingsManager.refreshAudioDeviceLists()
        } else {
            refreshAudioDeviceLists()
        }
    }

    function syncAudioSettings() {
        if (!settingsManager)
            return

        pendingAudioDeviceType = settingsManager.audioDeviceType
        if (!pendingAudioDeviceType && deckA && deckA.getCurrentAudioDeviceType)
            pendingAudioDeviceType = deckA.getCurrentAudioDeviceType()

        pendingMasterOutputDevice = settingsManager.audioMasterOutputDevice
        pendingMasterFirstChannel = settingsManager.audioMasterFirstChannel

        pendingHeadphonesOutputDevice = settingsManager.audioHeadphonesOutputDevice
        pendingHeadphonesFirstChannel = settingsManager.audioHeadphonesFirstChannel

        pendingBoothOutputDevice = settingsManager.audioBoothOutputDevice
        pendingBoothFirstChannel = settingsManager.audioBoothFirstChannel

        pendingAudioSampleRate = settingsManager.audioSampleRate
        pendingAudioBufferSize = settingsManager.audioBufferSize

        audioUiSyncing = true
        sampleRateCombo.currentIndex = indexForValue(sampleRateOptions, pendingAudioSampleRate)
        bufferSizeCombo.currentIndex = indexForValue(bufferSizeOptions, pendingAudioBufferSize)
        audioUiSyncing = false

        // Populate device type and output combos immediately using the pending values
        // we just set — no separate timer needed for the first open.
        refreshAudioDeviceLists()
    }

    function applyAudioSettings() {
        if (!settingsManager)
            return

        var deviceType = audioDeviceTypeOptions.length > 0 && audioDeviceTypeCombo.currentIndex >= 0
            ? audioDeviceTypeOptions[audioDeviceTypeCombo.currentIndex] : pendingAudioDeviceType

        var masterSelections = selectedRoleSelections("master")
        var masterOutputDevice = masterSelections.outputDevice
        var masterFirstChannel = masterSelections.firstChannel
        var headphonesSelections = selectedRoleSelections("headphones")
        var headphonesOutputDevice = headphonesSelections.outputDevice
        var headphonesFirstChannel = headphonesSelections.firstChannel
        var boothSelections = selectedRoleSelections("booth")
        var boothOutputDevice = boothSelections.outputDevice
        var boothFirstChannel = boothSelections.firstChannel

        var sampleRate = sampleRateOptions[sampleRateCombo.currentIndex]?.value ?? pendingAudioSampleRate
        var bufferSize = bufferSizeOptions[bufferSizeCombo.currentIndex]?.value ?? pendingAudioBufferSize

        pendingAudioDeviceType = deviceType
        pendingMasterOutputDevice = masterOutputDevice
        pendingMasterFirstChannel = masterFirstChannel
        pendingHeadphonesOutputDevice = headphonesOutputDevice
        pendingHeadphonesFirstChannel = headphonesFirstChannel
        pendingBoothOutputDevice = boothOutputDevice
        pendingBoothFirstChannel = boothFirstChannel

        pendingAudioSampleRate = sampleRate
        pendingAudioBufferSize = bufferSize

        // Persist the complete routing atomically. The old property-by-property
        // path forced a synchronous XML write and signal emission for every field.
        settingsManager.setAudioConfiguration(deviceType,
                                              masterOutputDevice,
                                              masterFirstChannel,
                                              headphonesOutputDevice,
                                              headphonesFirstChannel,
                                              boothOutputDevice,
                                              boothFirstChannel,
                                              sampleRate,
                                              bufferSize)

        var deckToApply = deckA && deckA.applyAudioDeviceSettings ? deckA
            : (deckB && deckB.applyAudioDeviceSettings ? deckB : null)

        if (!deckToApply) {
            audioApplyStatus.text = "Audio engine is still starting. Open Settings again in a moment."
            audioApplyStatus.color = UiTheme.warning
            return
        }

        if (deviceType && String(deviceType).toLowerCase().indexOf("jack") >= 0
            && deckToApply && deckToApply.isJackServerRunning && !deckToApply.isJackServerRunning()) {
            audioApplyStatus.text = deckToApply.jackServerStatus
                ? deckToApply.jackServerStatus()
                : "JACK server not running. Start PipeWire-JACK or jackd."
            audioApplyStatus.color = UiTheme.warning
            return
        }

        var applied = deckToApply
            ? deckToApply.applyAudioDeviceSettings(deviceType,
                                                   masterOutputDevice,
                                                   sampleRate,
                                                   bufferSize,
                                                   masterFirstChannel,
                                                   headphonesFirstChannel,
                                                   boothFirstChannel)
            : false

        if (applied) {
            if (deckToApply && deckToApply.getCurrentAudioSampleRate) {
                var actualSR = deckToApply.getCurrentAudioSampleRate()
                var actualBuf = deckToApply.getCurrentAudioBufferSize()
                if (actualSR > 0) {
                    audioUiSyncing = true
                    sampleRateCombo.currentIndex = indexForValue(sampleRateOptions, actualSR)
                    audioUiSyncing = false
                }
                if (actualBuf > 0) {
                    audioUiSyncing = true
                    bufferSizeCombo.currentIndex = indexForValue(bufferSizeOptions, actualBuf)
                    audioUiSyncing = false
                }
            }

            var warningText = (deckToApply && deckToApply.audioDeviceFallbackMessage)
                ? deckToApply.audioDeviceFallbackMessage : ""
            var note = "Audio setup applied."
            if (isJackDeviceSelected) {
                var actualSRNote = (deckToApply && deckToApply.getCurrentAudioSampleRate)
                    ? deckToApply.getCurrentAudioSampleRate() : 0
                var actualBufNote = (deckToApply && deckToApply.getCurrentAudioBufferSize)
                    ? deckToApply.getCurrentAudioBufferSize() : 0
                var jackState = actualBufNote > 0 && actualSRNote > 0
                    ? actualBufNote + " frames @ " + (actualSRNote / 1000).toFixed(1) + " kHz"
                    : ""
                if (warningText) {
                    note = warningText + (jackState ? " Current JACK setting: " + jackState + "." : "")
                } else {
                    note = "Applied (JACK). Sample rate and frames/period follow the JACK server"
                        + (jackState ? " (" + jackState + ")." : ".")
                }
            } else if (warningText) {
                note = warningText
            }
            audioApplyStatus.text = note
            audioApplyStatus.color = warningText ? UiTheme.warning : UiTheme.green
        } else {
            var errText = (deckToApply && deckToApply.lastAudioDeviceError)
                ? deckToApply.lastAudioDeviceError
                : "Saved, but the requested device, channels, or buffer could not be applied right now."
            audioApplyStatus.text = errText
            audioApplyStatus.color = UiTheme.warning
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            visible: settingsWindow.compactNavigation
            Layout.fillWidth: true
            Layout.leftMargin: settingsWindow.pageMargin
            Layout.rightMargin: settingsWindow.pageMargin
            Layout.topMargin: 6
            Layout.bottomMargin: 6

            Button {
                objectName: "settingsCategoryPicker"
                Layout.fillWidth: true
                Layout.minimumHeight: UiTheme.touchTarget
                Accessible.name: settingsWindow.categoriesOpen ? "Back" : "Settings category"
                text: settingsWindow.categoriesOpen ? "‹  Back"
                    : (settingsWindow.categories.find(category => category.page === settingsWindow.selectedCategory)?.label
                       ?? "Settings") + "  ›"
                onClicked: settingsWindow.categoriesOpen = !settingsWindow.categoriesOpen
            }
        }

        ListView {
            id: compactCategoryList
            objectName: "settingsCompactCategoryList"
            visible: settingsWindow.compactNavigation && settingsWindow.categoriesOpen
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: settingsWindow.pageMargin
            Layout.rightMargin: settingsWindow.pageMargin
            clip: true
            model: settingsWindow.categories
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            delegate: CategoryEntry {
                objectName: "settingsCategory_" + modelData.page
                width: compactCategoryList.width
                height: UiTheme.touchTarget
                onClicked: {
                    settingsWindow.selectedCategory = modelData.page
                    settingsWindow.categoriesOpen = false
                }
            }
        }

        RowLayout {
            visible: !settingsWindow.compactNavigation || !settingsWindow.categoriesOpen
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Rectangle {
                visible: !settingsWindow.compactNavigation
                Layout.preferredWidth: 208
                Layout.fillHeight: true
                color: UiTheme.panel

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    Label {
                        text: "Settings"
                        color: UiTheme.textPrimary
                        font.pixelSize: 18
                        Layout.margins: 8
                    }
                    ListView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: settingsWindow.categories
                        currentIndex: settingsWindow.categories.findIndex(
                            category => category.page === settingsWindow.selectedCategory)
                        ScrollBar.vertical: ScrollBar {}
                        delegate: CategoryEntry {
                            width: ListView.view.width
                            height: settingsWindow.touchNavigation ? UiTheme.touchTarget : UiTheme.controlHeightNormal
                            onClicked: settingsWindow.selectedCategory = modelData.page
                        }
                    }
                }
            }
            Rectangle {
                visible: !settingsWindow.compactNavigation
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: UiTheme.separatorSubtle
            }

            StackLayout {
                id: pageStack
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: settingsWindow.selectedCategory

            // ── Page 0: Audio Setup ────────────────────────────────────────
            Item {
                Rectangle {
                    anchors.fill: parent
                    color: "transparent"

                    // A touchscreen must never require sideways scrolling to
                    // reach controls: contentWidth is pinned to the viewport
                    // width (never to the layout's own implicit width) and the
                    // horizontal scrollbar/flick is disabled outright, so
                    // overflow can only ever resolve vertically.
                    ScrollView {
                        objectName: "audioSettingsScroll"
                        anchors.fill: parent
                        anchors.margins: settingsWindow.pageMargin
                        anchors.bottomMargin: audioFooter.height + settingsWindow.pageMargin
                        clip: true
                        contentWidth: availableWidth
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    ColumnLayout {
                        width: parent.width
                        spacing: UiTheme.space6

                        RowLayout {
                            Layout.fillWidth: true
                            Text {
                                text: "Audio & Monitoring"
                                color: UiTheme.textPrimary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 18
                                font.bold: true
                                Layout.fillWidth: true
                            }
                            Button {
                                text: "Reload devices"
                                Layout.minimumHeight: settingsWindow.compactContent ? UiTheme.touchTarget : 32
                                onClicked: settingsWindow.reloadAudioDeviceLists()
                            }
                        }
                        Rectangle {
                            objectName: "activeAudioCard"
                            Layout.fillWidth: true
                            implicitHeight: activeSetupDetails.implicitHeight + UiTheme.space7
                            color: UiTheme.surfaceInset

                            ColumnLayout {
                                id: activeSetupDetails
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 4
                                Label { text: "Active audio"; color: UiTheme.textPrimary; font.bold: true }
                                Label {
                                    objectName: "activeAudioDevice"
                                    Layout.fillWidth: true
                                    wrapMode: Text.Wrap
                                    color: settingsWindow.activeAudio.open ? UiTheme.textPrimary : UiTheme.warning
                                    text: settingsWindow.activeAudio.open
                                        ? settingsWindow.activeAudio.device + " · " + settingsWindow.activeAudio.backend
                                        : "No audio device open"
                                }
                                Label {
                                    Layout.fillWidth: true
                                    visible: settingsWindow.activeAudio.open === true
                                    wrapMode: Text.Wrap
                                    color: UiTheme.textSecondary
                                    text: visible ? (settingsWindow.activeAudio.sampleRate / 1000) + " kHz · "
                                          + settingsWindow.activeAudio.bufferSize + " frames" : ""
                                }
                                Label {
                                    Layout.fillWidth: true
                                    visible: settingsWindow.activeAudio.open === true
                                    wrapMode: Text.Wrap
                                    color: UiTheme.textSecondary
                                    text: visible ? "Master " + settingsWindow.channelPair(settingsWindow.activeAudio.master)
                                          + " · Headphones " + settingsWindow.channelPair(settingsWindow.activeAudio.headphones)
                                          + " · Booth " + settingsWindow.channelPair(settingsWindow.activeAudio.booth)
                                          + " · Input " + (settingsWindow.activeAudio.inputs || "Off") : ""
                                }
                            }
                        }

                        Text {
                            visible: !settingsWindow.audioOutputsAvailable
                                || !settingsWindow.selectedAudioBackendHasOutputs
                            text: !settingsWindow.audioOutputsAvailable
                                ? (settingsWindow.audioDeviceTypeOptions.length > 0
                                    && settingsWindow.audioDeviceTypeOptions[0] !== ""
                                    ? "No output devices found on any available audio API. Check the system audio service, then reload."
                                    : "No audio APIs are available. Check the application build and system audio service.")
                                : "The selected API (" + settingsWindow.pendingAudioDeviceType
                                    + ") has no outputs. Available outputs are listed below; choose an API with devices."
                            color: UiTheme.textDim
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 12
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                        }
                        Text {
                            visible: !settingsWindow.selectedAudioBackendHasOutputs
                                && settingsWindow.audioBackendOutputSummary.length > 0
                            text: "API outputs: " + settingsWindow.audioBackendOutputSummary.join("  |  ")
                            color: UiTheme.textDim
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 11
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            height: 1
                            color: UiTheme.separatorSubtle
                        }

                        Label {
                            text: "Device setup"
                            color: UiTheme.textPrimary
                            font.bold: true
                        }

                          // Global sound API
                          RowLayout {
                              Layout.fillWidth: true
                              spacing: UiTheme.space6

                              Text {
                                  text: "Sound API"
                                  color: UiTheme.textLabel
                                  font.family: UiTheme.uiFontFamily
                                  font.pixelSize: 12
                                  Layout.preferredWidth: settingsWindow.formLabelWidth
                              }

                              ComboBox {
                                  id: audioDeviceTypeCombo
                                  Layout.minimumHeight: settingsWindow.compactContent ? UiTheme.touchTarget : 32
                                  Layout.fillWidth: true
                                  model: settingsWindow.audioDeviceTypeOptions
                                  onCurrentIndexChanged: {
                                      if (settingsWindow.audioUiSyncing)
                                          return
                                      if (currentIndex >= 0 && currentIndex < settingsWindow.audioDeviceTypeOptions.length) {
                                          settingsWindow.pendingAudioDeviceType = settingsWindow.audioDeviceTypeOptions[currentIndex]
                                          settingsWindow.audioUiSyncing = true
                                          sampleRateCombo.currentIndex = settingsWindow.indexForValue(settingsWindow.sampleRateOptions, settingsWindow.pendingAudioSampleRate)
                                          bufferSizeCombo.currentIndex = settingsWindow.indexForValue(settingsWindow.bufferSizeOptions, settingsWindow.pendingAudioBufferSize)
                                          settingsWindow.audioUiSyncing = false
                                          settingsWindow.refreshOutputsForPendingType()
                                          settingsWindow.refreshAudioBackendStatus()
                                          settingsWindow.updateAudioDeviceListRetry()
                                      }
                                  }
                              }
                          }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: UiTheme.space6
                            Label {
                                text: "Output device"
                                Layout.preferredWidth: settingsWindow.formLabelWidth
                                color: UiTheme.textSecondary
                            }
                            ComboBox {
                                id: masterOutputCombo
                                objectName: "pendingAudioOutput"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.minimumHeight: UiTheme.touchTarget
                                Accessible.name: "Audio output device"
                                placeholderText: "No device selected"
                                model: settingsWindow.audioOutputDeviceOptions
                                onActivated: index => {
                                    if (index < 0 || index >= settingsWindow.audioOutputDeviceOptions.length)
                                        return
                                    settingsWindow.pendingMasterOutputDevice = settingsWindow.audioOutputDeviceOptions[index]
                                    settingsWindow.refreshRoleChannelPairs("master")
                                    settingsWindow.refreshRoleChannelPairs("headphones")
                                    settingsWindow.refreshRoleChannelPairs("booth")
                                }
                            }
                        }

                        Label {
                            text: "Output channels"
                            color: UiTheme.textPrimary
                            font.bold: true
                        }

                        Repeater {
                            id: audioRoleRepeater
                            model: settingsWindow.audioRoleDefinitions
                            delegate: AudioRoleRow {}
                        }

                        // Sample Rate row
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: UiTheme.space6

                            Text {
                                text: settingsWindow.isJackDeviceSelected ? "Sample Rate (JACK)" : "Sample Rate"
                                color: UiTheme.textLabel
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                Layout.preferredWidth: settingsWindow.formLabelWidth
                            }

                            ComboBox {
                                id: sampleRateCombo
                                Layout.minimumHeight: settingsWindow.compactContent ? UiTheme.touchTarget : 32
                                Layout.fillWidth: true
                                height: 32
                                model: settingsWindow.sampleRateOptions
                                textRole: "label"
                                enabled: !settingsWindow.isJackDeviceSelected
                                opacity: enabled ? 1.0 : 0.4

                                contentItem: Text {
                                    text: settingsWindow.isJackDeviceSelected
                                          ? (settingsWindow.pendingAudioSampleRate > 0
                                             ? "JACK server (" + (settingsWindow.pendingAudioSampleRate / 1000).toFixed(1) + " kHz)"
                                             : "JACK server")
                                          : (sampleRateCombo.currentIndex >= 0 ? sampleRateCombo.displayText : "44.1 kHz")
                                    color: UiTheme.textSecondary
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 12
                                    verticalAlignment: Text.AlignVCenter
                                    leftPadding: 12
                                    elide: Text.ElideRight
                                }

                                delegate: ItemDelegate {
                                    width: sampleRateCombo.width
                                    contentItem: Text {
                                        text: modelData.label
                                        color: UiTheme.textSecondary
                                        font.family: UiTheme.uiFontFamily
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    background: Rectangle {
                                        color: highlighted ? UiTheme.surfaceRaised : UiTheme.surfaceInset
                                    }
                                }

                                background: Rectangle {
                                    color: UiTheme.surfaceInset
                                    border.color: parent.activeFocus ? UiTheme.focus : UiTheme.borderSubtle
                                    radius: UiTheme.controlRadius
                                }
                            }
                        }

                        // Buffer Size row
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: UiTheme.space6

                            Text {
                                text: settingsWindow.isJackDeviceSelected ? "Server Frames / Period" : "Buffer Size"
                                color: UiTheme.textLabel
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                Layout.preferredWidth: settingsWindow.formLabelWidth
                            }

                            ComboBox {
                                id: bufferSizeCombo
                                Layout.minimumHeight: settingsWindow.compactContent ? UiTheme.touchTarget : 32
                                Layout.fillWidth: true
                                height: 32
                                model: settingsWindow.bufferSizeOptions
                                textRole: "label"
                                enabled: !settingsWindow.isJackDeviceSelected
                                opacity: settingsWindow.isJackDeviceSelected ? 0.65 : 1.0

                                contentItem: Text {
                                    text: bufferSizeCombo.currentIndex >= 0 ? bufferSizeCombo.displayText : "512 samples"
                                    color: UiTheme.textSecondary
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 12
                                    verticalAlignment: Text.AlignVCenter
                                    leftPadding: 12
                                    elide: Text.ElideRight
                                }

                                delegate: ItemDelegate {
                                    width: bufferSizeCombo.width
                                    contentItem: Text {
                                        text: modelData.label
                                        color: UiTheme.textSecondary
                                        font.family: UiTheme.uiFontFamily
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    background: Rectangle {
                                        color: highlighted ? UiTheme.surfaceRaised : UiTheme.surfaceInset
                                    }
                                }

                                background: Rectangle {
                                    color: UiTheme.surfaceInset
                                    border.color: parent.activeFocus ? UiTheme.focus : UiTheme.borderSubtle
                                    radius: UiTheme.controlRadius
                                }
                            }
                        }

                        Text {
                            text: settingsWindow.isJackDeviceSelected
                                ? "JACK sample rate and frames/period follow the server. Configure latency in JACK/PipeWire; the active value is shown after Apply."
                                : "Use the lowest stable buffer your device supports. On Windows, ASIO will appear here when available; on macOS and Linux this lists the active system audio backends and outputs."
                            color: settingsWindow.isJackDeviceSelected ? UiTheme.warning : UiTheme.textDim
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }

                        Label {
                            text: "Monitoring"
                            color: UiTheme.textPrimary
                            font.pixelSize: 14
                        }
                    Kit.UiSwitch { Layout.fillWidth: true; indicatorTrailing: true; text: "Split cue — cue left, master right"; checked: settingsManager ? settingsManager.splitCue : false; onClicked: settingsManager.splitCue = checked }
                    Kit.UiSwitch { Layout.fillWidth: true; indicatorTrailing: true; text: "Mono master"; checked: settingsManager ? settingsManager.masterMono : false; onClicked: settingsManager.masterMono = checked }
                    RowLayout {
                        Text { text: "Preview level"; color: UiTheme.textSecondary }
                        Slider {
                            from: 0; to: 1
                            value: typeof libraryPreview !== "undefined" && libraryPreview ? libraryPreview.level : 0.72
                            onMoved: if (typeof libraryPreview !== "undefined" && libraryPreview) libraryPreview.level = value
                        }
                    }
                    GroupBox {
                        title: "Microphone"
                        Layout.fillWidth: true
                        visible: !!settingsManager && !!settingsManager.applyMicrophoneSettings
                        function save(key, value) {
                            settingsManager.setUiState(key, String(value))
                            settingsManager.applyMicrophoneSettings()
                        }
                        id: microphone
                        ColumnLayout {
                            width: parent.width
                            RowLayout {
                                Label { text: "Mono input (0 = off)" }
                                SpinBox {
                                    from: 0; to: 64
                                    value: microphone.visible ? Number(settingsManager.getUiState("micChannel", "0")) : 0
                                    onValueModified: microphone.save("micChannel", value)
                                }
                            }
                            RowLayout {
                                Label { text: "Gain (%)" }
                                SpinBox {
                                    from: 0; to: 400; stepSize: 5
                                    value: microphone.visible ? Number(settingsManager.getUiState("micGain", "100")) : 100
                                    onValueModified: microphone.save("micGain", value)
                                }
                                ProgressBar {
                                    id: micMeter
                                    from: 0; to: 1
                                    Timer {
                                        interval: 100; repeat: true; running: microphone.visible
                                        onTriggered: micMeter.value = settingsManager.microphonePeak()
                                    }
                                }
                            }
                            Label {
                                text: "Apply Audio to open the selected mono input."
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                            }
                            GridLayout {
                                Layout.fillWidth: true
                                columns: settingsWindow.compactContent ? 2 : 4
                                Repeater {
                                    model: [{key: "micMute", label: "Mute", initial: "1"},
                                            {key: "micTalkover", label: "Talkover", initial: "0"},
                                            {key: "micBooth", label: "Booth", initial: "0"},
                                            {key: "micRecording", label: "Recording", initial: "0"}]
                                    CheckBox {
                                        required property var modelData
                                        text: modelData.label
                                checked: microphone.visible && settingsManager.getUiState(modelData.key, modelData.initial) === "1"
                                        onClicked: microphone.save(modelData.key, checked ? 1 : 0)
                                    }
                                }
                            }
                        }
                    }
                    }
                    }

                    Rectangle {
                        id: audioFooter
                        objectName: "audioApplyFooter"
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        implicitHeight: footerLayout.implicitHeight + 16
                        height: implicitHeight
                        color: UiTheme.panel
                        border.color: UiTheme.separatorSubtle

                        RowLayout {
                            id: footerLayout
                            anchors.fill: parent
                            anchors.margins: 8
                            anchors.leftMargin: settingsWindow.pageMargin
                            anchors.rightMargin: settingsWindow.pageMargin
                            Label {
                                id: audioApplyStatus
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: settingsWindow.activeAudio.open
                                    ? settingsWindow.activeAudio.device + " · " + settingsWindow.activeAudio.backend
                                    : "No audio device open"
                                color: UiTheme.textSecondary
                                wrapMode: Text.Wrap
                            }
                            Button {
                                objectName: "audioApplyButton"
                                Layout.minimumHeight: UiTheme.touchTarget
                                text: "Apply Audio"
                                enabled: settingsWindow.selectedAudioBackendHasOutputs
                                onClicked: settingsWindow.applyAudioSettings()
                            }
                        }
                    }
                }
            }

            // ── Page 1: MIDI Controller ────────────────────────────────────
            Item {
                id: midiSettingsPage

                onVisibleChanged: {
                    if (visible)
                        midiSettingsColumn.refreshAll()
                }

                ScrollView {
                    anchors.fill: parent
                    anchors.margins: settingsWindow.pageMargin
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                ColumnLayout {
                    id: midiSettingsColumn
                    width: parent.width
                    spacing: 20

                    property var midiDeviceList: []
                    property var midiOutputDeviceList: []
                    property var mappingList: []
                    property bool hasMidiDevices: false
                    property bool hasMidiOutputs: false
                    property bool hasMappings: false
                    property int availableMappingCount: 0
                    readonly property string noMappingLabel: "No Mapping (manual)"

                    ListModel { id: midiDeviceModel }
                    ListModel { id: midiOutputDeviceModel }
                    ListModel { id: mappingModel }

                    function updateComboSelection(comboBox, indexValue) {
                        if (!comboBox)
                            return
                        if (indexValue >= 0 && indexValue < comboBox.count)
                            comboBox.currentIndex = indexValue
                        else
                            comboBox.currentIndex = -1
                    }

                    function fillModel(listModel, values) {
                        listModel.clear()
                        for (var i = 0; i < values.length; ++i) {
                            listModel.append({ text: String(values[i]) })
                        }
                    }

                    function indexOfModelText(listModel, value) {
                        for (var i = 0; i < listModel.count; ++i) {
                            if (listModel.get(i).text === value)
                                return i
                        }
                        return -1
                    }

                    function syncFromBackend() {
                        if (midiManager) {
                            midiDeviceList = midiManager.getAvailableMidiDevices()
                            midiOutputDeviceList = midiManager.getAvailableMidiOutputDevices()
                            mappingList = midiManager.getAvailableMappingFiles()

                            hasMidiDevices = midiDeviceList.length > 0
                            hasMidiOutputs = midiOutputDeviceList.length > 0
                            hasMappings = mappingList.length > 0
                            availableMappingCount = mappingList.length

                            if (!hasMidiDevices)
                                midiDeviceList = ["No MIDI device found"]
                            if (!hasMidiOutputs)
                                midiOutputDeviceList = ["No MIDI output found"]

                            // Always allow manual mapping without a mapping file.
                            mappingList = [noMappingLabel].concat(mappingList)

                            fillModel(midiDeviceModel, midiDeviceList)
                            fillModel(midiOutputDeviceModel, midiOutputDeviceList)
                            fillModel(mappingModel, mappingList)

                            updateComboSelection(midiDeviceCombo, midiManager.getSelectedMidiDeviceIndex())
                            updateComboSelection(midiOutputDeviceCombo, midiManager.getSelectedMidiOutputIndex())
                            const selectedMapping = midiManager.getSelectedMapping()
                            mappingCombo.currentIndex = selectedMapping === ""
                                ? 0
                                : Math.max(0, indexOfModelText(mappingModel, selectedMapping))
                        }
                    }

                    function refreshAll() {
                        if (midiManager)
                            midiManager.refreshMidiAndMappings()
                        syncFromBackend()
                    }

                    Component.onCompleted: {
                        Qt.callLater(refreshAll)
                    }

                    Connections {
                        target: midiManager

                        function onMidiDevicesUpdated() {
                            midiSettingsColumn.syncFromBackend()
                        }

                        function onControllerListUpdated() {
                            midiSettingsColumn.syncFromBackend()
                        }

                        function onMappingListUpdated() {
                            midiSettingsColumn.syncFromBackend()
                        }
                    }

                    Text {
                        text: "MIDI Controller"
                        color: UiTheme.textPrimary
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 18
                        font.bold: true
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: UiTheme.separatorSubtle
                    }

                    RowLayout {
                        visible: false
                        Layout.preferredHeight: 0
                        spacing: 16
                        Text {
                            text: "MIDI Output"
                            color: UiTheme.textLabel
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 12
                            Layout.preferredWidth: 130
                        }

                        ComboBox {
                            id: midiOutputDeviceCombo
                            Layout.fillWidth: true
                            height: 32
                            model: midiOutputDeviceModel
                            textRole: "text"

                            contentItem: Text {
                                text: midiOutputDeviceCombo.currentIndex >= 0 ? midiOutputDeviceCombo.displayText : "No MIDI output"
                                color: UiTheme.textSecondary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                verticalAlignment: Text.AlignVCenter
                                leftPadding: 12
                                elide: Text.ElideRight
                            }

                            delegate: ItemDelegate {
                                width: midiOutputDeviceCombo.width
                                contentItem: Text {
                                    text: model.text
                                    color: UiTheme.textSecondary
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    verticalAlignment: Text.AlignVCenter
                                }
                                background: Rectangle {
                                    color: highlighted ? UiTheme.surfaceRaised : UiTheme.surfaceInset
                                }
                            }

                            background: Rectangle {
                                color: UiTheme.surfaceInset
                                border.color: parent.activeFocus ? UiTheme.focus : UiTheme.borderSubtle
                                radius: UiTheme.controlRadius
                            }

                            onActivated: {
                                if (midiManager && midiSettingsColumn.hasMidiOutputs)
                                    midiManager.selectMidiOutputDevice(currentIndex)
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: UiTheme.separatorSubtle
                    }

                    RowLayout {
                        spacing: 16

                        Text {
                            text: "Integrated Controller"
                            color: UiTheme.textLabel
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 12
                            Layout.preferredWidth: 130
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            CheckBox {
                                id: flx10SupportCheckBox
                                text: "Enable DDJ-FLX10 HID jog display support"
                                enabled: controllerManager ? controllerManager.flx10Available : false
                                checked: settingsManager ? settingsManager.flx10ControllerSupportEnabled : false
                                onToggled: {
                                    if (settingsManager)
                                        settingsManager.flx10ControllerSupportEnabled = checked
                                }
                            }

                            Button {
                                text: "Retry jog display connection"
                                enabled: controllerManager
                                         ? controllerManager.flx10Available && controllerManager.flx10Enabled
                                         : false
                                onClicked: controllerManager.refreshFlx10()
                            }

                            CheckBox {
                                id: flx10DisplayOnlyCheckBox
                                objectName: "flx10DisplayOnlyCheckBox"
                                visible: !!controllerManager && controllerManager.flx10DisplayOnlyAvailable === true
                                enabled: flx10SupportCheckBox.checked
                                text: qsTr("No Audio Driver Bypass (nur Jog-Displays)")
                                checked: !!settingsManager && settingsManager.flx10DisplayOnly === true
                                onToggled: if (settingsManager) settingsManager.flx10DisplayOnly = checked
                            }

                            Text {
                                visible: flx10DisplayOnlyCheckBox.visible
                                Layout.fillWidth: true
                                text: qsTr("This mode does not replace an audio driver. Without an audio driver the DDJ-FLX10 produces no sound. Choose a different audio output in BrockDJ.")
                                color: flx10DisplayOnlyCheckBox.checked ? UiTheme.warning : UiTheme.textLabel
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                            }

                            RowLayout {
                                spacing: 8

                                Text {
                                    text: "This computer is on"
                                    color: UiTheme.textLabel
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 11
                                }

                                ComboBox {
                                    id: flx10HostPortCombo
                                    objectName: "flx10HostPortCombo"
                                    model: ["Unknown", "USB A", "USB B"]
                                    currentIndex: settingsManager ? settingsManager.flx10HostUsbPort : 0
                                    onActivated: {
                                        if (settingsManager)
                                            settingsManager.flx10HostUsbPort = currentIndex
                                    }
                                }
                            }

                            Text {
                                text: "The controller does not report which USB port is connected. "
                                      + "Set it so channels switched to the other USB port or LINE "
                                      + "are paused and silenced here; while Unknown, no channel is touched."
                                color: UiTheme.textLabel
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }

                            Text {
                                text: controllerManager ? "DISPLAY · " + controllerManager.flx10ConnectionState.replace(/_/g, " ") + "\n" + controllerManager.flx10Status : ""
                                color: controllerManager && controllerManager.flx10Connected ? UiTheme.green : UiTheme.textLabel
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: UiTheme.separatorSubtle
                    }

                    // Device Selection
                    RowLayout {
                        spacing: 16
                        Text {
                            text: "Controller Device"
                            color: UiTheme.textLabel
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 12
                            Layout.preferredWidth: 130
                        }
                        
                        ComboBox {
                            id: midiDeviceCombo
                            Layout.fillWidth: true
                            height: 32
                            model: midiDeviceModel
                            textRole: "text"

                            contentItem: Text {
                                text: midiDeviceCombo.currentIndex >= 0 ? midiDeviceCombo.displayText : "No MIDI device"
                                color: UiTheme.textSecondary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                verticalAlignment: Text.AlignVCenter
                                leftPadding: 12
                                elide: Text.ElideRight
                            }

                            delegate: ItemDelegate {
                                width: midiDeviceCombo.width
                                contentItem: Text {
                                    text: model.text
                                    color: UiTheme.textSecondary
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    verticalAlignment: Text.AlignVCenter
                                }
                                background: Rectangle {
                                    color: highlighted ? UiTheme.surfaceRaised : UiTheme.surfaceInset
                                }
                            }
                            
                            background: Rectangle {
                                color: UiTheme.surfaceInset
                                border.color: parent.activeFocus ? UiTheme.focus : UiTheme.borderSubtle
                                radius: UiTheme.controlRadius
                            }
                            
                            onActivated: {
                                if (midiManager && midiSettingsColumn.hasMidiDevices) {
                                    midiManager.selectMidiDevice(currentIndex)
                                }
                            }
                        }

                        IconButton {
                            glyph: "refresh"
                            variant: "ghost"
                            Accessible.name: qsTr("Refresh MIDI devices and mappings")
                            ToolTip.visible: hovered
                            ToolTip.text: Accessible.name
                            Layout.preferredWidth: 32
                            Layout.preferredHeight: 32
                            onClicked: {
                                midiSettingsColumn.refreshAll()
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: UiTheme.separatorSubtle
                    }

                    RowLayout {
                        spacing: 16
                        Text {
                            text: "Mapping File"
                            color: UiTheme.textLabel
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 12
                            Layout.preferredWidth: 130
                        }

                        ComboBox {
                            id: mappingCombo
                            Layout.fillWidth: true
                            height: 32
                            model: mappingModel
                            textRole: "text"

                            contentItem: Text {
                                text: mappingCombo.currentIndex >= 0 ? mappingCombo.displayText : "No Mapping"
                                color: UiTheme.textSecondary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                verticalAlignment: Text.AlignVCenter
                                leftPadding: 12
                                elide: Text.ElideRight
                            }

                            delegate: ItemDelegate {
                                width: mappingCombo.width
                                contentItem: Text {
                                    text: model.text
                                    color: UiTheme.textSecondary
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    verticalAlignment: Text.AlignVCenter
                                }
                                background: Rectangle {
                                    color: highlighted ? UiTheme.surfaceRaised : UiTheme.surfaceInset
                                }
                            }

                            background: Rectangle {
                                color: UiTheme.surfaceInset
                                border.color: parent.activeFocus ? UiTheme.focus : UiTheme.borderSubtle
                                radius: UiTheme.controlRadius
                            }

                            onActivated: {
                                if (midiManager) {
                                    if (mappingCombo.currentText === midiSettingsColumn.noMappingLabel)
                                        midiManager.selectMapping("")
                                    else
                                        midiManager.selectMapping(mappingCombo.currentText)
                                }
                            }
                        }

                        IconButton {
                            glyph: "refresh"
                            variant: "ghost"
                            Accessible.name: qsTr("Refresh MIDI devices and mappings")
                            ToolTip.visible: hovered
                            ToolTip.text: Accessible.name
                            Layout.preferredWidth: 32
                            Layout.preferredHeight: 32
                            onClicked: {
                                midiSettingsColumn.refreshAll()
                            }
                        }
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        columns: settingsWindow.compactContent ? 1 : 2
                        columnSpacing: 12
                        Text {
                            text: "LED Tests"
                            color: UiTheme.textLabel
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 12
                            Layout.preferredWidth: 130
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Button {
                                text: "Raw LEDs"
                                enabled: midiSettingsColumn.hasMidiDevices
                                Layout.preferredWidth: 96
                                Layout.preferredHeight: 32
                                onClicked: {
                                    if (midiManager)
                                        midiManager.testFlx10LedOutput()
                                }
                            }

                            Button {
                                text: "Hotcue Pads"
                                enabled: midiSettingsColumn.hasMidiDevices
                                Layout.preferredWidth: 112
                                Layout.preferredHeight: 32
                                onClicked: {
                                    if (midiManager)
                                        midiManager.sendFlx10HotcuePaletteTest()
                                }
                            }
                        }
                    }

                    Text {
                        text: midiManager ? "Mapping-Ordner: " + midiManager.getMappingsDirectoryPath() : ""
                        color: UiTheme.textDim
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 11
                        elide: Text.ElideMiddle
                        Layout.fillWidth: true
                    }

                    Text {
                        text: "MIDI Devices: " + (midiSettingsColumn.hasMidiDevices ? midiSettingsColumn.midiDeviceList.length : 0)
                              + " | Mappings: " + midiSettingsColumn.availableMappingCount
                        color: UiTheme.textMuted
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 10
                        Layout.fillWidth: true
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        Button {
                            text: "Open mappings folder"
                            Layout.preferredHeight: 32

                            variant: "outline"

                            onClicked: {
                                if (midiManager)
                                    midiManager.openMappingsDirectory()
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: UiTheme.separatorSubtle
                    }

                    // ── Live MIDI monitor ─────────────────────────────────────────────
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 26
                        color: UiTheme.panelInset
                        border.color: UiTheme.borderSubtle
                        radius: 0

                        Row {
                            anchors.fill: parent
                            anchors.topMargin: parent.border.width
                            anchors.bottomMargin: parent.border.width
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 6

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "MIDI IN:"
                                color: UiTheme.textDim
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 10
                                font.bold: true
                                font.letterSpacing: 0.5
                            }

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: midiManager ? (midiManager.lastMidiEvent || "–  (move a control or press a button)") : "–"
                                color: midiManager && midiManager.lastMidiEvent ? UiTheme.green : UiTheme.textMuted
                                font.pixelSize: 11
                                font.family: UiTheme.numericFontFamily
                            }
                        }
                    }

                    // ── Open mapping editor ────────────────────────────────────────────
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        Item { Layout.fillWidth: true }

                        Button {
                            text: "Edit mappings"
                            Layout.preferredHeight: 34

                            variant: "secondary"

                            onClicked: settingsWindow.showMappingEditor()
                        }
                    }

                    Item { Layout.fillHeight: true }
                }
                }
            }

            Component {
                id: mappingEditorFactory
                MappingEditorWindow { }
            }

            // ── Page 2: Library ────────────────────────────────────────────
            Item {
                ScrollView {
                    anchors.fill: parent
                    anchors.margins: settingsWindow.pageMargin
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                ColumnLayout {
                    width: parent.width
                    spacing: 20

                    Text {
                        text: "Library"
                        color: UiTheme.textPrimary
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 18
                        font.bold: true
                    }


                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: UiTheme.separatorSubtle
                    }

                    ColumnLayout {
                        id: folderSyncSection
                        Layout.fillWidth: true
                        spacing: 10
                        readonly property var sync: typeof libraryDb !== "undefined" && libraryDb ? libraryDb.folderSync : null

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 16
                            Text {
                                text: qsTr("Music folders")
                                color: UiTheme.textLabel
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                Layout.preferredWidth: 130
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: qsTr("Add music from these folders automatically")
                                    color: UiTheme.textPrimary
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: qsTr("New files are added to the library, and tracks you moved or renamed inside these folders are found again with their cues, grid and playlists. Audio files are never changed.")
                                    color: UiTheme.textMuted
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }
                            }
                            Kit.UiSwitch {
                                enabled: folderSyncSection.sync !== null
                                checked: folderSyncSection.sync ? folderSyncSection.sync.enabled : false
                                onToggled: if (folderSyncSection.sync) folderSyncSection.sync.enabled = checked
                            }
                        }

                        Repeater {
                            model: folderSyncSection.sync ? folderSyncSection.sync.folders : []
                            delegate: RowLayout {
                                required property string modelData
                                Layout.fillWidth: true
                                spacing: 8
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 146
                                    height: 32
                                    color: UiTheme.surfaceInset
                                    border.color: UiTheme.borderSubtle
                                    radius: 0
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.margins: 12
                                        text: modelData
                                        elide: Text.ElideMiddle
                                        color: UiTheme.textSecondary
                                        font.pixelSize: 12
                                        font.family: UiTheme.numericFontFamily
                                    }
                                }
                                Button {
                                    text: qsTr("Remove")
                                    onClicked: folderSyncSection.sync.removeFolder(modelData)
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 146
                            spacing: 8
                            Button {
                                text: qsTr("Add folder…")
                                enabled: folderSyncSection.sync !== null
                                onClicked: musicFolderPicker.open()
                            }
                            Button {
                                text: qsTr("Scan now")
                                enabled: folderSyncSection.sync !== null && !folderSyncSection.sync.scanning
                                    && folderSyncSection.sync.folders.length > 0
                                onClicked: folderSyncSection.sync.scanNow()
                            }
                            Text {
                                Layout.fillWidth: true
                                text: folderSyncSection.sync ? folderSyncSection.sync.status : ""
                                elide: Text.ElideRight
                                color: UiTheme.textMuted
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 11
                            }
                        }

                        Dialogs.FolderDialog {
                            id: musicFolderPicker
                            title: qsTr("Choose a music folder")
                            onAccepted: if (folderSyncSection.sync) folderSyncSection.sync.addFolder(selectedFolder.toString())
                        }
                    }
                }
                }
            }

            // ── Page 3: Analyse ───────────────────────────────────────────
            Item {
                ScrollView {
                    anchors.fill: parent
                    anchors.margins: settingsWindow.pageMargin
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ColumnLayout {
                        width: parent.width
                        spacing: 20
                        id: analysisPage
                        readonly property var presets: [
                            { name: qsTr("All-round · Default"), low: 65, high: 190 },
                            { name: qsTr("Pop · Rock · Disco"), low: 75, high: 155 },
                            { name: qsTr("Hip-Hop · R&B"), low: 60, high: 115 },
                            { name: qsTr("House · Tech House"), low: 110, high: 135 },
                            { name: qsTr("Techno · Trance"), low: 120, high: 155 },
                            { name: qsTr("Hardstyle · Hard Techno"), low: 140, high: 175 },
                            { name: qsTr("Drum & Bass"), low: 155, high: 190 },
                            { name: qsTr("Hardcore · Uptempo"), low: 170, high: 260 },
                            { name: qsTr("Wide range"), low: 48, high: 255 }
                        ]
                        function applyPreset(index) {
                            if (!settingsManager || index < 0 || index >= presets.length) return
                            const p = presets[index]
                            // Expand the old interval before narrowing it to a disjoint range.
                            if (p.low >= settingsManager.analysisMaxBpm)
                                settingsManager.analysisMaxBpm = p.high
                            settingsManager.analysisMinBpm = p.low
                            settingsManager.analysisMaxBpm = p.high
                        }
                        Label { text: qsTr("Track analysis"); color: UiTheme.textPrimary; font.bold: true }
                        Label { text: qsTr("Tempo-Preset"); color: UiTheme.textLabel }
                        RowLayout {
                            Layout.fillWidth: true
                            ComboBox {
                                objectName: "analysisPresetCombo"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                model: analysisPage.presets.map(p => p.name + "  ·  " + p.low + "–" + p.high)
                                currentIndex: settingsManager ? analysisPage.presets.findIndex(
                                    p => p.low === settingsManager.analysisMinBpm && p.high === settingsManager.analysisMaxBpm) : -1
                                displayText: currentIndex < 0 ? qsTr("Custom") : currentText
                                onActivated: index => analysisPage.applyPreset(index)
                            }
                            Kit.Button {
                                text: qsTr("Standard")
                                onClicked: analysisPage.applyPreset(0)
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("All-round covers most songs. A narrower range helps with half or double tempo. Your model choice is kept.")
                            color: UiTheme.textLabel
                            wrapMode: Text.WordWrap
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "Profile"; color: UiTheme.textLabel; Layout.preferredWidth: 130 }
                            ComboBox {
                                objectName: "analysisProfileCombo"
                                model: ["Elektronisch", "Bisherige Analyse"]
                                currentIndex: settingsManager && settingsManager.analysisProfile === "legacy" ? 1 : 0
                                onActivated: if (settingsManager) settingsManager.analysisProfile = currentIndex === 1 ? "legacy" : "electronic"
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: settingsManager && settingsManager.beatThisAvailable === true
                            spacing: UiTheme.space4
                            Label { text: qsTr("Beat detection"); color: UiTheme.textLabel }
                            ComboBox {
                                objectName: "beatAnalysisEngineCombo"
                                Layout.fillWidth: true
                                model: [qsTr("Classic DSP"), qsTr("Hybrid AI – Small"), qsTr("Hybrid AI – Full")]
                                currentIndex: !settingsManager ? 0
                                    : settingsManager.beatAnalysisEngine === "full" ? 2
                                    : settingsManager.beatAnalysisEngine === "small" ? 1 : 0
                                onActivated: index => {
                                    if (!settingsManager) return
                                    if (index === 2 && !settingsManager.beatThisFullInstalled) {
                                        currentIndex = Qt.binding(() => !settingsManager ? 0 : settingsManager.beatAnalysisEngine === "full"
                                            ? 2 : settingsManager.beatAnalysisEngine === "small" ? 1 : 0)
                                        installFull.open()
                                    } else {
                                        settingsManager.beatAnalysisEngine = ["classic", "small", "full"][index]
                                    }
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Small · small0 · 10.6 MB · Included · MIT · CPU")
                                wrapMode: Text.WordWrap
                                color: UiTheme.textLabel
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Hybrid: Beat This! detects beats and downbeats. Phrase analysis combines the verified beatgrid with harmony, timbre and energy.")
                                wrapMode: Text.WordWrap
                                color: UiTheme.textLabel
                            }
                            Label {
                                Layout.fillWidth: true
                                text: settingsManager && settingsManager.beatThisFullInstalled
                                    ? qsTr("Full · final0 · 83.2 MB · Installed · MIT · CPU")
                                    : qsTr("Full · final0 · 83.2 MB · Optional download · MIT · CPU")
                                wrapMode: Text.WordWrap
                                color: UiTheme.textLabel
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: settingsManager && settingsManager.beatAnalysisEngine === "full"
                                    && !settingsManager.beatThisFullInstalled
                                text: qsTr("Until Full is installed, analysis uses Classic DSP.")
                                wrapMode: Text.WordWrap
                                color: UiTheme.textLabel
                            }
                            Dialog {
                                id: installFull
                                objectName: "beatModelConfirmation"
                                parent: Overlay.overlay
                                anchors.centerIn: parent
                                modal: true
                                title: qsTr("Hybrid AI – Full")
                                standardButtons: Dialog.Ok | Dialog.Cancel
                                Label {
                                    width: 280
                                    wrapMode: Text.WordWrap
                                    text: qsTr("Download 83.2 MB and enable Full for new analyses after verification?")
                                    color: UiTheme.textPrimary
                                }
                                onAccepted: if (settingsManager) settingsManager.installBeatThisFull()
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Kit.Button {
                                    objectName: "beatThisFullModelAction"
                                    text: settingsManager && settingsManager.beatModelDownloading ? qsTr("Cancel")
                                        : settingsManager && settingsManager.beatThisFullInstalled ? qsTr("Remove Full") : qsTr("Download & enable Full")
                                    onClicked: {
                                        if (settingsManager.beatModelDownloading) settingsManager.cancelBeatThisFullDownload()
                                        else if (settingsManager.beatThisFullInstalled) settingsManager.removeBeatThisFull()
                                        else settingsManager.installBeatThisFull()
                                    }
                                }
                                ProgressBar {
                                    objectName: "beatThisFullModelProgress"
                                    Layout.fillWidth: true
                                    visible: settingsManager && settingsManager.beatModelDownloading === true
                                    value: visible ? settingsManager.beatModelProgress : 0
                                    indeterminate: visible && value === 0
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                text: settingsManager && settingsManager.beatModelDownloading
                                    ? settingsManager.beatModelProgress > 0
                                        ? qsTr("%1 of 83.2 MB · Checksum is verified before installation").arg((settingsManager.beatModelProgress * 83.1627).toFixed(1))
                                        : qsTr("Preparing download …")
                                    : settingsManager ? (settingsManager.beatModelError || "") : ""
                                visible: text.length > 0
                                wrapMode: Text.WordWrap
                                color: UiTheme.textPrimary
                            }
                        }
                        GridLayout {
                            Layout.fillWidth: true
                            columns: settingsWindow.compactContent ? 3 : 4
                            Label {
                                text: "BPM range"
                                color: UiTheme.textLabel
                                Layout.columnSpan: settingsWindow.compactContent ? 3 : 1
                                Layout.preferredWidth: settingsWindow.compactContent ? -1 : 130
                            }
                            SpinBox {
                                objectName: "analysisMinBpmSpin"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                from: 30; to: settingsManager ? settingsManager.analysisMaxBpm - 1 : 254
                                value: settingsManager ? settingsManager.analysisMinBpm : 65
                                editable: true
                                onValueModified: if (settingsManager) settingsManager.analysisMinBpm = value
                            }
                            Label { text: "bis"; color: UiTheme.textLabel }
                            SpinBox {
                                objectName: "analysisMaxBpmSpin"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                from: settingsManager ? settingsManager.analysisMinBpm + 1 : 49; to: 300
                                value: settingsManager ? settingsManager.analysisMaxBpm : 190
                                editable: true
                                onValueModified: if (settingsManager) settingsManager.analysisMaxBpm = value
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            text: "Applies to new analyses. Existing results are kept until you re-analyze them."
                            color: UiTheme.textLabel
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }


            // ── Page 4: DJ / Sync ─────────────────────────────────────────
            Item {
                ScrollView {
                    anchors.fill: parent
                    anchors.margins: settingsWindow.pageMargin
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    ColumnLayout {
                        width: parent.width
                        spacing: 16

                        Text {
                            text: "Decks & Sync"
                            color: UiTheme.textPrimary
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 18
                            font.bold: true
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 16

                            Text {
                                text: "Keylock Engine"
                                color: UiTheme.textLabel
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                Layout.preferredWidth: 130
                            }

                            ComboBox {
                                id: timeStretchBackendCombo
                                Layout.minimumHeight: settingsWindow.compactContent ? UiTheme.touchTarget : 32
                                Layout.fillWidth: true
                                height: 32
                                model: ["Signalsmith (Standard)", "Rubber Band"]
                                currentIndex: settingsManager && settingsManager.timeStretchBackend === "rubberband" ? 1 : 0
                                onActivated: {
                                    if (settingsManager)
                                        settingsManager.timeStretchBackend = currentIndex === 1 ? "rubberband" : "signalsmith"
                                }
                            }
                        }

                        Text {
                            text: "Signalsmith is the default keylock engine. The selection applies to all decks immediately; Rubber Band remains available for compatibility."
                            color: UiTheme.textDim
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }

                    Text { text: "Deck behavior"; color: UiTheme.textPrimary; font.pixelSize: 14; font.weight: Font.DemiBold }
                    Kit.UiSwitch {
                        Layout.fillWidth: true; indicatorTrailing: true
                        text: "Load lock"
                        ToolTip.visible: hovered
                        ToolTip.text: "Stop the deck before replacing or ejecting its track."
                        checked: settingsManager ? settingsManager.loadLock : true
                        onClicked: settingsManager.loadLock = checked
                    }
                    Kit.UiSwitch { Layout.fillWidth: true; indicatorTrailing: true; text: "Smart Cue"; checked: settingsManager ? settingsManager.smartCue : false; onClicked: settingsManager.smartCue = checked }
                    Kit.UiSwitch { Layout.fillWidth: true; indicatorTrailing: true; text: "Auto Cue"; checked: settingsManager ? settingsManager.autoCueEnabled : true; onClicked: settingsManager.autoCueEnabled = checked }
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "Auto Cue threshold (dB)"
                            color: UiTheme.textSecondary
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                        }
                        SpinBox { from: -80; to: -20; stepSize: 5; value: settingsManager ? settingsManager.autoCueThresholdDb : -60; onValueModified: settingsManager.autoCueThresholdDb = value }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "Track-end warning (seconds; 0 disables)"
                            color: UiTheme.textSecondary
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                        }
                        SpinBox { from: 0; to: 120; value: settingsManager ? settingsManager.endWarningSeconds : 30; onValueModified: settingsManager.endWarningSeconds = value }
                    }
                        Rectangle {
                            Layout.fillWidth: true
                            height: 1
                            color: UiTheme.separatorSubtle
                        }

                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: UiTheme.textSecondary
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 12
                            text: "When the same file plays on two synced decks, waveforms may align on the beat grid but not sample-for-sample. Summing them in the mixer can cause comb filtering (thin/hollow bass). Nudge one deck, use EQ, or polarity invert (−) on one channel."
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12

                            Text {
                                text: "Tight Double (same-file sample align)"
                                color: UiTheme.textPrimary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                            }

                            Kit.UiSwitch {
                                id: tightDoubleSwitch
                                checked: typeof settingsManager !== "undefined"
                                         && settingsManager
                                         ? settingsManager.tightDoubleSync
                                         : false
                                onToggled: {
                                    if (typeof settingsManager !== "undefined" && settingsManager)
                                        settingsManager.tightDoubleSync = checked
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: UiTheme.textDim
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 11
                            text: "Optional: when SYNC is on and two decks share the same file, the follower trims transport position toward the master (including keylock latency). Off by default — normal beat/bar sync is unchanged."
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12

                            Text {
                                text: "Instant Doubles"
                                color: UiTheme.textPrimary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                            }

                            Kit.UiSwitch {
                                id: instantDoublesSwitch
                                objectName: "instantDoublesSwitch"
                                checked: typeof settingsManager !== "undefined"
                                         && settingsManager
                                         ? settingsManager.instantDoubles
                                         : false
                                onToggled: {
                                    if (typeof settingsManager !== "undefined" && settingsManager)
                                        settingsManager.instantDoubles = checked
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: UiTheme.textDim
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 11
                            text: "Like CDJ-3000 Instant Doubles: loading a track that is already on another deck copies its playhead, tempo, keylock, key shift and play state. Off by default."
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12

                            Text {
                                text: "Waveform rendering"
                                color: UiTheme.textPrimary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                Layout.fillWidth: true
                            }

                            ComboBox {
                                id: waveformRenderStyleCombo
                                Layout.preferredWidth: 180
                                model: ["RGB", "EQ Color", "3-Band"]
                                currentIndex: (typeof settingsManager !== "undefined"
                                               && settingsManager)
                                              ? settingsManager.waveformRenderStyle : 0
                                onActivated: (index) => {
                                    if (typeof settingsManager !== "undefined" && settingsManager)
                                        settingsManager.waveformRenderStyle = index
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: UiTheme.textDim
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 11
                            text: "Changes visible waveform tiles and overviews only. Audio analysis, beatgrids and playback caches are not rebuilt."
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12
                            Text {
                                text: "Playhead position"
                                color: UiTheme.textPrimary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 12
                                Layout.fillWidth: true
                            }
                            ComboBox {
                                objectName: "waveformPlayheadPositionCombo"
                                Layout.preferredWidth: 180
                                readonly property var positions: [0.5, 0.4, 0.33, 0.25, 0.2]
                                model: ["Center · 50%", "40%", "33%", "25%", "Left · 20%"]
                                currentIndex: {
                                    var value = (typeof settingsManager !== "undefined" && settingsManager)
                                                ? settingsManager.waveformPlayheadPosition : 0.5
                                    var closest = 0
                                    for (var i = 1; i < positions.length; ++i)
                                        if (Math.abs(positions[i] - value) < Math.abs(positions[closest] - value))
                                            closest = i
                                    return closest
                                }
                                onActivated: (index) => {
                                    if (typeof settingsManager !== "undefined" && settingsManager)
                                        settingsManager.waveformPlayheadPosition = positions[index]
                                }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: UiTheme.textSecondary
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: 11
                            text: "Move the white playhead left to see more upcoming audio. Applies to all scrolling waveforms and is saved automatically."
                        }

                        // ── MIDI Clock ─────────────────────────────────────
                        ColumnLayout {
                            id: midiClockSection
                            objectName: "midiClockSection"
                            Layout.fillWidth: true
                            Layout.topMargin: 12
                            spacing: 10
                            readonly property var clock: typeof midiClock !== "undefined" ? midiClock : null
                            visible: clock !== null

                            Rectangle {
                                Layout.fillWidth: true
                                height: 1
                                color: UiTheme.separatorSubtle
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "MIDI Clock"
                                    color: UiTheme.textPrimary
                                    font.family: UiTheme.uiFontFamily
                                    font.pixelSize: 14
                                    font.bold: true
                                    Layout.fillWidth: true
                                }
                                Button {
                                    text: "Refresh devices"
                                    onClicked: if (midiClockSection.clock) midiClockSection.clock.refreshDevices()
                                }
                            }

                            ClockStatus {
                                color: UiTheme.textSecondary
                                text: "Sync drum machines, grooveboxes and synths (e.g. Korg Electribe) to the master tempo. Clock follows Ableton Link, then the master deck, then the sampler's internal BPM. START is sent on the next bar."
                            }

                            GridLayout {
                                Layout.fillWidth: true
                                columns: settingsWindow.compactContent ? 2 : 3
                                columnSpacing: 12
                                rowSpacing: 4
                                ClockLabel { Layout.columnSpan: settingsWindow.compactContent ? 2 : 1; text: "Send MIDI clock" }
                                ComboBox {
                                    objectName: "midiClockOutputCombo"
                                    Layout.preferredWidth: 220
                                    Layout.fillWidth: settingsWindow.compactContent
                                    Layout.minimumWidth: 0
                                    readonly property var devices: midiClockSection.clock ? midiClockSection.clock.outputDevices : []
                                    model: devices.length > 0 ? devices : ["No MIDI output found"]
                                    enabled: devices.length > 0
                                    currentIndex: midiClockSection.clock ? Math.max(0, devices.indexOf(midiClockSection.clock.outputDevice)) : 0
                                    onActivated: (index) => {
                                        if (midiClockSection.clock && devices.length > 0)
                                            midiClockSection.clock.outputDevice = devices[index]
                                    }
                                }
                                ClockSwitch {
                                    objectName: "midiClockOutputSwitch"
                                    checked: midiClockSection.clock ? midiClockSection.clock.outputEnabled : false
                                    onToggled: {
                                        if (!midiClockSection.clock) return
                                        var devices = midiClockSection.clock.outputDevices
                                        if (checked && midiClockSection.clock.outputDevice === "" && devices.length > 0)
                                            midiClockSection.clock.outputDevice = devices[0]
                                        midiClockSection.clock.outputEnabled = checked
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                ClockLabel { text: "Send START / STOP with deck or sequencer playback" }
                                ClockSwitch {
                                    objectName: "midiClockTransportSwitch"
                                    checked: midiClockSection.clock ? midiClockSection.clock.sendTransport : true
                                    onToggled: if (midiClockSection.clock) midiClockSection.clock.sendTransport = checked
                                }
                            }

                            ClockStatus {
                                text: midiClockSection.clock ? midiClockSection.clock.outputStatus : ""
                            }

                            GridLayout {
                                Layout.fillWidth: true
                                columns: settingsWindow.compactContent ? 2 : 3
                                columnSpacing: 12
                                rowSpacing: 4
                                ClockLabel { Layout.columnSpan: settingsWindow.compactContent ? 2 : 1; text: "Follow external MIDI clock (sampler sequencer)" }
                                ComboBox {
                                    objectName: "midiClockInputCombo"
                                    Layout.preferredWidth: 220
                                    Layout.fillWidth: settingsWindow.compactContent
                                    Layout.minimumWidth: 0
                                    readonly property var devices: midiClockSection.clock ? midiClockSection.clock.inputDevices : []
                                    model: devices.length > 0 ? devices : ["No MIDI input found"]
                                    enabled: devices.length > 0
                                    currentIndex: midiClockSection.clock ? Math.max(0, devices.indexOf(midiClockSection.clock.inputDevice)) : 0
                                    onActivated: (index) => {
                                        if (midiClockSection.clock && devices.length > 0)
                                            midiClockSection.clock.inputDevice = devices[index]
                                    }
                                }
                                ClockSwitch {
                                    objectName: "midiClockInputSwitch"
                                    checked: midiClockSection.clock ? midiClockSection.clock.inputEnabled : false
                                    onToggled: {
                                        if (!midiClockSection.clock) return
                                        var devices = midiClockSection.clock.inputDevices
                                        if (checked && midiClockSection.clock.inputDevice === "" && devices.length > 0)
                                            midiClockSection.clock.inputDevice = devices[0]
                                        midiClockSection.clock.inputEnabled = checked
                                    }
                                }
                            }

                            ClockStatus {
                                text: midiClockSection.clock ? midiClockSection.clock.inputStatus : ""
                            }

                            ClockStatus {
                                text: "Ableton Link has priority over MIDI clock in. An incoming clock is never sent back out."
                            }
                        }

                    }
                }
            }

            // ── Page 5: Legal ─────────────────────────────────────────────
            Item {
                ScrollView {
                    anchors.fill: parent
                    anchors.margins: settingsWindow.pageMargin
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                ColumnLayout {
                    width: parent.width
                    spacing: 14

                    Text {
                        text: "Legal Notices"
                        color: UiTheme.textPrimary
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 18
                        font.bold: true
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: UiTheme.separatorSubtle
                    }

                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textSecondary
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 12
                        text: "This software is licensed under the GNU Affero General Public License v3.0 (AGPL-3.0-or-later)."
                    }

                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textLabel
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 12
                        text: "You are entitled to receive the corresponding source code under the terms of the AGPL."
                    }

                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textLabel
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 12
                        text: "Source repository: https://github.com/TimoRams/multiplatform-dj-software"
                    }

                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textLabel
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 12
                        text: "License and third-party notices are documented in the NOTICE file."
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        columns: settingsWindow.compactContent ? 1 : 3
                        columnSpacing: 10
                        rowSpacing: 6

                        Button {
                            text: "Open settings folder"
                            Layout.minimumHeight: UiTheme.touchTarget
                            onClicked: if (midiManager) midiManager.openSettingsDirectory()
                        }

                        Button {
                            text: "Open Project Source"
                            Layout.preferredHeight: 32

                            variant: "outline"
                            onClicked: Qt.openUrlExternally("https://github.com/TimoRams/multiplatform-dj-software")
                        }

                        Button {
                            text: "Open AGPL License"
                            Layout.preferredHeight: 32

                            variant: "outline"
                            onClicked: Qt.openUrlExternally("https://www.gnu.org/licenses/agpl-3.0.html")
                        }
                    }
                }
                }
            }

            Flickable {
                id: liveSettings
                clip: true
                contentWidth: width
                contentHeight: liveContent.implicitHeight + 32
                boundsBehavior: Flickable.StopAtBounds
                readonly property var recorder: typeof setRecorder !== "undefined" ? setRecorder : null
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: liveContent
                    x: 16; y: 16
                    width: Math.max(0, parent.width - 32)
                    spacing: 12
                    Text { text: "Recording"; color: UiTheme.textPrimary; font.pixelSize: 18; font.bold: true }
                    Text { text: "SET RECORDER"; color: UiTheme.textPrimary; font.pixelSize: 14; font.weight: Font.DemiBold }
                    TextField {
                        id: recordingFolder; Layout.fillWidth: true
                        placeholderText: "Recording folder (empty: Music/BrockDJ/Recordings)"
                        text: settingsManager ? settingsManager.recordingDirectory : ""
                        onEditingFinished: if (settingsManager) settingsManager.recordingDirectory = text
                        enabled: !liveSettings.recorder || !liveSettings.recorder.recording
                    }
                    RowLayout {
                        Button {
                            text: liveSettings.recorder && liveSettings.recorder.stopping ? "SAVING …" : liveSettings.recorder && liveSettings.recorder.recording ? "STOP RECORDING" : "START RECORDING"
                            enabled: liveSettings.recorder !== null && !liveSettings.recorder.stopping
                            accentColor: UiTheme.error
                            checked: liveSettings.recorder ? liveSettings.recorder.recording : false
                            onClicked: {
                                settingsManager.recordingDirectory = recordingFolder.text
                                liveSettings.recorder.toggleRecording()
                            }
                        }
                        Button { text: "TRACK MARK"; enabled: liveSettings.recorder && liveSettings.recorder.recording; onClicked: liveSettings.recorder.markTrack() }
                    }
                    Text {
                        Layout.fillWidth: true; wrapMode: Text.Wrap
                        text: liveSettings.recorder ? Math.floor(liveSettings.recorder.elapsedSeconds) + " s · " + Math.round(liveSettings.recorder.freeSpaceMb) + " MiB free · Peak " + liveSettings.recorder.peak.toFixed(2) + "\n" + liveSettings.recorder.filePath : "Audio engine not ready"
                        color: UiTheme.textSecondary
                    }
                    Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: liveSettings.recorder ? liveSettings.recorder.error : ""; color: UiTheme.error }
                    Text {
                        objectName: "mixTracklistStatus"
                        readonly property var tracklist: typeof mixTracklist !== "undefined" ? mixTracklist : null
                        Layout.fillWidth: true; elide: Text.ElideMiddle
                        visible: tracklist !== null
                        text: !tracklist ? ""
                            : tracklist.error !== "" ? tracklist.error
                            : "Tracklist: " + tracklist.entryCount + " track(s)"
                              + (tracklist.nowPlayingTitle !== "" ? " · On air: " + (tracklist.nowPlayingArtist !== "" ? tracklist.nowPlayingArtist + " - " : "") + tracklist.nowPlayingTitle : "")
                        color: tracklist && tracklist.error !== "" ? UiTheme.error : UiTheme.textSecondary
                    }
                    Text { text: "NOW PLAYING EXPORT"; color: UiTheme.textPrimary; font.pixelSize: 14; font.weight: Font.DemiBold }
                    CheckBox {
                        objectName: "nowPlayingExportCheck"
                        text: "Write now-playing files for stream overlays (OBS)"
                        enabled: typeof mixTracklist !== "undefined" && mixTracklist !== null
                        checked: enabled ? mixTracklist.nowPlayingExportEnabled : false
                        onClicked: mixTracklist.nowPlayingExportEnabled = checked
                    }
                    TextField {
                        objectName: "nowPlayingExportFolder"
                        Layout.fillWidth: true
                        placeholderText: "Export folder (empty: BrockDJ config folder/NowPlaying)"
                        text: typeof mixTracklist !== "undefined" && mixTracklist ? mixTracklist.nowPlayingExportFolder : ""
                        onEditingFinished: if (typeof mixTracklist !== "undefined" && mixTracklist) mixTracklist.nowPlayingExportFolder = text
                    }
                    Text {
                        Layout.fillWidth: true; wrapMode: Text.Wrap
                        readonly property var tracklist: typeof mixTracklist !== "undefined" ? mixTracklist : null
                        text: !tracklist ? ""
                            : tracklist.nowPlayingExportError !== "" ? tracklist.nowPlayingExportError
                            : "nowplaying.txt / .json / .js and overlay.html in " + tracklist.nowPlayingExportPath
                              + ". Add overlay.html as an OBS Browser Source (local file) or nowplaying.txt as a Text source."
                        color: tracklist && tracklist.nowPlayingExportError !== "" ? UiTheme.error : UiTheme.textLabel
                    }
                    Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: "Records the software master as 24-bit stereo WAV. A .cue and .txt tracklist is written next to the recording: a track is listed once it has been the loudest deck on air for 8 seconds. Headphone preview is excluded. Sources mixed only by external hardware require a recording return input."; color: UiTheme.textLabel }
                }
            }
            // Stems: user-installed model, independent of runtime packaging.
            Item {
                ScrollView {
                    anchors.fill: parent
                    anchors.margins: settingsWindow.pageMargin
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ColumnLayout {
                        width: parent.width
                        // ── Stems ──────────────────────────────────────────
                        ColumnLayout {
                            id: stemsSection
                            objectName: "stemsSection"
                            Layout.fillWidth: true
                            Layout.topMargin: 12
                            spacing: 10
                            readonly property var ctl: typeof stems !== "undefined" ? stems : null
                            visible: ctl !== null
                            onVisibleChanged: if (visible && ctl) ctl.refreshCacheSize()

                            Rectangle {
                                Layout.fillWidth: true
                                height: 1
                                color: UiTheme.separatorSubtle
                            }

                            Text {
                                text: "Stems"
                                color: UiTheme.textPrimary
                                font.family: UiTheme.uiFontFamily
                                font.pixelSize: 18
                                font.bold: true
                            }

                            ClockStatus {
                                color: UiTheme.textSecondary
                                text: "Separates every loaded track into VOCALS, MELODY, BASS and DRUMS in the background, starting at the playhead. Use the STEMS pad page to toggle parts and apply stem echo/braker effects. Not-yet-separated sections play unchanged. Results are cached on disk."
                            }

                            ClockStatus {
                                color: UiTheme.textSecondary
                                text: "Separation can take several seconds and require several GB of RAM. Use Stems Preanalysis in the library to prepare tracks before a set; green S badges indicate cached stems."
                            }

                            ClockStatus {
                                visible: stemsSection.ctl && !stemsSection.ctl.supported
                                color: UiTheme.cue
                                text: "This build has no ONNX Runtime. Install a BrockDJ build with stems support to enable separation."
                            }

                            ClockLabel { text: qsTr("Separation model") }

                            ComboBox {
                                objectName: "stemsModelSelector"
                                Layout.fillWidth: true
                                Layout.maximumWidth: 360
                                model: stemsSection.ctl ? stemsSection.ctl.models : []
                                currentIndex: stemsSection.ctl ? stemsSection.ctl.selectedModelIndex : -1
                                enabled: !!stemsSection.ctl && stemsSection.ctl.supported
                                    && !stemsSection.ctl.downloading && !stemsSection.ctl.switchingModel
                                    && !stemsSection.ctl.modelSelectionLocked
                                Accessible.name: qsTr("Separation model")
                                onActivated: index => stemsSection.ctl.selectModel(index)
                            }

                            ClockStatus {
                                visible: !!stemsSection.ctl && stemsSection.ctl.supported
                                text: stemsSection.ctl && stemsSection.ctl.selectedModelIndex === 1
                                    ? qsTr("Fine-tuned for separation quality. Uses more compute and memory. Preanalyze tracks before a set.")
                                    : qsTr("Standard four-stem model. Lower compute and memory use for live separation.")
                            }

                            ClockStatus {
                                visible: !!stemsSection.ctl && stemsSection.ctl.supported
                                text: qsTr("MIT licence. The app downloads the selected model from Hugging Face when you choose Install model. Audio stays on this computer. Each model keeps its own stem cache.")
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                visible: stemsSection.ctl && stemsSection.ctl.supported
                                ClockLabel {
                                    Layout.fillWidth: true
                                    wrapMode: Text.WordWrap
                                    text: !stemsSection.ctl ? ""
                                        : stemsSection.ctl.switchingModel ? qsTr("Switching separation model…")
                                        : stemsSection.ctl.downloading
                                            ? qsTr("Downloading %1… %2%").arg(stemsSection.ctl.modelName)
                                                .arg(Math.round(stemsSection.ctl.downloadProgress * 100))
                                            : stemsSection.ctl.modelInstalled ? qsTr("%1 installed").arg(stemsSection.ctl.modelName)
                                            : stemsSection.ctl.modelSelectionLocked ? qsTr("Configured model file is missing")
                                            : qsTr("%1 download").arg(stemsSection.ctl.modelSizeLabel)
                                }
                                Button {
                                    objectName: "stemsDownloadButton"
                                    visible: !!stemsSection.ctl && !stemsSection.ctl.modelInstalled
                                        && !stemsSection.ctl.switchingModel && !stemsSection.ctl.modelSelectionLocked
                                    text: stemsSection.ctl && stemsSection.ctl.downloading ? "Cancel download" : "Install model"
                                    onClicked: {
                                        if (stemsSection.ctl.downloading) stemsSection.ctl.cancelDownload()
                                        else stemsSection.ctl.downloadModel()
                                    }
                                }
                            }

                            Kit.UiProgress {
                                objectName: "stemsModelProgress"
                                Layout.fillWidth: true
                                visible: stemsSection.ctl && stemsSection.ctl.downloading
                                value: stemsSection.ctl ? stemsSection.ctl.downloadProgress : 0
                            }

                            ClockStatus {
                                objectName: "stemsModelPath"
                                text: stemsSection.ctl ? "Model location: " + stemsSection.ctl.modelPath : ""
                                wrapMode: Text.WrapAnywhere
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                visible: stemsSection.ctl && stemsSection.ctl.supported
                                ClockLabel { text: qsTr("Live stem analysis (when loading or using stem controls)") }
                                ClockSwitch {
                                    objectName: "stemsAutoSwitch"
                                    enabled: !!settingsManager && !!stemsSection.ctl && stemsSection.ctl.modelInstalled
                                        && !stemsSection.ctl.switchingModel
                                    checked: !!settingsManager && settingsManager.stemsEnabled
                                    onToggled: if (settingsManager) settingsManager.stemsEnabled = checked
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                visible: stemsSection.ctl && stemsSection.ctl.supported
                                ClockLabel { text: "Experimental GPU acceleration" }
                                ClockSwitch {
                                    objectName: "stemsGpuSwitch"
                                    enabled: !!settingsManager
                                    checked: !!settingsManager && settingsManager.stemsGpuAcceleration
                                    onToggled: if (settingsManager) settingsManager.stemsGpuAcceleration = checked
                                }
                            }

                            ClockStatus {
                                visible: stemsSection.ctl && stemsSection.ctl.supported
                                color: UiTheme.textSecondary
                                text: "Active backend: " + (stemsSection.ctl && stemsSection.ctl.backend
                                    ? stemsSection.ctl.backend : "not loaded")
                                    + ". Changes apply in the background. The first GPU preparation can take longer. Intel GPU preparation is cached for later starts. Intel GPUs need the optional OpenVINO plugin and compute driver; macOS uses CoreML when available. Unsupported operations may still run on CPU. GPU speed depends on the device and model."
                            }

                            ClockStatus {
                                visible: text !== ""
                                color: UiTheme.cue
                                text: stemsSection.ctl ? stemsSection.ctl.acceleratorWarning : ""
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                visible: stemsSection.ctl && stemsSection.ctl.supported
                                ClockLabel {
                                    text: "Selected model cache: " + (stemsSection.ctl ? stemsSection.ctl.cacheSizeMb.toFixed(0) : 0) + " MB (oldest entries are removed above 8 GB)"
                                }
                                Button {
                                    text: "Clear cache"
                                    onClicked: stemsSection.ctl.clearCache()
                                }
                            }

                            ClockStatus {
                                objectName: "stemsModelError"
                                visible: text !== ""
                                color: UiTheme.cue
                                text: stemsSection.ctl ? stemsSection.ctl.error : ""
                            }
                        }
                    }
                }
            }

            ScrollView {
                id: usbSettingsPage
                enabled: !!settingsManager
                clip: true
                readonly property var usbManager: typeof deviceLibraryManager !== "undefined" ? deviceLibraryManager : null
                readonly property bool recoveryNeeded: {
                    if (!usbManager) return false
                    var devices = usbManager.devices
                    for (var i = 0; i < devices.length; ++i)
                        if (devices[i].id === usbManager.selectedDeviceId) return !!devices[i].recoveryRequired
                    return false
                }
                ColumnLayout {
                    width: usbSettingsPage.availableWidth
                    spacing: 16
                    Text {
                        text: "USB library compatibility"
                        color: UiTheme.textPrimary
                        font.family: UiTheme.uiFontFamily
                        font.pixelSize: 22
                        font.bold: true
                        Layout.topMargin: 24
                        Layout.leftMargin: 24
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.margins: 24
                        spacing: 14
                        ClockLabel { text: qsTr("Local RB Library") }
                        RowLayout {
                            ClockLabel { text: qsTr("Enable automatic discovery") }
                            ClockSwitch {
                                checked: !!settingsManager && settingsManager.getUiState("localRbEnabled", "1") === "1"
                                onToggled: if (settingsManager) settingsManager.setUiState("localRbEnabled", checked ? "1" : "0")
                            }
                            ClockLabel { text: qsTr("Automatically refresh") }
                            ClockSwitch {
                                checked: !!settingsManager && settingsManager.getUiState("localRbAutoRefresh", "1") === "1"
                                onToggled: if (settingsManager) settingsManager.setUiState("localRbAutoRefresh", checked ? "1" : "0")
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            TextField {
                                id: localRbPath
                                Layout.fillWidth: true
                                text: settingsManager ? settingsManager.getUiState("localRbPath", "") : ""
                                placeholderText: "~/Library/Pioneer/rekordbox/master.db"
                                onEditingFinished: if (settingsManager) settingsManager.setUiState("localRbPath", text)
                            }
                            Button { text: qsTr("Browse"); onClicked: localRbPicker.open() }
                            Button {
                                text: qsTr("Rescan")
                                onClicked: if (typeof deviceLibraryManager !== "undefined" && deviceLibraryManager)
                                    deviceLibraryManager.refreshLocalRb()
                            }
                            Dialogs.FileDialog {
                                id: localRbPicker
                                title: qsTr("Select local library database")
                                nameFilters: [qsTr("Database files (*.db)"), qsTr("All files (*)")]
                                onAccepted: {
                                    if (settingsManager && typeof deviceLibraryManager !== "undefined" && deviceLibraryManager) {
                                        localRbPath.text = deviceLibraryManager.localRbFilePath(selectedFile)
                                        settingsManager.setUiState("localRbPath", localRbPath.text)
                                    }
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            TextField {
                                id: localRbSecret
                                Layout.fillWidth: true
                                echoMode: TextInput.Password
                                placeholderText: qsTr("SQLCipher passphrase")
                            }
                            Button {
                                text: qsTr("Unlock")
                                enabled: localRbSecret.length > 0
                                onClicked: {
                                    if (typeof deviceLibraryManager !== "undefined" && deviceLibraryManager)
                                        deviceLibraryManager.unlockLocalRb(localRbSecret.text,
                                            localRbRememberSetting.visible && localRbRememberSetting.checked)
                                    localRbSecret.clear()
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            CheckBox {
                                id: localRbRememberSetting
                                visible: typeof deviceLibraryManager !== "undefined" && deviceLibraryManager
                                    && deviceLibraryManager.localRbCanRemember
                                text: qsTr("Remember on this computer")
                            }
                            Button {
                                visible: typeof deviceLibraryManager !== "undefined" && deviceLibraryManager
                                    && deviceLibraryManager.localRbRemembered
                                text: qsTr("Forget saved key")
                                onClicked: deviceLibraryManager.forgetLocalRbKey()
                            }
                        }
                        ClockStatus {
                            text: typeof deviceLibraryManager !== "undefined" && deviceLibraryManager
                                ? deviceLibraryManager.localRbStorageError : ""
                            visible: text.length > 0
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            TextField {
                                Layout.fillWidth: true
                                text: settingsManager ? settingsManager.getUiState("localRbFrom", "") : ""
                                placeholderText: qsTr("External audio path prefix")
                                onEditingFinished: if (settingsManager) settingsManager.setUiState("localRbFrom", text)
                            }
                            TextField {
                                Layout.fillWidth: true
                                text: settingsManager ? settingsManager.getUiState("localRbTo", "") : ""
                                placeholderText: qsTr("Local audio directory")
                                onEditingFinished: if (settingsManager) settingsManager.setUiState("localRbTo", text)
                            }
                        }
                        ClockStatus {
                            text: typeof deviceLibraryManager !== "undefined" && deviceLibraryManager
                                ? deviceLibraryManager.localRbStatus : ""
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            ClockLabel { text: "Read rekordbox™ and Engine DJ USB libraries" }
                            ClockSwitch {
                                objectName: "usbLibraryReadSwitch"
                                checked: !!settingsManager && settingsManager.usbLibraryReadEnabled
                                Accessible.name: "Read compatible USB libraries"
                                onToggled: if (settingsManager) settingsManager.usbLibraryReadEnabled = checked
                            }
                        }
                        ClockStatus {
                            text: "Browse playlists and load tracks. Engine DJ libraries are read-only and currently load without cues or beat grids. Ordinary USB file browsing remains available when this is off."
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            ClockLabel { text: "Allow writing to USB libraries" }
                            ClockSwitch {
                                objectName: "usbLibraryWriteSwitch"
                                enabled: !!settingsManager && settingsManager.usbLibraryReadEnabled
                                checked: !!settingsManager && settingsManager.usbLibraryWriteEnabled
                                Accessible.name: "Allow writing to USB libraries"
                                onToggled: if (settingsManager) settingsManager.usbLibraryWriteEnabled = checked
                            }
                        }
                        ClockStatus {
                            text: "Off by default. When enabled, cue changes and saved loops are saved back to supported USB exports. Reload USB tracks after enabling updates. Static beat grids can be shifted or have their BPM changed. Dynamic-grid editing is not supported."
                        }
                        ClockStatus {
                            text: "BPM edits also update matching library BPM entries. From the track menu you can restore missing audio filenames when the audio can be verified. Wait for pending writes before ejecting."
                        }
                        ClockStatus {
                            text: "Independent compatibility feature. BrockDJ is not affiliated with or endorsed by AlphaTheta Corporation or Pioneer DJ. rekordbox is a trademark or registered trademark of AlphaTheta Corporation."
                        }
                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: UiTheme.borderSubtle }
                        ClockLabel { text: "Interrupted USB edits" }
                        ClockStatus {
                            text: "An interrupted metadata update blocks new library loads and edits on that device until it is restored. Select the device in the library, enable USB updates, then restore it here."
                        }
                        Button {
                            Layout.fillWidth: settingsWindow.compactContent
                            Layout.minimumWidth: 0
                            text: "Restore interrupted edit on selected USB"
                            objectName: "usbRecoverEditsButton"
                            enabled: !!settingsManager && settingsManager.usbLibraryWriteEnabled && usbSettingsPage.usbManager
                                && usbSettingsPage.usbManager.selectedDeviceReady
                                && !usbSettingsPage.usbManager.usbWritesPending && usbSettingsPage.recoveryNeeded
                            onClicked: usbSettingsPage.usbManager.recoverUsbEdits(usbSettingsPage.usbManager.selectedDeviceId)
                        }
                        ClockStatus {
                            objectName: "usbOperationStatus"
                            text: usbSettingsPage.usbManager ? usbSettingsPage.usbManager.statusMessage : ""
                        }
                        Item { Layout.preferredHeight: 12 }
                    }
                }
            }

            Flickable {
                id: cueSettings
                clip: true
                contentWidth: width
                contentHeight: cueContent.implicitHeight + 2 * settingsWindow.pageMargin
                boundsBehavior: Flickable.StopAtBounds
                property var selectedEngine: [deckA, deckB, deckC, deckD][liveDeck.currentIndex]
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: cueContent
                    x: settingsWindow.pageMargin
                    y: settingsWindow.pageMargin
                    width: Math.max(0, cueSettings.width - 2 * settingsWindow.pageMargin)
                    spacing: 12
                    Text { text: "Cues & Loops"; color: UiTheme.textPrimary; font.pixelSize: 14; font.weight: Font.DemiBold }
                    ComboBox { id: liveDeck; model: ["Deck A", "Deck B", "Deck C", "Deck D"] }
                    GridLayout {
                        Layout.fillWidth: true
                        columns: settingsWindow.compactContent ? 2 : 3
                        Button { text: "PREVIOUS CUE"; enabled: !!cueSettings.selectedEngine && cueSettings.selectedEngine.hasTrack; onClicked: cueSettings.selectedEngine.jumpMemoryCue(-1) }
                        Button { text: "NEXT CUE"; enabled: !!cueSettings.selectedEngine && cueSettings.selectedEngine.hasTrack; onClicked: cueSettings.selectedEngine.jumpMemoryCue(1) }
                        Button { text: "STORE CUE"; enabled: !!cueSettings.selectedEngine && cueSettings.selectedEngine.hasTrack; onClicked: cueSettings.selectedEngine.storeMemoryCue("Memory Cue") }
                    }
                    Repeater {
                        model: cueSettings.selectedEngine ? cueSettings.selectedEngine.memoryCues : []
                        RowLayout {
                            required property var modelData
                            required property int index
                            Layout.fillWidth: true
                            Text { text: Number(modelData.positionSec).toFixed(2) + " s"; color: UiTheme.cue; Layout.preferredWidth: 64 }
                            TextField { Layout.fillWidth: true; text: modelData.label; onEditingFinished: cueSettings.selectedEngine.renameMemoryCue(index, text) }
                            Button { text: "DELETE"; onClicked: cueSettings.selectedEngine.deleteMemoryCue(index) }
                        }
                    }
                    Repeater {
                        model: cueSettings.selectedEngine ? cueSettings.selectedEngine.savedLoops : []
                        CheckBox {
                            required property var modelData
                            required property int index
                            visible: modelData.set
                            text: "Active Loop " + (index + 1) + " · " + (modelData.label || "Saved loop")
                            checked: modelData.armed === true
                            onClicked: cueSettings.selectedEngine.setSavedLoopArmed(index, checked)
                        }
                    }
                }
            }

            // ── Page 10: Workspace ────────────────────────────────────────
            Item {
                id: workspaceSettings
                property string startupMode: settingsManager && settingsManager.getUiState
                    ? settingsManager.getUiState("startupWorkspace", "performance") : "performance"

                ColumnLayout {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: settingsWindow.pageMargin
                    spacing: 12
                    Text {
                        text: qsTr("Open at startup")
                        color: UiTheme.textPrimary
                        font.pixelSize: 14
                    }
                    ButtonGroup { id: startupModes }
                    Repeater {
                        model: [
                            { key: "ask", label: qsTr("Choose workspace") },
                            { key: "performance", label: qsTr("Performance Mode") },
                            { key: "library", label: qsTr("Library Mode") }
                        ]
                        RadioButton {
                            required property var modelData
                            objectName: "startupWorkspaceSetting_" + modelData.key
                            ButtonGroup.group: startupModes
                            text: modelData.label
                            checked: workspaceSettings.startupMode === modelData.key
                            onClicked: {
                                workspaceSettings.startupMode = modelData.key
                                if (settingsManager && settingsManager.setUiState)
                                    settingsManager.setUiState("startupWorkspace", modelData.key)
                            }
                        }
                    }
                }
            }

            // Page 11: display preferences requested by external players
            Flickable {
                id: playerSettings
                objectName: "networkPlayerSettings"
                clip: true
                contentWidth: width
                contentHeight: playerForm.implicitHeight + 2 * settingsWindow.pageMargin
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                readonly property var options: settingsManager && settingsManager.linkDisplay || ({})

                ColumnLayout {
                    id: playerForm
                    x: settingsWindow.pageMargin
                    y: x
                    width: Math.min(600, parent.width - 2 * x)
                    spacing: UiTheme.space4
                    Label {
                        text: qsTr("Player display")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textSecondary
                        text: qsTr("For external players that load music from the BrockDJ share. The display in BrockDJ is unchanged.")
                    }
                    Repeater {
                        model: [
                            { key: "overview", label: qsTr("Waveform overview"), choices: [qsTr("Half"), qsTr("Full")] },
                            { key: "color", label: qsTr("Waveform color"), choices: ["RGB", qsTr("3-Band"), qsTr("Blue")] },
                            { key: "playhead", label: qsTr("Playback position"), choices: [qsTr("Center"), qsTr("Left")] },
                            { key: "key", label: qsTr("Key"), choices: [qsTr("Classic"), qsTr("Alphanumeric")] }
                        ]
                        GridLayout {
                            id: optionRow
                            required property var modelData
                            Layout.fillWidth: true
                            columns: width < 360 ? 1 : 2
                            columnSpacing: UiTheme.space4
                            rowSpacing: UiTheme.space2
                            Label {
                                Layout.fillWidth: true
                                text: optionRow.modelData.label
                                color: UiTheme.textPrimary
                            }
                            Kit.ComboBox {
                                objectName: "linkDisplay_" + optionRow.modelData.key
                                Accessible.name: optionRow.modelData.label
                                Layout.preferredWidth: 180
                                Layout.fillWidth: optionRow.columns === 1
                                model: optionRow.modelData.choices
                                currentIndex: playerSettings.options[optionRow.modelData.key] || 0
                                onActivated: index => {
                                    if (settingsManager)
                                        settingsManager.setLinkDisplayOption(optionRow.modelData.key, index)
                                }
                            }
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: qsTr("The settings are sent with the player's next request. Reselect the source on the player if needed. Depending on the model, some options are ignored.")
                    }
                }
            }


            // Page 12: BROCKDJ Link (finding other BROCKDJ players, roles, player slots)
            Flickable {
                id: brockLinkPage
                objectName: "brockLinkPage"
                clip: true
                contentWidth: width
                contentHeight: brockLinkForm.implicitHeight + 2 * settingsWindow.pageMargin
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                readonly property var link: typeof brockLink !== "undefined" ? brockLink : null
                readonly property int decks: link ? link.deckCount : 2

                ColumnLayout {
                    id: brockLinkForm
                    x: settingsWindow.pageMargin
                    y: x
                    width: Math.min(640, parent.width - 2 * x)
                    spacing: UiTheme.space4

                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: qsTr("BROCKDJ Link")
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                            color: UiTheme.textPrimary
                            Layout.fillWidth: true
                        }
                        ClockSwitch {
                            objectName: "brockLinkEnabled"
                            checked: brockLinkPage.link ? brockLinkPage.link.enabled : false
                            onToggled: if (brockLinkPage.link) brockLinkPage.link.enabled = checked
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textSecondary
                        text: qsTr("Finds other BROCKDJ instances on the LAN or on this computer. All linked players appear in the beat strips, and tracks can be sent to them from the library.")
                    }
                    ClockStatus {
                        objectName: "brockLinkStatus"
                        text: !brockLinkPage.link || !brockLinkPage.link.enabled ? qsTr("Off")
                            : qsTr("This instance: %1 \u00b7 %2").arg(brockLinkPage.link.role.toUpperCase())
                                .arg(brockLinkPage.link.status)
                    }

                    Label {
                        text: qsTr("Pairing")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textSecondary
                        text: qsTr("Only computers with the same pairing code can see or control each other. Instances on this computer share the code automatically. For another computer, enter this code there once; it is remembered.")
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Label { text: qsTr("This group"); color: UiTheme.textSecondary }
                        TextEdit {
                            objectName: "brockLinkPairingCode"
                            readOnly: true
                            selectByMouse: true
                            text: brockLinkPage.link ? brockLinkPage.link.pairingCode : ""
                            color: UiTheme.textPrimary
                            font.family: "monospace"
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                        }
                        Label {
                            text: brockLinkPage.link ? "(" + brockLinkPage.link.groupFingerprint + ")" : ""
                            color: UiTheme.textMuted
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        TextField {
                            id: joinCodeField
                            objectName: "brockLinkJoinCode"
                            Layout.preferredWidth: 260
                            placeholderText: qsTr("Code from the other computer")
                            font.family: "monospace"
                            inputMethodHints: Qt.ImhUppercaseOnly | Qt.ImhNoPredictiveText
                        }
                        Button {
                            objectName: "brockLinkJoin"
                            text: qsTr("Join")
                            enabled: joinCodeField.text.length > 0
                            onClicked: {
                                joinResult.ok = brockLinkPage.link && brockLinkPage.link.joinGroup(joinCodeField.text)
                                joinResult.shown = true
                                if (joinResult.ok)
                                    joinCodeField.text = ""
                            }
                        }
                        Button {
                            objectName: "brockLinkNewGroup"
                            text: qsTr("New group")
                            onClicked: newGroupDialog.open()
                        }
                    }
                    Label {
                        id: joinResult
                        property bool ok: false
                        property bool shown: false
                        visible: shown
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: ok ? UiTheme.play : UiTheme.error
                        text: ok ? qsTr("Joined the group. Other computers with this code now appear below.")
                                 : qsTr("That is not a valid pairing code (16 letters and digits).")
                    }
                    Label {
                        visible: brockLinkPage.link && brockLinkPage.link.rejectedPackets > 0
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.warning
                        text: qsTr("%1 message(s) from computers with a different pairing code were ignored. Enter the same code on both computers.")
                            .arg(brockLinkPage.link ? brockLinkPage.link.rejectedPackets : 0)
                    }
                    Dialog {
                        id: newGroupDialog
                        title: qsTr("Create a new group?")
                        modal: true
                        anchors.centerIn: Overlay.overlay
                        standardButtons: Dialog.Ok | Dialog.Cancel
                        Label {
                            width: 340
                            wrapMode: Text.WordWrap
                            text: qsTr("All other computers lose their connection until they join with the new code. Use this if the code became known to someone else.")
                        }
                        onAccepted: if (brockLinkPage.link) brockLinkPage.link.newGroup()
                    }

                    Label {
                        text: qsTr("Setup")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    ComboBox {
                        id: linkModeCombo
                        objectName: "brockLinkMode"
                        Layout.preferredWidth: 380
                        readonly property var values: ["independent", "main", "remote"]
                        model: [qsTr("Independent: every computer plays its own audio"),
                                qsTr("Main device: audio and MIDI run here"),
                                qsTr("Remote: no audio on this computer")]
                        enabled: brockLinkPage.link ? brockLinkPage.link.enabled : false
                        currentIndex: brockLinkPage.link ? Math.max(0, values.indexOf(brockLinkPage.link.linkMode)) : 0
                        onActivated: if (brockLinkPage.link) brockLinkPage.link.linkMode = values[index]
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: linkModeCombo.currentIndex === 1
                            ? qsTr("Connect the controller (e.g. DDJ-FLX10) and the audio interface to this computer. All other linked computers automatically become remotes: they play no audio and use no MIDI of their own, but they can send tracks here and still show the beat strips.")
                            : linkModeCombo.currentIndex === 2
                              ? qsTr("This computer plays no audio. Its library sends tracks to the other computer, and a controller connected here drives that computer's decks.")
                              : qsTr("Every computer plays through its own audio device and controller. Choose Main device on the computer that should do all the audio and MIDI; the others then follow automatically.")
                    }
                    Label {
                        visible: linkModeCombo.currentIndex !== 0
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.warning
                        text: qsTr("Work in progress: the remote audio device mode is not fully implemented yet. Some controls on the remote computer (cue, pads, loops) may not work until the main device's track has arrived there.")
                    }
                    Label {
                        visible: brockLinkPage.link ? brockLinkPage.link.hubName.length > 0 : false
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.warning
                        text: qsTr("Following main device \"%1\": nothing plays on this computer. Set the setup to Independent to leave.")
                            .arg(brockLinkPage.link ? brockLinkPage.link.hubName : "")
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Label { text: qsTr("Sync offset (ms)"); color: UiTheme.textSecondary }
                        SpinBox {
                            objectName: "brockLinkSyncOffset"
                            from: -2000; to: 2000; stepSize: 5
                            // Shown in tenths of a millisecond.
                            value: brockLinkPage.link ? Math.round(brockLinkPage.link.syncOffsetMs * 10) : 0
                            textFromValue: function(v) { return (v / 10).toFixed(1) }
                            valueFromText: function(t) { return Math.round(parseFloat(t) * 10) }
                            onValueModified: if (brockLinkPage.link) brockLinkPage.link.syncOffsetMs = value / 10
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: qsTr("Fine tuning when this computer syncs to a deck on another computer. The timing across the network is compensated automatically; what is left is the different delay of the audio hardware. If this computer sounds behind the master, raise the value (it then plays earlier).")
                    }
                    CheckBox {
                        objectName: "brockLinkSyncSettings"
                        text: qsTr("Sync settings with linked computers")
                        enabled: brockLinkPage.link ? brockLinkPage.link.enabled : false
                        checked: brockLinkPage.link ? brockLinkPage.link.settingsSync : false
                        onToggled: if (brockLinkPage.link) brockLinkPage.link.settingsSync = checked
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: qsTr("Mirrors shared playback settings (auto cue, load lock, split cue, waveform look, ...) in both directions; the latest change wins. Switch it on on every computer that should take part. Audio devices, MIDI, folders, roles and slots always stay per computer and per window.")
                    }

                    Label {
                        visible: linkModeCombo.currentIndex === 0
                        text: qsTr("Role")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    RowLayout {
                        visible: linkModeCombo.currentIndex === 0
                        Layout.fillWidth: true
                        ComboBox {
                            objectName: "brockLinkRole"
                            Layout.preferredWidth: 260
                            readonly property var values: ["auto", "master", "client"]
                            model: [qsTr("Automatic"), qsTr("Master (MIDI & controllers)"), qsTr("Client")]
                            enabled: brockLinkPage.link ? brockLinkPage.link.enabled : false
                            currentIndex: brockLinkPage.link ? Math.max(0, values.indexOf(brockLinkPage.link.manualRole)) : 0
                            onActivated: if (brockLinkPage.link) brockLinkPage.link.manualRole = values[index]
                        }
                    }
                    Label {
                        visible: linkModeCombo.currentIndex === 0
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: qsTr("Automatic: the oldest instance is master. The master manages MIDI and controllers; this is not the tempo master deck.")
                    }

                    Label {
                        text: brockLinkPage.decks === 1 ? qsTr("Player deck") : qsTr("Player slots")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        ComboBox {
                            objectName: "brockLinkSlotBase"
                            Layout.preferredWidth: 260
                            enabled: brockLinkPage.decks < 4
                            model: brockLinkPage.decks === 1 ? [qsTr("Automatic"), qsTr("Deck A"), qsTr("Deck B"), qsTr("Deck C"), qsTr("Deck D")]
                                 : brockLinkPage.decks === 2 ? [qsTr("Automatic"), "A + C", "B + D"]
                                 : [qsTr("Automatic")]
                            currentIndex: {
                                var base = brockLinkPage.link ? brockLinkPage.link.slotBase : -1
                                if (base < 0 || brockLinkPage.decks > 2)
                                    return 0
                                return (brockLinkPage.decks === 2 ? base % 2 : base) + 1
                            }
                            onActivated: if (brockLinkPage.link)
                                brockLinkPage.link.slotBase = index - 1
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: brockLinkPage.decks === 1
                            ? qsTr("Single player: choose which deck this instance is. Automatic takes the first free deck. The other decks stop playing.")
                            : brockLinkPage.decks === 2
                              ? qsTr("Alone, the two decks are A and B. When linked, one instance takes A + C and the next B + D; a single player next to a two-deck player gets the free deck.")
                              : qsTr("Four-deck mode uses A to D.")
                    }

                    Label {
                        visible: linkModeCombo.currentIndex === 0
                        text: qsTr("Controllers")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    ComboBox {
                        visible: linkModeCombo.currentIndex === 0
                        objectName: "brockLinkControlScope"
                        Layout.preferredWidth: 320
                        readonly property var values: ["local", "all"]
                        model: [qsTr("Each player uses its own controls"), qsTr("This controller drives all linked players")]
                        currentIndex: brockLinkPage.link ? Math.max(0, values.indexOf(brockLinkPage.link.controlScope)) : 0
                        onActivated: if (brockLinkPage.link) brockLinkPage.link.controlScope = values[index]
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: qsTr("With \"drives all\", controller deck A-D means player A-D: controls for a deck owned by another player are sent to that player, and mixer, cue, pad and jog controls act there. Master mixer, crossfader, effects and special controller modes stay on this computer.")
                    }
                    CheckBox {
                        objectName: "brockLinkAcceptControl"
                        text: qsTr("Let other players control my decks")
                        checked: brockLinkPage.link ? brockLinkPage.link.acceptRemoteControl : true
                        onToggled: if (brockLinkPage.link) brockLinkPage.link.acceptRemoteControl = checked
                    }

                    Label {
                        text: qsTr("Received tracks")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    CheckBox {
                        objectName: "brockLinkAcceptLoads"
                        text: qsTr("Accept tracks sent by other players")
                        checked: brockLinkPage.link ? brockLinkPage.link.acceptRemoteLoads : true
                        onToggled: if (brockLinkPage.link) brockLinkPage.link.acceptRemoteLoads = checked
                    }
                    CheckBox {
                        objectName: "brockLinkShareLibrary"
                        text: qsTr("Let other players browse my library")
                        checked: brockLinkPage.link ? brockLinkPage.link.shareLibrary : true
                        onToggled: if (brockLinkPage.link) brockLinkPage.link.shareLibrary = checked
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: qsTr("Linked players then list this library as a source and can fetch single tracks from it. Only tracks of your library are served, and only to paired players.")
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: UiTheme.textMuted
                        text: qsTr("A sent track loads from the same path if it exists here; otherwise the file is transferred over the network into the cache folder (kept for 7 days). It never loads on a deck that is playing.")
                    }

                    Label {
                        text: qsTr("Players on the network")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    Label {
                        visible: !brockLinkPage.link || brockLinkPage.link.peers.length === 0
                        color: UiTheme.textMuted
                        text: brockLinkPage.link && brockLinkPage.link.enabled ? qsTr("No other BROCKDJ player found yet.")
                                                                                 : qsTr("Turn on BROCKDJ Link to search.")
                    }
                    Repeater {
                        model: brockLinkPage.link ? brockLinkPage.link.peers : []
                        ClockStatus {
                            required property var modelData
                            text: "\u2022 " + modelData.name + " \u00b7 " + qsTr("players %1").arg(modelData.slots)
                                  + (modelData.master ? " \u00b7 MASTER" : "")
                        }
                    }
                }
            }

        }
        }
    }

    // While a list, slider or number is being edited with the encoder.
    Rectangle {
        objectName: "settingsEditHint"
        visible: settingsWindow.navEditing !== null
        anchors.right: parent.right; anchors.bottom: parent.bottom
        anchors.margins: UiTheme.space5
        width: hintText.implicitWidth + 2 * UiTheme.space5; height: UiTheme.px(34)
        radius: UiTheme.controlRadius
        color: UiTheme.popupSurface; border.width: 1; border.color: UiTheme.productAccent
        z: 50
        Text {
            id: hintText
            anchors.centerIn: parent
            text: qsTr("Turn to change  ·  push to confirm")
            color: UiTheme.textPrimary; font.pixelSize: UiTheme.fontBody
        }
    }
}
