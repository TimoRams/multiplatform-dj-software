import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as Controls
import DJSoftware

// Edits the library entry of one local track: title, artist, album, genre,
// comment, rating, color, energy, tags and notes. Everything is stored in the
// library database only; the audio file is never written.
// Compact rows (caption left, value right). A text line is only changed after a double click, so a
// slip of the mouse or a key press never edits a track by accident.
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

    spacing: UiTheme.space2
    readonly property int captionWidth: UiTheme.px(60)
    readonly property int rowHeight: UiTheme.px(26)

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

    // One text line. Shown as plain text; a double click opens it for editing. Enter or leaving the line
    // saves, Escape drops the edit.
    component EditField: Item {
        id: row
        required property string fieldKey
        required property string caption
        property string value: ""
        property bool editing: false
        objectName: "trackRow_" + fieldKey
        Layout.fillWidth: true
        Layout.preferredHeight: editor.rowHeight
        implicitHeight: editor.rowHeight

        function beginEdit() {
            editing = true
            input.text = value
            input.forceActiveFocus()
            input.selectAll()
        }

        FieldLabel {
            id: rowCaption
            width: editor.captionWidth
            anchors.verticalCenter: parent.verticalCenter
            text: row.caption
        }
        Rectangle {
            id: rowBody
            anchors.left: rowCaption.right
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            radius: UiTheme.controlRadius
            color: hover.hovered && !row.editing ? UiTheme.surfaceRaised : "transparent"

            Text {
                id: shown
                objectName: "trackShown_" + row.fieldKey
                visible: !row.editing
                anchors.fill: parent
                anchors.leftMargin: UiTheme.space3
                anchors.rightMargin: UiTheme.space3
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                textFormat: Text.PlainText
                text: row.value !== "" ? row.value : "\u2014"
                color: row.value !== "" ? UiTheme.textPrimary : UiTheme.textMuted
                font.family: UiTheme.uiFontFamily
                font.pixelSize: UiTheme.fontBody
            }
            HoverHandler { id: hover }
            MouseArea {
                anchors.fill: parent
                enabled: !row.editing
                cursorShape: Qt.IBeamCursor
                onDoubleClicked: row.beginEdit()
                Controls.ToolTip.visible: containsMouse && row.value !== ""
                Controls.ToolTip.delay: 600
                Controls.ToolTip.text: row.value + "\n" + qsTr("Double-click to edit")
                hoverEnabled: true
                Accessible.role: Accessible.EditableText
                Accessible.name: row.caption + ": " + row.value
                Accessible.onPressAction: row.beginEdit()
            }
            TextInputField {
                id: input
                objectName: "trackEdit_" + row.fieldKey
                visible: row.editing
                anchors.fill: parent
                density: "compact"
                Accessible.name: row.caption
                onEditingFinished: {
                    if (!row.editing)
                        return
                    row.editing = false
                    if (text.trim() !== row.value.trim()) {
                        const fields = {}
                        fields[row.fieldKey] = text
                        editor.save(fields)
                    }
                }
                Keys.onEscapePressed: row.editing = false
            }
        }
    }

    EditField { fieldKey: "title";   caption: qsTr("TITLE");   value: editor.meta.title   || editor.track.title   || "" }
    EditField { fieldKey: "artist";  caption: qsTr("ARTIST");  value: editor.meta.artist  || "" }
    EditField { fieldKey: "album";   caption: qsTr("ALBUM");   value: editor.meta.album   || "" }
    EditField { fieldKey: "genre";   caption: qsTr("GENRE");   value: editor.meta.genre   || "" }
    EditField { fieldKey: "comment"; caption: qsTr("COMMENT"); value: editor.meta.comment || "" }

    // ── Rating ──────────────────────────────────────────────────────────────
    RowLayout {
        Layout.fillWidth: true
        spacing: 0
        FieldLabel { Layout.preferredWidth: editor.captionWidth; text: qsTr("RATING") }
        Row {
            spacing: 0
            Repeater {
                model: 5
                Controls.AbstractButton {
                    required property int index
                    readonly property bool filled: index < (editor.meta.rating || 0)
                    objectName: "trackRatingStar" + (index + 1)
                    width: UiTheme.px(22)
                    height: UiTheme.px(22)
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
                        text: "\u2605"
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        color: parent.filled ? UiTheme.cue : UiTheme.borderStrong
                        font.pixelSize: UiTheme.px(16)
                    }
                }
            }
        }
    }

    // ── Color ───────────────────────────────────────────────────────────────
    RowLayout {
        Layout.fillWidth: true
        spacing: 0
        FieldLabel { Layout.preferredWidth: editor.captionWidth; text: qsTr("COLOR") }
        Flow {
            Layout.fillWidth: true
            spacing: UiTheme.space2
            Repeater {
                model: editor.colorChoices
                Controls.AbstractButton {
                    required property string modelData
                    readonly property bool current: (editor.meta.color || "").toUpperCase() === modelData
                    objectName: "trackColor" + (modelData ? modelData.slice(1) : "None")
                    width: UiTheme.px(18)
                    height: UiTheme.px(18)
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
    RowLayout {
        Layout.fillWidth: true
        spacing: 0
        FieldLabel { Layout.preferredWidth: editor.captionWidth; text: qsTr("ENERGY") }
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
                    Layout.preferredHeight: UiTheme.px(22)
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
    RowLayout {
        Layout.fillWidth: true
        spacing: 0
        FieldLabel { Layout.preferredWidth: editor.captionWidth; Layout.alignment: Qt.AlignTop; Layout.topMargin: UiTheme.px(3); text: qsTr("TAGS") }
        ColumnLayout {
        Layout.fillWidth: true
        spacing: UiTheme.space1
        Flow {
            Layout.fillWidth: true
            spacing: UiTheme.space2
            Repeater {
                model: editor.trackTags
                Rectangle {
                    id: chip
                    required property var modelData
                    objectName: "trackTagChip"
                    height: UiTheme.px(20)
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
    }

    // ── Notes ───────────────────────────────────────────────────────────────
    // Two lines of plain text; a double click opens the note for editing. Leaving the note saves it,
    // Escape drops the edit.
    RowLayout {
        id: notesRow
        objectName: "trackRow_notes"
        Layout.fillWidth: true
        spacing: 0
        property bool editing: false
        readonly property string stored: editor.meta.notes || ""
        FieldLabel { Layout.preferredWidth: editor.captionWidth; Layout.alignment: Qt.AlignTop; Layout.topMargin: UiTheme.px(5); text: qsTr("NOTES") }
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: notesRow.editing ? UiTheme.px(84) : UiTheme.px(40)
            color: notesRow.editing ? UiTheme.surfaceInset : (notesHover.hovered ? UiTheme.surfaceRaised : "transparent")
            radius: UiTheme.controlRadius
            border.width: notesRow.editing ? 1 : 0
            border.color: notesInput.activeFocus ? UiTheme.focus : UiTheme.borderSubtle
            Text {
                objectName: "trackShown_notes"
                visible: !notesRow.editing
                anchors.fill: parent
                anchors.margins: UiTheme.space3
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                textFormat: Text.PlainText
                verticalAlignment: Text.AlignTop
                text: notesRow.stored !== "" ? notesRow.stored : qsTr("No notes")
                color: notesRow.stored !== "" ? UiTheme.textPrimary : UiTheme.textMuted
                font.family: UiTheme.uiFontFamily
                font.pixelSize: UiTheme.fontBody
            }
            HoverHandler { id: notesHover }
            MouseArea {
                anchors.fill: parent
                enabled: !notesRow.editing
                cursorShape: Qt.IBeamCursor
                onDoubleClicked: {
                    notesRow.editing = true
                    notesInput.text = notesRow.stored
                    notesInput.forceActiveFocus()
                    notesInput.selectAll()
                }
            }
            Controls.ScrollView {
                visible: notesRow.editing
                anchors.fill: parent
                anchors.margins: 1
                Controls.TextArea {
                    id: notesInput
                    objectName: "trackEdit_notes"
                    wrapMode: TextEdit.Wrap
                    color: UiTheme.textPrimary
                    selectByMouse: true
                    placeholderText: qsTr("Private notes about this track")
                    placeholderTextColor: UiTheme.textMuted
                    font.family: UiTheme.uiFontFamily
                    font.pixelSize: UiTheme.fontBody
                    leftPadding: UiTheme.space3
                    rightPadding: UiTheme.space3
                    topPadding: UiTheme.space2
                    bottomPadding: UiTheme.space2
                    background: null
                    Accessible.name: qsTr("Notes")
                    onActiveFocusChanged: {
                        if (activeFocus || !notesRow.editing)
                            return
                        notesRow.editing = false
                        if (text !== notesRow.stored)
                            editor.db.setTrackNotes(editor.trackId, text)
                    }
                    Keys.onEscapePressed: { notesRow.editing = false; focus = false }
                }
            }
        }
    }
}
