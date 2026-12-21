import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as Controls
import DJSoftware

Rectangle {
    id: strip
    required property var network
    required property var browser
    signal openRequested()
    implicitHeight: 76
    color: UiTheme.surface
    readonly property var players: visible ? network.devices.filter(p => p.linkPlayer)
                                                    .sort((a,b) => a.number - b.number) : []
    readonly property var master: players.find(p => p.master) || ({})
    readonly property string selection: browser && (browser.activeTab === "library" || browser.activeTab === "playlist")
                                        ? browser.activeTrackId || "" : ""
    property string target: ""
    property string track: ""
    property string replacing: ""
    function request(player, key) {
        if (!player.canLoadLibrary || !key)
            return
        if (!player.track) {
            network.loadLibrary(player.uid, key)
            return
        }
        target = player.uid
        track = key
        replacing = qsTr("Player %1 · %2").arg(player.number).arg(player.title || player.model)
        confirmation.open()
    }
    onVisibleChanged: if (!visible) confirmation.close()
    UiDialog {
        id: confirmation
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: 420
        height: 190
        modal: true
        title: qsTr("Replace the track on the CDJ?")
        standardButtons: Controls.Dialog.Ok | Controls.Dialog.Cancel
        contentItem: Controls.Label {
            text: strip.replacing
            textFormat: Text.PlainText
            color: UiTheme.textSecondary
            elide: Text.ElideRight
        }
        onAccepted: strip.network.loadLibrary(strip.target, strip.track)
    }
    component Caption: Text {
        font.family: UiTheme.uiFontFamily
        font.pixelSize: 12
        color: UiTheme.textSecondary
        textFormat: Text.PlainText
        elide: Text.ElideRight
    }
    Rectangle { width: parent.width; height: 1; color: UiTheme.borderSubtle }
    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 12
        ColumnLayout {
            Layout.preferredWidth: 198
            Layout.maximumWidth: 220
            spacing: 3
            Button {
                text: qsTr("DJ Network")
                variant: "outline"
                density: "compact"
                onClicked: strip.openRequested()
            }
            Caption {
                Layout.fillWidth: true
                text: strip.network.status
                Controls.ToolTip.visible: truncated && statusHover.hovered
                Controls.ToolTip.text: text
                HoverHandler { id: statusHover }
            }
        }
        ColumnLayout {
            spacing: 2
            Layout.preferredWidth: 100
            Layout.maximumWidth: 100
            Caption { text: strip.master.number ? "MASTER · " + strip.master.number : "MASTER BPM"; color: UiTheme.warning }
            Caption {
                text: strip.master.bpm > 0 ? Number(strip.master.bpm).toFixed(2) : "—"
                font.pixelSize: 22
                font.weight: Font.DemiBold
                color: UiTheme.textPrimary
            }
        }
        Caption {
            Layout.fillWidth: true
            visible: !strip.players.length
            text: qsTr("Waiting for player · open the BrockDJ library under SOURCE on the CDJ")
        }
        Repeater {
            model: strip.players.length
            delegate: Rectangle {
                id: tile
                required property int index
                readonly property var p: strip.players[index] || ({})
                readonly property bool compact: width < 236
                readonly property string bpm: p.bpm > 0 ? Number(p.bpm).toFixed(2) : ""
                readonly property string stateLabel: p.onAir ? "ON AIR" : p.playing ? "PLAY"
                    : p.loading ? qsTr("Loading …") : !p.mounted ? (compact ? "SOURCE" : qsTr("Open source"))
                    : !p.player ? qsTr("Waiting") : p.canLoadLibrary ? (compact ? qsTr("Ready") : qsTr("Drop a track"))
                    : qsTr("Pause")
                HoverHandler { id: tileHover }
                Controls.ToolTip.visible: tileHover.hovered && !drop.containsDrag
                Controls.ToolTip.delay: 450
                Controls.ToolTip.text: [p.model, p.artist, p.title, bpm, stateLabel].filter(Boolean).join(" · ")
                Layout.fillWidth: true
                Layout.preferredWidth: 240
                Layout.fillHeight: true
                radius: UiTheme.controlRadius
                color: drop.containsDrag ? UiTheme.controlHover : UiTheme.background
                border.width: drop.containsDrag ? 1 : 0
                border.color: UiTheme.productAccent
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: tile.compact ? 4 : 8
                    spacing: tile.compact ? 4 : 8
                    Caption {
                        text: tile.p.number || ""
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                        color: tile.p.master ? UiTheme.warning : UiTheme.productAccent
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: tile.compact ? 0 : 3
                        Caption {
                            Layout.fillWidth: true
                            color: UiTheme.textPrimary
                            font.weight: Font.Medium
                            text: tile.p.title || tile.p.model || ""
                        }
                        Caption {
                            Layout.fillWidth: true
                            text: tile.stateLabel + (!tile.compact && tile.bpm ? " · " + tile.bpm + " BPM" : "")
                            color: tile.p.playing || tile.p.onAir ? UiTheme.play : UiTheme.textMuted
                        }
                        Caption {
                            visible: tile.compact && !!tile.bpm
                            text: tile.bpm
                            font.pixelSize: 11
                        }
                    }
                    Button {
                        visible: strip.network.libraryShared
                        enabled: !!tile.p.canLoadLibrary && !!strip.selection
                        text: qsTr("Loading")
                        density: "compact"
                        Accessible.name: qsTr("Load selection on player %1").arg(tile.p.number || "")
                        onClicked: strip.request(tile.p, strip.selection)
                    }
                }
                DropArea {
                    id: drop
                    anchors.fill: parent
                    enabled: !!tile.p.canLoadLibrary && (strip.browser.activeTab === "library" || strip.browser.activeTab === "playlist")
                    keys: ["application/x-brockdj-track-id"]
                    onDropped: event => {
                        const key = event.getDataAsString("application/x-brockdj-track-id")
                        if (key) {
                            event.accept(Qt.CopyAction)
                            strip.request(tile.p, key)
                        }
                    }
                }
            }
        }
    }
}
