#include "ProfileStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QUuid>

ProfileStore::ProfileStore(const QString& dataDir, QObject* parent)
    : QObject(parent), m_dataDir(dataDir)
{
    load();
}

QString ProfileStore::profileDir(const QString& id) const
{
    return m_dataDir + "/profiles/" + id;
}

QVariantMap ProfileStore::defaults(const QString& id, const QString& name) const
{
    const QString dir = profileDir(id);
    return {
        {"id", id},
        {"name", name},
        {"host", QString()},
        {"sshPort", 22},
        {"user", QString()},
        {"keyPath", dir + "/id_ed25519"},
        {"remoteHost", QStringLiteral("127.0.0.1")},
        {"remotePort", 8765},
        {"tokenPath", dir + "/token.txt"},
        {"lastSession", QString()},
    };
}

int ProfileStore::indexOf(const QString& id) const
{
    for (int i = 0; i < m_profiles.size(); ++i)
        if (m_profiles[i].toMap().value("id").toString() == id) return i;
    return -1;
}

QVariantMap ProfileStore::profile(const QString& id) const
{
    const int i = indexOf(id);
    return i < 0 ? QVariantMap() : m_profiles[i].toMap();
}

bool ProfileStore::isComplete(const QString& id) const
{
    const QVariantMap p = profile(id);
    return !p.value("host").toString().isEmpty() && !p.value("user").toString().isEmpty() &&
           QFileInfo::exists(p.value("keyPath").toString());
}

QString ProfileStore::create(const QString& name)
{
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString n = name.trimmed();
    if (n.isEmpty()) n = QStringLiteral("profile %1").arg(m_profiles.size() + 1);
    m_profiles.append(defaults(id, n));
    QDir().mkpath(profileDir(id));
    if (m_currentId.isEmpty()) m_currentId = id;
    save();
    emit profilesChanged();
    if (m_currentId == id) emit currentChanged();
    return id;
}

QString ProfileStore::duplicate(const QString& id)
{
    const QVariantMap src = profile(id);
    if (src.isEmpty()) return QString();
    const QString nid = create(src.value("name").toString() + QStringLiteral(" copy"));
    QVariantMap copy = src;
    copy["id"]          = nid;
    copy["name"]        = src.value("name").toString() + QStringLiteral(" copy");
    copy["tokenPath"]   = profileDir(nid) + "/token.txt";
    copy["lastSession"] = QString();
    // A key inside the source profile's own folder stays shared, by path.
    m_profiles[indexOf(nid)] = copy;
    save();
    emit profilesChanged();
    return nid;
}

void ProfileStore::update(const QString& id, const QVariantMap& fields)
{
    const int i = indexOf(id);
    if (i < 0) return;
    QVariantMap p = m_profiles[i].toMap();
    for (auto it = fields.begin(); it != fields.end(); ++it) {
        if (it.key() == QLatin1String("id")) continue;
        QVariant v = it.value();
        if (v.typeId() == QMetaType::QString) v = v.toString().trimmed();
        p[it.key()] = v;
    }
    p["sshPort"]    = p.value("sshPort").toInt() > 0 ? p.value("sshPort").toInt() : 22;
    p["remotePort"] = p.value("remotePort").toInt() > 0 ? p.value("remotePort").toInt() : 8765;
    if (p.value("remoteHost").toString().isEmpty()) p["remoteHost"] = QStringLiteral("127.0.0.1");
    m_profiles[i] = p;
    save();
    emit profilesChanged();
    if (id == m_currentId) emit currentChanged();
    emit profileUpdated(id);
}

void ProfileStore::remove(const QString& id)
{
    const int i = indexOf(id);
    if (i < 0) return;
    emit profileAboutToBeRemoved(id);
    m_profiles.removeAt(i);
    QDir(m_dataDir + "/history/" + id).removeRecursively();
    QDir(profileDir(id)).removeRecursively();
    QFile::remove(m_dataDir + "/pending/" + id + ".json");

    const bool wasCurrent = id == m_currentId;
    if (m_previousId == id) m_previousId.clear();
    if (wasCurrent) {
        m_currentId = !m_previousId.isEmpty() ? m_previousId
                    : m_profiles.isEmpty()    ? QString()
                                              : m_profiles.first().toMap().value("id").toString();
        m_previousId.clear();
    }
    save();
    emit profilesChanged();
    if (wasCurrent) emit currentChanged();
}

