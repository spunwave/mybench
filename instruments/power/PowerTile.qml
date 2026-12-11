import QtQuick
import MyBench.Framework
import MyBench.Controls
import MyBench.Plot

// Overview tile of the Power Profiler (content only; the shell draws title, state and Run/Stop):
// the mean current of the run and the supply, with a bare trace of the latest second.
Item {
    id: root

    required property PowerController controller

    TileBody {
        anchors.fill: parent
        screenShown: root.controller.running || root.controller.hasData

        TileStat {
            big: true
            label: qsTr("Mean current")
            value: isNaN(root.controller.meanCurrent) ? "—" : Units.format(root.controller.meanCurrent, "A", 3)
            stale: !root.controller.running
        }
        TileStat {
            label: root.controller.supplyMode === PowerController.Source ? qsTr("Source") : qsTr("Ammeter")
            value: Units.format(root.controller.voltage, "V", 3)
        }

        TileStat {
            visible: root.controller.running && root.controller.hasSupply && !root.controller.dutPower
            label: qsTr("DUT power")
            value: qsTr("Off")
        }

        screen: BenchPlot {
            id: plot
            anchors.fill: parent
            bare: true
            placeholderText: ""
            xAxis { follow: true; labelsVisible: false; gridVisible: false }
            yAxis { autoScale: true; minimumSpan: 1e-6; labelsVisible: false; gridVisible: false }
            Connections {
                target: root.controller.current
                function onChanged() {
                    const hi = root.controller.current.xMaximum()
                    if (!isNaN(hi))
                        plot.xAxis.setRange(hi - 1, hi)
                }
            }
            PlotTrace { buffer: root.controller.current; color: Theme.signalCh0; width: 1.4 }
        }
    }
}
