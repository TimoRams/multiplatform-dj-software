import QtQuick

// Place it as a child of the item that covers the window (or any area). A press anywhere inside that item
// that is not on the text field being edited takes the focus away from that field, so its edit is saved and
// closed (editingFinished fires) just like clicking away from a menu. It only watches: the item that is
// pressed still gets its click. Presses inside popups never reach it, so popups keep their own rules.
TapHandler {
    id: root

    // Every press, in the coordinates of the item this handler sits on.
    signal pressedAt(real x, real y)

    acceptedButtons: Qt.AllButtons
    gesturePolicy: TapHandler.DragThreshold

    onPressedChanged: {
        if (!pressed)
            return
        const area = root.parent
        const window = area ? area.Window.window : null
        const point = root.point.position
        const focused = window ? window.activeFocusItem : null
        // Text fields (TextInput, TextEdit) have a selection; any other item keeps its focus.
        if (focused && focused !== window.contentItem && typeof focused.selectedText === "string") {
            const local = focused.mapFromItem(area, point.x, point.y)
            const inside = local.x >= 0 && local.y >= 0 && local.x <= focused.width && local.y <= focused.height
            if (!inside)
                focused.focus = false
        }
        root.pressedAt(point.x, point.y)
    }
}
