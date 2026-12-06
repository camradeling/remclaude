import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "status.js" as StatusUtil

// Right drawer, first page: the current profile's connection and app-level
// actions. Profile editing lives in ProfileEditor / ProfilesScreen.
Item {
    id: screen
    signal done()
    signal openProfiles()
    signal editProfile(string profileId)

    readonly property color bg:          "#1e1e2e"
    readonly property color surface:     "#2a2a3e"
    readonly property color textPrimary: "#e0e0e0"
    readonly property color textDim:     "#888899"
    readonly property color accent:      "#7b9ac4"

    readonly property var cur: profiles.current
    readonly property var st: StatusUtil.stateOf(remote.profileStates, profiles.currentId)

    Rectangle { anchors.fill: parent; color: bg }


    component SettingsButton: ActionButton {
        Layout.alignment: Qt.AlignHCenter
        Layout.preferredWidth: Math.min(180, col.width)
        Layout.preferredHeight: 56
    }

    Flickable {
        anchors.fill: parent
        contentWidth: width
        contentHeight: col.height + 48
        clip: true
        ScrollIndicator.vertical: ScrollIndicator {}

        ColumnLayout {
            id: col
            x: 16; y: 20
            width: screen.width - 32
            spacing: 10

            Label {
                text: "Settings"
                font.pixelSize: 20
                font.bold: true
                color: textPrimary
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: surface }

            // ── Current profile ──────────────────────────────────────────────
            Label { text: "Profile"; color: textDim; font.pixelSize: 12 }

            ColumnLayout {
                visible: profiles.count > 0
                Layout.fillWidth: true
                spacing: 4
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle { width: 10; height: 10; radius: 5; color: StatusUtil.dotColor(st) }
                    Label {
                        text: cur.name || ""
                        color: textPrimary
                        font.pixelSize: 18
                        font.bold: true
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
                Label {
                    text: (cur.user || "?") + "@" + (cur.host || "?") + ":" + cur.sshPort +
                          " → " + cur.remoteHost + ":" + cur.remotePort
                    color: textDim
                    font.pixelSize: 12
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Label {
                    text: StatusUtil.describe(st)
                    color: st.error ? "#c07070" : textDim
                    font.pixelSize: 12
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            Label {
                visible: profiles.count === 0
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: "No profile yet. Create one to connect to a remai server."
                color: textDim
                font.pixelSize: 13
            }

            SettingsButton {
                visible: profiles.count > 0
                text: remote.connected ? "Reconnect" : "Connect"
                enabled: !remote.busy
                onClicked: {
                    remote.connectToServer()
                    screen.done()
                }
            }

            SettingsButton {
                visible: remote.connected
                text: "Disconnect"
                onClicked: remote.disconnectFromServer()
            }

            SettingsButton {
                text: profiles.count > 0 ? "Edit profile" : "Create profile"
                onClicked: screen.editProfile(profiles.currentId)
            }

            SettingsButton {
                text: "All profiles…"
                onClicked: screen.openProfiles()
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: surface }

            SettingsButton {
                text: "Clear history"
                Accessible.description: "Clear this session’s local history"
                enabled: remote.currentSession !== ""
                destructive: true
                onClicked: {
                    remote.clearHistory()
                    screen.done()
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WrapAnywhere
                text: "App data folder:\n" + remote.dataDir
                color: textDim
                font.pixelSize: 11
            }
        }
    }
}
