#include "ProfileConnection.h"
#include "ProfileStore.h"
#include "SshWorker.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUrl>
#include <QUuid>

namespace {
constexpr int kHeartbeatMs   = 60 * 1000;  // link check + missed-reply collection
constexpr int kPendingPollMs = 15 * 1000;  // while the server still runs a prompt
}

ProfileConnection::ProfileConnection(const QString& profileId, ProfileStore* store,
                                     const QString& dataDir, QObject* parent)
    : QObject(parent), m_id(profileId), m_store(store), m_dataDir(dataDir)
{
    m_worker = new SshWorker;
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &SshWorker::reply,            this, &ProfileConnection::onReply);
    connect(m_worker, &SshWorker::failed,           this, &ProfileConnection::onFailed);
    connect(m_worker, &SshWorker::connectedChanged, this, &ProfileConnection::onConnectedChanged);
    m_thread.start();

    m_heartbeat.setInterval(kHeartbeatMs);
    connect(&m_heartbeat, &QTimer::timeout, this, &ProfileConnection::onHeartbeat);

    loadPending();
}

ProfileConnection::~ProfileConnection()
{
    m_worker->abort();
    m_thread.quit();
    m_thread.wait();
}

// ── state ────────────────────────────────────────────────────────────────────

void ProfileConnection::setActive(bool active)
{
    m_active = active;
    if (active && m_unread) {
        m_unread = 0;
        emit stateChanged();
    }
}

void ProfileConnection::reportError(const QString& msg)
{
    m_lastError = msg;
    m_errorUnseen = true;
    emit stateChanged();
    emit errorOccurred(msg);  // the facade shows it only for the active profile
}

QString ProfileConnection::takeUnseenError()
{
    if (!m_errorUnseen) return QString();
    m_errorUnseen = false;
    return m_lastError;
}

bool ProfileConnection::isSilent(const QString& tag) const
{
    return tag == QLatin1String("results") || tag == QLatin1String("ack") ||
           tag == QLatin1String("list-quiet") || tag.startsWith(QLatin1String("history:"));
}

void ProfileConnection::setVisiblePending(int delta)
{
    const bool was = busy();
    m_visiblePending = qMax(0, m_visiblePending + delta);
    if (busy() != was) {
        emit busyChanged();
        emit stateChanged();
    }
}

// ── connection ───────────────────────────────────────────────────────────────

void ProfileConnection::connectToServer()
{
    if (m_id.isEmpty()) {
        reportError(QStringLiteral("Create a profile first (⋮ → Profiles)"));
        return;
    }
    const QVariantMap p = m_store->profile(m_id);
    const QString tokenPath = p.value("tokenPath").toString();
    QFile tf(tokenPath);
    if (!tf.open(QIODevice::ReadOnly)) {
        reportError(QStringLiteral("Cannot read token file: %1").arg(tokenPath));
        return;
    }
    m_token = QString::fromUtf8(tf.readLine()).trimmed();
    if (m_token.isEmpty()) {
        reportError(QStringLiteral("Token file is empty: %1").arg(tokenPath));
        return;
    }

    SshConfig cfg;
    cfg.host           = p.value("host").toString();
    cfg.sshPort        = p.value("sshPort").toInt();
    cfg.user           = p.value("user").toString();
    cfg.keyPath        = p.value("keyPath").toString();
    cfg.knownHostsPath = m_dataDir + "/known_hosts";
    cfg.remoteHost     = p.value("remoteHost").toString();
    cfg.remotePort     = p.value("remotePort").toInt();

    m_wantConnected = true;
    setVisiblePending(+1);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, cfg] { w->connectTo(cfg); },
                              Qt::QueuedConnection);
    // Result arrives as reply("connect") or failed("connect").
}

void ProfileConnection::disconnectFromServer()
{
    m_wantConnected = false;
    m_heartbeat.stop();
    m_token.clear();
    m_worker->abort();
    QMetaObject::invokeMethod(m_worker, &SshWorker::disconnectFromHost, Qt::QueuedConnection);
}

void ProfileConnection::reconfigure(bool connectNow)
{
    // Stop waiting on a running prompt; its reply is collected after reconnecting.
    m_worker->abort();
    m_sessions.clear();
    emit sessionsChanged();
    if (!m_current.isEmpty()) {
        m_current.clear();  // restored from the profile's lastSession on the next list
        emit currentSessionChanged();
        loadHistory();
    }
    if (connectNow || m_wantConnected) {
        connectToServer();
    } else {
        m_token.clear();
        QMetaObject::invokeMethod(m_worker, &SshWorker::disconnectFromHost, Qt::QueuedConnection);
    }
}

