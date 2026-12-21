import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as Controls
import DJSoftware

Controls.Popup {
    id: page
    objectName: "djNetworkPage"
    required property var deck
    readonly property string editWarning: writeBack.checked
        ? qsTr("Write access enabled. Players on the shared network can change or delete hot cues and memory cues and move unlocked beatgrids. Changes are stored permanently.\n\n")
        : ""
    parent: Controls.Overlay.overlay
    width: parent.width
    height: parent.height
    modal: true
    padding: 10
    closePolicy: Controls.Popup.CloseOnEscape
    background: Rectangle { color: UiTheme.background }
    DjNetwork {
        id: network
        onPlayerEditStored: (trackId, grid) => {
            if (typeof libraryDb !== "undefined" && libraryDb)
                libraryDb.playerEditStored(trackId, grid)
        }
        playerDisplay: typeof settingsManager !== "undefined" && settingsManager
                       ? settingsManager.linkDisplay || ({}) : ({})
    }
    readonly property alias session: network
    readonly property var roster: visible ? network.devices : []
    readonly property bool connected: network.running
    readonly property bool exporting: network.libraryShared || !!network.shared
    onExportingChanged: {
        if (!exporting)
            writeBack.checked = false
    }
    property int span: 8
    property bool requestShareAfterDiscovery: false
    readonly property string activeIp: network.running ? network.localIp : (adapter.currentValue || "")
    readonly property string activeAdapter: adapter.model.find(item => item.ip === page.activeIp)?.name || page.activeIp
    onClosed: requestShareAfterDiscovery = false
    function dismissForQuit() {
        deckPopup.close()
        confirmation.close()
        page.close()
    }
    function openEmulatorSetup() {
        open()
        if (!network.running && !network.preparing && !adapter.model.some(item => item.emulator))
            page.confirm("tap", "")
    }
    function refreshAdapters() {
        if (network.running)
            return
        const old = adapter.currentValue
        const choices = network.adapters()
        if (choices.length)
            choices.unshift({name: qsTr("Automatic · find DJ network"), ip: "auto", emulator: false})
        adapter.model = choices
        const saved = choices.findIndex(item => item.ip === old)
        adapter.currentIndex = saved >= 0 ? saved : (choices.length ? 0 : -1)
    }
    onAboutToShow: refreshAdapters()
    Connections {
        target: network
        function onChanged() {
            if (page.requestShareAfterDiscovery && network.running && network.localIp) {
                page.requestShareAfterDiscovery = false
                if (page.visible)
                    page.confirm("library", network.localIp)
            }
            if (!network.preparing && !network.running && page.visible)
                page.refreshAdapters()
        }
    }
    property string target: ""
    property string confirmAction: ""
    property string trackPath: ""

    function preciseTime(seconds) {
        const ms = Math.round(seconds * 1000)
        return time(ms / 1000) + "." + String(ms % 1000).padStart(3, "0")
    }
    function sourceLabel(d) {
        if (!d.source) return ""
        const slots = {1:"CD", 2:"SD", 3:"USB", 4:"LINK Export", 6:"Streaming", 7:"USB 2", 9:"Beatport LINK", 14:"Beatport LINK"}
        return (slots[d.slot] || ("Slot " + d.slot)) + "  ·  #" + d.source
    }
    function transport(d) {
        if (d.emergency) return "EMERGENCY LOOP"
        if (d.playState === 2) return "LOAD"
        if (d.playState === 6) return "CUE"
        if (d.playState === 7) return "CUE PLAY"
        if (d.playState === 8) return "SCRATCH"
        if (d.playState === 9) return "SEARCH"
        if (d.playState === 17) return "END"
        if (d.playState === 5) return "PAUSE"
        return d.held && d.playing ? "HOLD" : d.reverse ? "REV" : d.playing ? "PLAY" : "STOP"
    }
    function time(s) {
        return Math.floor(s/60) + ":" + String(Math.floor(s%60)).padStart(2, "0")
    }
    function confirm(action, id) {
        confirmAction = action
        target = id
        trackPath = deck ? deck.trackFilePath : ""
        confirmation.open()
    }
    UiDialog {
        id: confirmation
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(480, page.width - 32)
        height: Math.min(page.height - 32, (page.confirmAction === "share" || page.confirmAction === "library") ? (writeBack.checked ? 428 : 320) : 240)
        modal: true
        title: page.confirmAction === "tap" ? qsTr("Set up local emulator network?")
             : page.confirmAction === "library" ? qsTr("Share library on the DJ network?")
             : page.confirmAction === "share" ? qsTr("Share track?")
             : page.confirmAction === "load" ? qsTr("Replace track on player?")
             : qsTr("Stop sharing?")
        standardButtons: Controls.Dialog.Ok | Controls.Dialog.Cancel
        contentItem: Controls.Label {
            id: confirmText
            elide: Text.ElideMiddle
            maximumLineCount: 15
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: page.confirmAction === "tap"
                ? qsTr("NetworkManager creates the persistent TAP adapter brockdj0 for this user (169.254.77.1/16). It starts at boot without a Wi-Fi bridge or default route. Then choose Network → brockdj0 in the emulator.")
                : page.confirmAction === "library"
                ? page.editWarning + qsTr("Enable deck monitor and library sharing on %1? Players detected now or later can read all available local tracks and playlists unencrypted. Use only on a trusted DJ network. Sharing ends on disconnect or quit.").arg(page.activeAdapter)
                : page.confirmAction === "share"
                ? page.editWarning + qsTr("Use only on a trusted, isolated DJ network. The device %1 can read this file unencrypted. Sharing stays active when switching to Prepare.").arg(page.target)
                    + "\n\n" + page.trackPath
                : page.confirmAction === "load" ? qsTr("The load request replaces the current track on %1.").arg(page.target) + "\n" + network.shared
                : qsTr("Playback on the player may stop. Unload the track on the device first.")
        }
        onAccepted: {
            if (page.confirmAction === "tap")
                network.setupEmulator()
            else if (page.confirmAction === "library") {
                // Stopping passive mode refreshes the adapter list.
                const approvedIp = page.target
                if (!approvedIp || approvedIp === "auto" || approvedIp !== page.activeIp)
                    return
                if (network.running && mode.currentIndex === 0)
                    network.stop()
                if (!network.running && !adapter.model.some(item => item.ip === approvedIp))
                    return
                mode.currentIndex = 1
                if (!network.running)
                    network.start(approvedIp, 1)
                if (network.running)
                    network.shareLibrary(writeBack.checked)
            } else if (page.confirmAction === "load")
                network.load(page.target)
            else if (page.confirmAction === "share") {
                if (page.deck && page.deck.trackFilePath === page.trackPath && !page.deck.readOnlyExternalTrack)
                    network.share(page.target, page.deck, writeBack.checked)
            } else if (page.confirmAction === "stop")
                network.stop()
            else
                network.unshare()
        }
    }

    component Detail: Text {
        color: UiTheme.textSecondary
        font.pixelSize: 13
        textFormat: Text.PlainText
        elide: Text.ElideRight
    }
    readonly property var players: roster.filter(d => d.linkPlayer || d.player)
        .sort((a,b) => a.number - b.number || String(a.ip).localeCompare(String(b.ip)))
    readonly property var others: roster.filter(d => !d.linkPlayer && !d.player)
    property string detailId: ""
    function deckInk(number) { return UiTheme.deckColor("ABCD"[(number-1)%4]) }
    function zoom(closer) { span = Math.max(2, Math.min(32, span * (closer ? 0.5 : 2))) }
    function loopText(d) {
        return "LOOP" + (d.loopBeats ? "  ·  " + d.loopBeats + " beats" : "")
            + (d.loopEnd > 0 ? (d.loopAligned ? "   " : "   ≈ ") + preciseTime(d.loopStart) + " – " + preciseTime(d.loopEnd) : "")
    }
    function rhythm(d) {
        return [d.pitch !== undefined ? Number(d.pitch).toFixed(2) + " %" : "",
                d.beat ? "Beat " + d.beat + (d.barBeat ? " / " + d.barBeat : "") : "",
                d.cueBeats > 0 ? qsTr("Cue in %1 beats").arg(d.cueBeats) : ""].filter(Boolean).join("   ")
    }

    component WallClock: Row {
        id: digits
        spacing: 4
        property string value: Qt.formatTime(new Date(), "HH:mm:ss")
        Accessible.role: Accessible.StaticText
        Accessible.name: value
        Timer {
            interval: 250
            running: page.visible
            repeat: true
            triggeredOnStart: true
            onTriggered: digits.value = Qt.formatTime(new Date(), "HH:mm:ss")
        }
        Repeater {
            model: 8
            delegate: Item {
                id: digit
                required property int index
                readonly property bool colon: index === 2 || index === 5
                readonly property int mask: colon ? 0 : [63,6,91,79,102,109,125,7,127,111][Number(digits.value[index])]
                width: colon ? 5 : 21
                height: 38
                Repeater {
                    model: digit.colon ? 2 : 7
                    delegate: Rectangle {
                        required property int index
                        readonly property bool horizontal: index === 0 || index === 3 || index === 6
                        x: digit.colon ? 0 : horizontal ? 3 : index < 3 ? 17 : 0
                        y: digit.colon ? 10 + index * 14 : [0,3,20,34,20,3,17][index]
                        width: !digit.colon && horizontal ? 15 : 4
                        height: digit.colon || horizontal ? 4 : 15
                        radius: 2
                        color: digit.colon || (digit.mask & (1 << index)) ? UiTheme.textPrimary : UiTheme.surfaceRaised
                    }
                }
            }
        }
    }

    UiDialog {
        id: deckPopup
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(page.width - 24, 590)
        height: 340
        modal: true
        readonly property var d: page.players.find(item => item.uid === page.detailId) || ({})
        title: qsTr("Deck %1 · %2").arg(d.number || "–").arg(d.model || "")
        standardButtons: Controls.Dialog.Close
        contentItem: ColumnLayout {
            spacing: 8
            Detail { Layout.fillWidth: true; text: [deckPopup.d.protocol,deckPopup.d.ip,deckPopup.d.firmware ? "FW " + deckPopup.d.firmware : ""].filter(Boolean).join("  ·  ") }
            Detail { Layout.fillWidth: true; text: [deckPopup.d.artist,deckPopup.d.title].filter(Boolean).join("  ·  "); color: UiTheme.textPrimary; font.pixelSize: 16 }
            Detail { Layout.fillWidth: true; text: [deckPopup.d.album,deckPopup.d.genre,page.sourceLabel(deckPopup.d)].filter(Boolean).join("  ·  ") }
            Detail {
                Layout.fillWidth: true
                text: [deckPopup.d.sourceBpm > 0 ? qsTr("Original %1 BPM").arg(Number(deckPopup.d.sourceBpm).toFixed(2)) : "",
                       deckPopup.d.gridBeats ? qsTr("Beatgrid · %1 Beats").arg(deckPopup.d.gridBeats) : deckPopup.d.gridChecked ? qsTr("No beatgrid available") : "",
                       deckPopup.d.cues?.length ? qsTr("%1 cue/loop markers").arg(deckPopup.d.cues.length) : ""].filter(Boolean).join("   ")
            }
            Detail { Layout.fillWidth: true; text: page.rhythm(deckPopup.d) }
            Detail { visible: !!deckPopup.d.looping; text: page.loopText(deckPopup.d); color: UiTheme.warning }
            Detail { Layout.fillWidth: true; text: deckPopup.d.detail || "" }
            RowLayout {
                Button {
                    visible: !!deckPopup.d.track && !!deckPopup.d.canShare
                    density: "compact"
                    text: qsTr("Fetch again")
                    onClicked: network.retry(deckPopup.d.uid)
                }
                Button {
                    visible: !!deckPopup.d.canShare && !network.shared && !network.libraryShared
                    enabled: !!page.deck && page.deck.hasTrack && !page.deck.readOnlyExternalTrack
                    density: "compact"
                    text: qsTr("Share track…")
                    onClicked: { deckPopup.close(); page.confirm("share", page.detailId) }
                }
                Button {
                    visible: !!deckPopup.d.canLoad
                    text: qsTr("Load to deck %1…").arg(deckPopup.d.number || "")
                    density: "compact"
                    onClicked: { deckPopup.close(); page.confirm("load", page.detailId) }
                }
            }
        }
    }
    contentItem: ColumnLayout {
        spacing: 5
        RowLayout {
            spacing: 12
            WallClock {}
            Detail { text: qsTr("DJ Network"); font.pixelSize: 21; font.weight: Font.DemiBold; color: UiTheme.textPrimary }
            Detail { Layout.fillWidth: true; text: network.status || qsTr("Network off") }
            Button {
                id: config
                visible: network.running
                checkable: true
                density: "compact"
                variant: "ghost"
                text: qsTr("Connection")
            }
            Button { density: "compact"; variant: "ghost"; text: "−"; enabled: page.span < 32; Accessible.name: qsTr("Zoom out waveform"); onClicked: page.zoom(false) }
            Detail { text: page.span + " s" }
            Button { density: "compact"; variant: "ghost"; text: "+"; enabled: page.span > 2; Accessible.name: qsTr("Zoom in waveform"); onClicked: page.zoom(true) }
            Button { text: qsTr("Back to Prepare"); onClicked: page.close() }
        }
        RowLayout {
            visible: !network.running || config.checked
            spacing: 8
            ComboBox {
                id: adapter
                Layout.fillWidth: true
                enabled: !network.running && !network.preparing
                model: []
                textRole: "name"
                valueRole: "ip"
                displayText: network.running && network.localIp ? page.activeAdapter : currentText
                Accessible.name: qsTr("Network interface")
            }
            ComboBox {
                id: mode
                enabled: !network.running && !network.preparing
                Layout.preferredWidth: 250
                currentIndex: 1
                model: [qsTr("Passive · receive only"),qsTr("Deck monitor")]
            }
            Button {
                variant: network.running ? "secondary" : "primary"
                enabled: !network.preparing && (network.running || adapter.currentIndex >= 0)
                text: network.running ? qsTr("Disconnect") : qsTr("Connect")
                onClicked: {
                    page.requestShareAfterDiscovery = false
                    if (!network.running)
                        network.start(adapter.currentValue, mode.currentIndex)
                    else if (network.shared || network.libraryShared)
                        page.confirm("stop", "")
                    else
                        network.stop()
                }
            }
        }
        RowLayout {
            visible: !network.running
            Button {
                density: "compact"
                enabled: !network.preparing
                text: qsTr("Refresh adapters")
                onClicked: page.refreshAdapters()
            }
            Button {
                density: "compact"
                visible: Qt.platform.os === "linux" && !adapter.model.some(item => item.emulator)
                enabled: !network.preparing
                text: qsTr("Set up emulator…")
                onClicked: page.confirm("tap", "")
            }
            Detail {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: adapter.currentIndex >= 0 && adapter.model[adapter.currentIndex]?.emulator
                    ? qsTr("Emulator · choose Network → brockdj0. NAT blocks discovery.")
                    : adapter.currentValue === "auto" ? qsTr("Detects the network from the first player signal. Choose an adapter to share without a player.")
                    : qsTr("For real players choose the LAN adapter on the shared DJ network. No virtual network required.")
            }
        }
        Detail {
            Layout.fillWidth: true
            color: UiTheme.textMuted
            visible: network.running && config.checked
            text: network.diagnostics
        }
        Detail {
            Layout.fillWidth: true
            color: UiTheme.textMuted
            wrapMode: Text.Wrap
            visible: !network.running || config.checked
            text: !adapter.count ? qsTr("No active IPv4 network adapter found.")
                : page.roster.some(d => d.model === "XDJ-AZ") ? qsTr("XDJ-AZ · PRO DJ LINK mode disables the internal decks 3 and 4. The monitor shows the decks reported on the network.")
                : mode.currentIndex === 0 ? qsTr("PRO DJ LINK · status and beats, when received. StageLinQ · device discovery.")
                : qsTr("The deck monitor receives status and waveforms via PRO DJ LINK. Library sharing is optional.")
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: UiTheme.borderSubtle }
        RowLayout {
            visible: !network.running || config.checked
            UiSwitch {
                objectName: "linkExportLibrary"
                text: qsTr("Share library")
                checked: network.libraryShared
                enabled: network.libraryShared || (!page.requestShareAfterDiscovery && !network.preparing && !network.shared && adapter.currentIndex >= 0)
                onToggled: {
                    checked = Qt.binding(() => network.libraryShared)
                    if (network.libraryShared) {
                        page.confirm("unshare", "")
                    } else if (adapter.currentValue === "auto" && !network.localIp) {
                        if (!network.running) {
                            mode.currentIndex = 1
                            network.start("auto", 1)
                        }
                        page.requestShareAfterDiscovery = network.running
                    } else {
                        page.confirm("library", page.activeIp)
                    }
                }
            }
            UiSwitch {
                id: writeBack
                objectName: "linkExportWriteBack"
                text: qsTr("Write cues & grid back")
                checked: false
                enabled: !page.exporting && !network.preparing && !page.requestShareAfterDiscovery
            }
            Detail { text: network.shared ? qsTr("Sharing") : qsTr("Prepare A"); font.weight: Font.DemiBold }
            Detail {
                Layout.fillWidth: true
                text: network.shared || (page.deck && page.deck.hasTrack ? page.deck.trackTitle : qsTr("Load a local track in Prepare to export."))
            }
            Button {
                visible: !!network.shared
                text: qsTr("Stop sharing")
                onClicked: page.confirm("unshare", "")
            }
        }
        ListView {
            id: tracks
            Layout.fillHeight: true
            Layout.fillWidth: true
            Layout.minimumHeight: 80
            clip: true
            spacing: 4
            model: page.players.length
            // Only collapse secondary information when four lanes need the space.
            readonly property bool compact: height < 4 * 120 + 3 * spacing
            Controls.ScrollBar.vertical: UiScrollBar {}
            Detail {
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                visible: !tracks.count
                wrapMode: Text.Wrap
                text: network.running ? qsTr("Waiting for players on the selected network …")
                    : qsTr("Connect players and laptop to the same DJ network.\nChoose deck monitor for waveforms.")
            }
            delegate: Rectangle {
                id: lane
                required property int index
                readonly property var d: page.players[index] || ({})
                readonly property color accent: page.deckInk(d.number)
                width: tracks.width - (tracks.contentHeight > tracks.height ? 10 : 0)
                height: Math.ceil(info.implicitHeight) + 8
                color: UiTheme.surface
                Rectangle { width: 3; height: parent.height; color: lane.accent }
                ColumnLayout {
                    id: info
                    anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
                    width: Math.min(350, Math.max(230, lane.width * 0.255))
                    spacing: 3
                    RowLayout {
                        spacing: 8
                        Detail { text: "D" + (lane.d.number || "–"); color: lane.accent; font.pixelSize: 18; font.bold: true }
                        Detail {
                            text: lane.d.bpm ? Number(lane.d.bpm).toFixed(2) : "–"
                            font.pixelSize: 18
                            font.weight: Font.DemiBold
                            color: UiTheme.textPrimary
                        }
                        Detail { text: lane.d.key || ""; color: lane.d.key ? UiTheme.camelotColor(lane.d.key) : lane.accent }
                        Detail {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignRight
                            text: [lane.d.master ? "MASTER" : "", lane.d.onAir ? "ON AIR" : ""].filter(Boolean).join("  ")
                            color: lane.d.onAir ? UiTheme.play : UiTheme.warning
                            font.weight: Font.DemiBold
                            font.pixelSize: 11
                        }
                        Button {
                            density: "compact"
                            variant: "ghost"
                            text: "•••"
                            Accessible.name: qsTr("Deck %1 · details and actions").arg(lane.d.number)
                            onClicked: {
                                page.detailId = lane.d.uid
                                deckPopup.open()
                            }
                        }
                    }
                    Detail {
                        Layout.fillWidth: true
                        text: lane.d.title || (lane.d.track ? "Track #" + lane.d.track : lane.d.model || "")
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: UiTheme.textPrimary
                    }
                    Detail {
                        Layout.fillWidth: true
                        text: [lane.d.artist, page.sourceLabel(lane.d)].filter(Boolean).join("  ·  ")
                        font.pixelSize: 12
                        Layout.minimumHeight: 15
                        color: UiTheme.textMuted
                    }
                    RowLayout {
                        spacing: 6
                        Detail {
                            text: page.transport(lane.d)
                            color: lane.d.emergency || lane.d.unsafeEject ? UiTheme.error : lane.d.playing ? UiTheme.play : UiTheme.textSecondary
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                        }
                        Detail {
                            Layout.fillWidth: true
                            text: [lane.d.slipping ? "SLIP" : "", lane.d.sync ? lane.d.bpmSync ? "BPM SYNC" : "SYNC" : "",
                                   lane.d.unsafeEject ? qsTr("Media removed") : lane.d.jogMode].filter(Boolean).join("  ")
                            font.pixelSize: 11
                        }
                        Detail {
                            text: lane.d.position === undefined ? "–:––" : (lane.d.approx ? "≈ " : "") + page.time(lane.d.position)
                                + (lane.d.duration ? "  −" + page.time(Math.max(0, lane.d.duration - lane.d.position)) : "")
                            font.pixelSize: 12
                        }
                    }
                    Detail {
                        Layout.fillWidth: true
                        visible: !tracks.compact
                        Layout.minimumHeight: 15
                        text: page.rhythm(lane.d)
                        font.pixelSize: 12
                        color: UiTheme.textMuted
                    }
                }
                Item {
                    anchors { left: info.right; leftMargin: 12; verticalCenter: info.verticalCenter; right: parent.right }
                    height: info.height
                    clip: true
                    LinkWaveform {
                        id: plot
                        anchors.fill: parent
                        seconds: page.span
                        FrameAnimation {
                            running: page.visible && plot.visible && !!lane.d.uid && (!!lane.d.hasDetail || !!lane.d.gridBeats || !!lane.d.loopEnd || !!lane.d.cues)
                            onTriggered: plot.sample(network, lane.d.uid, lane.d.position || 0)
                        }
                        visible: !!lane.d.uid && (!!lane.d.hasDetail || !!lane.d.gridBeats || !!lane.d.loopEnd || !!lane.d.cues?.length)
                    }
                    Rectangle { anchors.horizontalCenter: parent.horizontalCenter; width: 2; height: parent.height; color: UiTheme.textPrimary; visible: plot.visible }
                    Detail {
                        anchors.centerIn: parent
                        visible: !plot.visible
                        text: lane.d.detail || (lane.d.track ? qsTr("No detail waveform") : qsTr("No track loaded"))
                        color: UiTheme.textMuted
                    }
                    WheelHandler {
                        acceptedModifiers: Qt.ControlModifier
                        onWheel: event => page.zoom(event.angleDelta.y > 0)
                    }
                }
            }
        }
        ListView {
            id: devices
            visible: count > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 100)
            model: page.others.length
            clip: true
            spacing: 4
            Controls.ScrollBar.vertical: UiScrollBar {}
            delegate: Rectangle {
                id: unit
                required property int index
                readonly property var d: page.others[index] || ({})
                width: devices.width - 8
                height: controls.implicitHeight + 10
                color: UiTheme.surface
                ColumnLayout {
                    id: controls
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: 10 }
                    spacing: 4
                    RowLayout {
                        spacing: 8
                        Detail { text: unit.d.model || ""; font.weight: Font.DemiBold; color: UiTheme.textPrimary }
                        Detail { text: [unit.d.ip,unit.d.software,unit.d.version,unit.d.stageStatus].filter(Boolean).join(" · "); Layout.fillWidth: true; color: UiTheme.textMuted }
                        Detail { visible: !!unit.d.master; text: "MASTER"; color: UiTheme.warning }
                        Detail { visible: !!unit.d.sync; text: "SYNC" }
                        Detail { visible: !!unit.d.channels; text: "ON AIR"; font.pixelSize: 11 }
                        Repeater {
                            model: unit.d.channels || []
                            delegate: Rectangle {
                                required property int index
                                required property bool modelData
                                implicitWidth: 32
                                implicitHeight: 20
                                radius: 4
                                color: modelData ? UiTheme.play : UiTheme.surfaceRaised
                                Detail { anchors.centerIn: parent; text: parent.index + 1; color: parent.modelData ? UiTheme.background : UiTheme.textSecondary }
                            }
                        }
                        Detail { text: unit.d.faderCommand || ""; color: UiTheme.productAccent }
                        Detail { visible: unit.d.handoff > 0 && unit.d.handoff < 255; text: "MASTER → " + unit.d.handoff }
                        Repeater {
                            model: unit.d.barBeat > 0 && unit.d.barBeat <= 4 ? 4 : 0
                            delegate: Rectangle {
                                required property int index
                                implicitWidth: 12
                                implicitHeight: 5
                                radius: 2
                                color: unit.d.barBeat === index + 1 ? UiTheme.productAccent : UiTheme.textMuted
                            }
                        }
                        Detail { visible: !!unit.d.bpm || !!unit.d.mixer; text: "LINK  " + (unit.d.bpm ? Number(unit.d.bpm).toFixed(2) : "–") + " BPM"; font.weight: Font.DemiBold }
                        Button {
                            visible: !!unit.d.canStage
                            density: "compact"
                            text: unit.d.listening ? qsTr("Stop status") : qsTr("Fetch deck status")
                            onClicked: network.stage(unit.d.uid)
                        }
                    }
                    RowLayout {
                        visible: !!unit.d.mix
                        Repeater {
                            model: unit.d.mix?.strips || []
                            delegate: RowLayout {
                                required property int index
                                required property var modelData
                                Detail { text: "CH " + (index + 1); color: modelData.cue ? UiTheme.warning : UiTheme.textSecondary }
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 5
                                    color: UiTheme.surfaceRaised
                                    Rectangle { width: parent.width * modelData.fader / 255; height: parent.height; color: UiTheme.deckB }
                                }
                            }
                        }
                        Detail {
                            text: unit.d.mix ? "XF " + unit.d.mix.cross + "   MASTER " + unit.d.mix.master
                                + "   FX " + (unit.d.mix.fxOn ? "ON" : "OFF") + "  " + Math.round(100 * unit.d.mix.depth / 255) + "%  "
                                + [unit.d.mix.low ? "LO" : "", unit.d.mix.mid ? "MID" : "", unit.d.mix.high ? "HI" : ""].filter(Boolean).join(" ") : ""
                        }
                    }
                }
            }
        }
        RowLayout {
            visible: page.players.length > 0
            spacing: 6
            Repeater {
                model: page.players.length
                delegate: Rectangle {
                    id: mini
                    required property int index
                    readonly property var d: page.players[index] || ({})
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    implicitHeight: 88
                    color: UiTheme.surface
                    clip: true
                    RowLayout {
                        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 6 }
                        Detail { text: "D" + (mini.d.number || "–"); color: page.deckInk(mini.d.number); font.bold: true }
                        Detail { Layout.fillWidth: true; text: mini.d.title || mini.d.model || ""; font.weight: Font.Medium }
                        Detail { text: mini.d.duration ? page.time(mini.d.duration) : ""; font.pixelSize: 12 }
                    }
                    Item {
                        anchors { left: parent.left; right: parent.right; top: parent.top; topMargin: 27; bottom: parent.bottom; bottomMargin: 19 }
                        Image {
                            anchors.fill: parent
                            visible: !mini.d.hasDetail
                            source: visible ? mini.d.wave || "" : ""
                            cache: false
                            sourceClipRect: Qt.rect(0,0,400,32)
                        }
                        LinkWaveform {
                            id: overviewPlot
                            anchors.fill: parent
                            overview: true
                            visible: !!mini.d.uid && (!!mini.d.hasDetail || !!mini.d.loopEnd || !!mini.d.cues?.length)
                        }
                        Rectangle {
                            height: parent.height
                            width: 2
                            color: UiTheme.textPrimary
                            visible: mini.d.position !== undefined && !!mini.d.duration
                            x: visible ? Math.max(0, Math.min(1, mini.d.position / (mini.d.waveSeconds || mini.d.duration))) * (parent.width-width) : 0
                        }
                    }
                    function refresh() { if (overviewPlot && d.uid) overviewPlot.sample(network, d.uid, 0) }
                    Component.onCompleted: refresh()
                    onDChanged: refresh()
                    Detail {
                        anchors { bottom: parent.bottom; bottomMargin: 2; left: parent.left; leftMargin: 6; right: parent.right }
                        text: mini.d.looping ? page.loopText(mini.d) : page.rhythm(mini.d)
                        font.pixelSize: 11
                        color: mini.d.looping ? UiTheme.warning : UiTheme.textMuted
                    }
                }
            }
        }
    }
}
