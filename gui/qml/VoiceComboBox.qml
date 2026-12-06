import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

ComboBox {
    id: control
    Layout.minimumWidth: 0
    implicitHeight: 48
    font.pixelSize: 16
    font.bold: true
    leftPadding: 12
    rightPadding: 36
    indicator: Label {
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        text: "▾"
        color: control.palette.text
    }
    contentItem: Label {
        text: control.displayText
        font: control.font
        color: control.palette.text
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: 10
        color: control.palette.base
        border.color: control.visualFocus ? control.palette.highlight : "#44445a"
    }
    delegate: Component {
        ItemDelegate {
            width: ListView.view.width
            height: 44
            highlighted: index === control.highlightedIndex
            contentItem: Label {
                text: control.textAt(index)
                font: control.font
                color: control.palette.text
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            background: Rectangle {
                radius: 7
                color: parent.highlighted || parent.down ? "#3a4a64" : control.palette.base
            }
        }
    }
    popup: Popup {
        y: control.height + 4
        width: control.width
        padding: 4
        margins: 8
        implicitHeight: Math.min(184, choices.contentHeight + topPadding + bottomPadding)
        contentItem: ListView {
            id: choices
            clip: true
            model: control.delegateModel
            currentIndex: control.highlightedIndex
            ScrollBar.vertical: ScrollBar {}
        }
        background: Rectangle {
            radius: 10
            color: control.palette.base
            border.color: "#44445a"
        }
    }
}