void ProfileConnection::checkAlive()
{
    if (!m_wantConnected || m_token.isEmpty() || busy()) return;
    if (m_active) refreshSessions(true);
    collectResults();
}

void ProfileConnection::onConnectedChanged(bool c)
{
    const bool cameUp = c && !m_connected;
    if (m_connected != c) {
        m_connected = c;
        emit connectedChanged();
        emit stateChanged();
    }
    // A lazy reconnect inside a request: fetch whatever was missed meanwhile.
    if (cameUp && !m_pending.isEmpty())
        QMetaObject::invokeMethod(this, &ProfileConnection::collectResults, Qt::QueuedConnection);
}

void ProfileConnection::onHeartbeat()
{
    if (!m_wantConnected || busy()) return;
    collectResults();
    if (m_active) refreshHistory();
}

void ProfileConnection::cancel()
{
    m_worker->abort();
}

// ── requests ─────────────────────────────────────────────────────────────────

void ProfileConnection::send(const QString& tag, QJsonObject req)
{
    if (m_token.isEmpty()) {
        if (!isSilent(tag))
            reportError(QStringLiteral("Not connected — open ⋮ and press Connect"));
        return;
    }
    req["token"] = m_token;
    if (!isSilent(tag)) setVisiblePending(+1);
    QMetaObject::invokeMethod(m_worker, [w = m_worker, tag, req] { w->request(tag, req); },
                              Qt::QueuedConnection);
}

void ProfileConnection::refreshSessions(bool quiet)
{
    send(quiet ? QStringLiteral("list-quiet") : QStringLiteral("list"), {{"cmd", "list"}});
}

void ProfileConnection::collectResults()
{
    if (!m_serverHasResults || m_token.isEmpty()) return;
    send(QStringLiteral("results"), {{"cmd", "results"}});
}

void ProfileConnection::createSession(const QString& name)
{
    const QString n = name.trimmed();
    if (n.isEmpty()) return;
    send(QStringLiteral("create:") + n, {{"cmd", "create"}, {"name", n}});
}

void ProfileConnection::deleteSession(const QString& name)
{
    if (name.isEmpty()) return;
    send(QStringLiteral("delete:") + name, {{"cmd", "delete"}, {"name", name}});
}

void ProfileConnection::selectSession(const QString& name)
{
    setCurrent(name);
    refreshHistory();
}

void ProfileConnection::refreshHistory()
{
    if (m_current.isEmpty() || m_token.isEmpty() || m_pending.values().contains(m_current)) return;
    for (const auto& row : m_sessions) {
        const auto session = row.toMap();
        if (session.value("name").toString() != m_current) continue;
        if (session.value("history").toBool())
            send(QStringLiteral("history:") + m_current, {{"cmd", "history"}, {"name", m_current}});
        return;
    }
}

void ProfileConnection::sendMessage(const QString& text)
{
    const QString t = text.trimmed();
    if (t.isEmpty() || m_current.isEmpty() || busy()) return;
    if (m_token.isEmpty()) {
        reportError(QStringLiteral("Not connected — open ⋮ and press Connect"));
        return;
    }
    const QString reqId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_pending.insert(reqId, m_current);
    m_inflight.insert(reqId);
    savePending();  // before sending: the reply must be recoverable even if we die now
    emit stateChanged();
    push(QStringLiteral("user"), t);
    send(QStringLiteral("prompt:") + reqId,
         {{"cmd", "prompt"}, {"name", m_current}, {"text", t}, {"req_id", reqId}});
}

