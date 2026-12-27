import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as Controls
import DJSoftware

// Edits the library entry of one local track: title, artist, album, genre,
// comment, rating, color, energy, tags and notes. Everything is stored in the
// library database only; the audio file is never written.
ColumnLayout {
    id: editor

    required property var db
    required property string trackId
    property var track: ({})
    readonly property bool active: !!db && trackId.length > 0

    // Library data of this track, reloaded when it changes elsewhere.
    property var meta: ({})
    property var trackTags: []
    property var allTags: []
    property bool addingTag: false

    readonly property var colorChoices: ["", "#E84040", "#E87830", "#E8C030", "#40C040", "#4090E8", "#A040E8", "#E040A0"]
    readonly property int labelSize: UiTheme.fontMetadata

    spacing: UiTheme.space4

    // These functions run from change handlers, where `active` may not be updated yet.
    function hasTrack() { return !!db && trackId.length > 0 }
    function reload() {
        if (!hasTrack()) {
            meta = ({})
            trackTags = []
            return
        }
        meta = db.getTrackMeta(trackId) || ({})
        trackTags = db.getTagsForTrack(trackId) || []
    }
    function reloadAllTags() { allTags = hasTrack() ? (db.getAllTags() || []) : [] }
    function save(fields) { if (hasTrack()) db.updateTrackMetadata(trackId, fields) }

    onTrackIdChanged: { addingTag = false; reload(); reloadAllTags() }
    Component.onCompleted: { reload(); reloadAllTags() }

    Connections {
        target: editor.db
        enabled: editor.active
        function onTrackMetaChanged(id) { if (id === editor.trackId) editor.reload() }
        function onTagsChanged() { editor.reload(); editor.reloadAllTags() }
    }

    component FieldLabel: Text {
        color: UiTheme.textMuted
        font.family: UiTheme.uiFontFamily
        font.pixelSize: editor.labelSize
        font.weight: Font.DemiBold
        font.letterSpacing: 0.4
    }

    // One text field. It saves on Enter or when it loses focus and drops the edit on Escape.
    component EditField: ColumnLayout {
        id: row
        required property string fieldKey
        required property string caption
        property string value: ""
        property bool multiLine: false
        Layout.fillWidth: true
        spacing: UiTheme.space1
        FieldLabel { text: row.caption }
        TextInputField {
            id: input
            objectName: "trackEdit_" + row.fieldKey
            Layout.fillWidth: true
            density: "compact"
            text: row.value
            Accessible.name: row.caption
            // Show the start of a long value while the field is not being edited.
            onTextChanged: if (!activeFocus) cursorPosition = 0
            onActiveFocusChanged: if (!activeFocus) cursorPosition = 0
            onEditingFinished: {
                if (text.trim() !== row.value.trim()) {
                    const fields = {}
                    fields[row.fieldKey] = text
                    editor.save(fields)
                }
                text = Qt.binding(() => row.value)
            }
            Keys.onEscapePressed: {
                text = row.value
                focus = false
            }
        }
    }

    EditField { fieldKey: "title";   caption: qsTr("TITLE");   value: editor.meta.title   || editor.track.title   || "" }
    EditField { fieldKey: "artist";  caption: qsTr("ARTIST");  value: editor.meta.artist  || "" }
    EditField { fieldKey: "album";   caption: qsTr("ALBUM");   value: editor.meta.album   || "" }
    EditField { fieldKey: "genre";   caption: qsTr("GENRE");   value: editor.meta.genre   || "" }
    EditField { fieldKey: "comment"; caption: qsTr("COMMENT"); value: editor.meta.comment || "" }

    // ── Rating ──────────────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space1
        FieldLabel { text: qsTr("RATING") }
        Row {
            spacing: UiTheme.space1
            Repeater {
                model: 5
                Controls.AbstractButton {
                    required property int index
                    readonly property bool filled: index < (editor.meta.rating || 0)
                    objectName: "trackRatingStar" + (index + 1)
                    width: UiTheme.px(26)
                    height: UiTheme.px(26)
                    focusPolicy: Qt.StrongFocus
                    Accessible.name: qsTr("Rate %1").arg(index + 1)
                    // Pressing the current rating again clears it.
                    onClicked: editor.db.setTrackRating(editor.trackId, (editor.meta.rating || 0) === index + 1 ? 0 : index + 1)
                    background: Rectangle {
                        radius: UiTheme.compactRadius
                        color: parent.hovered ? UiTheme.controlHover : "transparent"
                        border.width: parent.visualFocus ? 1 : 0
                        border.color: UiTheme.focus
                    }
                    contentItem: Text {
                        text: "★"
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        color: parent.filled ? UiTheme.cue : UiTheme.borderStrong
                        font.pixelSize: UiTheme.px(18)
                    }
                }
            }
        }
    }

    // ── Color ───────────────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space1
        FieldLabel { text: qsTr("COLOR") }
        Flow {
            Layout.fillWidth: true
            spacing: UiTheme.space2
            Repeater {
                model: editor.colorChoices
                Controls.AbstractButton {
                    required property string modelData
                    readonly property bool current: (editor.meta.color || "").toUpperCase() === modelData
                    objectName: "trackColor" + (modelData ? modelData.slice(1) : "None")
                    width: UiTheme.px(20)
                    height: UiTheme.px(20)
                    focusPolicy: Qt.StrongFocus
                    Accessible.name: modelData ? qsTr("Color %1").arg(modelData) : qsTr("No color")
                    onClicked: editor.db.setTrackColor(editor.trackId, modelData)
                    background: Rectangle {
                        radius: width / 2
                        color: modelData || "transparent"
                        border.width: parent.current || parent.visualFocus ? 2 : 1
                        border.color: parent.current ? UiTheme.textPrimary
                            : parent.visualFocus ? UiTheme.focus : UiTheme.borderStrong
                        // "No color" is drawn as an empty ring with a slash.
                        Rectangle {
                            visible: !modelData
                            anchors.centerIn: parent
                            width: parent.width - 6
                            height: 1
                            rotation: -45
                            color: UiTheme.textMuted
                        }
                    }
                }
            }
        }
    }

    // ── Energy ──────────────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space1
        FieldLabel { text: qsTr("ENERGY") }
        RowLayout {
            Layout.fillWidth: true
            spacing: UiTheme.space1
            Repeater {
                model: 5
                Button {
                    required property int index
                    objectName: "trackEnergy" + (index + 1)
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    density: "compact"
                    touchTarget: false
                    variant: "segment"
                    labelSize: 11
                    text: String(index + 1)
                    emphasized: (editor.meta.energy || 0) === index + 1
                    Accessible.name: qsTr("Energy %1").arg(index + 1)
                    onClicked: editor.db.setTrackEnergy(editor.trackId, emphasized ? 0 : index + 1)
                }
            }
        }
    }

    // ── Tags ────────────────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space1
        FieldLabel { text: qsTr("TAGS") }
        Flow {
            Layout.fillWidth: true
            spacing: UiTheme.space2
            Repeater {
                model: editor.trackTags
                Rectangle {
                    id: chip
                    required property var modelData
                    objectName: "trackTagChip"
                    height: UiTheme.px(22)
                    width: chipRow.implicitWidth + UiTheme.space4 * 2
                    radius: UiTheme.compactRadius
                    color: UiTheme.surfaceRaised
                    border.width: 1
                    border.color: UiTheme.borderSubtle
                    Row {
                        id: chipRow
                        anchors.centerIn: parent
                        spacing: UiTheme.space2
                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: UiTheme.px(8)
                            height: width
                            radius: width / 2
                            color: chip.modelData.color || UiTheme.textMuted
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: chip.modelData.name
                            textFormat: Text.PlainText
                            color: UiTheme.textPrimary
                            font.family: UiTheme.uiFontFamily
                            font.pixelSize: editor.labelSize
                        }
                        Controls.AbstractButton {
                            anchors.verticalCenter: parent.verticalCenter
                            width: UiTheme.px(14)
                            height: UiTheme.px(14)
                            focusPolicy: Qt.StrongFocus
                            Accessible.name: qsTr("Remove tag %1").arg(chip.modelData.name)
                            onClicked: editor.db.removeTagFromTrack(editor.trackId, chip.modelData.id)
                            background: Item {}
                            contentItem: Text {
                                text: "×"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                color: parent.hovered ? UiTheme.textPrimary : UiTheme.textMuted
                                font.pixelSize: UiTheme.px(14)
                            }
                        }
                    }
                }
            }
            Button {
                id: addTagButton
                objectName: "trackAddTag"
                density: "compact"
                touchTarget: false
                variant: "ghost"
                labelSize: 11
                height: UiTheme.px(22)
                text: qsTr("+ Tag")
                onClicked: {
                    editor.reloadAllTags()
                    tagMenu.open()
                }

                UiMenu {
                    id: tagMenu
                    y: addTagButton.height
                    Instantiator {
                        model: editor.allTags.filter(tag => !editor.trackTags.some(own => own.id === tag.id))
                        delegate: MenuEntry {
                            required property var modelData
                            text: modelData.name
                            onTriggered: editor.db.addTagToTrack(editor.trackId, modelData.id)
                        }
                        onObjectAdded: (index, object) => tagMenu.insertItem(index, object)
                        onObjectRemoved: (index, object) => tagMenu.removeItem(object)
                    }
                    UiMenuSeparator {}
                    MenuEntry {
                        text: qsTr("New tag…")
                        onTriggered: {
                            editor.addingTag = true
                            newTagInput.forceActiveFocus()
                        }
                    }
                }
            }
        }
        TextInputField {
            id: newTagInput
            objectName: "trackNewTag"
            visible: editor.addingTag
            Layout.fillWidth: true
            density: "compact"
            placeholderText: qsTr("Tag name, then Enter")
            Accessible.name: qsTr("New tag name")
            onAccepted: {
                const name = text.trim()
                if (name.length > 0) {
                    const existing = editor.allTags.find(tag => tag.name.toLowerCase() === name.toLowerCase())
                    const id = existing ? existing.id : editor.db.createTag(name)
                    if (id)
                        editor.db.addTagToTrack(editor.trackId, id)
                }
                text = ""
                editor.addingTag = false
            }
            Keys.onEscapePressed: { text = ""; editor.addingTag = false }
        }
    }

    // ── Notes ───────────────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space1
        FieldLabel { text: qsTr("NOTES") }
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: UiTheme.px(72)
            color: UiTheme.surfaceInset
            radius: UiTheme.controlRadius
            border.width: 1
            border.color: notesInput.activeFocus ? UiTheme.focus : UiTheme.borderSubtle
            Controls.ScrollView {
                anchors.fill: parent
                anchors.margins: 1
                Controls.TextArea {
                    id: notesInput
                    objectName: "trackEdit_notes"
                    readonly property string stored: editor.meta.notes || ""
                    text: stored
                    wrapMode: TextEdit.Wrap
                    color: UiTheme.textPrimary
                    selectByMouse: true
                    placeholderText: qsTr("Private notes about this track")
                    placeholderTextColor: UiTheme.textMuted
                    font.family: UiTheme.uiFontFamily
                    font.pixelSize: UiTheme.fontBody
                    leftPadding: UiTheme.space4
                    rightPadding: UiTheme.space4
                    topPadding: UiTheme.space3
                    bottomPadding: UiTheme.space3
                    background: null
                    Accessible.name: qsTr("Notes")
                    onActiveFocusChanged: {
                        if (activeFocus)
                            return
                        if (text !== stored)
                            editor.db.setTrackNotes(editor.trackId, text)
                        text = Qt.binding(() => notesInput.stored)
                    }
                    Keys.onEscapePressed: { text = stored; focus = false }
                }
            }
        }
    }
}
