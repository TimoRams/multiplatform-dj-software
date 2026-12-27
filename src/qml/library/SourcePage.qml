import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import DJSoftware

Rectangle {
    id: root
    required property var appWindow
    property string activeSourceType: "local"
    property string activeDeviceId: ""
    property bool managedSelection: false
    signal libraryRequested()
    signal usbLibraryRequested()
    signal providerRequested(string deviceId)
    signal sourceBackRequested()

    readonly property color selectionSurface: UiTheme.browserSelectionSurface
    readonly property color selectionAccent: UiTheme.browserSelectionAccent
    property string cursorDeviceId: ""
    property bool navigationReady: false
    color: UiTheme.displayBackground
    focus: visible
    property string sourcePane: "sources"
    property int sourceCursorIndex: 0
    property int serviceCursorIndex: 0
    readonly property var devices: typeof deviceLibraryManager !== "undefined"
                                 && deviceLibraryManager ? deviceLibraryManager.devices.filter(device => !device.localRb) : []
    readonly property var localRb: typeof deviceLibraryManager !== "undefined" && deviceLibraryManager
        ? deviceLibraryManager.devices.find(device => device.localRb) || null : null
    readonly property int sourceCount: 1 + devices.length
    readonly property var selectedDevice: devices[sourceCursorIndex - 1] || null
    readonly property var services: {
        if (sourceCursorIndex === 0) {
            const rows = [{id: "collection", title: qsTr("BrockDJ Library"), detail: qsTr("Native tracks and playlists"), icon: "library"}]
            if (localRb)
                rows.push({id: "local-rb", title: qsTr("RB Local Library"), detail: localRb.status || qsTr("Read-only library"), icon: "library"})
            return rows
        }
        const device = selectedDevice
        if (!device || !device.ready)
            return []
        const rows = []
        if (device.libraryAvailable) {
            rows.push({id: device.id, title: device.libraryType === "brockLink" ? qsTr("Track library") : device.libraryType === "engineDj" ? "Engine DJ" : device.libraryType === "rekordboxDeviceLibraryPlus"
                ? qsTr("OneLibrary") : qsTr("RB Device Library"), detail: device.status || qsTr("Tracks and playlists"), icon: "library"})
        }
        return rows
    }
    readonly property int serviceCount: services.length

    function selectedSourceLabel() {
        if (sourceCursorIndex === 0)
            return qsTr("Local")
        var device = devices[sourceCursorIndex - 1]
        return device ? (device.name || "USB") : "USB"
    }

    function selectLocalLibrary() {
        libraryRequested()
    }

    function selectUsbLibrary(deviceId) {
        if (typeof deviceLibraryManager === "undefined" || !deviceLibraryManager)
            return
        if (managedSelection)
            providerRequested(deviceId)
        else {
            deviceLibraryManager.chooseDevice(deviceId)
            usbLibraryRequested()
        }
    }

    function ensureSourceCursor() {
        sourceCursorIndex = Math.max(0, Math.min(sourceCount - 1, sourceCursorIndex))
    }

    function syncCursorToActiveSource() {
        sourceCursorIndex = 0
        if (activeSourceType === "usb") {
            for (var i = 0; i < devices.length; ++i) {
                if (String(devices[i].id) === String(activeDeviceId)) {
                    sourceCursorIndex = i + 1
                    break
                }
            }
        }
        ensureSourceCursor()
    }

    function moveCursor(rawDelta) {
        if (rawDelta === 0)
            return
        var steps = Math.max(1, Math.min(24, Math.round(Math.abs(rawDelta))))
        var delta = rawDelta > 0 ? steps : -steps
        if (sourcePane === "sources") {
            sourceCursorIndex = Math.max(0, Math.min(sourceCount - 1,
                                                      sourceCursorIndex + delta))
            if (sourceCursorIndex > 0)
                deviceList.positionViewAtIndex(sourceCursorIndex - 1, ListView.Contain)
        } else {
            if (!serviceCount)
                return
            serviceCursorIndex = Math.max(0, Math.min(serviceCount - 1,
                                                       serviceCursorIndex + delta))
        }
    }

    function activateSourceCursor() {
        if (sourceCursorIndex === 0) {
            sourcePane = "services"
            serviceCursorIndex = 0
            return
        }

        var device = devices[sourceCursorIndex - 1]
        if (!device || typeof deviceLibraryManager === "undefined" || !deviceLibraryManager)
            return
        if (serviceCount > 0) {
            sourcePane = "services"
            serviceCursorIndex = 0
        }
        else if (device.canMount && !device.operationPending)
            deviceLibraryManager.mountDevice(device.id)
    }

    Dialog {
        id: localRbUnlock
        anchors.centerIn: parent
        width: Math.min(root.width - 32, 420)
        title: qsTr("Unlock Local RB Library")
        modal: true
        standardButtons: Dialog.Cancel
        onOpened: localRbPassphrase.forceActiveFocus()
        onClosed: localRbPassphrase.clear()

        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                text: deviceLibraryManager ? deviceLibraryManager.localRbStatus : ""
                wrapMode: Text.WordWrap
            }
            TextField {
                id: localRbPassphrase
                Layout.fillWidth: true
                placeholderText: qsTr("SQLCipher passphrase")
                echoMode: TextInput.Password
                onAccepted: if (localRbUnlockButton.enabled) localRbUnlockButton.clicked()
            }
            CheckBox {
                id: localRbRemember
                visible: deviceLibraryManager && deviceLibraryManager.localRbCanRemember
                text: qsTr("Remember on this computer")
            }
            Button {
                id: localRbUnlockButton
                text: qsTr("Unlock")
                enabled: localRbPassphrase.length > 0
                onClicked: {
                    deviceLibraryManager.unlockLocalRb(localRbPassphrase.text, localRbRemember.visible && localRbRemember.checked)
                    localRbUnlock.close()
                }
            }
        }
    }

    function activateServiceCursor() {
        const service = services[serviceCursorIndex]
        if (!service)
            return
        if (service.id === "collection")
            selectLocalLibrary()
        else if (service.id === "local-rb" && localRb.locked)
            localRbUnlock.open()
        else if (service.id !== "local-rb" || localRb.libraryAvailable !== false)
            selectUsbLibrary(service.id)
    }

    function activateCursor() {
        if (sourcePane === "sources")
            activateSourceCursor()
        else
            activateServiceCursor()
    }

    function selectSourceItem(index) {
        sourcePane = "sources"
        sourceCursorIndex = index
    }

    function selectServiceItem(index) {
        sourcePane = "services"
        serviceCursorIndex = index
        activateServiceCursor()
    }

    function goBack() {
        if (sourcePane === "services") {
            sourcePane = "sources"
            return
        }
        sourceBackRequested()
    }

    function rememberSourceCursor() {
        if (!navigationReady) return
        const device = sourceCursorIndex > 0 ? devices[sourceCursorIndex - 1] : null
        cursorDeviceId = device ? String(device.id) : ""
    }

    function restoreSourceCursor() {
        if (!navigationReady) return
        var index = 0
        if (cursorDeviceId) {
            for (var i = 0; i < devices.length; ++i) {
                if (String(devices[i].id) === cursorDeviceId) { index = i + 1; break }
            }
            if (index === 0) {
                cursorDeviceId = ""
                sourcePane = "sources"
            }
        }
        sourceCursorIndex = index
        ensureSourceCursor()
    }

    onSourceCursorIndexChanged: { serviceCursorIndex = 0; rememberSourceCursor() }
    onDevicesChanged: restoreSourceCursor()
    onServiceCountChanged: serviceCursorIndex = Math.max(0, Math.min(serviceCursorIndex, serviceCount - 1))
    onVisibleChanged: if (visible && navigationReady) {
        syncCursorToActiveSource()
        sourcePane = "sources"
        forceActiveFocus()
    }
    Component.onCompleted: {
        syncCursorToActiveSource()
        navigationReady = true
        rememberSourceCursor()
        if (visible) forceActiveFocus()
    }

    Connections {
        target: typeof parameterStore !== "undefined" && parameterStore ? parameterStore : null
        function onParameterChanged(id, value) {
            if (!root.visible)
                return
            if (id.indexOf("library_") === 0 && typeof window !== "undefined" && window
                    && window.isActiveScreen === false)
                return
            if (id === "library_browse") {
                if (value !== 0)
                    root.moveCursor(value)
                return
            }
            if (value <= 0)
                return
            if (id === "library_expand"
                    || id.indexOf("library_load_deck_") === 0)
                root.activateCursor()
            else if (id === "library_back" || id === "library_collapse")
                root.goBack()
        }
    }

    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_Up) {
            moveCursor(-1)
            event.accepted = true
        } else if (event.key === Qt.Key_Down) {
            moveCursor(1)
            event.accepted = true
        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            activateCursor()
            event.accepted = true
        } else if (event.key === Qt.Key_Right) {
            sourcePane = "services"
            event.accepted = true
        } else if (event.key === Qt.Key_Escape || event.key === Qt.Key_Left) {
            goBack()
            event.accepted = true
        }
    }

    component MediaIcon: UiIcon {
        kind: "computer"
    }

    Item {
        id: browser
        // The page is made of full-height parts that touch and are separated by 1 px lines.
        anchors.fill: parent

        Item {
            id: heading
            width: parent.width; height: 64
            Rectangle {
                anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                height: UiTheme.dividerWidth; color: UiTheme.borderSubtle
            }
            Column {
                x: 20; anchors.verticalCenter: parent.verticalCenter
                spacing: 5
                Text {
                    text: "Sources"; color: UiTheme.textPrimary
                    font.pixelSize: 24; font.weight: Font.DemiBold
                }
                Text {
                    text: qsTr("Choose a location, then open one of its libraries.")
                    color: UiTheme.textSecondary; font.pixelSize: 12
                }
            }
            IconButton {
                anchors.right: parent.right; anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                glyph: "close"
                variant: "ghost"
                Accessible.name: qsTr("Close sources")
                ToolTip.visible: hovered
                ToolTip.text: Accessible.name
                onClicked: root.sourceBackRequested()
            }
        }

        RowLayout {
            anchors.top: heading.bottom
            anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
            spacing: -UiTheme.dividerWidth

            Rectangle {
                id: sourcePanel
                Layout.preferredWidth: Math.min(400, browser.width * 0.34)
                Layout.fillHeight: true
                color: UiTheme.inspectorSurface
                border.color: UiTheme.borderSubtle

                ColumnLayout {
                    anchors.fill: parent; anchors.margins: 8
                    spacing: 4
                    Item {
                        Layout.fillWidth: true; Layout.preferredHeight: 32
                        Text {
                            anchors.left: parent.left; anchors.leftMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("DEVICES & LOCATIONS"); color: UiTheme.textLabel
                            font.pixelSize: 10; font.weight: Font.DemiBold; font.letterSpacing: 1
                        }
                        Text {
                            anchors.right: parent.right; anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: root.devices.length + " USB"
                            color: UiTheme.textLabel; font.pixelSize: 10
                        }
                    }
                    Rectangle {
                        objectName: "localSourceRow"
                        Layout.fillWidth: true; Layout.preferredHeight: 46
                        readonly property bool focused: root.sourcePane === "sources" && root.sourceCursorIndex === 0
                        color: root.sourceCursorIndex === 0 ? root.selectionSurface
                            : localMouse.containsMouse ? UiTheme.surfaceRaised : UiTheme.inspectorInset
                        border.color: focused ? root.selectionAccent : "transparent"
                        radius: UiTheme.controlRadius
                        MediaIcon {
                            anchors.left: parent.left; anchors.leftMargin: 13
                            anchors.verticalCenter: parent.verticalCenter
                            width: 24; height: 24
                            ink: parent.focused ? root.selectionAccent : UiTheme.textSecondary
                        }
                        Column {
                            anchors.left: parent.left; anchors.leftMargin: 52
                            anchors.right: parent.right; anchors.rightMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 4
                            Text {
                                width: parent.width; text: qsTr("Local")
                                color: UiTheme.textPrimary; font.pixelSize: 14; font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text { text: qsTr("This computer"); color: UiTheme.textSecondary; font.pixelSize: 11 }
                        }
                        MouseArea {
                            id: localMouse
                            hoverEnabled: true
                            anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: root.selectSourceItem(0)
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: typeof deviceLibraryManager !== "undefined" && deviceLibraryManager
                              ? (deviceLibraryManager.statusMessage || "") : ""
                        visible: text.length > 0
                        color: UiTheme.textSecondary
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                    ListView {
                        id: deviceList
                        Layout.fillWidth: true; Layout.fillHeight: true
                        clip: true; model: root.devices; spacing: 4
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                        delegate: Rectangle {
                            required property var modelData
                            required property int index
                            readonly property bool focused: root.sourcePane === "sources" && root.sourceCursorIndex === index + 1
                            width: ListView.view.width; height: 46; radius: UiTheme.controlRadius
                            color: root.sourceCursorIndex === index + 1 ? root.selectionSurface
                                : locationMouse.containsMouse ? UiTheme.surfaceRaised : UiTheme.inspectorInset
                            border.color: focused ? root.selectionAccent : "transparent"
                            MediaIcon {
                                kind: "usb"; width: 24; height: 24
                                anchors.left: parent.left; anchors.leftMargin: 13
                                anchors.verticalCenter: parent.verticalCenter
                                ink: parent.focused ? root.selectionAccent : UiTheme.textSecondary
                            }
                            Column {
                                anchors.left: parent.left; anchors.leftMargin: 52
                                anchors.right: deviceAction.left; anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter; spacing: 4
                                Text {
                                    width: parent.width
                                    text: modelData.name || ("USB " + (index + 1))
                                    textFormat: Text.PlainText
                                    color: UiTheme.textPrimary; font.pixelSize: 14; font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Text {
                                    width: parent.width
                                    text: modelData.operationPending ? modelData.status
                                          : modelData.scanning ? qsTr("Scanning library…")
                                          : modelData.libraryAvailable ? qsTr("%n track(s) · USB %1", "", modelData.trackCount || 0).arg(index + 1)
                                          : (modelData.status || qsTr("No supported library"))
                                    textFormat: Text.PlainText
                                    color: UiTheme.textSecondary; font.pixelSize: 10
                                    elide: Text.ElideRight
                                }
                            }
                            UsbDeviceAction {
                                id: deviceAction
                                anchors.right: parent.right
                                anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                width: visible ? 62 : 0
                                height: 32
                                device: modelData
                                onMountRequested: deviceLibraryManager.mountDevice(modelData.id)
                                onEjectRequested: deviceLibraryManager.ejectDevice(modelData.id)
                            }
                            MouseArea {
                                id: locationMouse
                                hoverEnabled: true
                                anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                                anchors.right: deviceAction.left
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.selectSourceItem(index + 1)
                            }
                        }
                        Text {
                            anchors.centerIn: parent; visible: deviceList.count === 0
                            text: "No USB devices connected"
                            color: UiTheme.textLabel; font.pixelSize: 11
                        }
                    }
                }
            }

            Rectangle {
                id: servicePanel
                Layout.fillWidth: true; Layout.fillHeight: true
                color: UiTheme.inspectorSurface
                border.color: UiTheme.borderSubtle
                ColumnLayout {
                    anchors.fill: parent; anchors.margins: 12
                    spacing: 6
                    Text {
                        text: qsTr("AVAILABLE LIBRARIES"); color: UiTheme.textLabel
                        font.pixelSize: 10; font.weight: Font.DemiBold; font.letterSpacing: 1
                    }
                    Text {
                        Layout.fillWidth: true
                        text: root.selectedSourceLabel()
                        textFormat: Text.PlainText
                        color: UiTheme.textPrimary; font.pixelSize: 16; font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: root.serviceCount === 0
                        text: root.selectedDevice && root.selectedDevice.status
                            ? root.selectedDevice.status : qsTr("No supported library is available.")
                        textFormat: Text.PlainText
                        color: UiTheme.textSecondary; font.pixelSize: 12
                        wrapMode: Text.WordWrap
                    }
                    Repeater {
                        model: root.services
                        Item {
                            id: serviceRow
                            required property var modelData
                            required property int index
                            Layout.fillWidth: true
                            Layout.preferredHeight: 46
                            readonly property bool isLocalRb: modelData.id === "local-rb"

                            Button {
                                anchors.fill: parent
                                objectName: serviceRow.index === 0 ? "sourceLibraryRow" : "sourceLibraryRow" + serviceRow.index
                                text: serviceRow.modelData.title
                                emphasized: root.sourcePane === "services" && root.serviceCursorIndex === serviceRow.index
                                enabled: !serviceRow.isLocalRb || (root.localRb
                                    && (root.localRb.locked || root.localRb.libraryAvailable !== false))
                                variant: "outline"
                                rightPadding: serviceRow.isLocalRb ? reloadButton.width + 2 * UiTheme.space2 : leftPadding
                                Accessible.description: serviceRow.modelData.detail
                                ToolTip.visible: hovered && !reloadButton.hovered
                                ToolTip.text: serviceRow.modelData.detail
                                contentItem: RowLayout {
                                    spacing: 10
                                    UiIcon {
                                        Layout.preferredWidth: UiTheme.controlIcon
                                        Layout.preferredHeight: UiTheme.controlIcon
                                        kind: serviceRow.modelData.icon
                                        ink: UiTheme.textSecondary
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2
                                        Text {
                                            Layout.fillWidth: true
                                            text: serviceRow.modelData.title
                                            color: UiTheme.textPrimary
                                            font.family: UiTheme.uiFontFamily
                                            font.pixelSize: UiTheme.fontMetadata + 2
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: serviceRow.modelData.detail
                                            textFormat: Text.PlainText
                                            color: UiTheme.textSecondary
                                            font.family: UiTheme.uiFontFamily
                                            font.pixelSize: UiTheme.fontMetadata
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                                onClicked: root.selectServiceItem(serviceRow.index)
                            }

                            IconButton {
                                id: reloadButton
                                objectName: serviceRow.isLocalRb ? "sourceRbRefresh" : ""
                                visible: serviceRow.isLocalRb
                                anchors.right: parent.right
                                anchors.rightMargin: UiTheme.space2
                                anchors.verticalCenter: parent.verticalCenter
                                glyph: "refresh"
                                variant: "ghost"
                                density: "compact"
                                Accessible.name: qsTr("Refresh RB Library")
                                ToolTip.visible: hovered
                                ToolTip.text: Accessible.name
                                onClicked: deviceLibraryManager.refreshLocalRb()
                            }
                        }
                    }
                    Item { Layout.fillHeight: true }
                }
            }
        }
    }
}
