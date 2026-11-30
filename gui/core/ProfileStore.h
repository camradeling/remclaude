#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// Connection profiles (QML context property "profiles"). Each profile is one
// remclaude server plus the credentials to reach it:
//   id, name, host, sshPort, user, keyPath, remoteHost, remotePort,
//   tokenPath, lastSession
// Persisted in <dataDir>/profiles.json. Secrets stay in the key/token files
// the paths point at, never in profiles.json itself.
class ProfileStore : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList profiles  READ profiles  NOTIFY profilesChanged)
    Q_PROPERTY(int          count     READ count     NOTIFY profilesChanged)
    Q_PROPERTY(QString      currentId READ currentId NOTIFY currentChanged)
    Q_PROPERTY(QVariantMap  current   READ current   NOTIFY currentChanged)
    Q_PROPERTY(QString      previousId READ previousId NOTIFY currentChanged)

public:
    explicit ProfileStore(const QString& dataDir, QObject* parent = nullptr);

    QVariantList profiles()   const { return m_profiles; }
    int          count()      const { return m_profiles.size(); }
    QString      currentId()  const { return m_currentId; }
    QString      previousId() const { return m_previousId; }
    QVariantMap  current()    const { return profile(m_currentId); }

    Q_INVOKABLE QVariantMap profile(const QString& id) const;
    Q_INVOKABLE QString     profileDir(const QString& id) const;
    // Returns the new profile's id; does not switch to it.
    Q_INVOKABLE QString     create(const QString& name);
    // Copies all fields; the token path moves to the new profile's own folder.
    Q_INVOKABLE QString     duplicate(const QString& id);
    // Merges the given fields into the profile. Emits profileUpdated(id).
    Q_INVOKABLE void        update(const QString& id, const QVariantMap& fields);
    // Deletes the profile with its local history and its profiles/<id>/ folder.
    Q_INVOKABLE void        remove(const QString& id);
    Q_INVOKABLE void        setCurrent(const QString& id);
    Q_INVOKABLE void        switchToPrevious();

    // Not a user edit: no profileUpdated (no reconnect).
    void setLastSession(const QString& id, const QString& session);
    // True when host, user and key file are set, i.e. connecting can work.
    bool isComplete(const QString& id) const;

signals:
    void profilesChanged();
    void currentChanged();
    void profileUpdated(const QString& id);
    void profileAboutToBeRemoved(const QString& id);

private:
    int  indexOf(const QString& id) const;
    void load();
    void save() const;
    bool migrateFromSettings();
    QVariantMap defaults(const QString& id, const QString& name) const;

    QString      m_dataDir;
    QVariantList m_profiles;
    QString      m_currentId;
    QString      m_previousId;
};
