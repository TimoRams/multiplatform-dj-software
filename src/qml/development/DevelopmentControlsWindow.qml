import QtQuick
import QtQuick.Controls
import QtQuick.Controls as Controls
import QtQuick.Layouts
import QtQuick.Window
import DJSoftware

Window {
    id: root
    required property var appWindow

    width: 1280
    height: 430
    minimumWidth: 1280
    maximumWidth: 1280
    minimumHeight: 430
    maximumHeight: 430
    visible: appWindow && appWindow.showDevelopmentControls && !appWindow.secondaryScreen
    title: "BrockDJ — Development Controls"
    color: UiTheme.surfaceInset
    palette: ControlPalette {}

    // FxBar historically derives its height from the containing window.
    readonly property int fxBarHeight: UiTheme.px(90)

    onVisibleChanged: {
        if (!visible && appWindow)
            appWindow.showDevelopmentControls = false
    }

    Item {
        anchors.fill: parent
        clip: true

        Item {
            id: committedContent
            anchors.fill: parent

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 26
                    Layout.minimumHeight: 26
                    Layout.maximumHeight: 26
                    color: UiTheme.surfaceInset

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Development controls")
                        color: UiTheme.textPrimary
                        font.pixelSize: 10
                        font.family: UiTheme.uiFontFamily
                        font.bold: true
                        font.letterSpacing: 0.2
                    }

                    Row {
                        anchors.right: parent.right
                        anchors.rightMargin: UiTheme.space4
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: UiTheme.space2
                        Button {
                            objectName: "openFlx10BeatFxDiagnostics"
                            height: 26
                            variant: "ghost"
                            checked: flx10Loader.active
                            text: qsTr("FLX10 Beat FX")
                            onClicked: {
                                galleryLoader.active = false
                                beatAnalysisLoader.active = false
                                flx10Loader.active = !flx10Loader.active
                                controlFlickable.contentY = 0
                            }
                        }
                        Button {
                            objectName: "openBeatAnalysisDiagnostics"
                            height: 26
                            variant: "ghost"
                            visible: typeof settingsManager !== "undefined" && settingsManager
                                && settingsManager.beatThisAvailable === true
                            checked: beatAnalysisLoader.active
                            text: qsTr("Neural Beat Analysis")
                            onClicked: {
                                galleryLoader.active = false
                                flx10Loader.active = false
                                beatAnalysisLoader.active = !beatAnalysisLoader.active
                                controlFlickable.contentY = 0
                            }
                        }
                        Button {
                            height: 26
                            variant: "ghost"
                            visible: Qt.platform.os === "linux"
                            text: qsTr("Emulator-TAP")
                            onClicked: {
                                root.appWindow.raise()
                                root.appWindow.requestActivate()
                                root.appWindow.openEmulatorSetup()
                            }
                        }
                        Button {
                            objectName: "openComponentGallery"
                            height: 26
                            variant: "ghost"
                            text: galleryLoader.active ? qsTr("Back to controls") : qsTr("Component gallery")
                            onClicked: {
                                flx10Loader.active = false
                                beatAnalysisLoader.active = false
                                galleryLoader.active = !galleryLoader.active
                            }
                        }
                    }

                    UiCheckBox {
                        objectName: "soundColorAdjustToggle"
                        anchors.centerIn: parent
                        height: parent.height
                        padding: 0
                        font.pixelSize: 10
                        text: "Color FX: Adjust"
                        checked: typeof settingsManager !== "undefined" && settingsManager
                                 ? settingsManager.soundColorAdjustEnabled : true
                        onToggled: {
                            if (typeof settingsManager !== "undefined" && settingsManager)
                                settingsManager.soundColorAdjustEnabled = checked
                        }
                        ToolTip.visible: hovered
                        ToolTip.text: "Off: use Color FX with a single control and matching defaults."
                    }
                }

                Loader {
                    id: galleryLoader
                    active: false
                    visible: active
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    sourceComponent: ComponentGallery {}
                }

                Flickable {
                    id: controlFlickable
                    visible: !galleryLoader.active
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: width
                    contentHeight: controlsColumn.implicitHeight

                    ColumnLayout {
                        id: controlsColumn
                        width: controlFlickable.width
                        spacing: 1

                        CrossfaderFxControls {
                            settings: typeof settingsManager !== "undefined" ? settingsManager : null
                            mixer: typeof mixerControl !== "undefined" ? mixerControl : null
                            monitoring: root.visible && controlFlickable.visible
                                && y + height > controlFlickable.contentY
                                && y < controlFlickable.contentY + controlFlickable.height
                            deckCount: root.appWindow && root.appWindow.fourDeckMode ? 4 : 2
                            Layout.fillWidth: true
                            Layout.leftMargin: UiTheme.space4
                            Layout.rightMargin: UiTheme.space4
                        }

                        Loader {
                            id: flx10Loader
                            active: false
                            visible: active
                            Layout.fillWidth: true
                            Layout.margins: UiTheme.space4
                            sourceComponent: Flx10BeatFxDiagnostics {}
                        }

                        Loader {
                            id: beatAnalysisLoader
                            active: false
                            visible: active
                            Layout.fillWidth: true
                            Layout.margins: UiTheme.space4
                            sourceComponent: ColumnLayout {
                                spacing: UiTheme.space2
                                property string report: ""
                                function refresh() {
                                    if (reportScope.currentIndex === 0) {
                                        report = settingsManager.beatAnalysisDiagnostics()
                                        return
                                    }
                                    const deck = [deckA, deckB, deckC, deckD][ (reportScope.currentIndex - 1) % 4 ]
                                    if (reportScope.currentIndex > 4) {
                                        const evidence = deck?.trackData?.keyEvidence || ({})
                                        report = evidence.source ? JSON.stringify(evidence, null, 2) : ""
                                        return
                                    }
                                    const segments = deck ? deck.currentSegments : []
                                    report = segments.length ? JSON.stringify(segments, null, 2) : ""
                                }
                                ComboBox {
                                    id: reportScope
                                    model: [qsTr("Latest beat analysis"), qsTr("Deck A structure"), qsTr("Deck B structure"),
                                        qsTr("Deck C structure"), qsTr("Deck D structure"),
                                        qsTr("Deck A harmony"), qsTr("Deck B harmony"), qsTr("Deck C harmony"), qsTr("Deck D harmony")]
                                    onActivated: parent.refresh()
                                }
                                Component.onCompleted: refresh()
                                Timer {
                                    interval: 1000
                                    repeat: true
                                    running: root.visible
                                    onTriggered: parent.refresh()
                                }
                                Label {
                                    text: report.length ? "" : qsTr("No analysis recorded yet")
                                    visible: text.length > 0
                                    color: UiTheme.textPrimary
                                    font.bold: true
                                }
                                TextArea {
                                    id: diagnosticJson
                                    Layout.fillWidth: true
                                    visible: report.length > 0
                                    readOnly: true
                                    selectByMouse: true
                                    text: report
                                    color: UiTheme.textSecondary
                                    font.family: UiTheme.uiFontFamily
                                }
                                Button {
                                    text: qsTr("Copy diagnostic JSON")
                                    enabled: report.length > 0
                                    onClicked: {
                                        diagnosticJson.selectAll()
                                        diagnosticJson.copy()
                                        diagnosticJson.deselect()
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            property string result: ""
                            ComboBox { id: emergencyDeck; model: ["A", "B", "C", "D"] }
                            Button {
                                text: "Test Emergency Loop"
                                onClicked: {
                                    const deck = [deckA, deckB, deckC, deckD][emergencyDeck.currentIndex]
                                    parent.result = deck && deck.testEmergencyLoop()
                                        ? "Emergency Loop active" : "Play at least four cached beats first"
                                }
                            }
                            Label { text: parent.result }
                            Item { Layout.fillWidth: true }

                            RowLayout {
                                Layout.rightMargin: 8
                                spacing: 8
                                Label {
                                    text: qsTr("Master L/R")
                                    font.pixelSize: 11
                                    color: UiTheme.textSecondary
                                }
                                Rectangle {
                                    Layout.preferredWidth: 82
                                    Layout.preferredHeight: 82
                                    Layout.topMargin: 4
                                    Layout.bottomMargin: 4
                                    color: UiTheme.surfaceInset
                                    border.color: UiTheme.borderSubtle

                                    Canvas {
                                        id: stereoScope
                                        objectName: "developmentStereoScope"
                                        anchors.fill: parent
                                        anchors.margins: 3
                                        readonly property var bridge: typeof mixerControl !== "undefined" ? mixerControl : null
                                        readonly property bool captureActive: root.visible && !!bridge
                                            && typeof bridge.setStereoScopeEnabled === "function"
                                        property var points: []

                                        onCaptureActiveChanged: {
                                            if (bridge && typeof bridge.setStereoScopeEnabled === "function")
                                                bridge.setStereoScopeEnabled(captureActive)
                                            if (!captureActive) {
                                                points = []
                                                requestPaint()
                                            }
                                        }
                                        Component.onCompleted: {
                                            if (captureActive)
                                                bridge.setStereoScopeEnabled(true)
                                        }
                                        Component.onDestruction: {
                                            if (captureActive)
                                                bridge.setStereoScopeEnabled(false)
                                        }

                                        Timer {
                                            interval: 33
                                            repeat: true
                                            running: stereoScope.captureActive
                                            onTriggered: {
                                                stereoScope.points = stereoScope.bridge.readStereoScope()
                                                stereoScope.requestPaint()
                                            }
                                        }

                                        onPaint: {
                                            const context = getContext("2d")
                                            context.reset()
                                            context.clearRect(0, 0, width, height)
                                            const cx = width / 2
                                            const cy = height / 2
                                            const scale = Math.min(cx, cy) - 4
                                            context.lineWidth = 1
                                            context.strokeStyle = UiTheme.borderSubtle
                                            context.beginPath()
                                            context.moveTo(cx - scale, cy + scale)
                                            context.lineTo(cx + scale, cy - scale)
                                            context.stroke()
                                            context.strokeStyle = UiTheme.borderStrong
                                            context.beginPath()
                                            context.moveTo(cx - scale, cy)
                                            context.lineTo(cx + scale, cy)
                                            context.moveTo(cx, cy - scale)
                                            context.lineTo(cx, cy + scale)
                                            context.stroke()

                                            context.fillStyle = UiTheme.blue
                                            for (const point of points) {
                                                if (!Number.isFinite(point.x) || !Number.isFinite(point.y))
                                                    continue
                                                const x = cx + Math.max(-1, Math.min(1, point.x)) * scale
                                                const y = cy - Math.max(-1, Math.min(1, point.y)) * scale
                                                context.fillRect(x - .75, y - .75, 1.5, 1.5)
                                            }
                                        }
                                    }

                                    Text {
                                        anchors.right: parent.right
                                        anchors.rightMargin: 4
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "L"
                                        color: UiTheme.textSecondary
                                        font.pixelSize: 9
                                    }
                                    Text {
                                        anchors.top: parent.top
                                        anchors.topMargin: 2
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: "R"
                                        color: UiTheme.textSecondary
                                        font.pixelSize: 9
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.preferredHeight: mixerAB.minimumUsableHeight
                            Layout.minimumHeight: mixerAB.minimumUsableHeight
                            Layout.maximumHeight: mixerAB.minimumUsableHeight
                            spacing: 1

                            DeckControl {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                deckName: "A"
                                engine: deckA
                                hostWindow: root.appWindow
                                developmentControls: true
                                controlsOnly: true
                            }

                            MixerSection {
                                id: mixerAB
                                Layout.fillHeight: true
                                Layout.preferredWidth: UiTheme.mixerPreferredWidth
                                Layout.minimumWidth: UiTheme.mixerPreferredWidth
                                Layout.maximumWidth: UiTheme.mixerPreferredWidth
                                engineA: deckA
                                engineB: deckB
                                mc: mixerControl
                                fx: fxManager
                            }

                            DeckControl {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                deckName: "B"
                                engine: deckB
                                hostWindow: root.appWindow
                                developmentControls: true
                                controlsOnly: true
                            }
                        }

                        RowLayout {
                            visible: root.appWindow && root.appWindow.fourDeckMode
                            Layout.fillWidth: true
                            Layout.preferredHeight: visible ? mixerCD.minimumUsableHeight : 0
                            Layout.minimumHeight: visible ? mixerCD.minimumUsableHeight : 0
                            Layout.maximumHeight: visible ? mixerCD.minimumUsableHeight : 0
                            spacing: 1

                            DeckControl {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                deckName: "C"
                                engine: deckC
                                hostWindow: root.appWindow
                                developmentControls: true
                                controlsOnly: true
                            }

                            MixerSection {
                                id: mixerCD
                                Layout.fillHeight: true
                                Layout.preferredWidth: UiTheme.mixerPreferredWidth
                                Layout.minimumWidth: UiTheme.mixerPreferredWidth
                                Layout.maximumWidth: UiTheme.mixerPreferredWidth
                                engineA: deckC
                                engineB: deckD
                                channelAId: "deckC"
                                channelBId: "deckD"
                                deckNameA: "C"
                                deckNameB: "D"
                                mc: mixerControl
                                fx: fxManager
                            }

                            DeckControl {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                deckName: "D"
                                engine: deckD
                                hostWindow: root.appWindow
                                developmentControls: true
                                controlsOnly: true
                            }
                        }

                        CrossfaderBar {
                            Layout.fillWidth: true
                            Layout.preferredHeight: UiTheme.px(36)
                            Layout.minimumHeight: UiTheme.px(36)
                            Layout.maximumHeight: UiTheme.px(36)
                            hostWindow: root.appWindow
                            mc: mixerControl
                            engineA: deckA
                            engineB: deckB
                            engineC: deckC
                            engineD: deckD
                            fourDeckMode: root.appWindow ? root.appWindow.fourDeckMode : false
                        }

                        FxBar {
                            Layout.fillWidth: true
                            Layout.preferredHeight: root.fxBarHeight
                            Layout.minimumHeight: root.fxBarHeight
                            Layout.maximumHeight: root.fxBarHeight
                        }
                    }
                }
            }
        }
    }

    component CrossfaderFxControls: RowLayout {
        id: crossfaderFx
        required property var settings
        property var mixer: null
        property bool monitoring: false
        property int deckCount: 2
        property var cuts: []

        Timer {
            running: crossfaderFx.monitoring && !!crossfaderFx.mixer
            interval: 50
            repeat: true
            triggeredOnStart: true
            onTriggered: crossfaderFx.cuts = crossfaderFx.mixer.readTransitionCuts()
        }

        Label { text: qsTr("Crossfader FX") }
        ComboBox {
            objectName: "crossfaderFxPreset"
            Accessible.name: qsTr("Crossfader FX preset")
            model: [qsTr("Off"), qsTr("Auto EQ"), qsTr("High-pass")]
            enabled: !!crossfaderFx.settings
            currentIndex: crossfaderFx.settings ? crossfaderFx.settings.crossfaderEffect : 0
            onActivated: function(index) { crossfaderFx.settings.crossfaderEffect = index }
        }
        Controls.Slider {
            id: crossfaderFxAmount
            objectName: "crossfaderFxAmount"
            Accessible.name: qsTr("Crossfader FX amount")
            Layout.preferredWidth: 140
            from: 0
            to: 1
            stepSize: 0.05
            enabled: !!crossfaderFx.settings && crossfaderFx.settings.crossfaderEffect !== 0
            value: crossfaderFx.settings ? crossfaderFx.settings.crossfaderEffectAmount : 1
            function commitAmount() {
                if (enabled)
                    crossfaderFx.settings.crossfaderEffectAmount = value
            }
            onMoved: { if (!pressed) commitAmount() }
            onPressedChanged: { if (!pressed) commitAmount() }
        }
        Label { text: qsTr("%1%").arg(Math.round(crossfaderFxAmount.value * 100)) }
        Label {
            Layout.fillWidth: true
            text: qsTr("Auto cut · lows")
            color: UiTheme.textSecondary
            horizontalAlignment: Text.AlignRight
            ToolTip.visible: cutHint.hovered
            ToolTip.text: qsTr("Shows the automatic low-frequency cut, separate from the manual EQ.")
            HoverHandler { id: cutHint }
        }
        Repeater {
            model: crossfaderFx.deckCount
            delegate: ColumnLayout {
                id: cutMeter
                required property int index
                readonly property real cut: crossfaderFx.cuts[index] || 0
                readonly property real decibels: 20 * Math.log10(Math.max(0.001, 1 - cut))
                Layout.preferredWidth: 75
                spacing: 2
                Label {
                    objectName: "crossfaderFxCut" + cutMeter.index
                    text: qsTr("%1  %2 dB").arg("ABCD".charAt(cutMeter.index)).arg(cutMeter.decibels.toFixed(1))
                    color: cutMeter.cut > 0.01 ? UiTheme.deckColor("ABCD".charAt(cutMeter.index)) : UiTheme.textSecondary
                }
                Rectangle {
                    Layout.fillWidth: true
                    height: 3
                    color: UiTheme.borderSubtle
                    Rectangle {
                        width: parent.width * cutMeter.cut
                        height: parent.height
                        color: UiTheme.deckColor("ABCD".charAt(cutMeter.index))
                    }
                }
            }
        }
    }

    component CrossfaderBar: Rectangle {
        id: cfBar
        color: UiTheme.panel
        required property var hostWindow

        property var  engineA: null
        property var  engineB: null
        property var  engineC: null
        property var  engineD: null
        property bool fourDeckMode: false

        property string assignA: "A"
        property string assignB: "B"
        property string assignC: "A"
        property string assignD: "B"

        property real cfPos: 0.0

        // 0 = smooth/wide fade, 1 = sharp/cut (exponential mode only)
        property real cfSharpness: 0.0

        // "exponential" (Serato-style power curve) or "linear"
        property string cfCurveMode: "exponential"

        property bool _restoringSettings: false
        property bool _stateReady: false

        readonly property color clrA: UiTheme.deckA
        readonly property color clrB: UiTheme.deckB
        readonly property color clrC: UiTheme.deckC
        readonly property color clrD: UiTheme.deckD

        readonly property bool cfCurveIsLinear: cfCurveMode === "linear"

        // Exponential mode: e = 1 → equal linear slopes; e → 0 → sharp cut
        function curveExponent() {
            return Math.pow(10.0, -cfSharpness * 2.0)
        }

        function channelGain(t, isA) {
            if (cfCurveIsLinear)
                return isA ? Math.max(0.0, 1.0 - t) : Math.max(0.0, t)

            var e = curveExponent()
            if (isA)
                return Math.pow(Math.max(0.0, 1.0 - t), e)
            return Math.pow(Math.max(0.0, t), e)
        }

        property var mc: null
        readonly property bool crossfaderLocked: !!mc && mc.crossfaderLocked === true

        function applyVolumes() {
            if (!mc || _restoringSettings || !_stateReady)
                return
            mc.syncCrossfaderState(cfPos, assignA, assignB, assignC, assignD,
                                   cfSharpness, cfCurveMode)
            mc.applyAllVolumes()
        }

        function restoreSettings() {
            if (!mc)
                return

            var state = mc.crossfaderState
            _restoringSettings = true
            cfPos = state.position
            cfSharpness = state.sharpness
            cfCurveMode = state.curveMode
            assignA = state.assignA
            assignB = state.assignB
            assignC = state.assignC
            assignD = state.assignD
            cfSlider.value = cfPos
            curveDial.value = cfSharpness
            _restoringSettings = false
        }

        property real volA: 1.0
        property real volB: 1.0
        property real volC: 1.0
        property real volD: 1.0

        onCfPosChanged: {
            if (_restoringSettings)
                return
            applyVolumes()
        }
        onCfSharpnessChanged: {
            applyVolumes()
        }
        onCfCurveModeChanged: {
            applyVolumes()
        }
        onAssignAChanged: applyVolumes()
        onAssignBChanged: applyVolumes()
        onAssignCChanged: applyVolumes()
        onAssignDChanged: applyVolumes()
        onEngineAChanged: applyVolumes()
        onEngineBChanged: applyVolumes()
        onEngineCChanged: applyVolumes()
        onEngineDChanged: applyVolumes()

        Component.onCompleted: {
            restoreSettings()
            _stateReady = true
            applyVolumes()
        }

        Connections {
            target: cfBar.mc
            function onCrossfaderStateChanged() { cfBar.restoreSettings() }
        }

        Connections {
            target: parameterStore
            function onParameterChanged(id, value) {
                // Audio + MixerControl fader state: MixerControl (C++).
                if      (id === "deckA_vol") cfBar.volA = value
                else if (id === "deckB_vol") cfBar.volB = value
                else if (id === "deckC_vol") cfBar.volC = value
                else if (id === "deckD_vol") cfBar.volD = value
            }
        }

        // ── Curve settings — anchored to right ────────────────────────────────
        RowLayout {
            id: rightPanel
            anchors.right: parent.right; anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3

            Rectangle {
                width: 1; height: cfBar.height - 12; color: UiTheme.separatorSubtle
                Layout.rightMargin: 5
            }

            // Curve type: linear vs exponential
            Repeater {
                model: [
                    { label: "EXP", mode: "exponential" },
                    { label: "LIN", mode: "linear" }
                ]
                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    Layout.preferredWidth: 28; Layout.preferredHeight: 20
                    radius: UiTheme.compactRadius
                    readonly property bool isActive: cfBar.cfCurveMode === modelData.mode
                    color: isActive ? UiTheme.panelRaised : UiTheme.panelDeep

                    Rectangle {
                        anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                        height: 1
                        visible: isActive
                        color: UiTheme.blue
                    }
                    Text {
                        anchors.centerIn: parent; text: parent.modelData.label
                        color: parent.isActive ? UiTheme.blue : UiTheme.textLabel
                        font.pixelSize: 9; font.bold: true; font.family: UiTheme.uiFontFamily
                    }
                    HoverHandler { id: modeHov }
                    Rectangle { anchors.fill: parent; radius: parent.radius; color: UiTheme.textPrimary
                        opacity: modeHov.hovered && !parent.isActive ? 0.04 : 0.0 }
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            cfBar.cfCurveMode = modelData.mode
                            if (modelData.mode === "linear")
                                cfBar.cfSharpness = 0.0
                        }
                    }
                }
            }

            Item { Layout.preferredWidth: 4 }

            // Sharpness presets (exponential mode)
            Repeater {
                model: [
                    { label: "SFT", s: 0.0 },
                    { label: "SHP", s: 0.5 },
                    { label: "CUT", s: 1.0 }
                ]
                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    Layout.preferredWidth: 28; Layout.preferredHeight: 20
                    radius: UiTheme.compactRadius
                    readonly property bool isActive: !cfBar.cfCurveIsLinear
                                                     && Math.abs(cfBar.cfSharpness - modelData.s) < 0.02
                    opacity: cfBar.cfCurveIsLinear ? 0.45 : 1.0
                    color: isActive ? UiTheme.panelRaised : UiTheme.panelDeep

                    Rectangle {
                        anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                        height: 1
                        visible: isActive
                        color: UiTheme.blue
                    }
                    Text {
                        anchors.centerIn: parent; text: parent.modelData.label
                        color: parent.isActive ? UiTheme.blue : UiTheme.textLabel
                        font.pixelSize: 9; font.bold: true; font.family: UiTheme.uiFontFamily
                    }
                    HoverHandler { id: ph }
                    Rectangle { anchors.fill: parent; radius: parent.radius; color: UiTheme.textPrimary
                        opacity: ph.hovered && !parent.isActive ? 0.04 : 0.0 }
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        enabled: !cfBar.cfCurveIsLinear
                        onClicked: {
                            cfBar.cfCurveMode = "exponential"
                            cfBar.cfSharpness = modelData.s
                            curveDial.value = modelData.s
                        }
                    }
                }
            }

            Item { Layout.preferredWidth: 4 }

            // Manual sharpness knob (exponential mode)
            Item {
                Layout.preferredWidth: 22; Layout.preferredHeight: 22
                Layout.alignment: Qt.AlignVCenter
                opacity: cfBar.cfCurveIsLinear ? 0.45 : 1.0

                Dial {
                    id: curveDial
                    anchors.fill: parent
                    from: 0.0; to: 1.0; value: 0.0; stepSize: 0.01
                    enabled: !cfBar.cfCurveIsLinear
                    onValueChanged: {
                        if (!cfBar.cfCurveIsLinear)
                            cfBar.cfSharpness = value
                    }

                    MouseArea {
                        id: curveDragLock
                        anchors.fill: parent
                        z: 100
                        acceptedButtons: Qt.LeftButton
                        preventStealing: true
                        enabled: !cfBar.cfCurveIsLinear

                        property real _pressGX:  0
                        property real _pressGY:  0
                        property real _pressVal: 0
                        property bool _active:   false

                        onPressed: (mouse) => {
                            var g    = curveDragLock.mapToGlobal(mouse.x, mouse.y)
                            _pressGX  = g.x
                            _pressGY  = g.y
                            _pressVal = curveDial.value
                            _active   = false
                            mouse.accepted = true
                        }

                        onPositionChanged: (mouse) => {
                            var g  = curveDragLock.mapToGlobal(mouse.x, mouse.y)
                            var dy = _pressGY - g.y
                            if (!_active) {
                                if (Math.abs(dy) < 4) return
                                _active = true
                                cursorControl.hideCursor()
                            }
                            cfBar.cfCurveMode = "exponential"
                            var newVal = _pressVal + dy * (curveDial.to - curveDial.from) / 150.0
                            curveDial.value = Math.min(curveDial.to, Math.max(curveDial.from, newVal))
                        }

                        onReleased: {
                            if (_active) {
                                _active = false
                                cursorControl.restoreCursor()
                                cursorControl.moveCursor(_pressGX, _pressGY)
                            }
                        }

                        onDoubleClicked: {
                            cfBar.cfCurveMode = "exponential"
                            curveDial.value = 0.0
                        }
                    }

                    background: Rectangle {
                        x: curveDial.width/2 - width/2; y: curveDial.height/2 - height/2
                        width: curveDial.width; height: curveDial.height
                        radius: width/2; color: "transparent"
                        Canvas {
                            id: dialArc; anchors.fill: parent; antialiasing: true
                            onPaint: {
                                var ctx = getContext("2d"); ctx.reset()
                                var cx = width/2; var cy = height/2
                                var r  = Math.min(width,height) * 0.42
                                var s0 = 120 * Math.PI/180; var span = 300 * Math.PI/180
                                ctx.lineWidth = 2; ctx.lineCap = "round"
                                ctx.strokeStyle = UiTheme.knobTrack
                                ctx.beginPath(); ctx.arc(cx,cy,r, s0, s0+span, false); ctx.stroke()
                                ctx.strokeStyle = cfBar.cfCurveIsLinear ? UiTheme.knobTrack : UiTheme.blue
                                ctx.beginPath(); ctx.arc(cx,cy,r, s0, s0 + curveDial.value*span, false); ctx.stroke()
                            }
                            Connections {
                                target: cfBar
                                function onCfSharpnessChanged() { dialArc.requestPaint() }
                                function onCfCurveModeChanged() { dialArc.requestPaint() }
                            }
                            Connections { target: curveDial; function onValueChanged() { dialArc.requestPaint() } }
                        }
                        Rectangle {
                            anchors.centerIn: parent
                            width: parent.width*0.72; height: parent.height*0.72
                            radius: width/2; color: UiTheme.knobFace
                        }
                    }
                    handle: Rectangle {
                        id: dh
                        x: curveDial.background.x + curveDial.background.width /2 - width /2
                        y: curveDial.background.y + curveDial.background.height/2 - height/2
                        width: curveDial.width*0.72; height: curveDial.height*0.72; color: "transparent"
                        Rectangle {
                            color: UiTheme.knobHandle; width: 1; height: parent.height*0.38
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.top: parent.top; anchors.topMargin: -1
                        }
                        transform: Rotation { angle: curveDial.angle; origin.x: dh.width/2; origin.y: dh.height/2 }
                    }
                }
            }

            Item { Layout.preferredWidth: 4 }

            // Curve visualizer uses the same channel-gain formula.
            Canvas {
                id: curveViz
                Layout.preferredWidth: 58; Layout.preferredHeight: 24
                Layout.alignment: Qt.AlignVCenter
                antialiasing: true

                onPaint: {
                    var ctx = getContext("2d"); ctx.reset()
                    var w = width; var h = height
                    var pad = 2

                    ctx.fillStyle = UiTheme.displayBackground; ctx.fillRect(0,0,w,h)
                    ctx.strokeStyle = UiTheme.separatorSubtle; ctx.lineWidth = 1
                    ctx.beginPath(); ctx.moveTo(w/2, pad); ctx.lineTo(w/2, h-pad); ctx.stroke()

                    function drawCurve(color, isA) {
                        ctx.strokeStyle = color; ctx.lineWidth = 1.3
                        ctx.beginPath()
                        for (var i = 0; i <= w; i++) {
                            var xn = (i / w) * 2.0 - 1.0
                            var t  = (xn + 1.0) * 0.5
                            var vol = cfBar.channelGain(t, isA)
                            var py  = (h - pad) - vol * (h - pad*2)
                            if (i === 0) ctx.moveTo(i, py); else ctx.lineTo(i, py)
                        }
                        ctx.stroke()
                    }
                    drawCurve(cfBar.clrA, true)
                    drawCurve(cfBar.clrB, false)
                }

                Connections {
                    target: cfBar
                    function onCfSharpnessChanged() { curveViz.requestPaint() }
                    function onCfCurveModeChanged() { curveViz.requestPaint() }
                }
            }
        }

        // ── Crossfader + assigns — truly centered in the full bar ─────────────
        RowLayout {
            id: centerGroup
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.verticalCenter: parent.verticalCenter
            height: parent.height
            spacing: 0

            AssignGroup {
                crossfader: cfBar
                deckLabel: "A"; deckAccent: cfBar.clrA; currentAssign: cfBar.assignA
                enabled: !cfBar.crossfaderLocked
                Layout.alignment: Qt.AlignVCenter
                onPicked: (v) => { cfBar.assignA = v }
            }
            AssignGroup {
                crossfader: cfBar
                visible: cfBar.fourDeckMode; Layout.preferredWidth: visible ? implicitWidth : 0
                deckLabel: "C"; deckAccent: cfBar.clrC; currentAssign: cfBar.assignC
                Layout.leftMargin: visible ? 6 : 0; Layout.alignment: Qt.AlignVCenter
                onPicked: (v) => { cfBar.assignC = v }
            }

            Item { Layout.preferredWidth: 10 }

            Item {
                Layout.preferredWidth: 220; Layout.fillHeight: true

                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 0; width: 1; height: 4; color: UiTheme.separatorSubtle
                }
                Text {
                    anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                    text: "◄"; color: cfBar.clrA; font.pixelSize: 9
                    font.family: UiTheme.uiFontFamily
                }
                Text {
                    anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                    text: "►"; color: cfBar.clrB; font.pixelSize: 9
                    font.family: UiTheme.uiFontFamily
                }

                Slider {
                    id: cfSlider
                    enabled: !cfBar.crossfaderLocked
                    anchors.left: parent.left;   anchors.leftMargin:  14
                    anchors.right: parent.right; anchors.rightMargin: 14
                    anchors.verticalCenter: parent.verticalCenter
                    height: 22
                    from: -1.0; to: 1.0; value: 0.0; stepSize: 0.005
                    onValueChanged: cfBar.cfPos = value

                    property bool cfDragActive: false

                    background: Rectangle {
                        x: cfSlider.leftPadding; y: cfSlider.height/2 - height/2
                        width: cfSlider.availableWidth; height: 4
                        radius: 0; color: UiTheme.faderTrack
                        Rectangle {
                            y: 1; height: parent.height - 2; radius: 0
                            color: cfSlider.pressed ? UiTheme.borderHover : UiTheme.faderFill
                            readonly property real mid: parent.width / 2
                            readonly property real pos: 1 + cfSlider.visualPosition * (parent.width - 2)
                            x: Math.min(mid, pos); width: Math.max(0, Math.abs(pos - mid))
                        }
                    }

                    handle: Rectangle {
                        x: cfSlider.leftPadding + cfSlider.visualPosition * (cfSlider.availableWidth - width)
                        y: cfSlider.height / 2 - height / 2
                        implicitWidth: 18; implicitHeight: 22; radius: 0
                        color: cfSlider.pressed || cfSlider.cfDragActive ? UiTheme.textPrimary : UiTheme.faderCap

                        Rectangle { anchors.centerIn: parent; width: 2; height: parent.height * 0.48; color: UiTheme.borderStrong }
                    }

                    MouseArea {
                        id: cfDragLock
                        anchors.fill: parent
                        z: 100
                        acceptedButtons: Qt.LeftButton
                        preventStealing: true

                        property real _pressGX:  0
                        property real _pressGY:  0
                        property real _pressVal: 0
                        property bool _active:   false

                        onPressed: (mouse) => {
                            var g    = cfDragLock.mapToGlobal(mouse.x, mouse.y)
                            _pressGX  = g.x
                            _pressGY  = g.y
                            _pressVal = cfSlider.value
                            _active   = false
                            mouse.accepted = true
                        }

                        onPositionChanged: (mouse) => {
                            var g     = cfDragLock.mapToGlobal(mouse.x, mouse.y)
                            var delta = g.x - _pressGX
                            if (!_active) {
                                if (Math.abs(delta) < 4) return
                                _active = true
                                cfSlider.cfDragActive = true
                                cursorControl.hideCursor()
                            }
                            var newVal = _pressVal + delta * (cfSlider.to - cfSlider.from) / 200.0
                            cfSlider.value = Math.max(cfSlider.from, Math.min(cfSlider.to, newVal))
                        }

                        onReleased: {
                            if (_active) {
                                _active = false
                                cfSlider.cfDragActive = false
                                cursorControl.restoreCursor()
                                cursorControl.moveCursor(_pressGX, _pressGY)
                            }
                        }

                        onDoubleClicked: {
                            cfSlider.enabled = false
                            cfSlider.value   = 0.0
                            cfSlider.enabled = true
                        }
                    }
                }
            }

            Item { Layout.preferredWidth: 10 }

            AssignGroup {
                crossfader: cfBar
                visible: cfBar.fourDeckMode; Layout.preferredWidth: visible ? implicitWidth : 0
                deckLabel: "D"; deckAccent: cfBar.clrD; currentAssign: cfBar.assignD
                Layout.rightMargin: visible ? 6 : 0; Layout.alignment: Qt.AlignVCenter
                onPicked: (v) => { cfBar.assignD = v }
            }
            AssignGroup {
                crossfader: cfBar
                deckLabel: "B"; deckAccent: cfBar.clrB; currentAssign: cfBar.assignB
                enabled: !cfBar.crossfaderLocked
                Layout.alignment: Qt.AlignVCenter
                onPicked: (v) => { cfBar.assignB = v }
            }
        }

    }

    component AssignGroup: RowLayout {
        id: ag
        required property var crossfader
        required property string deckLabel
        required property color deckAccent
        property string currentAssign: "A"
        signal picked(string v)

        spacing: 1

        Text {
            text: ag.deckLabel
            color: ag.deckAccent
            font.pixelSize: 10
            font.bold: true
            font.family: UiTheme.uiFontFamily
            Layout.alignment: Qt.AlignVCenter
            Layout.rightMargin: 3
        }
        Repeater {
            model: ["A", "T", "B"]
            delegate: Rectangle {
                required property string modelData
                required property int index
                Layout.preferredWidth: 18
                Layout.preferredHeight: 20
                color: ag.currentAssign === modelData ? UiTheme.panelRaised : UiTheme.panelDeep

                Rectangle {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 1
                    visible: ag.currentAssign === modelData
                    color: ag.deckAccent
                }
                Text {
                    anchors.centerIn: parent
                    text: parent.modelData
                    color: ag.currentAssign === parent.modelData ? ag.deckAccent : UiTheme.textLabel
                    font.pixelSize: 9
                    font.bold: true
                    font.family: UiTheme.uiFontFamily
                }
                HoverHandler { id: hov }
                Rectangle {
                    anchors.fill: parent
                    color: UiTheme.textPrimary
                    opacity: hov.hovered && ag.currentAssign !== parent.modelData ? 0.04 : 0.0
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: ag.picked(parent.modelData)
                }
            }
        }
    }
}
