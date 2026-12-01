import QtQuick
import QtQuick.Controls
import QtQuick.Controls as Controls
import QtQuick.Layouts
import DJSoftware

Item {
    id: root
    required property var appWindow
    required property var mainLayout
    z: 1000
    readonly property bool startupOverlayVisible: startupOverlay.welcomeActive || startupOverlay.splashActive

    StartupOverlay {
        id: startupOverlay
        anchors.fill: parent
        appWindow: root.appWindow
        mainLayout: root.mainLayout
        onRecoveryWarning: message => statusOverlay.post("recovery", qsTr("Wiederherstellung"), message, true)
    }

    StatusOverlay {
        id: statusOverlay
        anchors.fill: parent
        appWindow: root.appWindow
        startupOverlayVisible: root.startupOverlayVisible
    }

    ExitOverlay {
        anchors.fill: parent
        appWindow: root.appWindow
        mainLayout: root.mainLayout
    }

    component LifecycleStatus: Rectangle {
        id: lifecycleStatus
        required property var appWindow
        required property string statusText
        property real progress: 0
        color: UiTheme.displayBackground

        Column {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.76, 320)
            spacing: 28

            Text {
                width: parent.width
                text: "BROCK DJ"
                color: UiTheme.textPrimary
                font.pixelSize: lifecycleStatus.appWindow.sp(24)
                font.weight: Font.DemiBold
                font.letterSpacing: 2
                horizontalAlignment: Text.AlignHCenter
            }

            Column {
                width: parent.width
                spacing: 14

                Rectangle {
                    width: parent.width
                    height: 2
                    color: UiTheme.borderSubtle

                    Rectangle {
                        width: parent.width * Math.max(0, Math.min(1, lifecycleStatus.progress))
                        height: parent.height
                        color: UiTheme.textSecondary
                        Behavior on width {
                            enabled: lifecycleStatus.visible
                            NumberAnimation { duration: 140; easing.type: Easing.OutQuad }
                        }
                    }
                }

                Text {
                    width: parent.width
                    text: lifecycleStatus.statusText
                    color: UiTheme.textSecondary
                    font.pixelSize: lifecycleStatus.appWindow.sp(12)
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                }
            }
        }
    }

    component StartupOverlay: Item {
        id: root
        required property var appWindow
        required property var mainLayout
        signal recoveryWarning(string message)
        readonly property bool splashActive: loadingIndicator.visible
        readonly property var window: appWindow
        property bool welcomeActive: false

        Timer {
            id: loadingTimer
            interval: 80
            running: true
            repeat: true

            function finishLoading() {
                if (!window.startupReady)
                    return
                loadingIndicator.running = false
                loadingIndicator.activeStage = loadingIndicator.startupStages.length - 1
                loadingIndicator.stageProgress = 1.0
                mainLayout.visible = true
                if (typeof appConfig !== "undefined" && appConfig && !appConfig.firstRunCompleted)
                    root.welcomeActive = true
                if (typeof libraryDb !== "undefined" && libraryDb && libraryDb.recoveryWarningNeeded)
                    root.recoveryWarning(libraryDb.recoveryWarningMessage())
            }

            onTriggered: {
                loadingIndicator.refreshStatus()
                if (window.startupReady) {
                    stop()
                    finishLoading()
                }
            }
        }

        Item {
            id: welcomeScreen
            anchors.fill: parent
            z: 999
            visible: root.welcomeActive
            opacity: root.welcomeActive ? 1.0 : 0.0

            Behavior on opacity {
                NumberAnimation { duration: 280; easing.type: Easing.InOutQuad }
            }

            Rectangle {
                anchors.fill: parent
                color: UiTheme.displayBackground
                opacity: 0.78
                MouseArea { anchors.fill: parent }
            }

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width * 0.92, 620)
                height: welcomeContent.implicitHeight + 56
                color: UiTheme.surface
                border.color: UiTheme.borderSubtle
                radius: 0

                ColumnLayout {
                    id: welcomeContent
                    anchors.fill: parent
                    anchors.margins: 40
                    spacing: 16

                    Text {
                        Layout.fillWidth: true
                        text: "BrockDJ"
                        color: UiTheme.orange
                        font.pixelSize: window.sp(28)
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                    }

                    RowLayout {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 8

                        Repeater {
                            model: ["PRE-ALPHA", "DEVELOPER BUILD"]
                            Rectangle {
                                required property string modelData
                                implicitWidth: badgeText.implicitWidth + 16
                                implicitHeight: 22
                                color: UiTheme.surfaceInset
                                border.color: UiTheme.borderSubtle
                                radius: 0

                                Text {
                                    id: badgeText
                                    anchors.centerIn: parent
                                    text: modelData
                                    color: UiTheme.textSecondary
                                    font.pixelSize: window.sp(10)
                                    font.bold: true
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: "BrockDJ is being built as a fast, performance-grade DJ platform for live venues, club sets and professional hardware."
                        color: UiTheme.textSecondary
                        font.pixelSize: window.sp(13)
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignHCenter
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: warningText.implicitHeight + 28
                        color: UiTheme.panelInset
                        border.color: UiTheme.borderSubtle
                        radius: 0

                        Text {
                            id: warningText
                            anchors.fill: parent
                            anchors.margins: 14
                            text: "Ultra-early state: APIs are unstable and crashes or audio glitches are possible. Do not use this build where reliability matters."
                            color: UiTheme.warning
                            font.pixelSize: window.sp(12)
                            font.bold: true
                            wrapMode: Text.WordWrap
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: "Source and updates: github.com/TimoRams/multiplatform-dj-software"
                        color: UiTheme.textLabel
                        font.pixelSize: window.sp(11)
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap

                        TapHandler {
                            onTapped: Qt.openUrlExternally(
                                "https://github.com/TimoRams/multiplatform-dj-software")
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        CheckBox {
                            id: dontShowAgainCheckBox
                            checked: true
                            text: "Don't show again on startup"
                        }

                        Item { Layout.fillWidth: true }

                        Button {
                            text: "Let's Go"
                            onClicked: {
                                if (typeof appConfig !== "undefined" && appConfig)
                                    appConfig.completeFirstRun(dontShowAgainCheckBox.checked)
                                root.welcomeActive = false
                            }
                        }
                    }
                }
            }
        }

        LifecycleStatus {
            id: loadingIndicator
            objectName: "startupTransition"
            anchors.fill: parent
            appWindow: root.appWindow
            z: 1000
            property bool running: true
            property int activeStage: 0
            property real stageProgress: 0.04
            readonly property var startupStages: [
                "Starting interface", "Opening library", "Starting audio engine",
                "Preparing decks", "Connecting controller"
            ]
            statusText: running ? startupStages[activeStage] : "Ready"
            progress: stageProgress
            opacity: running ? 1 : 0
            visible: opacity > 0

            Behavior on opacity {
                NumberAnimation { duration: 160; easing.type: Easing.OutQuad }
            }

            // Keep input behind the startup gate blocked until runtime readiness.
            MouseArea { anchors.fill: parent; enabled: loadingIndicator.running }

            function refreshStatus() {
                var readyStage = 0
                if (typeof libraryDb !== "undefined" && libraryDb)
                    readyStage = 1
                if (typeof deckA !== "undefined" && deckA && typeof deckB !== "undefined" && deckB)
                    readyStage = 2
                if (typeof deckC !== "undefined" && deckC && typeof deckD !== "undefined" && deckD)
                    readyStage = 3
                if (typeof midiManager !== "undefined" && midiManager)
                    readyStage = 4
                activeStage = Math.max(activeStage, readyStage)
                stageProgress = Math.max(stageProgress, 0.9 * (activeStage + 1) / startupStages.length)
            }
        }
    }

    component StatusOverlay: Item {
        id: status
        objectName: "notificationHost"
        required property var appWindow
        required property bool startupOverlayVisible
        readonly property string startupAudioMessage: appWindow.startupAudioError || ""
        readonly property string recorderError: recorder ? (recorder.error || "") : ""
        readonly property var recorder: typeof setRecorder !== "undefined" ? setRecorder : null
        readonly property var preview: typeof libraryPreview !== "undefined" ? libraryPreview : null
        readonly property var decks: [typeof deckA !== "undefined" ? deckA : null,
                                       typeof deckB !== "undefined" ? deckB : null,
                                       typeof deckC !== "undefined" ? deckC : null,
                                       typeof deckD !== "undefined" ? deckD : null]
        visible: appWindow.startupReady && !startupOverlayVisible && !appWindow.exitPromptVisible
        ListModel { id: notices }

        function dismiss(key) {
            for (let i = 0; i < notices.count; ++i) {
                if (notices.get(i).noticeKey === key) {
                    notices.remove(i)
                    return
                }
            }
        }

        function post(key, source, message, warning) {
            if (!notices)
                return
            dismiss(key)
            if (message) {
                notices.insert(0, {noticeKey: key, source: source, message: message, warning: warning})
                if (stack)
                    stack.contentY = 0
            }
        }

        function updateStartupAudio() {
            post("startupAudio", qsTr("Audio"), startupAudioMessage
                 ? qsTr("Audio is unavailable: %1. Open Audio Settings to choose an output device.")
                       .arg(startupAudioMessage) : "", false)
        }

        onStartupAudioMessageChanged: updateStartupAudio()
        onRecorderErrorChanged: post("recorder", qsTr("Aufnahme"), recorderError, false)
        Component.onCompleted: {
            updateStartupAudio()
            post("recorder", qsTr("Aufnahme"), recorderError, false)
            if (preview)
                post("preview", qsTr("Vorhören"), preview.error, false)
        }

        Connections {
            target: status.recorder
            function onStartFailed() {
                status.post("recorder", qsTr("Aufnahme"), status.recorder.error, false)
            }
        }

        Connections {
            target: status.preview
            function onErrorChanged() {
                status.post("preview", qsTr("Vorhören"), status.preview.error, false)
            }
        }

        Repeater {
            model: status.decks
            delegate: Item {
                id: deckSource
                required property int index
                required property var modelData
                readonly property string deckLabel: qsTr("Deck %1").arg("ABCD"[index])

                function syncLoadError() {
                    status.post("deckLoad" + index, deckLabel,
                                modelData ? modelData.trackLoadError : "", false)
                }

                function syncUsbRemoval() {
                    status.post("usbRemoval" + index, deckLabel,
                                modelData ? modelData.usbRemovalNotice : "", true)
                }

                function syncFallback() {
                    // The notification is shared across the deck adapters.
                    if (index !== 0 || !modelData)
                        return
                    const message = modelData.audioDeviceFallbackMessage
                    status.post("audioFallback", qsTr("Audio-Gerät"), message, true)
                    if (message)
                        fallbackTimer.restart()
                    else
                        fallbackTimer.stop()
                }

                Component.onCompleted: {
                    syncLoadError()
                    syncUsbRemoval()
                    syncFallback()
                }

                Connections {
                    target: deckSource.modelData
                    function onTrackLoadErrorChanged() { deckSource.syncLoadError() }
                    function onUsbRemovalNoticeChanged() { deckSource.syncUsbRemoval() }
                    function onAudioDeviceFallbackChanged() { deckSource.syncFallback() }
                }
            }
        }

        Timer {
            id: fallbackTimer
            objectName: "audioFallbackDismissTimer"
            interval: 12000
            onTriggered: status.dismiss("audioFallback")
        }

        Flickable {
            id: stack
            objectName: "notificationStack"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 12
            width: Math.min(680, Math.max(0, parent.width - 24))
            height: Math.min(cards.implicitHeight, Math.max(0, parent.height - 24), Math.max(56, parent.height * 0.45))
            contentHeight: cards.implicitHeight
            contentWidth: width
            visible: notices.count > 0 && height > 0
            clip: true
            interactive: contentHeight > height
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: Controls.ScrollBar { policy: Controls.ScrollBar.AsNeeded }

            Column {
                id: cards
                width: stack.width - (stack.interactive ? 12 : 0)
                spacing: 6
                Repeater {
                    model: notices
                    delegate: NotificationCard {
                        required property string noticeKey
                        required property string source
                        required property string message
                        required property bool warning
                        objectName: "notification_" + noticeKey
                        width: cards.width
                        title: source
                        detail: message
                        accent: warning ? UiTheme.warning : UiTheme.error
                        onDismissed: status.dismiss(noticeKey)
                        onCloseFocused: {
                            if (y < stack.contentY)
                                stack.contentY = y
                            else if (y + 52 > stack.contentY + stack.height)
                                stack.contentY = Math.min(y, stack.contentHeight - stack.height)
                        }
                    }
                }
            }
        }
    }

    component NotificationCard: Rectangle {
        id: card
        required property string title
        required property string detail
        required property color accent
        signal dismissed()
        signal closeFocused()
        height: content.implicitHeight + 16
        color: UiTheme.surfaceRaised
        border.color: UiTheme.borderSubtle
        radius: UiTheme.popupRadius

        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 3
            color: card.accent
        }

        RowLayout {
            id: content
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: 12
            anchors.rightMargin: 8
            anchors.topMargin: 8
            spacing: 8

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 3
                Text {
                    Layout.fillWidth: true
                    text: card.title
                    color: card.accent
                    font.family: UiTheme.uiFontFamily
                    font.pixelSize: 12
                    font.bold: true
                    wrapMode: Text.Wrap
                }
                Text {
                    Layout.fillWidth: true
                    text: card.detail
                    textFormat: Text.PlainText
                    color: UiTheme.textPrimary
                    font.family: UiTheme.uiFontFamily
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }

            Controls.Button {
                id: closeButton
                objectName: "notificationClose"
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: 44
                Layout.minimumWidth: 44
                Layout.preferredHeight: 44
                Layout.minimumHeight: 44
                focusPolicy: Qt.TabFocus
                hoverEnabled: true
                Accessible.name: qsTr("Meldung schließen")
                contentItem: Text {
                    text: "×"
                    color: UiTheme.textPrimary
                    font.pixelSize: 20
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: closeButton.down || closeButton.hovered ? UiTheme.surfaceInset : "transparent"
                    border.color: closeButton.visualFocus ? UiTheme.focus : UiTheme.borderSubtle
                }
                Controls.ToolTip.visible: closeButton.hovered
                Controls.ToolTip.text: qsTr("Meldung schließen")
                onActiveFocusChanged: if (activeFocus) card.closeFocused()
                onClicked: card.dismissed()
            }
        }
    }

    component ExitOverlay: Rectangle {
        id: exitOverlay
        required property var appWindow
        required property Item mainLayout
        readonly property var window: appWindow
        anchors.fill: parent
        z: 1000
        visible: window.exitPromptVisible
        color: "transparent"
        focus: visible

        PerformanceBackdrop {
            objectName: "exitBackdrop"
            anchors.fill: parent
            sourceItem: requested ? exitOverlay.mainLayout : null
            sourceOrigin: Qt.point(0, 0)
            requested: exitOverlay.visible && !window.exitShutdownInProgress
            maximumCaptureSize: Qt.size(512, 512)
            captureSupersampling: 4
            blurRadius: 28
            frameVisible: false
            live: true
            tint: Qt.rgba(UiTheme.displayBackground.r, UiTheme.displayBackground.g,
                          UiTheme.displayBackground.b, 0.65)
        }

        MouseArea {
            anchors.fill: parent
        }

        LifecycleStatus {
            anchors.fill: parent
            appWindow: exitOverlay.appWindow
            statusText: "Saving and closing…"
            progress: window.exitProgress
            opacity: window.exitShutdownInProgress ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                NumberAnimation { duration: 140; easing.type: Easing.OutQuad }
            }
        }

        Column {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.82, 460)
            spacing: 18
            visible: !window.exitShutdownInProgress

            Text {
                width: parent.width
                text: "Quit BrockDJ?"
                color: UiTheme.textPrimary
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                font.pixelSize: window.sp(20)
                font.bold: true
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 10
                visible: !window.exitShutdownInProgress

                Rectangle {
                    width: 118
                    height: 38
                    radius: 0
                    color: UiTheme.buttonBg(false, yesArea.containsMouse, yesArea.pressed)
                    border.width: 1
                    border.color: yesArea.containsMouse ? UiTheme.borderHover : UiTheme.borderSubtle

                    Text {
                        anchors.centerIn: parent
                        text: "Quit"
                        color: UiTheme.textPrimary
                        font.pixelSize: window.sp(13)
                        font.bold: true
                    }

                    MouseArea {
                        id: yesArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: window.confirmAppClose()
                    }
                }

                Rectangle {
                    width: 118
                    height: 38
                    radius: 0
                    color: UiTheme.buttonBg(false, noArea.containsMouse, noArea.pressed)
                    border.width: 1
                    border.color: noArea.containsMouse ? UiTheme.borderHover : UiTheme.borderSubtle

                    Text {
                        anchors.centerIn: parent
                        text: "Cancel"
                        color: UiTheme.textPrimary
                        font.pixelSize: window.sp(13)
                        font.bold: true
                    }

                    MouseArea {
                        id: noArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: window.cancelAppClosePrompt()
                    }
                }
            }

            Text {
                width: parent.width
                visible: !window.exitShutdownInProgress
                text: (typeof libraryDb !== "undefined" && libraryDb !== null)
                      ? (libraryDb.mirroredDatabaseStatus ? libraryDb.mirroredDatabaseStatus : "DB A: unknown | DB B: unknown")
                      : "DB A: unknown | DB B: unknown"
                color: UiTheme.textSecondary
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                font.pixelSize: window.sp(11)
            }

            CheckBox {
                id: manualBackupCheck
                visible: !window.exitShutdownInProgress
                checked: false
                padding: 0
                spacing: 8
                text: "Save manual database backup"
                indicator: Rectangle {
                    implicitWidth: 16
                    implicitHeight: 16
                    radius: 0
                    border.width: 1
                    border.color: manualBackupCheck.activeFocus ? UiTheme.borderActive
                                : manualBackupCheck.checked ? UiTheme.borderStrong : UiTheme.borderSubtle
                    color: manualBackupCheck.checked ? UiTheme.surfaceRaised : UiTheme.panelInset

                    Rectangle {
                        anchors.centerIn: parent
                        width: 8
                        height: 8
                        radius: 0
                        color: parent.visible && parent.parent.checked ? UiTheme.textPrimary : "transparent"
                        visible: parent.parent.checked
                    }
                }
                contentItem: Text {
                    text: manualBackupCheck.text
                    color: UiTheme.textPrimary
                    font.pixelSize: window.sp(12)
                    font.bold: true
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: manualBackupCheck.indicator.width + manualBackupCheck.spacing
                }
                onCheckedChanged: {
                    if (window.exitShutdownInProgress)
                        return
                    window.exitManualBackupRequested = checked
                }
            }

            Text {
                width: parent.width
                visible: !window.exitShutdownInProgress
                text: "When enabled, a separate backup file is saved on exit, only updated through this option."
                color: UiTheme.textLabel
                font.pixelSize: window.sp(10)
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }
        }
    }
}
