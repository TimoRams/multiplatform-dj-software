import QtQuick
import QtQuick.Layouts
import DJSoftware

// Compact player information for the library view: one cell per player (1, 2 or 4, plus linked
// players) with the deck letter, title, key, remaining time and BPM in a box that marks the tempo
// master, the waveform overview and the song parts below it. The height never changes.
Rectangle {
    id: bar
    required property var appWindow
    // Only the players that run on this computer (1, 2 or 4 by the deck mode). A computer
    // without audio shows the decks it controls instead.
    readonly property var entries: appWindow.beatStripModel.filter(function(e) {
        return !e.placeholder && (!!e.engine || appWindow.controllerOnlyActive)
    })
    readonly property int cellHeight: UiTheme.px(84)
    color: UiTheme.background
    implicitHeight: cellHeight + 2
    Layout.minimumHeight: implicitHeight
    Layout.preferredHeight: implicitHeight
    Layout.maximumHeight: implicitHeight

    function clock(seconds) {
        var s = Math.max(0, Math.round(seconds))
        var m = Math.floor(s / 60)
        var r = s % 60
        return m + ":" + (r < 10 ? "0" : "") + r
    }

    Rectangle {
        anchors.top: parent.top
        width: parent.width
        height: 1
        color: UiTheme.divider
    }

    Row {
        anchors.fill: parent
        anchors.topMargin: 1
        spacing: 2
        Repeater {
            model: bar.entries
            delegate: Item {
                id: cell
                required property var modelData
                readonly property var engine: modelData.engine
                readonly property var remote: modelData.remote
                readonly property bool local: !!engine
                readonly property bool hasTrack: local ? engine.hasTrack : (!!remote && remote.hasTrack)
                readonly property bool master: local ? engine.syncMaster === true : (!!remote && remote.isMaster === true)
                readonly property color tone: UiTheme.deckColor(modelData.name)
                readonly property real duration: local && hasTrack ? engine.trackDurationSec : 0
                readonly property real progress: local && hasTrack ? engine.progress : 0
                readonly property var parts: local && hasTrack ? (engine.currentSegments || []) : []
                width: Math.floor((bar.width - (bar.entries.length - 1) * 2) / Math.max(1, bar.entries.length))
                height: bar.cellHeight

                Rectangle {
                    id: infoBox
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: UiTheme.px(30)
                    color: UiTheme.displayBackground
                    border.width: cell.master ? 2 : 1
                    border.color: cell.master ? cell.tone : UiTheme.borderSubtle

                    Rectangle {
                        id: letterTab
                        width: infoBox.height
                        height: infoBox.height
                        color: cell.master ? cell.tone : UiTheme.displayBackground
                        Text {
                            anchors.centerIn: parent
                            text: cell.modelData.name
                            color: cell.master ? UiTheme.displayBackground : cell.tone
                            font.pixelSize: Math.round(parent.height * 0.6)
                            font.bold: true
                        }
                    }
                    RowLayout {
                        anchors.left: letterTab.right
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: 6
                        anchors.rightMargin: 6
                        spacing: 8
                        Text {
                            Layout.fillWidth: true
                            text: !cell.hasTrack ? qsTr("Empty")
                                : cell.local ? (cell.engine.trackTitle || cell.engine.trackFilePath.split("/").pop())
                                : cell.remote.title
                            color: cell.hasTrack ? UiTheme.textPrimary : UiTheme.textMuted
                            font.pixelSize: UiTheme.fontBody
                            font.bold: true
                            elide: Text.ElideRight
                        }
                        Text {
                            visible: cell.local && cell.hasTrack && !!cell.engine.trackKey
                            text: cell.local ? cell.engine.trackKey : ""
                            color: UiTheme.camelotColor(text)
                            font.pixelSize: UiTheme.fontBody
                            font.bold: true
                        }
                        Text {
                            visible: cell.local && cell.hasTrack
                            text: "−" + bar.clock(cell.duration * (1 - cell.progress))
                            color: UiTheme.textSecondary
                            font.pixelSize: UiTheme.fontBody
                            font.family: UiTheme.numericFontFamily
                        }
                        Text {
                            visible: cell.hasTrack
                            readonly property real bpm: cell.local ? cell.engine.currentBpm
                                : (cell.remote ? cell.remote.effectiveBpm : 0)
                            text: bpm > 0 ? bpm.toFixed(1) : ""
                            color: UiTheme.textPrimary
                            font.pixelSize: UiTheme.fontBody
                            font.bold: true
                        }
                    }
                }

                Item {
                    id: overview
                    anchors.top: infoBox.bottom
                    anchors.topMargin: 2
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: UiTheme.px(34)
                    clip: true
                    Rectangle { anchors.fill: parent; color: UiTheme.displayBackground }
                    OverviewWaveformItem {
                        anchors.fill: parent
                        visible: cell.local
                        engine: cell.local ? cell.engine : null
                        rectified: true
                        renderStyle: 0
                    }
                    Rectangle {
                        visible: cell.local && cell.hasTrack
                        width: 2
                        height: parent.height
                        x: Math.max(0, Math.min(parent.width - width, parent.width * cell.progress))
                        color: UiTheme.playhead
                    }
                }

                Item {
                    id: songParts
                    anchors.top: overview.bottom
                    anchors.topMargin: 2
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: UiTheme.px(12)
                    clip: true
                    Repeater {
                        model: cell.parts
                        delegate: Rectangle {
                            required property var modelData
                            readonly property real startSec: Number(modelData.startTime)
                            readonly property real endSec: Number(modelData.endTime)
                            x: cell.duration > 0 ? Math.round(startSec * songParts.width / cell.duration) : 0
                            width: cell.duration > 0
                                ? Math.max(0, Math.round(endSec * songParts.width / cell.duration) - x - 1) : 0
                            height: songParts.height
                            color: modelData.colorHex || UiTheme.knobTrack
                            opacity: cell.progress * cell.duration >= startSec && cell.progress * cell.duration < endSec ? 1 : 0.65
                            Text {
                                anchors.fill: parent
                                leftPadding: 2
                                text: parent.width < 24 ? String(modelData.label || "").charAt(0) : String(modelData.label || "")
                                color: "white"
                                font.pixelSize: 9
                                font.bold: true
                                elide: Text.ElideRight
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }
            }
        }
    }

    // The overviews' playheads follow the engines' progress signals; keep the clock text moving.
}
