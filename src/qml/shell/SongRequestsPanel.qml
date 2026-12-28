import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import DJSoftware

// The party wish list: switch the request page on, see the address guests open, and work through the wishes.
// Nothing here costs anything while the page is off or this popup is closed.
Popup {
    id: root
    objectName: "songRequestsPanel"
    readonly property var requests: typeof songRequests !== "undefined" ? songRequests : null
    parent: Overlay.overlay
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: UiTheme.space4
    width: Math.min(parent ? parent.width - UiTheme.space6 : 520, UiTheme.px(520))
    height: Math.min(parent ? parent.height - UiTheme.space6 * 2 : 600, UiTheme.px(620))
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    background: PopupFrame {}

    // Status numbers of SongRequestStore::Status.
    readonly property var statusDefs: [
        { value: 1, label: qsTr("In library"), tone: UiTheme.green },
        { value: 2, label: qsTr("Not in library"), tone: UiTheme.errorText },
        { value: 3, label: qsTr("Played"), tone: UiTheme.textSecondary }
    ]
    function statusLabel(status) {
        return status === "available" ? qsTr("In library") : status === "missing" ? qsTr("Not in library")
             : status === "played" ? qsTr("Played") : status === "dismissed" ? qsTr("Dismissed") : qsTr("New")
    }
    function statusColor(status) {
        return status === "available" ? UiTheme.green : status === "missing" ? UiTheme.errorText
             : status === "pending" ? UiTheme.textPrimary : UiTheme.textMuted
    }

    contentItem: ColumnLayout {
        spacing: UiTheme.space3

        RowLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: qsTr("Song requests")
                color: UiTheme.textPrimary
                font.pixelSize: UiTheme.fontBody + 3
                font.weight: Font.DemiBold
            }
            Button {
                objectName: "songRequestsClose"
                text: qsTr("Close")
                onClicked: root.close()
            }
        }

        // Switch and address
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: serverColumn.implicitHeight + UiTheme.space3 * 2
            color: UiTheme.surfaceInset
            radius: 6
            ColumnLayout {
                id: serverColumn
                anchors.fill: parent
                anchors.margins: UiTheme.space3
                spacing: UiTheme.space2

                RowLayout {
                    Layout.fillWidth: true
                    Switch {
                        id: enabledSwitch
                        objectName: "songRequestsEnabled"
                        text: qsTr("Accept requests")
                        checked: root.requests ? root.requests.enabled : false
                        onToggled: if (root.requests) root.requests.enabled = checked
                    }
                    Item { Layout.fillWidth: true }
                    Switch {
                        objectName: "songRequestsOpen"
                        text: qsTr("Open")
                        enabled: root.requests && root.requests.running
                        checked: root.requests ? root.requests.open : true
                        onToggled: if (root.requests) root.requests.open = checked
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: root.requests && root.requests.running
                    wrapMode: Text.WrapAnywhere
                    text: root.requests && root.requests.addresses.length > 0
                          ? qsTr("Guests open: %1").arg(root.requests.addresses.join("   "))
                          : qsTr("Running, but no network address found. Connect to Wi-Fi or LAN.")
                    color: UiTheme.textSecondary
                    font.pixelSize: UiTheme.fontBody
                    objectName: "songRequestsAddress"
                }
                Text {
                    Layout.fillWidth: true
                    visible: !!root.requests && root.requests.lastError !== ""
                    wrapMode: Text.WordWrap
                    text: qsTr("Could not start on port %1: %2. Ports below 1024 need special rights on Linux; try 8080.")
                              .arg(root.requests ? root.requests.port : 0).arg(root.requests ? root.requests.lastError : "")
                    color: UiTheme.errorText
                    font.pixelSize: UiTheme.fontBody
                    objectName: "songRequestsError"
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: UiTheme.space2
                    Text {
                        text: qsTr("Mode")
                        color: UiTheme.textSecondary
                        font.pixelSize: UiTheme.fontBody
                    }
                    Button {
                        objectName: "songRequestsModeAll"
                        text: qsTr("Collect everything")
                        checkable: true
                        checked: root.requests && root.requests.mode === 0
                        onClicked: if (root.requests) root.requests.mode = 0
                    }
                    Button {
                        objectName: "songRequestsModeLibrary"
                        text: qsTr("Library only")
                        checkable: true
                        checked: root.requests && root.requests.mode === 1
                        onClicked: if (root.requests) root.requests.mode = 1
                    }
                }
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: (root.requests && root.requests.mode === 1
                           ? qsTr("Guests are told at once whether you have the song and can only request songs you have.")
                           : qsTr("Every wish is kept; BrockDJ looks each one up in your library."))
                          + (root.requests && root.requests.librarySize > 0 ? "  " + qsTr("%1 songs searched.").arg(root.requests.librarySize) : "")
                    color: UiTheme.textMuted
                    font.pixelSize: UiTheme.fontBody - 1
                }
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: qsTr("Port")
                        color: UiTheme.textSecondary
                        font.pixelSize: UiTheme.fontBody
                    }
                    SpinBox {
                        objectName: "songRequestsPort"
                        from: 1; to: 65535
                        editable: true
                        value: root.requests ? root.requests.port : 8080
                        onValueModified: if (root.requests) root.requests.port = value
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Only on your own network. Audio always has priority.")
                        color: UiTheme.textMuted
                        font.pixelSize: UiTheme.fontBody - 1
                        elide: Text.ElideRight
                    }
                }
            }
        }

        Text {
            visible: list.count === 0
            Layout.fillWidth: true
            Layout.topMargin: UiTheme.space4
            horizontalAlignment: Text.AlignHCenter
            text: root.requests && root.requests.running ? qsTr("No requests yet.") : qsTr("Switch on \"Accept requests\" to let guests send wishes.")
            color: UiTheme.textMuted
            font.pixelSize: UiTheme.fontBody
            wrapMode: Text.WordWrap
        }

        ListView {
            id: list
            objectName: "songRequestsList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: count > 0
            clip: true
            spacing: UiTheme.space2
            model: root.requests ? root.requests.requests : null
            boundsBehavior: Flickable.StopAtBounds

            delegate: Rectangle {
                id: row
                required property int requestId
                required property string text
                required property string requester
                required property int votes
                required property string status
                required property string suggestion
                width: list.width
                implicitHeight: rowColumn.implicitHeight + UiTheme.space3 * 2
                color: UiTheme.surfaceInset
                radius: 6
                opacity: status === "played" || status === "dismissed" ? 0.55 : 1.0

                ColumnLayout {
                    id: rowColumn
                    anchors.fill: parent
                    anchors.margins: UiTheme.space3
                    spacing: UiTheme.space2
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            Layout.fillWidth: true
                            text: row.text
                            color: UiTheme.textPrimary
                            font.pixelSize: UiTheme.fontBody + 1
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                        }
                        Text {
                            visible: row.votes > 1
                            text: "\u00d7" + row.votes
                            color: UiTheme.green
                            font.pixelSize: UiTheme.fontBody + 1
                            font.weight: Font.DemiBold
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: row.suggestion !== ""
                        spacing: UiTheme.space2
                        Text {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: (row.status === "available" ? "\u2192 " : qsTr("Did you mean: ")) + row.suggestion
                            color: row.status === "available" ? UiTheme.green : UiTheme.textSecondary
                            font.pixelSize: UiTheme.fontBody
                        }
                        Button {
                            visible: row.status === "pending"
                            objectName: "songRequestsAcceptSuggestion"
                            text: qsTr("Yes, that one")
                            onClicked: root.requests.acceptSuggestion(row.requestId)
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: UiTheme.space2
                        Text {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: (row.requester !== "" ? row.requester + " \u00b7 " : "") + root.statusLabel(row.status)
                            color: root.statusColor(row.status)
                            font.pixelSize: UiTheme.fontBody
                        }
                        Repeater {
                            model: root.statusDefs
                            delegate: Button {
                                required property var modelData
                                text: modelData.label
                                onClicked: root.requests.requests.setStatus(row.requestId, modelData.value)
                            }
                        }
                        Button {
                            text: qsTr("Remove")
                            onClicked: root.requests.requests.remove(row.requestId)
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: root.requests ? qsTr("%1 waiting").arg(root.requests.pendingCount) : ""
                color: UiTheme.textSecondary
                font.pixelSize: UiTheme.fontBody
            }
            Button {
                objectName: "songRequestsClearFinished"
                text: qsTr("Clear finished")
                enabled: list.count > 0
                onClicked: root.requests.requests.clearFinished()
            }
        }
    }
}
