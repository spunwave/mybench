import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MyBench.Framework
import MyBench.Controls

// The content of the Device Info window: identity, state and capabilities of the current device,
// and which instrument uses which part of it.
Rectangle {
    id: pane

    implicitWidth: 440
    implicitHeight: grid.implicitHeight + 2 * Theme.spacingXl
    color: Theme.window

    component Label: Text {
        Layout.alignment: Qt.AlignTop
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSizeBody
    }
    component Value: Text {
        Layout.fillWidth: true
        color: Theme.text
        font.pixelSize: Theme.fontSizeBody
        wrapMode: Text.WordWrap
    }

    ResourceChips {
        id: resourceChips
        visible: false
        textForm: true
    }

    GridLayout {
        id: grid
        x: Theme.spacingXl
        y: Theme.spacingXl
        width: pane.width - 2 * Theme.spacingXl
        columns: 2
        columnSpacing: Theme.spacingL
        rowSpacing: Theme.spacingS

        Label { text: qsTr("Name") }
        Value { text: DeviceHub.name || "—" }
        Label { text: qsTr("State") }
        Value {
            text: DeviceHub.connectionState === DeviceHub.Connected ? qsTr("Connected")
                : DeviceHub.connectionState === DeviceHub.Resetting ? qsTr("Resetting…")
                : DeviceHub.connectionState === DeviceHub.Disconnected ? qsTr("Disconnected") : qsTr("No device")
        }
        Label { text: qsTr("Product") }
        Value { text: DeviceHub.productType || "—" }
        Label { text: qsTr("Serial number") }
        Value { text: DeviceHub.serialNumber || "—"; font.family: Theme.monoFamily }
        Label { text: qsTr("Device id") }
        Value { text: DeviceHub.currentId || "—"; font.family: Theme.monoFamily }
        Label { text: qsTr("Connection") }
        Value { text: DeviceHub.simulated ? qsTr("Simulated") : (DeviceHub.backend || "—") }
        Label { text: qsTr("Analog input") }
        Value {
            text: DeviceHub.maxAiRate > 0 ? qsTr("%1 per channel").arg(Units.format(DeviceHub.maxAiRate, "S/s")) : "—"
            font.features: Theme.tabularFigures
        }
        Label { text: qsTr("Analog output") }
        Value {
            text: DeviceHub.maxAoRate > 0 ? qsTr("%1 per channel").arg(Units.format(DeviceHub.maxAoRate, "S/s")) : "—"
            font.features: Theme.tabularFigures
        }
        Label { text: qsTr("In use") }
        Value { text: resourceChips.summaryText.length > 0 ? resourceChips.summaryText : qsTr("Nothing") }

        // Self-test (read-only, like NI MAX's): stops the instruments, checks that every part answers.
        Label { text: qsTr("Self-test") }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingS
            Button {
                objectName: "deviceInfoSelfTest"
                text: DeviceHub.selfTesting ? qsTr("Testing…") : qsTr("Run Self-Test")
                enabled: DeviceHub.connected && !DeviceHub.selfTesting && !DeviceHub.resetting
                onClicked: DeviceHub.selfTest()
            }
            Value {
                visible: DeviceHub.selfTestChecks.length > 0 && !DeviceHub.selfTesting
                text: DeviceHub.selfTestChecks.every(c => c.ok) ? qsTr("Passed") : qsTr("Failed")
                color: DeviceHub.selfTestChecks.every(c => c.ok) ? Theme.positive : Theme.negative
            }
        }
        Repeater {
            model: DeviceHub.selfTesting ? [] : DeviceHub.selfTestChecks
            delegate: Value {
                required property var modelData
                Layout.columnSpan: 2
                objectName: "deviceInfoSelfTestCheck"
                text: (modelData.ok ? "✓ " : "✗ ") + modelData.name + ": " + modelData.detail
                color: modelData.ok ? Theme.text : Theme.negative
            }
        }

        // Calibration, read-only: what the device's stored calibration contains. mybench applies it to
        // every reading and never writes it.
        Label { text: qsTr("Calibration") }
        Value {
            objectName: "deviceInfoCalibrationStatus"
            text: !DeviceCalibration.available ? qsTr("Not available")
                  : (DeviceCalibration.simulated ? qsTr("Simulated block · ") : "") + DeviceCalibration.statusText
            color: !DeviceCalibration.available ? Theme.textSecondary
                   : DeviceCalibration.statusOk ? Theme.positive : Theme.negative
        }
        Label { visible: DeviceCalibration.available; text: qsTr("Calibrated") }
        Value {
            visible: DeviceCalibration.available
            objectName: "deviceInfoCalibrationDates"
            text: qsTr("AI and AO %1 · multimeter %2").arg(DeviceCalibration.aiAoDate || "—").arg(DeviceCalibration.dmmDate || "—")
                  + (DeviceCalibration.userInfo.length > 0 ? " · " + DeviceCalibration.userInfo : "")
            font.features: Theme.tabularFigures
        }
        Value {
            Layout.columnSpan: 2
            objectName: "deviceInfoCalibrationPolicy"
            text: DeviceCalibration.policyText
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeCaption
        }
        Flickable {
            id: calibrationTable
            objectName: "deviceInfoCalibrationTable"
            visible: DeviceCalibration.available
            Layout.columnSpan: 2
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 170)
            contentWidth: width
            contentHeight: tableGrid.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}

            // One header per section, then name | gain | offset.
            readonly property var lines: {
                const out = [{ header: false, title: true, name: qsTr("Constant"), gain: qsTr("Gain"), offset: qsTr("Offset") }]
                let section = ""
                for (const row of DeviceCalibration.rows) {
                    if (row.section !== section) {
                        section = row.section
                        out.push({ header: true, name: row.section, gain: row.formula, offset: "" })
                    }
                    out.push({ header: false, name: row.name, gain: row.gainText, offset: row.offsetText })
                }
                return out
            }

            GridLayout {
                id: tableGrid
                width: calibrationTable.width - Theme.spacingM
                columns: 3
                columnSpacing: Theme.spacingM
                rowSpacing: 2
                Repeater {
                    model: calibrationTable.lines
                    delegate: Item {
                        id: cell
                        required property var modelData
                        required property int index
                        Layout.columnSpan: 3
                        Layout.fillWidth: true
                        implicitHeight: lineRow.implicitHeight + (modelData.header ? Theme.spacingS : 0)
                        Row {
                            id: lineRow
                            anchors.bottom: parent.bottom
                            spacing: Theme.spacingM
                            width: parent.width
                            Text {
                                width: cell.modelData.header ? parent.width : 110
                                text: cell.modelData.header ? cell.modelData.name + "  ·  " + cell.modelData.gain : cell.modelData.name
                                color: cell.modelData.header ? Theme.textSecondary : cell.modelData.title === true ? Theme.textTertiary : Theme.text
                                font.pixelSize: cell.modelData.header ? Theme.fontSizeCaption : Theme.fontSizeBody
                                font.bold: cell.modelData.header
                                elide: Text.ElideRight
                            }
                            Text {
                                visible: !cell.modelData.header
                                width: (parent.width - 110 - 2 * Theme.spacingM) / 2
                                text: cell.modelData.gain
                                color: cell.modelData.title === true ? Theme.textTertiary : Theme.text
                                font.pixelSize: Theme.fontSizeBody
                                font.family: Theme.monoFamily
                            }
                            Text {
                                visible: !cell.modelData.header
                                width: (parent.width - 110 - 2 * Theme.spacingM) / 2
                                text: cell.modelData.offset
                                color: cell.modelData.title === true ? Theme.textTertiary : Theme.text
                                font.pixelSize: Theme.fontSizeBody
                                font.family: Theme.monoFamily
                            }
                        }
                    }
                }
            }
        }
        Value {
            Layout.columnSpan: 2
            visible: DeviceCalibration.available
            objectName: "deviceInfoCalibrationMissing"
            text: qsTr("Not shown (the device API does not pass it on): %1.").arg(DeviceCalibration.missing.join("; "))
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeCaption
        }
    }
}
