pragma Singleton
import QtQuick

QtObject {
    readonly property string uiFontFamily: "Inter"
    readonly property string numericFontFamily: "Inter"
    readonly property bool numericPreferTypoMetrics: true
    readonly property real scale: (typeof uiScaleController !== "undefined" && uiScaleController)
                                  ? uiScaleController.scale : 1.0

    function px(value) { return Math.round(value * scale) }

    // Camelot wheel colour of a key such as "8B" or "12A". Hours are spread
    // around the hue circle, B (major) is lighter than A (minor). Returns a
    // neutral grey when the text is not a Camelot key.
    function camelotColor(key) {
        const m = String(key || "").trim().match(/^(1[0-2]|[1-9])\s*([ABab])$/)
        if (!m)
            return textMuted
        const hue = (((parseInt(m[1], 10) + 8) % 12) / 12)
        return m[2].toUpperCase() === "B" ? Qt.hsla(hue, 0.62, 0.64, 1.0) : Qt.hsla(hue, 0.55, 0.58, 1.0)
    }

    // Layout uses logical pixels; DPR is reserved for raster alignment.
    readonly property int touchTarget: Math.max(44, px(44))
    // Rectangular UI surfaces stay square at every UI scale.
    readonly property int radiusSmall: 0
    readonly property int space7: px(24)
    readonly property int motionFast: 120
    readonly property int motionPanel: 180
    readonly property int controlRadius: px(6)
    readonly property int compactRadius: px(4)
    readonly property int popupRadius: px(8)
    readonly property int dialogRadius: px(10)
    readonly property int menuInset: px(4)
    readonly property int menuRowHeight: px(28)
    readonly property int controlPadding: px(12)
    readonly property int controlIcon: px(16)
    readonly property int focusHaloWidth: px(2)
    readonly property color focusHalo: Qt.rgba(focus.r, focus.g, focus.b, 0.30)
    readonly property color popupSurface: "#1c1c20"
    readonly property color dangerFill: "#70292e"

    function fieldHeight(density) {
        return px(density === "compact" ? 28 : density === "large" ? 40 : 34)
    }

    readonly property int iconSmall: px(14)
    readonly property int iconNormal: px(18)
    readonly property int fontMetadata: px(11)
    readonly property int fontHeading: px(18)
    readonly property int desktopCompactWidth: 1100
    readonly property int desktopCompactHeight: 700
    readonly property int desktopWideWidth: 1600
    readonly property color background: "#09090b"
    readonly property color controlPressed: "#37373e"
    readonly property color controlDisabled: "#171719"
    readonly property color controlSelected: "#232732"
    readonly property color productAccent: "#dfbd86"
    readonly property color navigationSurface: "#141416"
    readonly property color controlHover: "#29292e"
    readonly property color focus: "#b9d1ff"

    function layoutProfile(width, height, userScale) {
        var factor = isFinite(userScale) && userScale > 0 ? userScale : 1
        var w = Math.max(0, width) / factor
        var h = Math.max(0, height) / factor
        if (w < desktopCompactWidth || h < desktopCompactHeight) return "compact"
        return w >= desktopWideWidth ? "wide" : "standard"
    }

    function fontSize(reference, viewportHeight, userScale) {
        var factor = isFinite(userScale) && userScale > 0 ? userScale : 1
        // Labels have a readability floor; extra space goes to content.
        return Math.max(reference <= 12 ? 11 : 12,
                        reference * Math.max(0.92, Math.min(1.12, viewportHeight / 800))) * factor
    }

    function applyNumericFontMetrics(textItem) {
        // Optional font features retain compatibility with Qt 6.4.
        if ("features" in textItem.font)
            textItem.font.features = { "tnum": 1 }
        // This optional font property was introduced in Qt 6.8.
        if ("preferTypoLineMetrics" in textItem.font)
            textItem.font.preferTypoLineMetrics = Qt.binding(function() {
                return UiTheme.numericPreferTypoMetrics
            })
    }

    readonly property int space1: px(2)
    readonly property int space2: px(4)
    readonly property int space3: px(6)
    readonly property int space4: px(8)
    readonly property int space5: px(12)
    readonly property int space6: px(16)

    readonly property int fontMicro: px(9)
    readonly property int fontLabel: px(10)
    readonly property int fontBody: px(12)
    readonly property int fontValue: px(14)
    readonly property int fontDeckTitle: px(15)
    readonly property int fontBpm: px(21)
    readonly property int fontTime: px(17)

    readonly property int controlHeightSmall: px(22)
    readonly property int controlHeightNormal: px(30)
    readonly property int toolbarContentHeight: Math.max(44, px(48))
    readonly property int sourceTileSide: Math.max(toolbarContentHeight, px(56))
    readonly property int toolbarHeight: sourceTileSide
    readonly property int toolbarControlHeight: px(34)
    readonly property int toolbarSeparatorHeight: px(22)
    readonly property int toolbarPullExtra: px(144)
    readonly property int deckHeaderHeight: px(42)
    readonly property int transportStripHeight: px(62)
    readonly property int waveformMinimumHeight: px(120)
    readonly property int mixerMinimumWidth: px(260)
    readonly property int mixerPreferredWidth: px(308)
    readonly property int dividerWidth: Math.max(1, px(1))
    readonly property int libraryRowHeightCompact: px(24)
    readonly property int libraryRowHeightNormal: px(30)
    readonly property int performancePadSize: px(34)

    // Prepare workspace tokens (additive; other workspaces do not use them).
    // Large parts (panels, cards, deck blocks) are square and meet at 1 px lines; only controls are rounded.
    readonly property int cardRadius: 0
    readonly property int rowHeight: px(32)
    readonly property int toolbarRowHeight: px(32)
    readonly property int controlHeightPrepare: px(32)
    readonly property color textSubtle: "#8b8b94"
    readonly property color hairline: "#222226"
    readonly property color selectionSurface: "#1f1f23"
    readonly property color hoverSurface: "#18181b"

    // Canonical design-token names. Existing aliases below remain during the
    // component migration; new UI code uses these semantic names.
    readonly property color surface:           "#151517"
    readonly property color surfaceRaised:     "#202023"
    readonly property color surfaceInset:      "#101012"
    readonly property color displayBackground: "#0b0b0e"
    readonly property color inspectorSurface:   "#101012"
    readonly property color inspectorInset:     "#151517"

    readonly property color borderSubtle:      "#2b2b30"
    readonly property color borderStrong:      "#48484f"
    readonly property color warning:           "#e6a019"
    readonly property color errorText: "#ff9390"
    readonly property color error:             "#e03535"
    readonly property color play:              "#43d17b"
    readonly property color cue:               "#f2b134"
    readonly property color browserSelectionAccent: "#f0bf63"
    readonly property color browserSelectionSurface: "#393023"
    readonly property color sync:              "#56a8ff"

    // Opaque working surfaces keep contrast independent of moving content.
    readonly property color panel:         surface
    readonly property color panelDeep:     surfaceInset
    readonly property color panelInset:    "#19191c"
    readonly property color panelRaised:   surfaceRaised

    // Legacy aliases — keep call sites working with the flat palette
    readonly property color bgDeep:        panelDeep
    readonly property color bg0:           panelDeep
    readonly property color bg1:           panel
    readonly property color bg2:           panelRaised
    readonly property color bg3:           panelRaised
    readonly property color bg4:           "#303037"
    readonly property color bg5:           "#37373e"
    readonly property color bgDisplay:     displayBackground

    // ── Separators (soft grey, never pitch-black) ─────────────────────────
    readonly property color separator:       "#34343b"
    readonly property color separatorSubtle: borderSubtle
    readonly property color divider:         separatorSubtle
    readonly property color dividerStrong:   separator

    // Legacy bezel tokens → flat separators (highlights/shadows disabled)
    readonly property color bezelOuter:      separatorSubtle
    readonly property color bezelInner:      separatorSubtle
    readonly property color bezelHighlight:  separatorSubtle
    readonly property color bezelShadow:     separatorSubtle

    // ── Controls ──────────────────────────────────────────────────────────
    readonly property color border:        "#38383f"
    readonly property color borderHover:   "#55555f"
    readonly property color borderActive:  "#839dca"

    // ── Text ──────────────────────────────────────────────────────────────
    readonly property color textPrimary:   "#fafaf9"
    readonly property color textSecondary: "#d4d4d8"
    readonly property color textLabel:     "#ababb4"
    readonly property color textDim:       "#bcbcc4"
    readonly property color textMuted:     "#a1a1aa"

    // ── Functional accents ────────────────────────────────────────────────
    readonly property color green:       "#62cf9e"
    readonly property color greenBright:  "#5dffa0"
    readonly property color greenDim:    "#243c36"
    readonly property color greenGlow:   "#2c5144"
    readonly property color blue:        "#89b8f5"
    readonly property color blueDim:     "#26364e"
    readonly property color masterBlue:  blue
    readonly property color orange:      "#e9b16c"
    readonly property color orangeDim:   "#3b3229"
    readonly property color red:         "#e03535"
    readonly property color playhead:    "#ffffff"

    // ── Deck identity ─────────────────────────────────────────────────────
    readonly property color deckA:  "#e9b16c"
    readonly property color deckB:  "#89b8f5"
    readonly property color deckC:  "#be9bea"
    readonly property color deckD:  "#62cfb6"

    // ── Knob / fader ──────────────────────────────────────────────────────
    readonly property color knobTrack:   "#333338"
    readonly property color knobFace:    "#222226"
    readonly property color knobHandle:  "#e4e4e7"
    readonly property color faderTrack:  "#0d0d10"
    readonly property color faderFill:   "#81818d"
    readonly property color faderCap:    "#e4e4e7"
    readonly property real  knobArcW:    0.08

    // ── VU meters (shared across mixer + header for a consistent look) ──────
    readonly property color vuLow:   "#2f9e44"   // quiet — deep green
    readonly property color vuMid:   "#52c463"   // nominal — bright green
    readonly property color vuHigh:  "#e6a019"   // hot — amber
    readonly property color vuClip:  red          // clipping — red
    readonly property color vuPeak:  "#ffffff"   // peak-hold marker
    readonly property color vuOff:   knobTrack    // unlit segment

    // ── Performance pads ──────────────────────────────────────────────────
    readonly property color padEmpty:    panelInset
    readonly property color padBorder:   separatorSubtle
    readonly property color padBorderHi: separator

    function padBackground(accent, populated, active, hovered) {
        if (!populated && !active)
            return hovered ? surfaceRaised : padEmpty
        var opacity = active ? 0.28 : (hovered ? 0.16 : 0.09)
        return Qt.tint(padEmpty, Qt.rgba(accent.r, accent.g, accent.b, opacity))
    }

    function deckColor(name) {
        switch (name) {
        case "A": return deckA
        case "B": return deckB
        case "C": return deckC
        case "D": return deckD
        default:  return deckA
        }
    }

    function deckTint(name) {
        switch (name) {
        case "A": return orangeDim
        case "B": return blueDim
        case "C": return "#332d43"
        case "D": return "#243c38"
        default:  return orangeDim
        }
    }

    function controlFill(variant, enabled, active, hovered, pressed, accent) {
        const bare = variant === "ghost" || variant === "tab" || variant === "segment"
        if (!enabled) return bare ? "transparent" : controlDisabled
        if (variant === "primary")
            return pressed ? Qt.darker(textPrimary, 1.25) : hovered ? textSecondary : textPrimary
        if (variant === "destructive")
            return pressed ? Qt.darker(dangerFill, 1.18) : hovered ? Qt.lighter(dangerFill, 1.16) : dangerFill
        if (pressed) return controlPressed
        if (variant === "segment" && active) return hovered ? controlHover : surfaceRaised
        if (active) return Qt.tint(surface, Qt.rgba(accent.r, accent.g, accent.b, hovered ? 0.24 : 0.17))
        if (hovered) return controlHover
        if (bare) return "transparent"
        return variant === "outline" ? surfaceInset : surfaceRaised
    }

    function buttonBg(active, hovered, pressed) {
        if (pressed)  return bg5
        if (active)   return bg4
        if (hovered)  return bg3
        return panelRaised
    }
    // BrockDJ's own paths use a 24-unit view box and one stroke weight.
    readonly property var iconPaths: ({
        bluetooth: "M12 2V22L18 16L6 6M6 18L18 8L12 2",
        wifi: "M3 9Q12 1 21 9M6 13Q12 8 18 13M9 17Q12 14 15 17M12 20H12.1",
        search: "M16 10A6 6 0 1 1 4 10A6 6 0 1 1 16 10M14.4 14.4L21 21",
        filter: "M3 5H21L14 13V19L10 21V13Z",
        library: "M3 5H7V20H3ZM9 3H13V20H9ZM15 6L18.5 5L22 19L18.4 20Z",
        artist: "M16 7A4 4 0 1 1 8 7A4 4 0 1 1 16 7M4 21V19A6 6 0 0 1 10 13H14A6 6 0 0 1 20 19V21",
        album: "M21 12A9 9 0 1 1 3 12A9 9 0 1 1 21 12M14 12A2 2 0 1 1 10 12A2 2 0 1 1 14 12",
        musicalKey: "M10 3L7 21M17 3L14 21M5 9H20M4 15H19",
        computer: "M3 4H21V16H3ZM12 16V20M7 20H17",
        ethernet: "M4 3H20V13H4ZM12 13V20M4 20H20M4 17V22M20 17V22",
        usb: "M9 2H15V8H9ZM6.5 8H17.5V22H6.5ZM10.5 4.5H10.6M13.5 4.5H13.6M12 12V17",
        audio: "M3 9H7L12 5V19L7 15H3ZM16 8Q20 12 16 16M19 5Q25 12 19 19",
        controller: "M3 5H21V19H3ZM12 5V19M6 9H9M6 15H9M15 9H18M15 15H18",
        analysis: "M2 12H6L8 5L12 19L16 8L18 12H22",
        sync: "M4 10A8 8 0 0 1 18 6L20 9M20 4V9H15M20 14A8 8 0 0 1 6 18L4 15M4 20V15H9",
        autoDj: "M20.5 8A9 9 0 1 0 20.5 16M20.5 3.5V8H16",
        refresh: "M20 10A8 8 0 1 0 20 15M20 4V10H14",
        legal: "M5 3H19V21H5ZM8 8H16M8 12H16M8 16H13",
        chevronDown: "M5 9L12 16L19 9",
        chevronLeft: "M15 5L8 12L15 19",
        chevronRight: "M9 5L16 12L9 19",
        fullscreen: "M9 4H4V9M15 4H20V9M20 15V20H15M4 15V20H9",
        check: "M5 12L10 17L19 7",
        minus: "M6 12H18",
        plus: "M6 12H18M12 6V18",
        lock: "M5 10H19V21H5ZM8 10V7A4 4 0 0 1 16 7V10M12 14V17",
        unlock: "M5 10H19V21H5ZM8 10V7A4 4 0 0 1 15.5 5M12 14V17",
        close: "M6 6L18 18M6 18L18 6",
        play: "M8 4L20 12L8 20Z",
        pause: "M9 5V19M15 5V19",
        settings: "M4 6H20M4 12H20M4 18H20M8 4V8M16 10V14M10 16V20",
        folder: "M3 6H10L12 8H21V19H3Z",
        history: "M3 11A9 9 0 1 1 6 19M3 5V11H9M12 7V12L16 14",
        heart: "M12 20L4 12A5 5 0 0 1 12 6A5 5 0 0 1 20 12Z",
        crate: "M4 8H20V20H4ZM3 4H21V8H3ZM9 12H15M12 12V16M10 14H14",
        queue: "M4 6H20M4 12H14M4 18H11M18 14V22M14 18H22",
        load: "M12 3V14M8 10L12 14L16 10M5 15V20H19V15",
        list: "M5 6H21M5 12H21M5 18H21M2 6H2.1M2 12H2.1M2 18H2.1",
        playlist: "M4 6H20M4 12H20M4 18H13",
        disc: "M12 3A9 9 0 1 0 12 21A9 9 0 1 0 12 3M12 10A2 2 0 1 0 12 14A2 2 0 1 0 12 10M16 7L17 8M7 16L8 17",
        smartPlaylist: "M4 6H20M4 12H11M4 18H11M17.5 11L18.8 14.2L22 15.5L18.8 16.8L17.5 20L16.2 16.8L13 15.5L16.2 14.2Z",
        streaming: "M4 8A12 12 0 0 1 20 8M7 12A8 8 0 0 1 17 12M10 16A3 3 0 0 1 14 16M12 20H12.1",
        collectionCheck: "M19 5H5V21H19V5M9 5V3H15V5M8 13L11 16L16 10",
        music: "M10 18V5L20 3V16M10 18A3 2 0 1 1 4 18A3 2 0 1 1 10 18M20 16A3 2 0 1 1 14 16A3 2 0 1 1 20 16",
        cue: "M5 4V20M9 4.5L20 12L9 19.5Z",
        master: "M4 18L3 7L8.5 12L12 5L15.5 12L21 7L20 18ZM4 21H20",
        jumpBack: "M12 6L6 12L12 18M19 6L13 12L19 18",
        jumpForward: "M5 6L11 12L5 18M12 6L18 12L12 18",
        keyLock: "M5 11H19V21H5ZM8 11V8A4 4 0 0 1 16 8V11M12 15V17",
        slip: "M4 8H17M13 4L17 8L13 12M20 16H7M11 12L7 16L11 20",
        quantize: "M5 3V12A7 7 0 0 0 19 12V3H15V12A3 3 0 0 1 9 12V3ZM5 7H9M15 7H19",
        unknown: "M21 12A9 9 0 1 1 3 12A9 9 0 1 1 21 12M3 12H21M12 3C6 8 6 16 12 21C18 16 18 8 12 3"
    })

}
