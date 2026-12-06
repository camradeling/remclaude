import QtQuick 2.15
import QtQuick.Controls 2.15

Dialog {
    id: confirmation
    property string confirmText: "Confirm"
    property bool destructive: false
    anchors.centerIn: parent
    width: Math.min(parent.width - 32, 340)
    padding: 16
    modal: true

    background: Rectangle {
        radius: 14
        color: confirmation.palette.window
        border.color: "#44445a"
    }
    footer: DialogButtonBox {
        spacing: 8
        padding: 12
        alignment: Qt.AlignRight
        ActionButton {
            text: "Cancel"
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
        ActionButton {
            text: confirmation.confirmText
            destructive: confirmation.destructive
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
        }
    }
}