void ProfileConnection::onReply(const QString& tag, const QJsonObject& resp)
{
    if (!isSilent(tag)) setVisiblePending(-1);
    const bool ok = resp.value("ok").toBool();

    if (tag.startsWith(QLatin1String("history:"))) {
        if (!ok || tag.mid(8) != m_current || m_pending.values().contains(m_current)) return;
        const auto messages = resp.value("messages").toArray().toVariantList();
        if (messages.isEmpty() || messages == m_messages) return;
        m_messages = messages;
        saveHistory();
        emit messagesChanged();
        return;
    }

    if (tag == QLatin1String("results")) {
        if (!ok) {
            // Pre-Phase-4 server: no reply store. Stop asking.
            if (resp.value("error").toString() == QLatin1String("unknown cmd"))
                m_serverHasResults = false;
            return;
        }
        if (!m_lastError.isEmpty()) {
            m_lastError.clear();
            emit stateChanged();
        }
        QSet<QString> onServer;
        QJsonArray ackIds;
        bool stillRunning = false;
        for (const QJsonValue& v : resp.value("results").toArray()) {
            const QJsonObject e = v.toObject();
            const QString id = e.value("req_id").toString();
            onServer.insert(id);
            // Only our own prompts: another device's replies are not ours to take.
            if (!m_pending.contains(id) || m_inflight.contains(id)) continue;
            if (e.value("state").toString() == QLatin1String("done")) {
                deliver(m_pending.take(id), e.value("response").toObject(), true);
                ackIds.append(id);
            } else {
                stillRunning = true;
            }
        }
        // Waiting on a prompt the server has no record of: it never got there,
        // or its stored reply expired. Close it out instead of waiting forever.
        for (auto it = m_pending.begin(); it != m_pending.end();) {
            if (!onServer.contains(it.key()) && !m_inflight.contains(it.key())) {
                const QString session = it.value();
                it = m_pending.erase(it);
                deliver(session,
                        QJsonObject{{"ok", false},
                                    {"error", "No reply: the prompt did not reach the server, "
                                              "or its stored reply expired."}},
                        true);
            } else {
                ++it;
            }
        }
        savePending();
        emit stateChanged();
        if (!ackIds.isEmpty()) send(QStringLiteral("ack"), {{"cmd", "ack"}, {"req_ids", ackIds}});
        if (stillRunning) QTimer::singleShot(kPendingPollMs, this, &ProfileConnection::collectResults);
        return;
    }
    if (tag == QLatin1String("ack")) {
        if (!ok && resp.value("error").toString() == QLatin1String("unknown cmd"))
            m_serverHasResults = false;
        return;
    }

    if (tag.startsWith(QLatin1String("prompt:"))) {
        const QString reqId = tag.mid(7);
        m_inflight.remove(reqId);
        const QString session = m_pending.take(reqId);
        savePending();
        emit stateChanged();
        deliver(session, resp, false);
        if (m_serverHasResults)
            send(QStringLiteral("ack"), {{"cmd", "ack"}, {"req_ids", QJsonArray{reqId}}});
        return;
    }

    if (!ok) {
        const QString err = resp.value("error").toString(QStringLiteral("server error"));
        if (isSilent(tag)) {
            m_lastError = err;
            emit stateChanged();
        } else {
            reportError(err);
        }
        return;
    }
    if (!m_lastError.isEmpty()) {
        m_lastError.clear();
        emit stateChanged();
    }

    if (tag == QLatin1String("connect")) {
        m_heartbeat.start();
        refreshSessions();
        if (!m_pending.isEmpty()) collectResults();
    } else if (tag == QLatin1String("list") || tag == QLatin1String("list-quiet")) {
        m_sessions = resp.value("sessions").toArray().toVariantList();
        emit sessionsChanged();
        // Restore the profile's last used session if it still exists.
        if (m_current.isEmpty()) {
            const QString last = m_store->profile(m_id).value("lastSession").toString();
            for (const QVariant& v : m_sessions)
                if (v.toMap().value("name").toString() == last) {
                    setCurrent(last);
                    break;
                }
        }
        refreshHistory();
    } else if (tag.startsWith(QLatin1String("create:"))) {
        setCurrent(resp.value("name").toString(tag.mid(7)));
        refreshSessions();
    } else if (tag.startsWith(QLatin1String("delete:"))) {
        const QString name = tag.mid(7);
        QFile::remove(historyPath(name));
        // The server dropped that session's stored replies too.
        for (auto it = m_pending.begin(); it != m_pending.end();)
            it = it.value() == name ? m_pending.erase(it) : std::next(it);
        savePending();
        if (name == m_current) setCurrent(QString());
        refreshSessions();
    }
}

void ProfileConnection::onFailed(const QString& tag, const QString& error)
{
    if (!isSilent(tag)) setVisiblePending(-1);

    if (isSilent(tag)) {
        // Background link check failed: show it on the profile's dot, no toast.
        m_lastError = error;
        emit stateChanged();
        return;
    }
    if (tag == QLatin1String("connect")) {
        m_token.clear();
        m_heartbeat.stop();
    }
    if (tag.startsWith(QLatin1String("prompt:"))) {
        const QString reqId = tag.mid(7);
        m_inflight.remove(reqId);
        if (m_serverHasResults) {
            // The prompt keeps running on the server; the stored reply is fetched later.
            reportError(error == QLatin1String("cancelled")
                            ? QStringLiteral("Stopped waiting. The prompt will finish on the server, and "
                                             "the reply will show up here.")
                            : error + QStringLiteral(" — the reply will be collected when the "
                                                     "connection is back"));
            emit stateChanged();
            return;
        }
        m_pending.remove(reqId);
        savePending();
        emit stateChanged();
    }
    reportError(error);
}

