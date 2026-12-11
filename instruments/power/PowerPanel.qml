pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import MyBench.Framework
import MyBench.Controls
import MyBench.Plot

// Power Profiler panel (docs/help/power.md), PicoScope-style layout (docs/UI.md §13.8b):
// - pane header: Run / Stop;
// - display: the current over time (min/max per pixel, linear or log, µA/mA axis) and, under it,
//   the logic lines D0..D7 on the same time axis; samples lost on the wire are gaps, not lines;
// - controls: Supply (mode, voltage, DUT power) and Display cards;
// - bottom strip: mean, min, max, charge, energy and the lost samples of the run or of a window.
Item {
    id: root

    required property PowerController controller

    readonly property color currentColor: Theme.signalCh0
    readonly property bool windowBasis: root.controller.statsBasis === 1
    readonly property var timeWindows: [ { text: qsTr("1 s"), seconds: 1 }, { text: qsTr("10 s"), seconds: 10 },
                                         { text: qsTr("1 min"), seconds: 60 }, { text: qsTr("All"), seconds: 0 } ]

    InstrumentPanel {
        id: panel
        objectName: "powerPane"
        anchors.fill: parent
        controller: root.controller
        showRunControls: false
        inspector: []
        // The header's device picker already names the device when there are several.
        displayInfo: root.controller.deviceReady
                     ? (root.controller.deviceCandidates.length > 1
                        ? (root.controller.running && root.controller.sampleRate > 0
                           ? Units.format(root.controller.sampleRate, "S/s", 3) : " ")
                        : root.controller.deviceName)
                     : qsTr("No power profiler")

        headerContent: [
            RunButton {
                objectName: "powerRunButton"
                running: root.controller.running
                busy: root.controller.state === InstrumentController.Stopping
                enabled: root.controller.running || root.controller.canRun
                onToggled: root.controller.toggle()
            }
        ]
        headerSettings: [
            Button {
                objectName: "powerOpenButton"
                text: qsTr("Open…")
                icon.source: Theme.icon("folder-open")
                enabled: !root.controller.running
                focusPolicy: Qt.TabFocus
                ToolTip.visible: hovered
                ToolTip.delay: Theme.toolTipDelay
                ToolTip.text: qsTr("Open a PPK2 capture (.ppk2) to look at it offline")
                onClicked: openCaptureDialog.open()
            },
            Button {
                objectName: "powerSaveButton"
                text: qsTr("Save…")
                icon.source: Theme.icon("save")
                enabled: !root.controller.running && root.controller.hasData
                focusPolicy: Qt.TabFocus
                ToolTip.visible: hovered
                ToolTip.delay: Theme.toolTipDelay
                ToolTip.text: qsTr("Save the record as a PPK2 capture (.ppk2)")
                onClicked: saveCaptureDialog.open()
            },
            Button {
                objectName: "powerClearButton"
                text: qsTr("Clear")
                icon.source: Theme.icon("trash")
                enabled: !root.controller.running && root.controller.hasData
                focusPolicy: Qt.TabFocus
                ToolTip.visible: hovered
                ToolTip.delay: Theme.toolTipDelay
                ToolTip.text: qsTr("Clear the record")
                onClicked: root.controller.clearRecord()
            }
        ]

        Item {
            id: display
            objectName: "powerDisplay"
            anchors.fill: parent

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.spacingXs

                TrendView {
                    id: trend
                    objectName: "powerTrend"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 200
                    windows: root.timeWindows
                    windowIndex: root.controller.timeWindow
                    minimumSpan: 1
                    epochAxis: false
                    onWindowActivated: index => root.controller.timeWindow = index
                    onClearRequested: root.controller.clearRecord()
                    buffers: [root.controller.current]
                    plot.objectName: "powerPlot"
                    function fitLog() {
                        if (root.controller.logScale)
                            plot.yAxis.setRange(root.controller.logRangeMin, root.controller.logRangeMax)
                    }
                    plot.xAxis.unit: "s"
                    plot.xAxis.unitInLabels: true
                    plot.yAxis.unit: "A"
                    plot.yAxis.unitInLabels: true
                    plot.yAxis.autoScale: !root.controller.logScale
                    // A log axis is fitted to the decades of the run, not to the (zero-containing) samples.
                    Connections {
                        target: root.controller
                        function onStatsChanged() { trend.fitLog() }
                        function onLogScaleChanged() { trend.fitLog() }
                    }
                    plot.yAxis.autoScaleMargin: 0.15
                    plot.yAxis.minimumSpan: 1e-6
                    plot.yAxis.scale: root.controller.logScale ? PlotAxis.Log : PlotAxis.Linear
                    plot.leftMargin: Math.max(plot.implicitLeftMargin, lanes.implicitLeftMargin)
                    plot.xLabelsVisible: !lanes.visible
                    PlotTrace {
                        buffer: root.controller.current
                        unit: "A"
                        color: root.currentColor
                        width: 1.4
                    }
                    PlotRegion {
                        visible: root.windowBasis
                        from: root.controller.selectionFrom
                        to: root.controller.selectionTo
                        color: Theme.alpha(Theme.accent, 0.14)
                        draggable: true
                        resizable: true
                        onMoved: (f, t) => root.controller.setSelection(f, t)
                    }
                }

                BenchPlot {
                    id: lanes
                    objectName: "powerLogic"
                    visible: root.controller.hasLogic && root.controller.showLogic
                    Layout.fillWidth: true
                    Layout.preferredHeight: 150
                    Layout.minimumHeight: 110
                    xAxis: trend.plot.xAxis
                    yAxis { min: 0; max: 8; divisions: 8; minorTicks: 0; inverted: true; labelsVisible: false
                            interactive: false; minorGridVisible: false }
                    leftMargin: trend.plot.leftMargin
                    tools: false
                    PlotLogicTrace {
                        buffer: root.controller.logic
                        laneNames: ["D0", "D1", "D2", "D3", "D4", "D5", "D6", "D7"]
                        laneColors: [lanes.paletteColor(0), lanes.paletteColor(1), lanes.paletteColor(2), lanes.paletteColor(3),
                                     lanes.paletteColor(4), lanes.paletteColor(5), lanes.paletteColor(6), lanes.paletteColor(7)]
                    }
                }
            }
        }

        banners: [
            Banner {
                objectName: "powerDutOffBanner"
                visible: root.controller.running && root.controller.hasSupply && !root.controller.dutPower
                text: qsTr("DUT power is off: no current flows")
            }
        ]

        controls: [
            ChannelCard {
                objectName: "powerSupplyCard"
                Layout.fillWidth: true
                title: qsTr("Supply")
                subtitle: root.controller.supplyMode === PowerController.Source ? qsTr("Source") : qsTr("Ammeter")
                checkable: false
                color: "transparent"
                enabled: root.controller.deviceReady && root.controller.hasSupply

                FormRow {
                    label: qsTr("Mode")
                    SegmentedControl {
                        objectName: "powerMode"
                        Layout.fillWidth: true
                        stretch: true
                        model: [ { text: qsTr("Ammeter"), toolTip: qsTr("The DUT has its own supply; only the current is measured") },
                                 { text: qsTr("Source"), toolTip: qsTr("The profiler supplies the DUT") } ]
                        currentIndex: root.controller.supplyMode
                        onActivated: i => root.controller.supplyMode = i
                    }
                }
                KnobField {
                    objectName: "powerVoltage"
                    Layout.fillWidth: true
                    label: root.controller.supplyMode === PowerController.Source ? qsTr("Supply voltage") : qsTr("DUT voltage")
                    unit: "V"
                    digits: 3
                    from: root.controller.voltageMinimum
                    to: root.controller.voltageMaximum
                    stepSize: root.controller.voltageStep > 0 ? root.controller.voltageStep : 0.1
                    defaultValue: 3.3
                    value: root.controller.voltage
                    toolTip: root.controller.supplyMode === PowerController.Source
                             ? qsTr("Voltage the profiler supplies") : qsTr("Voltage of the DUT: used for the current and the energy")
                    onValueModified: v => root.controller.voltage = v
                }
                ToggleSwitch {
                    objectName: "powerDut"
                    Layout.fillWidth: true
                    text: qsTr("DUT power")
                    checked: root.controller.dutPower
                    onToggled: {
                        if (checked && !root.controller.dutPowerConfirmed) {
                            checked = Qt.binding(() => root.controller.dutPower)   // stays off until confirmed
                            dutConfirm.open()
                        } else {
                            root.controller.dutPower = checked
                        }
                    }
                    ToolTip.visible: hovered
                    ToolTip.delay: Theme.toolTipDelay
                    ToolTip.text: root.controller.supplyMode === PowerController.Source
                                  ? qsTr("Connect the supply to the DUT") : qsTr("Connect the DUT to the measurement path")
                }
            },

            ChannelCard {
                objectName: "powerDisplayCard"
                Layout.fillWidth: true
                title: qsTr("Display")
                checkable: false
                color: "transparent"

                FormRow {
                    label: qsTr("Scale")
                    SegmentedControl {
                        objectName: "powerScale"
                        Layout.fillWidth: true
                        stretch: true
                        model: [qsTr("Linear"), qsTr("Log")]
                        currentIndex: root.controller.logScale ? 1 : 0
                        onActivated: i => root.controller.logScale = i === 1
                    }
                }
                FormRow {
                    label: qsTr("Statistics")
                    SegmentedControl {
                        objectName: "powerBasis"
                        Layout.fillWidth: true
                        stretch: true
                        model: [ { text: qsTr("Run"), toolTip: qsTr("The whole run") },
                                 { text: qsTr("Window"), toolTip: qsTr("The selected window of the record") } ]
                        currentIndex: root.controller.statsBasis
                        onActivated: i => root.controller.statsBasis = i
                    }
                }
                ToggleSwitch {
                    objectName: "powerShowLogic"
                    Layout.fillWidth: true
                    visible: root.controller.hasLogic
                    text: qsTr("Logic lines")
                    checked: root.controller.showLogic
                    onToggled: root.controller.showLogic = checked
                }
            }
        ]

        measurements: [
            MeasurementStrip {
                objectName: "powerStatistics"
                // A fixed model: the cards stay while the values change.
                Repeater {
                    model: 6
                    delegate: MeasurementCard {
                        required property int index
                        title: [qsTr("Mean"), qsTr("Min"), qsTr("Max"), qsTr("Charge"), qsTr("Energy"), qsTr("Lost")][index]
                        color: index === 5 && root.controller.lostSamples > 0 ? Theme.warning : root.currentColor
                        value: {
                            const c = root.controller
                            switch (index) {
                            case 0: return isNaN(c.meanCurrent) ? "" : Units.format(c.meanCurrent, "A", 4)
                            case 1: return isNaN(c.minCurrent) ? "" : Units.format(c.minCurrent, "A", 4)
                            case 2: return isNaN(c.maxCurrent) ? "" : Units.format(c.maxCurrent, "A", 4)
                            case 3: return isNaN(c.charge) ? "" : c.chargeText
                            case 4: return isNaN(c.energy) ? "" : c.energyText
                            default: return c.lostSamples > 0 ? qsTr("%1 · %n gap(s)", "", c.gapCount).arg(Number(c.lostSamples)) : (c.duration > 0 ? qsTr("none") : "")
                            }
                        }
                        stats: null
                        removable: false
                    }
                }
            }
        ]
    }

    ConfirmDialog {
        id: dutConfirm
        objectName: "powerDutConfirm"
        title: qsTr("Power the circuit?")
        text: root.controller.supplyMode === PowerController.Source
              ? qsTr("This powers the connected circuit from the PPK2 at %1.").arg(Units.format(root.controller.voltage, "V", 3))
              : qsTr("This connects the circuit to the PPK2's measurement path at %1.").arg(Units.format(root.controller.voltage, "V", 3))
        acceptText: qsTr("Power On")
        onAccepted: {
            root.controller.confirmDutPower()
            root.controller.dutPower = true
        }
    }
    FileDialog {
        id: saveCaptureDialog
        objectName: "powerSaveDialog"
        title: qsTr("Save Capture")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "ppk2"
        nameFilters: [qsTr("PPK2 capture (*.ppk2)")]
        currentFolder: DataExport.lastFolderFor("ppk2")
        selectedFile: DataExport.suggestedFileUrl("power", "ppk2")
        onAccepted: {
            if (!root.controller.saveCapture(selectedFile))
                Notifications.notify(Notifications.Error, qsTr("Could not save the capture"), root.controller.lastFileError())
        }
    }
    FileDialog {
        id: openCaptureDialog
        objectName: "powerOpenDialog"
        title: qsTr("Open Capture")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("PPK2 capture (*.ppk2)")]
        currentFolder: DataExport.lastFolderFor("ppk2")
        onAccepted: {
            if (!root.controller.openCapture(selectedFile))
                Notifications.notify(Notifications.Error, qsTr("Could not open the capture"), root.controller.lastFileError())
        }
    }
}
