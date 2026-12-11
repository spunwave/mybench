pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import MyBench.Framework

// The Device menu (docs/UI.md §7 toolbar device button, §9 "Device" menu): the devices (radio),
// Simulated Device, Rescan, Reset Device…, Device Info…, Simulator Settings…. Content only: the
// owner confirms switching and resetting (DeviceButton does it; a menu bar can call the
// DeviceButton's requestSelect()/requestReset(), or confirm on its own).
//     MenuBar { DeviceMenu { title: qsTr("&Device"); onSelectRequested: id => button.requestSelect(id) ... } }
//     DeviceMenu { id: menu }  menu.popup(button, 0, button.height)
Menu {
    id: menu

    signal selectRequested(string deviceId)
    signal resetRequested()
    signal deviceInfoRequested()
    signal simulatorSettingsRequested()

    title: qsTr("Device")
    popupType: Theme.inlinePopups ? Popup.Item : Popup.Native

    // Devices (inserted at the top; native menus ignore `visible`, entries come and go).
    Instantiator {
        id: devices
        model: DeviceHub.devices
        delegate: MenuItem {
            required property string deviceId
            required property string displayName
            required property string serialNumber
            required property bool simulated
            required property bool connected
            text: displayName
            checkable: true
            checked: deviceId === DeviceHub.currentId
            enabled: connected
            onTriggered: {
                checked = Qt.binding(() => deviceId === DeviceHub.currentId)
                menu.selectRequested(deviceId)
            }
        }
        onObjectAdded: (index, object) => menu.insertItem(index, object as Item)
        onObjectRemoved: (index, object) => menu.removeItem(object as Item)
    }
    Instantiator {
        model: DeviceHub.devices.count === 0 && DeviceHub.unavailableCount === 0 && LmbHub.devices.count === 0 ? 1 : 0
        delegate: MenuItem {
            text: qsTr("No Device Found")
            enabled: false
        }
        onObjectAdded: (index, object) => menu.insertItem(0, object as Item)
        onObjectRemoved: (index, object) => menu.removeItem(object as Item)
    }
    // A myDAQ that is attached but cannot be opened: the state, then the way out (help page).
    Instantiator {
        model: DeviceHub.unavailable
        delegate: MenuItem {
            required property var modelData
            text: qsTr("myDAQ · Not available")
            enabled: false
            ToolTip.visible: hovered
            ToolTip.delay: Theme.toolTipDelay
            ToolTip.text: modelData.hint
        }
        onObjectAdded: (index, object) => menu.insertItem(menu.indexOfItem(listEnd), object as Item)
        onObjectRemoved: (index, object) => menu.removeItem(object as Item)
    }
    Instantiator {
        model: DeviceHub.unavailable
        delegate: MenuItem {
            required property var modelData
            text: qsTr("How to Fix: %1").arg(modelData.label)
            ToolTip.visible: hovered
            ToolTip.delay: Theme.toolTipDelay
            ToolTip.text: modelData.hint
            onTriggered: Help.show(modelData.helpTopic)
        }
        onObjectAdded: (index, object) => menu.insertItem(menu.indexOfItem(listEnd), object as Item)
        onObjectRemoved: (index, object) => menu.removeItem(object as Item)
    }
    // Devices of libmybench (power profilers...), listed next to the myDAQ: each is open while selected,
    // the instruments that need its facets use it. Selecting one does not touch the myDAQ.
    Instantiator {
        model: LmbHub.devices
        delegate: MenuItem {
            required property string deviceId
            required property string displayName
            required property bool simulated
            required property bool connected
            // "Simulated PPK2 · streaming 100 kS/s" while an instrument uses it.
            readonly property string activity: ConnectedDevices.revision >= 0 ? ConnectedDevices.activity(deviceId) : ""
            text: activity.length > 0 ? qsTr("%1 · %2").arg(displayName).arg(activity) : displayName
            checkable: true
            checked: deviceId === LmbHub.currentId
            enabled: connected
            ToolTip.visible: hovered && LmbHub.lastError.length > 0 && checked
            ToolTip.delay: Theme.toolTipDelay
            ToolTip.text: LmbHub.lastError
            onTriggered: {
                checked = Qt.binding(() => deviceId === LmbHub.currentId)
                LmbHub.select(deviceId)
            }
        }
        onObjectAdded: (index, object) => menu.insertItem(menu.indexOfItem(listEnd), object as Item)
        onObjectRemoved: (index, object) => menu.removeItem(object as Item)
    }
    MenuSeparator { id: listEnd }
    Instantiator {
        model: DeviceHub.simulatorAvailable ? 1 : 0
        delegate: MenuItem {
            text: qsTr("Simulated Device")
            checkable: true
            checked: DeviceHub.simulatorPlugged
            onTriggered: DeviceHub.simulatorPlugged = !DeviceHub.simulatorPlugged
        }
        onObjectAdded: (index, object) => menu.insertItem(menu.indexOfItem(rescanItem), object as Item)
        onObjectRemoved: (index, object) => menu.removeItem(object as Item)
    }
    MenuItem {
        id: rescanItem
        text: qsTr("Rescan")
        onTriggered: DeviceHub.rescan()
    }
    MenuSeparator {}
    MenuItem {
        text: qsTr("Reset Device…")
        enabled: DeviceHub.connected && !DeviceHub.resetting && !InstrumentRegistry.anyRunning
        onTriggered: menu.resetRequested()
    }
    MenuItem {
        text: qsTr("Device Info…")
        enabled: DeviceHub.currentId.length > 0
        onTriggered: menu.deviceInfoRequested()
    }
    Instantiator {
        model: DeviceHub.simulatorAvailable ? 1 : 0
        delegate: MenuItem {
            text: qsTr("Simulator Settings…")
            onTriggered: menu.simulatorSettingsRequested()
        }
        onObjectAdded: (index, object) => menu.addItem(object as Item)
        onObjectRemoved: (index, object) => menu.removeItem(object as Item)
    }

    function indexOfItem(item: Item): int {
        for (let i = 0; i < count; ++i) {
            if (itemAt(i) === item)
                return i
        }
        return count
    }
}