void ProfileStore::setCurrent(const QString& idRef)
{
    const QString id = idRef;  // may alias m_previousId
    if (id == m_currentId || indexOf(id) < 0) return;
    m_previousId = m_currentId;
    m_currentId  = id;
    save();
    emit currentChanged();
}

void ProfileStore::switchToPrevious()
{
    const QString prev = m_previousId;  // copy: setCurrent() overwrites m_previousId
    if (!prev.isEmpty()) setCurrent(prev);
}

void ProfileStore::setLastSession(const QString& id, const QString& session)
{
    const int i = indexOf(id);
    if (i < 0) return;
    QVariantMap p = m_profiles[i].toMap();
    if (p.value("lastSession").toString() == session) return;
    p["lastSession"] = session;
    m_profiles[i] = p;
    save();
}

// ── persistence ──────────────────────────────────────────────────────────────

void ProfileStore::load()
{
    QFile f(m_dataDir + "/profiles.json");
    if (!f.open(QIODevice::ReadOnly)) {
        if (migrateFromSettings()) save();
        return;
    }
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    for (const QJsonValue& v : root.value("profiles").toArray()) {
        const QJsonObject o = v.toObject();
        const QString id = o.value("id").toString();
        if (id.isEmpty()) continue;
        QVariantMap p = defaults(id, o.value("name").toString());
        for (auto it = o.begin(); it != o.end(); ++it) p[it.key()] = it.value().toVariant();
        m_profiles.append(p);
    }
    m_currentId  = root.value("current").toString();
    m_previousId = root.value("previous").toString();
    if (indexOf(m_currentId) < 0)
        m_currentId = m_profiles.isEmpty() ? QString() : m_profiles.first().toMap().value("id").toString();
    if (indexOf(m_previousId) < 0 || m_previousId == m_currentId) m_previousId.clear();
}

void ProfileStore::save() const
{
    QDir().mkpath(m_dataDir);
    QJsonObject root;
    root["current"]  = m_currentId;
    root["previous"] = m_previousId;
    root["profiles"] = QJsonArray::fromVariantList(m_profiles);
    QSaveFile f(m_dataDir + "/profiles.json");
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(QJsonDocument(root).toJson());
    f.commit();
}

// One-time upgrade from the single-connection settings (conn/* in QSettings,
// history/<session>.json) to a profile named "default".
bool ProfileStore::migrateFromSettings()
{
    QSettings s;
    if (!s.contains("conn/host") && !s.contains("conn/user")) return false;

    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QVariantMap p = defaults(id, QStringLiteral("default"));
    p["host"]        = s.value("conn/host").toString();
    p["sshPort"]     = s.value("conn/sshPort", 22).toInt();
    p["user"]        = s.value("conn/user").toString();
    p["keyPath"]     = s.value("conn/keyPath", m_dataDir + "/id_ed25519").toString();
    p["remoteHost"]  = s.value("conn/remoteHost", "127.0.0.1").toString();
    p["remotePort"]  = s.value("conn/remotePort", 8765).toInt();
    p["tokenPath"]   = s.value("conn/tokenPath", m_dataDir + "/token.txt").toString();
    p["lastSession"] = s.value("ui/lastSession").toString();
    m_profiles.append(p);
    m_currentId = id;
    QDir().mkpath(profileDir(id));

    // Old flat history files move under this profile.
    QDir hist(m_dataDir + "/history");
    const QString dest = m_dataDir + "/history/" + id;
    QDir().mkpath(dest);
    for (const QString& fn : hist.entryList({"*.json"}, QDir::Files))
        hist.rename(fn, id + "/" + fn);

    s.remove("conn");
    s.remove("ui/lastSession");
    return true;
}
