pragma Singleton
import QtQuick

// Which window ("screen") of the dual-screen mode is in charge. Controllers with a single
// select wheel drive the screen that was used last: the one that was clicked, that got the
// keyboard focus, or where the library was opened or a track was loaded.
QtObject {
    id: focus

    // The window item itself (or null before anything was used).
    property var activeWindow: null

    function claim(window) {
        if (window && focus.activeWindow !== window)
            focus.activeWindow = window
    }

    // A window that is closed gives the focus back to the other one.
    function release(window, fallback) {
        if (focus.activeWindow === window)
            focus.activeWindow = fallback || null
    }

    // True when `window` should react to controller input meant for "the" screen.
    function isActive(window, dualScreen) {
        return !dualScreen || focus.activeWindow === window
            || (focus.activeWindow === null && window.screenNumber === 1)
    }
}