// ── replies into history ─────────────────────────────────────────────────────

void ProfileConnection::deliver(const QString& session, const QJsonObject& resp, bool recovered)
{
    if (session.isEmpty()) return;
    QVariantMap msg;
    if (resp.value("ok").toBool()) {
        msg["role"] = QStringLiteral("assistant");
        msg["text"] = resp.value("result").toString();
        m_lastCost = resp.value("cost_usd").toDouble();
        emit lastCostChanged();
        if (resp.value("is_error").toBool())
            reportError(QStringLiteral("The server reported an error for this prompt"));
    } else {
        const QString err = resp.value("error").toString(QStringLiteral("server error"));
        msg["role"] = QStringLiteral("error");
        msg["text"] = err;
        if (!recovered) reportError(err);
    }
    if (recovered) msg["recovered"] = true;

    if (session == m_current) {
        m_messages.append(msg);
        saveHistory();
        emit messagesChanged();
    } else {
        appendToHistoryFile(session, msg);
    }
    if (!m_active) {
        ++m_unread;
        emit stateChanged();
    }
}

void ProfileConnection::appendToHistoryFile(const QString& session, const QVariantMap& msg) const
{
    QFile f(historyPath(session));
    QJsonArray arr;
    if (f.open(QIODevice::ReadOnly)) arr = QJsonDocument::fromJson(f.readAll()).array();
    f.close();
    arr.append(QJsonObject::fromVariantMap(msg));
    QDir().mkpath(m_dataDir + "/history/" + m_id);
    QSaveFile out(historyPath(session));
    if (out.open(QIODevice::WriteOnly)) {
        out.write(QJsonDocument(arr).toJson());
        out.commit();
    }
}

// ── local history ────────────────────────────────────────────────────────────

void ProfileConnection::setCurrent(const QString& name)
{
    if (name == m_current) return;
    m_current = name;
    if (!m_id.isEmpty()) m_store->setLastSession(m_id, name);
    emit currentSessionChanged();
    loadHistory();
}

QString ProfileConnection::historyPath(const QString& session) const
{
    return m_dataDir + "/history/" + m_id + "/" +
           QString::fromLatin1(QUrl::toPercentEncoding(session)) + ".json";
}

void ProfileConnection::loadHistory()
{
    m_messages.clear();
    if (!m_current.isEmpty()) {
        QFile f(historyPath(m_current));
        if (f.open(QIODevice::ReadOnly))
            m_messages = QJsonDocument::fromJson(f.readAll()).array().toVariantList();
    }
    emit messagesChanged();
}

void ProfileConnection::saveHistory() const
{
    if (m_current.isEmpty() || m_id.isEmpty()) return;
    QDir().mkpath(m_dataDir + "/history/" + m_id);
    QSaveFile f(historyPath(m_current));
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(QJsonDocument(QJsonArray::fromVariantList(m_messages)).toJson());
    f.commit();
}

void ProfileConnection::clearHistory()
{
    m_messages.clear();
    if (!m_current.isEmpty()) QFile::remove(historyPath(m_current));
    emit messagesChanged();
}

void ProfileConnection::push(const QString& role, const QString& text)
{
    QVariantMap msg;
    msg["role"] = role;
    msg["text"] = text;
    m_messages.append(msg);
    saveHistory();
    emit messagesChanged();
}

// ── pending prompts ──────────────────────────────────────────────────────────

void ProfileConnection::loadPending()
{
    if (m_id.isEmpty()) return;
    QFile f(m_dataDir + "/pending/" + m_id + ".json");
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    for (auto it = o.begin(); it != o.end(); ++it) m_pending.insert(it.key(), it.value().toString());
}

void ProfileConnection::savePending() const
{
    if (m_id.isEmpty()) return;
    const QString path = m_dataDir + "/pending/" + m_id + ".json";
    if (m_pending.isEmpty()) {
        QFile::remove(path);
        return;
    }
    QJsonObject o;
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) o[it.key()] = it.value();
    QDir().mkpath(m_dataDir + "/pending");
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(QJsonDocument(o).toJson());
    f.commit();
}
