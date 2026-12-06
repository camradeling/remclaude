import QtQuick 2.15
import QtQuick.Controls 2.15

Button {
    id: action
    property bool destructive: false
    implicitWidth: Math.max(76, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: 52
    leftPadding: 12
    rightPadding: 12
    font.pixelSize: 16
    font.bold: true

    contentItem: Label {
        text: action.text
        font: action.font
        color: action.enabled ? action.palette.buttonText : action.palette.placeholderText
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: 12
        color: !action.enabled ? action.palette.base
             : action.down ? (action.destructive ? "#754747" : "#4d6080")
             : action.destructive ? "#5a3a3a" : action.palette.button
        border.color: action.visualFocus ? action.palette.highlight : "#44445a"
    }
}
