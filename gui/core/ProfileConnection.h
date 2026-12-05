#pragma once

#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QVariantList>

class SshWorker;
class ProfileStore;

// One live connection to one profile's remclaude server, on its own SSH
// worker thread. All profiles that have been opened keep one of these, so
// switching profiles in the UI is instant and replies keep arriving for
// profiles that are not on screen.
//
// Prompts carry a req_id that is saved to <dataDir>/pending/<profile>.json
// before sending. If the connection dies while Claude works, the reply is
// collected later with the server's "results" command (after a reconnect,
// on the periodic heartbeat, on app resume, or at the next start).
class ProfileConnection : public QObject
{
    Q_OBJECT
public:
    // An empty profileId gives a placeholder used when there are no profiles.
    ProfileConnection(const QString& profileId, ProfileStore* store, const QString& dataDir,
                      QObject* parent = nullptr);
    ~ProfileConnection() override;

    QString      profileId()      const { return m_id; }
    bool         connected()      const { return m_connected; }
    bool         busy()           const { return m_visiblePending > 0; }
    bool         awaitingReplies() const { return !m_pending.isEmpty(); }
    QVariantList messages()       const { return m_messages; }
    QVariantList sessions()       const { return m_sessions; }
    QString      currentSession() const { return m_current; }
    double       lastCost()       const { return m_lastCost; }
    int          unread()         const { return m_unread; }
    QString      lastError()      const { return m_lastError; }
    bool         everOpened()     const { return m_wantConnected || m_connected; }

    void setActive(bool active);
    void connectToServer();
    void disconnectFromServer();
    // quiet: background refresh (switching, app resume) that doesn't mark the profile busy.
    void refreshSessions(bool quiet = false);
    void createSession(const QString& name);
    void deleteSession(const QString& name);
    void selectSession(const QString& name);
    void sendMessage(const QString& text);
    void cancel();
    void clearHistory();
    // The profile's settings changed. Reconnects with the new config if
    // connectNow is set or this connection was in use.
    void reconfigure(bool connectNow);
    // App came back to the foreground: verify the link, fetch missed replies.
    void checkAlive();
    // The last error, once, if it has not been shown yet ("" otherwise).
    QString takeUnseenError();

signals:
    void connectedChanged();
    void busyChanged();
    void messagesChanged();
    void sessionsChanged();
    void currentSessionChanged();
    void lastCostChanged();
    void stateChanged();   // unread / error / awaiting-replies, for the switcher
    void errorOccurred(const QString& msg);

private slots:
    void onReply(const QString& tag, const QJsonObject& resp);
    void onFailed(const QString& tag, const QString& error);
    void onConnectedChanged(bool c);
    void onHeartbeat();

private:
    void    send(const QString& tag, QJsonObject req);
    bool    isSilent(const QString& tag) const;
    void    collectResults();
    void    refreshHistory();
    void    deliver(const QString& session, const QJsonObject& resp, bool recovered);
    void    appendToHistoryFile(const QString& session, const QVariantMap& msg) const;
    void    push(const QString& role, const QString& text);
    void    setVisiblePending(int delta);
    void    setCurrent(const QString& name);
    void    loadHistory();
    void    saveHistory() const;
    QString historyPath(const QString& session) const;
    void    loadPending();
    void    savePending() const;
    void    reportError(const QString& msg);

    QString       m_id;
    ProfileStore* m_store = nullptr;
    QString       m_dataDir;

    QThread    m_thread;
    SshWorker* m_worker = nullptr;
    QTimer     m_heartbeat;

    bool         m_active = false;
    bool         m_connected = false;
    bool         m_wantConnected = false;
    bool         m_serverHasResults = true;
    int          m_visiblePending = 0;
    QVariantList m_messages;
    QVariantList m_sessions;
    QString      m_current;
    double       m_lastCost = 0.0;
    QString      m_token;
    int          m_unread = 0;
    QString      m_lastError;     // cleared by the next successful reply
    bool         m_errorUnseen = false;

    // req_id -> session, for prompts whose reply has not been received yet.
    QMap<QString, QString> m_pending;
    // req_ids whose prompt request is still queued or running in the worker.
    QSet<QString>          m_inflight;
};
