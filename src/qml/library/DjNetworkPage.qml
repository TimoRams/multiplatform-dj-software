import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as Controls
import DJSoftware

Controls.Popup {
    id: page
    objectName: "djNetworkPage"
    required property var deck
    parent: Controls.Overlay.overlay
    width: parent.width
    height: parent.height
    modal: true
    padding: 16
    closePolicy: Controls.Popup.CloseOnEscape
    background: Rectangle { color: UiTheme.background }
    DjNetwork {
        id: network
        playerDisplay: typeof settingsManager !== "undefined" && settingsManager
                       ? settingsManager.linkDisplay || ({}) : ({})
    }
    readonly property alias session: network
    readonly property var roster: visible ? network.devices : []
    readonly property bool connected: network.running
    readonly property bool exporting: network.libraryShared || !!network.shared
    property int span: 8
    property bool requestShareAfterDiscovery: false
    readonly property string activeIp: network.running ? network.localIp : (adapter.currentValue || "")
    readonly property string activeAdapter: adapter.model.find(item => item.ip === page.activeIp)?.name || page.activeIp
    onClosed: requestShareAfterDiscovery = false
    function dismissForQuit() {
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
            choices.unshift({name: qsTr("Automatisch · DJ-Netz finden"), ip: "auto", emulator: false})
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
        height: Math.min(page.height - 32, (page.confirmAction === "share" || page.confirmAction === "library") ? 320 : 240)
        modal: true
        title: page.confirmAction === "tap" ? qsTr("Lokales Emulator-Netz einrichten?")
             : page.confirmAction === "library" ? qsTr("Bibliothek im DJ-Netz freigeben?")
             : page.confirmAction === "share" ? qsTr("Track freigeben?")
             : page.confirmAction === "load" ? qsTr("Track am Player ersetzen?")
             : qsTr("Freigabe beenden?")
        standardButtons: Controls.Dialog.Ok | Controls.Dialog.Cancel
        contentItem: Controls.Label {
            id: confirmText
            elide: Text.ElideMiddle
            maximumLineCount: 8
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: page.confirmAction === "tap"
                ? qsTr("NetworkManager legt den dauerhaft gespeicherten TAP-Adapter brockdj0 für diesen Benutzer an (169.254.77.1/16). Startet beim Hochfahren ohne WLAN-Brücke oder Standardroute. Im Emulator danach Network → brockdj0 wählen.")
                : page.confirmAction === "library"
                ? qsTr("Deck-Monitor und Bibliotheksfreigabe auf %1 aktivieren? Jetzt und später erkannte Player können alle verfügbaren lokalen Tracks und Playlists unverschlüsselt lesen. Nur im vertrauenswürdigen DJ-Netz verwenden. Die Freigabe endet beim Trennen oder Beenden.").arg(page.activeAdapter)
                : page.confirmAction === "share"
                ? qsTr("Nur in einem vertrauenswürdigen, isolierten DJ-Netz verwenden. Das Gerät %1 kann diese Datei unverschlüsselt lesen. Die Freigabe bleibt beim Wechsel zu Prepare aktiv.").arg(page.target)
                    + "\n\n" + page.trackPath
                : page.confirmAction === "load" ? qsTr("Die Ladeanfrage ersetzt den aktuellen Track auf %1.").arg(page.target) + "\n" + network.shared
                : qsTr("Die Wiedergabe am Player kann abbrechen. Zuerst den Track am Gerät entladen.")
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
                    network.shareLibrary()
            } else if (page.confirmAction === "load")
                network.load(page.target)
            else if (page.confirmAction === "share") {
                if (page.deck && page.deck.trackFilePath === page.trackPath && !page.deck.readOnlyExternalTrack)
                    network.share(page.target, page.deck)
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
    contentItem: ColumnLayout {
        spacing: 12
        RowLayout {
            spacing: 12
            Detail { text: qsTr("DJ-Netzwerk"); font.pixelSize: 21; font.weight: Font.DemiBold; color: UiTheme.textPrimary }
            Detail { Layout.fillWidth: true; text: network.status || qsTr("Netzwerk aus") }
            Button { density: "compact"; variant: "ghost"; text: "−"; enabled: page.span < 32; Accessible.name: qsTr("Wellenform verkleinern"); onClicked: page.span *= 2 }
            Detail { text: page.span + " s" }
            Button { density: "compact"; variant: "ghost"; text: "+"; enabled: page.span > 2; Accessible.name: qsTr("Wellenform vergrößern"); onClicked: page.span /= 2 }
            Button { text: qsTr("Zurück zu Prepare"); onClicked: page.close() }
        }
        RowLayout {
            spacing: 8
            ComboBox {
                id: adapter
                Layout.fillWidth: true
                enabled: !network.running && !network.preparing
                model: []
                textRole: "name"
                valueRole: "ip"
                displayText: network.running && network.localIp ? page.activeAdapter : currentText
                Accessible.name: qsTr("Netzwerkschnittstelle")
            }
            ComboBox {
                id: mode
                enabled: !network.running && !network.preparing
                Layout.preferredWidth: 250
                currentIndex: 1
                model: [qsTr("Passiv · Nur empfangen"),qsTr("Deck-Monitor")]
            }
            Button {
                variant: network.running ? "secondary" : "primary"
                enabled: !network.preparing && (network.running || adapter.currentIndex >= 0)
                text: network.running ? qsTr("Trennen") : qsTr("Verbinden")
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
                text: qsTr("Adapter aktualisieren")
                onClicked: page.refreshAdapters()
            }
            Button {
                density: "compact"
                visible: Qt.platform.os === "linux" && !adapter.model.some(item => item.emulator)
                enabled: !network.preparing
                text: qsTr("Emulator einrichten…")
                onClicked: page.confirm("tap", "")
            }
            Detail {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: adapter.currentIndex >= 0 && adapter.model[adapter.currentIndex]?.emulator
                    ? qsTr("Emulator · Network → brockdj0 auswählen. NAT blockiert die Erkennung.")
                    : adapter.currentValue === "auto" ? qsTr("Erkennt das Netz am ersten Player-Signal. Für Freigaben ohne Player einen Adapter wählen.")
                    : qsTr("Für echte Player den LAN-Adapter im gemeinsamen DJ-Netz wählen. Kein virtuelles Netz erforderlich.")
            }
        }
        Detail {
            Layout.fillWidth: true
            color: UiTheme.textMuted
            visible: network.running
            text: network.diagnostics
        }
        Detail {
            Layout.fillWidth: true
            color: UiTheme.textMuted
            wrapMode: Text.Wrap
            text: !adapter.count ? qsTr("Kein aktiver IPv4-Netzwerkadapter gefunden.")
                : page.roster.some(d => d.model === "XDJ-AZ") ? qsTr("XDJ-AZ · PRO DJ LINK Mode deaktiviert die internen Decks 3 und 4. Der Monitor zeigt die im Netzwerk gemeldeten Decks.")
                : mode.currentIndex === 0 ? qsTr("PRO DJ LINK · Status und Beats, sofern empfangen. StageLinQ · Geräteerkennung.")
                : qsTr("Der Deck-Monitor empfängt Status und Waveforms über PRO DJ LINK. Die Bibliotheksfreigabe ist optional.")
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: UiTheme.borderSubtle }
        RowLayout {
            UiSwitch {
                objectName: "linkExportLibrary"
                text: qsTr("Bibliothek freigeben")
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
            Detail { text: network.shared ? qsTr("Freigabe") : qsTr("Prepare A"); font.weight: Font.DemiBold }
            Detail {
                Layout.fillWidth: true
                text: network.shared || (page.deck && page.deck.hasTrack ? page.deck.trackTitle : qsTr("Für den Export einen lokalen Track in Prepare laden."))
            }
            Button {
                visible: !!network.shared
                text: qsTr("Freigabe beenden")
                onClicked: page.confirm("unshare", "")
            }
        }
        ListView {
            Layout.fillHeight: true
            Layout.fillWidth: true
            clip: true
            spacing: 8
            model: page.roster.length
            Controls.ScrollBar.vertical: UiScrollBar {}
            Detail {
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                visible: !parent.count
                wrapMode: Text.Wrap
                text: network.running ? qsTr("Warte auf Geräte im gewählten Netzwerk …")
                    : qsTr("Verbinde Player und Laptop mit demselben DJ-Netzwerk.\nFür Waveforms den Monitor wählen, für Laptop-Tracks die Bibliothek freigeben.")
            }
            delegate: Rectangle {
                id: row
                required property int index
                readonly property var d: page.roster[index] || ({})
                readonly property bool showTimeline: !!d.hasDetail || d.gridBeats > 0
                function sampleWaveforms() {
                    if (d.hasDetail)
                        overviewPlot.sample(network, d.uid, 0)
                    if (showTimeline)
                        scrollingPlot.refresh()
                }
                Component.onCompleted: sampleWaveforms()
                onDChanged: if (overviewPlot && scrollingPlot) sampleWaveforms()
                width: ListView.view.width - 12
                height: details.implicitHeight + 24
                color: UiTheme.surface
                radius: UiTheme.controlRadius
                ColumnLayout {
                    id: details
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    spacing: 8
                    RowLayout {
                        spacing: 12
                        Detail {
                            text: row.d.linkPlayer ? qsTr("Deck %1").arg(row.d.number)
                                : row.d.number === 33 ? qsTr("Mixer") : row.d.number ? "#" + row.d.number : "Engine"
                            color: UiTheme.productAccent
                            font.pixelSize: 18
                            font.weight: Font.DemiBold
                        }
                        Detail {
                            Layout.fillWidth: true
                            text: [row.d.model,row.d.protocol,row.d.ip,row.d.software,row.d.version].filter(Boolean).join("  ·  ")
                        }
                        Detail { visible: !!row.d.stageStatus; text: row.d.stageStatus || "" }
                        Button {
                            visible: !!row.d.canStage
                            density: "compact"
                            text: row.d.listening ? qsTr("Status trennen") : qsTr("Deckstatus abrufen")
                            onClicked: network.stage(row.d.uid)
                        }
                        Detail { visible: !!row.d.master; text: "MASTER"; color: UiTheme.warning }
                        Detail { visible: !!row.d.sync; text: "SYNC" }
                        Detail { visible: !!row.d.onAir; text: "ON AIR"; color: UiTheme.play }
                        Detail { visible: !!row.d.player; text: row.d.playing ? "PLAY" : "STOP" }
                        Detail {
                            visible: !!row.d.bpm
                            text: Number(row.d.bpm || 0).toFixed(2) + " BPM"
                            font.pixelSize: 18
                            font.weight: Font.DemiBold
                        }
                    }
                    RowLayout {
                        visible: !!row.d.track
                        Detail {
                            Layout.fillWidth: true
                            text: [row.d.artist,row.d.title || (row.d.protocol === "StageLinQ" ? "–" : "Track #" + row.d.track),row.d.key].filter(Boolean).join("  ·  ")
                            font.pixelSize: 16
                            color: UiTheme.textPrimary
                            font.weight: Font.Medium
                        }
                        Detail {
                            text: (row.d.approx ? "≈ " : "") + (row.d.position === undefined ? "–:––" : page.time(row.d.position))
                                + " / " + (row.d.duration ? page.time(row.d.duration) : "–:––")
                        }
                    }
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        visible: !!row.d.hasDetail || !!row.d.wave
                        Image {
                            anchors.fill: parent
                            visible: !row.d.hasDetail
                            source: visible ? row.d.wave || "" : ""
                            cache: false
                            sourceClipRect: Qt.rect(0, 0, 400, 32)
                        }
                        LinkWaveform {
                            id: overviewPlot
                            anchors.fill: parent
                            overview: true
                            visible: !!row.d.hasDetail
                        }
                        Rectangle {
                            height: parent.height
                            width: 2
                            color: UiTheme.textPrimary
                            visible: row.d.position !== undefined && !!row.d.duration
                            x: visible ? Math.max(0, Math.min(1, row.d.position / row.d.duration)) * (parent.width-width) : 0
                        }
                    }
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: row.d.hasDetail ? 104 : 36
                        visible: row.showTimeline
                        LinkWaveform {
                            id: scrollingPlot
                            anchors.fill: parent
                            seconds: page.span
                            function refresh() { sample(network, row.d.uid || "", row.d.position || 0) }
                            onSecondsChanged: if (visible && row.d) refresh()
                        }
                        FrameAnimation {
                            // Jog positions also arrive while paused. sample() skips
                            // unchanged frames before requesting a repaint.
                            running: scrollingPlot.visible && page.visible && row.showTimeline
                            onTriggered: scrollingPlot.refresh()
                        }
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            height: parent.height
                            width: 2
                            color: UiTheme.textPrimary
                        }
                    }
                    RowLayout {
                        visible: !!row.d.canShare || (!!row.d.track && row.d.protocol !== "StageLinQ")
                        Detail {
                            Layout.fillWidth: true
                            text: [row.d.source ? qsTr("Quelle %1 · Slot %2").arg(row.d.source).arg(row.d.slot) : "",
                                   row.d.gridBeats > 0 ? qsTr("Beatgrid · %1 Beats").arg(row.d.gridBeats)
                                       : row.d.gridChecked ? qsTr("Kein Beatgrid verfügbar") : "",
                                   row.d.beat ? "Beat " + row.d.beat + (row.d.barBeat ? " / " + row.d.barBeat : "") : "",
                                   row.d.pitch !== undefined ? Number(row.d.pitch).toFixed(2)+" %" : "", row.d.detail].filter(Boolean).join("    ")
                            color: UiTheme.textMuted
                        }
                        Button {
                            visible: !!row.d.track && !!row.d.canShare
                            density: "compact"
                            text: qsTr("Neu abrufen")
                            onClicked: network.retry(row.d.uid)
                        }
                        Button {
                            visible: !!row.d.canShare && !network.shared && !network.libraryShared
                            enabled: !!page.deck && page.deck.hasTrack && !page.deck.readOnlyExternalTrack
                            density: "compact"
                            text: qsTr("Track freigeben…")
                            onClicked: page.confirm("share",row.d.uid)
                        }
                        Button {
                            visible: !!row.d.canLoad
                            text: qsTr("Auf Deck %1 laden…").arg(row.d.number || "")
                            density: "compact"
                            onClicked: page.confirm("load",row.d.uid)
                        }
                    }
                }
            }
        }
    }
}
