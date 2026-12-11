pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Templates as T
import MyBench.Framework

// The toolbar's device button (docs/UI.md §7): a state dot and the device name ("Simulated myDAQ",
// "myDAQ 036CD1C6", "Disconnected — waiting for device"); its DeviceMenu lists the devices and
// the device commands. Switching while instruments run and resetting ask first.
//     DeviceButton { onDeviceInfoRequested: deviceInfo.show(); onSimulatorSettingsRequested: ... }
// Built on the template (own content and background), so platform styles never have to accept
// customized parts; it looks like a MyBench tool button everywhere.
T.ToolButton {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)
    padding: 0
    horizontalPadding: Theme.spacingS
    hoverEnabled: true
    focusPolicy: Qt.TabFocus
    font.pixelSize: Theme.fontSizeBody

    // Name only, no state word (narrow toolbars).
    property bool compact: false
    readonly property alias menu: deviceMenu
    // The device of the focused instrument: the myDAQ for the myDAQ instruments and the Overview, a
    // libmybench device (the PPK2) for an instrument that runs on one.
    readonly property var focused: ConnectedDevices.focusedDevice
    readonly property bool onLmb: focused.kind === "lmb"
    readonly property int otherDevices: Math.max(0, ConnectedDevices.count - (focused.deviceId ? 1 : 0))
    readonly property string label: {
        if (onLmb) {
            if (!focused.deviceId)
                return qsTr("No Device")
            return focused.state === "disconnected" ? qsTr("%1 · disconnected").arg(focused.name) : focused.name
        }
        switch (DeviceHub.connectionState) {
        case DeviceHub.NoDevice:
            return qsTr("No Device")
        case DeviceHub.Disconnected:
            return compact ? qsTr("Disconnected") : qsTr("Disconnected")
        case DeviceHub.Resetting:
            return qsTr("Resetting %1…").arg(deviceName)
        default:
            return deviceName
        }
    }
    readonly property string deviceName: DeviceHub.simulated ? qsTr("Simulated myDAQ")
                                         : DeviceHub.serialNumber.length > 0 ? qsTr("myDAQ %1").arg(DeviceHub.serialNumber)
                                         : DeviceHub.name
    readonly property color stateColor: onLmb ? (focused.state === "connected" ? Theme.positive
                                                 : focused.state === "disconnected" ? Theme.negative : Theme.textTertiary)
                                        : DeviceHub.connectionState === DeviceHub.Connected ? Theme.positive
                                        : DeviceHub.connectionState === DeviceHub.Resetting ? Theme.caution
                                        : DeviceHub.connectionState === DeviceHub.Disconnected ? Theme.negative
                                        : Theme.textTertiary

    signal deviceInfoRequested()
    signal simulatorSettingsRequested()

    // Selects a device, asking first while instruments run.
    function requestSelect(deviceId: string) {
        if (deviceId === DeviceHub.currentId)
            return
        if (InstrumentRegistry.anyRunning) {
            switchConfirm.deviceId = deviceId
            switchConfirm.open()
        } else {
            DeviceHub.select(deviceId)
        }
    }
    function requestReset() {
        resetConfirm.open()
    }

    down: pressed || deviceMenu.visible
    onClicked: deviceMenu.popup(control, 0, control.height)
    Accessible.name: qsTr("Device: %1").arg(label)
    ToolTip.visible: hovered && !deviceMenu.visible
    ToolTip.delay: Theme.toolTipDelay
    ToolTip.text: ConnectedDevices.count > 1 ? ConnectedDevices.overviewText
                : DeviceHub.currentId.length > 0 ? qsTr("%1 · %2").arg(DeviceHub.productType).arg(DeviceHub.backend)
                                                 : qsTr("No device")

    contentItem: RowLayout {
        spacing: Theme.spacingS
        Rectangle {
            implicitWidth: 8
            implicitHeight: 8
            radius: 4
            color: control.stateColor
        }
        Text {
            objectName: "deviceButtonLabel"
            Layout.fillWidth: true
            text: control.label
            color: (control.onLmb ? control.focused.state === "disconnected" : DeviceHub.connectionState === DeviceHub.Disconnected)
                   ? Theme.negative : Theme.text
            font.pixelSize: Theme.fontSizeBody
            font.weight: Font.Medium
            elide: Text.ElideRight
        }
        // More devices are connected: how many, the menu names them.
        Text {
            objectName: "deviceButtonMore"
            visible: control.otherDevices > 0 && !control.compact
            text: qsTr("+%1").arg(control.otherDevices)
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeCaption
            font.features: Theme.tabularFigures
        }
        Icon {
            name: "chevron-down"
            size: 12
            color: Theme.textSecondary
        }
    }

    background: Rectangle {
        implicitWidth: Theme.controlHeight
        implicitHeight: Theme.controlHeight
        radius: Theme.radiusControl
        color: control.down ? Theme.pressedFill : control.hovered ? Theme.hoverFill : "transparent"
        FocusRing { shown: control.visualFocus }
    }

    DeviceMenu {
        id: deviceMenu
        onSelectRequested: deviceId => control.requestSelect(deviceId)
        onResetRequested: control.requestReset()
        onDeviceInfoRequested: control.deviceInfoRequested()
        onSimulatorSettingsRequested: control.simulatorSettingsRequested()
    }

    ConfirmDialog {
        id: switchConfirm
        property string deviceId
        title: qsTr("Switch device?")
        text: qsTr("Running instruments stop")
        acceptText: qsTr("Switch")
        onAccepted: DeviceHub.select(deviceId)
    }
    ConfirmDialog {
        id: resetConfirm
        title: qsTr("Reset %1?").arg(control.deviceName)
        text: qsTr("Outputs to 0 V, lines to inputs")
        acceptText: qsTr("Reset")
        destructive: true
        onAccepted: DeviceHub.reset()
    }
}
