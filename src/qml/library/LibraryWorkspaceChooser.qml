import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Layouts
import DJSoftware

Controls.Popup {
    id: chooser
    objectName: "workspaceStartupChooser"
    signal workspaceSelected(string mode)
    width: Math.min(540, parent ? parent.width - 32 : 540)
    padding: 24
    modal: true
    focus: true
    closePolicy: Controls.Popup.NoAutoClose
    background: Rectangle {
        color: UiTheme.surfaceRaised
        border.color: UiTheme.borderStrong
    }

    contentItem: ColumnLayout {
        spacing: 12
        Text {
            text: qsTr("Arbeitsbereich wählen")
            color: UiTheme.textPrimary
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }
        Repeater {
            model: [
                { mode: "performance", title: qsTr("Performance Mode"), description: qsTr("Mixen mit Decks, Mixer und Performance-Pads.") },
                { mode: "library", title: qsTr("Library Mode"), description: qsTr("Sammlung, Playlists und USB-Sticks durchsuchen und Tracks abspielen.") }
            ]
            Controls.Button {
                required property var modelData
                objectName: "startupWorkspace_" + modelData.mode
                Layout.fillWidth: true
                text: modelData.title
                Accessible.description: modelData.description
                leftPadding: 14
                rightPadding: 14
                topPadding: 10
                bottomPadding: 10
                contentItem: Column {
                    spacing: 4
                    Text { text: modelData.title; color: UiTheme.textPrimary; font.pixelSize: 15; font.bold: true }
                    Text {
                        width: parent.width
                        text: modelData.description
                        color: UiTheme.textSecondary
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }
                background: Rectangle {
                    color: parent.hovered || parent.down ? UiTheme.surfaceRaised : UiTheme.surfaceInset
                    border.color: parent.visualFocus ? UiTheme.focus : UiTheme.borderSubtle
                }
                onClicked: chooser.workspaceSelected(modelData.mode)
            }
        }
    }
}
