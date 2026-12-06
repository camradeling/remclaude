import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "status.js" as StatusUtil

// All profiles: tap to switch, ⋮ for edit / duplicate / delete.
Item {
    id: screen
    signal done()                     // back
    signal edit(string profileId)     // "" = new profile

    readonly property color bg:          "#1e1e2e"
    readonly property color surface:     "#2a2a3e"
    readonly property color textPrimary: "#e0e0e0"
    readonly property color textDim:     "#888899"
    readonly property color accent:      "#7b9ac4"

    property string menuId: ""

    Rectangle { anchors.fill: parent; color: bg }

    ColumnLayout {
        anchors { fill: parent; margins: 20; topMargin: 16 }
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            ActionButton {
                text: "Back"
                onClicked: screen.done()
            }
            Label {
                text: "Profiles"
                font.pixelSize: 20
                font.bold: true
                color: textPrimary
                Layout.fillWidth: true
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: surface }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 6
            model: profiles.profiles
            ScrollBar.vertical: ScrollBar {}

            delegate: Rectangle {
                width: list.width
                height: 60
                radius: 8
                readonly property bool isCurrent: modelData.id === profiles.currentId
                readonly property var st: StatusUtil.stateOf(remote.profileStates, modelData.id)
                color: isCurrent ? "#34345a" : surface
                border.color: isCurrent ? accent : "transparent"
                border.width: 1

                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        profiles.setCurrent(modelData.id)
                        screen.done()
                    }
                }

                RowLayout {
                    anchors { fill: parent; leftMargin: 12; rightMargin: 4 }
                    spacing: 10
                    Rectangle {
                        width: 10; height: 10; radius: 5
                        color: StatusUtil.dotColor(st)
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            text: modelData.name
                            color: textPrimary
                            font.pixelSize: 17
                            font.bold: true
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Label {
                            text: (modelData.user || "?") + "@" + (modelData.host || "?") + ":" +
                                  modelData.sshPort + " → " + modelData.remotePort
                            color: textDim
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                    Rectangle {
                        visible: st.unread > 0
                        width: Math.max(20, badgeText.implicitWidth + 10); height: 20; radius: 10
                        color: accent
                        Label { id: badgeText; anchors.centerIn: parent; text: st.unread
                                color: "#1e1e2e"; font.pixelSize: 11; font.bold: true }
                    }
                    ActionButton {
                        implicitWidth: 44
                        Accessible.name: "Profile actions"
                        onClicked: {
                            screen.menuId = modelData.id
                            rowMenu.popup()
                        }
                        contentItem: Item { Icon { anchors.centerIn: parent; kind: "more"; color: textPrimary } }
                    }
                }
            }

            Label {
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                visible: list.count === 0
                text: "No profiles yet. A profile is one remai server and the " +
                      "credentials to reach it."
                color: textDim
                font.pixelSize: 14
            }
        }

        ActionButton {
            text: "New profile"
            Layout.fillWidth: true
            onClicked: screen.edit("")
        }
    }

    component ProfileMenuItem: MenuItem {
        id: item
        implicitHeight: 48
        font.pixelSize: 16
        font.bold: true
        contentItem: Label {
            text: item.text
            font: item.font
            color: screen.textPrimary
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: 8
            color: item.highlighted ? item.palette.button : screen.surface
        }
    }

    Menu {
        id: rowMenu
        padding: 6
        background: Rectangle { radius: 12; color: screen.surface; border.color: "#44445a" }
        ProfileMenuItem { text: "Edit"; onTriggered: screen.edit(screen.menuId) }
        ProfileMenuItem {
            text: "Duplicate"
            onTriggered: screen.edit(profiles.duplicate(screen.menuId))
        }
        ProfileMenuItem { text: "Delete"; onTriggered: confirmDelete.open() }
    }

    ConfirmDialog {
        id: confirmDelete
        confirmText: "Delete"
        destructive: true
        contentItem: Label {
            wrapMode: Text.WordWrap
            color: screen.textPrimary
            font.pixelSize: 14
            textFormat: Text.StyledText
            text: "<b>Delete profile “" + (profiles.profile(screen.menuId).name || "") + "”?</b><br><br>" +
                  "Its local chat history and its folder (including any key and token in it) " +
                  "are deleted from this device. Sessions on the server are not touched."
        }
        onAccepted: profiles.remove(screen.menuId)
    }
}
