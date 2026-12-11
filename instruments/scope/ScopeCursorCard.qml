import QtQuick
import MyBench.Controls

// The readout of a cursor pair in the measurement strip, a MeasurementCard: the two cursor colours as
// tags in the caption row (C1, C2 / H1, H2), the main difference as the value (Δt or ΔV) and up to
// four labelled figures beside it (1/Δt, ΔV, C1, C2 …), two per row.
//     ScopeCursorCard { names: ["C1", "C2"]; title: qsTr("on CH0"); value: "1.25 ms"
//                       items: [{ name: "1/Δt", text: "800 Hz" }, { name: "ΔV", text: "1.2 V" }] }
MeasurementCard {
    id: card

    property var names: ["C1", "C2"]
    property color color1: Theme.cursor1
    property color color2: Theme.cursor2

    swatch: false
    removable: false
    chips: [{ name: names[0], color: color1 }, { name: names[1], color: color2 }]
}
