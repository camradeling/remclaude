#include "RemoteSession.h"
#include "ProfileConnection.h"
#include "ProfileStore.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStandardPaths>

RemoteSession::RemoteSession(ProfileStore* store, QObject* parent)
    : QObject(parent), m_store(store), m_dataDir(resolveDataDir())
{
    QDir().mkpath(m_dataDir);
    m_placeholder = new ProfileConnection(QString(), m_store, m_dataDir, this);

    connect(m_store, &ProfileStore::currentChanged, this, &RemoteSession::activate);
    connect(m_store, &ProfileStore::profilesChanged, this, &RemoteSession::profileStatesChanged);
    connect(m_store, &ProfileStore::profileUpdated, this, [this](const QString& id) {
        if (ProfileConnection* c = m_conns.value(id))
            c->reconfigure(id == m_store->currentId() && m_store->isComplete(id));
        else if (id == m_store->currentId() && m_store->isComplete(id))
            ensure(id)->connectToServer();
    });
    connect(m_store, &ProfileStore::profileAboutToBeRemoved, this, [this](const QString& id) {
        ProfileConnection* c = m_conns.take(id);
        if (!c) return;
        if (c == m_active) m_active = m_placeholder;
        delete c;  // aborts and joins its worker thread
        emit profileStatesChanged();
    });
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState s) {
        if (s == Qt::ApplicationActive) onAppActive();
    });

    // Profiles with replies still owed from the last run reconnect to fetch them.
    QDir pending(m_dataDir + "/pending");
    for (const QString& fn : pending.entryList({"*.json"}, QDir::Files)) {
        const QString id = fn.chopped(5);
        if (id != m_store->currentId() && m_store->isComplete(id))
            QMetaObject::invokeMethod(this, [this, id] { ensure(id)->connectToServer(); },
                                      Qt::QueuedConnection);
    }

    m_active = m_placeholder;
    activate();
}

RemoteSession::~RemoteSession()
{
    qDeleteAll(m_conns);
    m_conns.clear();
}

QString RemoteSession::resolveDataDir()
{
#ifdef Q_OS_ANDROID
    // Prefer the app-specific *external* dir (/sdcard/Android/data/<pkg>/files):
    // reachable with `adb push`, no storage permission needed.
    const QStringList dirs = QStandardPaths::standardLocations(QStandardPaths::AppDataLocation);
    for (const QString& d : dirs)
        if (d.contains(QLatin1String("/Android/data/")))
            return d;
    return dirs.value(0);
#else
    // ~/.local/share/remclaude (AppDataLocation would add org/app twice).
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           QStringLiteral("/remclaude");
#endif
}

ProfileConnection* RemoteSession::ensure(const QString& id)
{
    if (id.isEmpty()) return m_placeholder;
    if (ProfileConnection* c = m_conns.value(id)) return c;

    auto* c = new ProfileConnection(id, m_store, m_dataDir);
    m_conns.insert(id, c);
    // Forward a connection's signals only while it is the one on screen.
    auto fwd = [this, c](auto signal, auto ours) {
        connect(c, signal, this, [this, c, ours] { if (c == m_active) emit (this->*ours)(); });
    };
    fwd(&ProfileConnection::connectedChanged,      &RemoteSession::connectedChanged);
    fwd(&ProfileConnection::busyChanged,           &RemoteSession::busyChanged);
    fwd(&ProfileConnection::messagesChanged,       &RemoteSession::messagesChanged);
    fwd(&ProfileConnection::sessionsChanged,       &RemoteSession::sessionsChanged);
    fwd(&ProfileConnection::currentSessionChanged, &RemoteSession::currentSessionChanged);
    fwd(&ProfileConnection::lastCostChanged,       &RemoteSession::lastCostChanged);
    connect(c, &ProfileConnection::stateChanged, this, &RemoteSession::profileStatesChanged);
    connect(c, &ProfileConnection::errorOccurred, this, [this, c](const QString& msg) {
        // Errors from background profiles wait on their red dot until you switch.
        if (c == m_active) {
            c->takeUnseenError();
            emit errorOccurred(msg);
        }
    });
    return c;
}

void RemoteSession::activate()
{
    const QString id = m_store->currentId();
    ProfileConnection* next = ensure(id);
    if (m_active && m_active != next) m_active->setActive(false);
    m_active = next;
    m_active->setActive(true);
    emitAll();

    if (!id.isEmpty() && !m_active->everOpened() && m_store->isComplete(id))
        m_active->connectToServer();
    else if (m_active->connected())
        m_active->refreshSessions(true);
    const QString err = m_active->takeUnseenError();
    if (!err.isEmpty()) emit errorOccurred(err);
}

void RemoteSession::emitAll()
{
    emit connectedChanged();
    emit busyChanged();
    emit messagesChanged();
    emit sessionsChanged();
    emit currentSessionChanged();
    emit lastCostChanged();
    emit profileStatesChanged();
}

void RemoteSession::onAppActive()
{
    for (ProfileConnection* c : std::as_const(m_conns)) c->checkAlive();
}

// ── forwarded state ──────────────────────────────────────────────────────────

bool         RemoteSession::connected()       const { return m_active->connected(); }
bool         RemoteSession::busy()            const { return m_active->busy(); }
bool         RemoteSession::awaitingReplies() const { return m_active->awaitingReplies(); }
QVariantList RemoteSession::messages()        const { return m_active->messages(); }
QVariantList RemoteSession::sessions()        const { return m_active->sessions(); }
QString      RemoteSession::currentSession()  const { return m_active->currentSession(); }
double       RemoteSession::lastCost()        const { return m_active->lastCost(); }

QVariantList RemoteSession::profileStates() const
{
    QVariantList out;
    for (const QVariant& v : m_store->profiles()) {
        const QString id = v.toMap().value("id").toString();
        const ProfileConnection* c = m_conns.value(id);
        QVariantMap s;
        s["id"]        = id;
        s["opened"]    = c != nullptr;
        s["connected"] = c && c->connected();
        s["busy"]      = c && c->busy();
        s["awaiting"]  = c && c->awaitingReplies();
        s["unread"]    = c ? c->unread() : 0;
        s["error"]     = c ? c->lastError() : QString();
        out.append(s);
    }
    return out;
}

int RemoteSession::otherUnread() const
{
    int n = 0;
    for (const ProfileConnection* c : m_conns)
        if (c != m_active) n += c->unread();
    return n;
}

bool RemoteSession::profileBusy(const QString& id) const
{
    const ProfileConnection* c = m_conns.value(id);
    return c && (c->busy() || c->awaitingReplies());
}

bool RemoteSession::fileExists(const QString& path) const
{
    return !path.isEmpty() && QFileInfo::exists(path);
}

// ── forwarded actions ────────────────────────────────────────────────────────

void RemoteSession::connectToServer()                    { m_active->connectToServer(); }
void RemoteSession::disconnectFromServer()               { m_active->disconnectFromServer(); }
void RemoteSession::refreshSessions()                    { m_active->refreshSessions(); }
void RemoteSession::createSession(const QString& name)   { m_active->createSession(name); }
void RemoteSession::deleteSession(const QString& name)   { m_active->deleteSession(name); }
void RemoteSession::selectSession(const QString& name)   { m_active->selectSession(name); }
void RemoteSession::sendMessage(const QString& text)     { m_active->sendMessage(text); }
void RemoteSession::cancel()                             { m_active->cancel(); }
void RemoteSession::clearHistory()                       { m_active->clearHistory(); }
