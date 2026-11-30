#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantList>

class ProfileConnection;
class ProfileStore;

// QML-facing controller (context property "remote"). Owns one
// ProfileConnection per opened profile and forwards every property and
// action to the *active* one (the current profile in ProfileStore), so the
// chat and session screens stay profile-agnostic. Background connections
// keep running; profileStates reports their status for the switcher.
class RemoteSession : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool         connected      READ connected      NOTIFY connectedChanged)
    Q_PROPERTY(bool         busy           READ busy           NOTIFY busyChanged)
    Q_PROPERTY(bool         awaitingReplies READ awaitingReplies NOTIFY profileStatesChanged)
    Q_PROPERTY(QVariantList messages       READ messages       NOTIFY messagesChanged)
    Q_PROPERTY(QVariantList sessions       READ sessions       NOTIFY sessionsChanged)
    Q_PROPERTY(QString      currentSession READ currentSession NOTIFY currentSessionChanged)
    Q_PROPERTY(double       lastCost       READ lastCost       NOTIFY lastCostChanged)
    Q_PROPERTY(QString      dataDir        READ dataDir        CONSTANT)
    // [{id, connected, busy, awaiting, unread, error}] for every profile.
    Q_PROPERTY(QVariantList profileStates  READ profileStates  NOTIFY profileStatesChanged)
    // Unread replies in profiles other than the current one.
    Q_PROPERTY(int          otherUnread    READ otherUnread    NOTIFY profileStatesChanged)

public:
    explicit RemoteSession(ProfileStore* store, QObject* parent = nullptr);
    ~RemoteSession() override;

    static QString resolveDataDir();

    bool         connected()       const;
    bool         busy()            const;
    bool         awaitingReplies() const;
    QVariantList messages()        const;
    QVariantList sessions()        const;
    QString      currentSession()  const;
    double       lastCost()        const;
    QString      dataDir()         const { return m_dataDir; }
    QVariantList profileStates()   const;
    int          otherUnread()     const;

    Q_INVOKABLE bool fileExists(const QString& path) const;
    Q_INVOKABLE bool profileBusy(const QString& id) const;
    Q_INVOKABLE void connectToServer();
    Q_INVOKABLE void disconnectFromServer();
    Q_INVOKABLE void refreshSessions();
    Q_INVOKABLE void createSession(const QString& name);
    Q_INVOKABLE void deleteSession(const QString& name);
    Q_INVOKABLE void selectSession(const QString& name);
    Q_INVOKABLE void sendMessage(const QString& text);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearHistory();

signals:
    void connectedChanged();
    void busyChanged();
    void messagesChanged();
    void sessionsChanged();
    void currentSessionChanged();
    void lastCostChanged();
    void profileStatesChanged();
    void errorOccurred(const QString& msg);

private:
    ProfileConnection* active() const { return m_active; }
    ProfileConnection* ensure(const QString& id);
    void               activate();
    void               emitAll();
    void               onAppActive();

    ProfileStore*                       m_store = nullptr;
    QString                             m_dataDir;
    QHash<QString, ProfileConnection*>  m_conns;
    ProfileConnection*                  m_placeholder = nullptr;  // no profiles yet
    ProfileConnection*                  m_active = nullptr;
};
