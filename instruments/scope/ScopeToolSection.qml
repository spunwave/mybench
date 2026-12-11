import QtQuick
import QtQuick.Layouts
import MyBench.Controls

// A flat section of a tool panel: the ChannelCard look (header row with a title, an optional switch
// at the right, form rows below, a closing hairline) spanning the panel edge to edge. Declared
// inside a ToolPanel, whose own padding it cancels.
//     ScopeToolSection { title: qsTr("Time Cursors"); checkable: true; checked: ctl.on
//                        onToggled: on => ctl.on = on
//                        FormRow { label: qsTr("Style"); ComboBox { Layout.fillWidth: true } } }
ChannelCard {
    Layout.fillWidth: true
    Layout.leftMargin: -Theme.spacingM
    Layout.rightMargin: -Theme.spacingM
    Layout.topMargin: -Theme.spacingM / 2
    Layout.bottomMargin: -Theme.spacingM / 2
    color: "transparent"
    checkable: false
    collapseWhenOff: true
}
