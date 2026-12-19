import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

Controls.Button {
    id: control
    objectName: "usbDeviceAction"
    required property var device
    signal mountRequested()
    signal ejectRequested()
    property real fillProgress: 0
    readonly property bool pending: !!device && !!device.operationPending
    readonly property bool canMount: !!device && !!device.canMount
    readonly property bool canEject: !!device && !!device.canEject
    readonly property bool canHoldToEject: enabled && visible && canEject
    readonly property string deviceId: device ? device.id || "" : ""

    visible: canMount || canEject || pending
    enabled: !pending && (canMount || canEject)
    implicitHeight: UiTheme.fieldHeight("compact")
    text: pending ? "…" : canMount ? qsTr("Mount") : qsTr("Eject")
    Accessible.name: pending ? (device.status || "USB operation in progress")
                             : canMount ? "Mount USB" : "Hold to eject USB"
    Controls.ToolTip.visible: hovered && canHoldToEject && !pressed
    Controls.ToolTip.text: "Hold to eject"

    function cancelHold() {
        holdFill.stop()
        fillProgress = 0
    }

    onPressed: if (canHoldToEject) holdFill.start()
    onPressedChanged: if (!pressed) cancelHold()
    onCanHoldToEjectChanged: if (!canHoldToEject) cancelHold()
    onDeviceIdChanged: cancelHold()
    onClicked: {
        if (canMount)
            mountRequested()
    }

    NumberAnimation {
        id: holdFill
        target: control
        property: "fillProgress"
        from: 0
        to: 1
        duration: 650
        onFinished: {
            if (control.pressed && control.canHoldToEject)
                control.ejectRequested()
        }
    }

    background: Rectangle {
        radius: UiTheme.controlRadius
        color: UiTheme.controlFill("outline", control.enabled, false, control.hovered, control.down, UiTheme.blue)
        border.color: control.visualFocus ? UiTheme.focus : UiTheme.borderSubtle
        clip: true
        Rectangle {
            x: 1
            y: 1
            height: Math.max(0, parent.height - 2)
            width: Math.max(0, parent.width - 2) * control.fillProgress
            radius: UiTheme.compactRadius
            color: UiTheme.blueDim
        }
    }
    contentItem: Text {
        text: control.text
        color: UiTheme.textPrimary
        font.family: UiTheme.uiFontFamily
        font.pixelSize: 12
        font.weight: Font.Medium
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
}
