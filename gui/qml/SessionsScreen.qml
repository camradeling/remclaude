import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Item {
    id: screen
    signal done()
    signal switchProfile()

    readonly property color bg:          "#1e1e2e"
    readonly property color surface:     "#2a2a3e"
    readonly property color textPrimary: "#e0e0e0"
    readonly property color textDim:     "#888899"
    readonly property color accent:      "#7b9ac4"
    readonly property color danger:      "#5a3a3a"

    property string pendingDelete: ""
    property string pendingTitle: ""
    property bool pendingHide: false

    Rectangle { anchors.fill: parent; color: bg }

    ColumnLayout {
        anchors { fill: parent; margins: 20 }
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: "Sessions"
                font.pixelSize: 20
                font.bold: true
                color: textPrimary
                Layout.fillWidth: true
            }
            ActionButton {
                text: "Refresh"
                enabled: remote.connected && !remote.busy
                onClicked: remote.refreshSessions()
            }
        }

        // ── Profile these sessions belong to ─────────────────────────────────
        Rectangle {
            visible: profiles.count > 0
            Layout.fillWidth: true
            implicitHeight: 60
            radius: 12
            color: surface
            RowLayout {
                anchors { fill: parent; leftMargin: 12; rightMargin: 12 }
                Label { text: "Profile:"; color: textDim; font.pixelSize: 13 }
                Label {
                    text: profiles.current.name || ""
                    color: textPrimary
                    font.pixelSize: 17
                    font.bold: true
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                ActionButton {
                    text: "Switch"
                    onClicked: screen.switchProfile()
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: surface }

        // ── New session ──────────────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            TextField {
                id: newName
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: 52
                placeholderText: "New session name"
                enabled: remote.connected
                color: textPrimary
                placeholderTextColor: textDim
                font.pixelSize: 14
                background: Rectangle {
                    radius: 6
                    color: surface
                    border.color: newName.activeFocus ? accent : "#44445a"
                    border.width: 1
                }
                Keys.onReturnPressed: createBtn.clicked()
            }

            ActionButton {
                id: createBtn
                text: "Create"
                enabled: remote.connected && !remote.busy && (newName.text + newName.preeditText).trim() !== ""
                onClicked: {
                    if (!enabled) return
                    Qt.inputMethod.commit()   // include Android pre-edit text
                    remote.createSession(newName.text.trim())
                    newName.clear()
                    screen.done()
                }
            }
        }

        // ── List ─────────────────────────────────────────────────────────────
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 6
            model: remote.sessions
            ScrollBar.vertical: ScrollBar {}

            delegate: Rectangle {
                width: list.width
                height: 62
                radius: 8
                readonly property bool isCurrent: modelData.name === remote.currentSession
                color: isCurrent ? "#34345a" : surface
                border.color: isCurrent ? accent : "transparent"
                border.width: 1

                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        remote.selectSession(modelData.name)
                        screen.done()
                    }
                }

                RowLayout {
                    anchors { fill: parent; leftMargin: 12; rightMargin: 4 }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            text: modelData.title || modelData.name
                            color: textPrimary
                            font.pixelSize: 15
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Label {
                            text: "last used: " + (modelData.last_used || "—")
                            color: textDim
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                    ActionButton {
                        Accessible.name: modelData.discovered ? "Hide session" : "Delete session"
                        enabled: !remote.busy
                        onClicked: {
                            screen.pendingDelete = modelData.name
                            screen.pendingTitle = modelData.title || modelData.name
                            screen.pendingHide = modelData.discovered === true
                            confirmDelete.open()
                        }
                        implicitWidth: 44
                        contentItem: Item { Icon { anchors.centerIn: parent; kind: "close"; color: parent.parent.enabled ? textPrimary : textDim } }
                    }
                }
            }

            Label {
                anchors.centerIn: parent
                visible: list.count === 0
                text: remote.connected ? "No sessions yet" : "Not connected"
                color: textDim
                font.pixelSize: 14
            }
        }
    }

    ConfirmDialog {
        id: confirmDelete
        confirmText: screen.pendingHide ? "Hide" : "Delete"
        destructive: !screen.pendingHide
        contentItem: Label {
            wrapMode: Text.WordWrap
            color: screen.textPrimary
            font.pixelSize: 14
            textFormat: Text.PlainText
            text: screen.pendingHide
                  ? "Hide “" + screen.pendingTitle + "” from " + Qt.application.displayName + "?"
                  : "Delete “" + screen.pendingTitle + "” and its transcript from the server?"
        }
        onAccepted: remote.deleteSession(screen.pendingDelete)
    }
}
