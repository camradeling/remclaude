// remclaude server: wraps Claude Code or Codex App Server, exposing named
// resumable sessions over a newline-delimited-JSON TCP protocol.
//
// Wire protocol (NDJSON, one JSON object per line, both directions):
//   -> {"token":"...","cmd":"list"}
//   <- {"ok":true,"sessions":[{"name":...,"id":...,"created":...,"last_used":...}]}
//   -> {"token":"...","cmd":"create","name":"..."}
//   <- {"ok":true,"name":"...","id":"..."}
//   -> {"token":"...","cmd":"delete","name":"..."}
//   <- {"ok":true}
//   -> {"token":"...","cmd":"prompt","name":"...","text":"...","req_id":"..."}
//   <- {"ok":true,"result":"...","is_error":false,"cost_usd":0.01}
//   <- {"ok":false,"error":"..."}   (any command, on failure)
//   -> {"token":"...","cmd":"results"}
//   <- {"ok":true,"results":[{"req_id":...,"session":...,"state":"pending"|"done",
//                             "started":...,"finished":...,"response":{...}}]}
//   -> {"token":"...","cmd":"ack","req_ids":["...", ...]}
//   <- {"ok":true}
//
// "req_id" on prompt is optional. With it, the response is stored in the
// result store *before* it is sent, so a client whose connection died while
// Claude was working can collect it later with "results" and drop it with
// "ack". A repeated prompt with a req_id the store already knows is not run
// again: it returns the stored response, or an error while still pending.
//
// Usage: server <config.json>
// See config.example.json for all fields.
//
// Run this from (or point project_workdir at) the directory whose Claude
// Code project bucket you want sessions to live in (transcripts land under
// ~/.claude/projects/<encoded-cwd>/<session-id>.jsonl).

#include <nlohmann/json.hpp>

#include "codex_backend.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

std::string g_project_dir;

struct Config {
    std::string bind_ip;
    int port = 0;
    std::string token;
    std::string backend = "claude";
    std::string codex_binary = "codex";
    int codex_timeout_sec = 1800;
    bool codex_network_access = false;
    bool codex_discover_sessions = true;
    bool codex_discover_recursively = false;
    std::string project_workdir;  // empty = keep the server's own cwd
    std::string registry_path = "remclaude_sessions.json";
    std::string log_path = "remclaude.log";
    int max_connections = 8;
    int read_timeout_sec = 300;       // 0 disables the timeout
    size_t max_line_bytes = 1 << 20;  // 1 MiB
    int session_max_age_days = 0;     // 0 disables age-based eviction
    int max_sessions = 0;             // 0 disables the cap
    std::string results_path;         // empty = <registry_path>.results.json
    int results_max_age_hours = 72;   // uncollected results older than this are dropped
};

Config g_cfg;

std::string time_iso(std::time_t t) {
    char buf[32];
    std::tm utc{};
    gmtime_r(&t, &utc);
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buf;
}

std::string now_iso() { return time_iso(std::time(nullptr)); }

// Parses a "YYYY-MM-DDTHH:MM:SSZ" stamp (as produced by now_iso) into epoch
// seconds, for age comparisons. Returns -1 on failure.
long long parse_iso_to_epoch(const std::string& s) {
    std::tm tm{};
    if (strptime(s.c_str(), "%Y-%m-%dT%H:%M:%SZ", &tm) == nullptr) return -1;
    return static_cast<long long>(timegm(&tm));
}

std::string gen_uuid() {
    static thread_local std::mt19937_64 rng(std::random_device{}());
    std::uniform_int_distribution<int> dist(0, 15);
    static const char* hex = "0123456789abcdef";
    std::string s(36, '-');
    for (int i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) continue;
        int v = dist(rng);
        if (i == 14) v = 4;                    // UUID version 4
        else if (i == 19) v = (v & 0x3) | 0x8;  // RFC 4122 variant
        s[i] = hex[v];
    }
    return s;
}

fs::path transcript_path(const std::string& id) {
    return fs::path(g_project_dir) / (id + ".jsonl");
}

// Appends structured JSON-lines audit entries. Deliberately never logs
// prompt/response *content* (only lengths/metadata) since that's sensitive
// by nature.
class Logger {
public:
    explicit Logger(std::string path) : path_(std::move(path)) {}

    void log(json entry) {
        entry["ts"] = now_iso();
        std::lock_guard<std::mutex> lk(mtx_);
        std::ofstream f(path_, std::ios::app);
        f << entry.dump() << "\n";
    }

private:
    std::string path_;
    std::mutex mtx_;
};

std::unique_ptr<Logger> g_logger;

struct RunResult {
    int exit_code = -1;
    std::string out;
    std::string err;
};

void read_all(int fd, std::string& out) {
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) out.append(buf, n);
}

void send_line(int fd, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = write(fd, data.data() + off, data.size() - off);
        if (n <= 0) return;  // peer gone; nothing more we can do
        off += static_cast<size_t>(n);
    }
}

// Runs `claude` with the given args via fork/exec (no shell involved, so
// prompt text can never be interpreted as shell syntax).
RunResult run_claude(const std::vector<std::string>& args) {
    RunResult res;
    int outp[2], errp[2];
    if (pipe(outp) != 0 || pipe(errp) != 0) {
        res.err = "pipe() failed";
        return res;
    }
    pid_t pid = fork();
    if (pid < 0) {
        res.err = "fork() failed";
        return res;
    }
    if (pid == 0) {
        dup2(outp[1], STDOUT_FILENO);
        dup2(errp[1], STDERR_FILENO);
        close(outp[0]); close(outp[1]);
        close(errp[0]); close(errp[1]);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>("claude"));
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp("claude", argv.data());
        _exit(127);
    }
    close(outp[1]);
    close(errp[1]);
    std::thread t_out([&] { read_all(outp[0], res.out); });
    std::thread t_err([&] { read_all(errp[0], res.err); });
    t_out.join();
    t_err.join();
    close(outp[0]);
    close(errp[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    res.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return res;
}

// One-time calibration: figure out which ~/.claude/projects/<...>/ directory
// this server's cwd maps to, without reimplementing Claude Code's internal
// path-encoding scheme. Costs one tiny throwaway API call at startup.
bool discover_project_dir(std::string& err) {
    std::string uuid = gen_uuid();
    RunResult r = run_claude({"-p", "reply with exactly: OK", "--output-format", "json",
                               "--session-id", uuid});
    if (r.exit_code != 0) {
        err = "claude invocation failed (exit " + std::to_string(r.exit_code) + "): " + r.err;
        return false;
    }
    try {
        json j = json::parse(r.out);
        if (j.value("is_error", false)) {
            err = "calibration call reported an error: " + r.out;
            return false;
        }
    } catch (...) {
        err = "failed to parse claude output during calibration: " + r.out;
        return false;
    }
    const char* home = getenv("HOME");
    if (!home) {
        err = "HOME not set";
        return false;
    }
    fs::path projects = fs::path(home) / ".claude" / "projects";
    std::error_code ec;
    for (auto& entry : fs::directory_iterator(projects, ec)) {
        if (!entry.is_directory()) continue;
        fs::path candidate = entry.path() / (uuid + ".jsonl");
        if (fs::exists(candidate)) {
            g_project_dir = entry.path().string();
            fs::remove(candidate, ec);  // clean up the calibration session
            return true;
        }
    }
    err = "could not locate project directory after calibration call";
    return false;
}

struct SessionInfo {
    std::string name, id, created, last_used;
    std::string codex_thread_id;
    std::string title;
    std::string workdir;
    bool codex_thread_provisional = false;
    bool discovered = false;
    bool hidden = false;
};

class Registry {
public:
    explicit Registry(std::string path) : path_(std::move(path)) { load(); }

    std::vector<SessionInfo> list() {
        std::lock_guard<std::mutex> lk(mtx_);
        std::vector<SessionInfo> visible;
        for (const auto& session : sessions_)
            if (!session.hidden) visible.push_back(session);
        return visible;
    }

    void refresh_codex_sessions(const std::map<std::string, std::string>& titles,
                                std::vector<SessionInfo> threads) {
        std::lock_guard<std::mutex> lk(mtx_);
        for (auto& session : sessions_) {
            if (session.discovered || session.hidden) continue;
            const auto title = titles.find(session.codex_thread_id);
            if (title != titles.end()) session.title = title->second;
        }
        sessions_.erase(std::remove_if(sessions_.begin(), sessions_.end(), [](const auto& session) {
            return session.discovered && !session.hidden;
        }), sessions_.end());
        for (auto& thread : threads) {
            if (std::any_of(sessions_.begin(), sessions_.end(), [&](const auto& session) {
                return session.codex_thread_id == thread.codex_thread_id;
            })) continue;
            while (find(thread.name)) thread.name += "_";
            sessions_.push_back(std::move(thread));
        }
        // Only hidden discoveries need persistent registry entries.
    }

    size_t count() {
        std::lock_guard<std::mutex> lk(mtx_);
        return sessions_.size();
    }

    bool create(const std::string& name, std::string& id_out, std::string& err) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (find(name) || (g_cfg.backend == "codex" && g_cfg.codex_discover_sessions &&
                          name.rfind("Codex thread ", 0) == 0)) {
            err = "session name already exists";
            return false;
        }
        const auto managed = std::count_if(sessions_.begin(), sessions_.end(), [](const auto& session) {
            return !session.discovered;
        });
        if (g_cfg.max_sessions > 0 && managed >= g_cfg.max_sessions) {
            err = "session limit reached (" + std::to_string(g_cfg.max_sessions) +
                  "); delete an old one first";
            return false;
        }
        SessionInfo s;
        s.name = name;
        s.id = gen_uuid();
        s.created = now_iso();
        s.last_used = s.created;
        id_out = s.id;
        sessions_.push_back(s);
        save();
        return true;
    }

    bool get_id(const std::string& name, std::string& id_out) {
        std::lock_guard<std::mutex> lk(mtx_);
        auto* s = find(name);
        if (!s) return false;
        id_out = s->id;
        return true;
    }

    SessionInfo get_session(const std::string& name) {
        std::lock_guard<std::mutex> lk(mtx_);
        auto* session = find(name);
        return session ? *session : SessionInfo{};
    }

    void set_codex_thread(const std::string& name, const std::string& thread_id, bool provisional) {
        std::lock_guard<std::mutex> lk(mtx_);
        auto* session = find(name);
        if (!session) throw std::runtime_error("no such session");
        const auto previous_id = session->codex_thread_id;
        const auto previous_provisional = session->codex_thread_provisional;
        session->codex_thread_id = thread_id;
        session->codex_thread_provisional = provisional;
        if (!save()) {
            session->codex_thread_id = previous_id;
            session->codex_thread_provisional = previous_provisional;
            throw std::runtime_error("cannot save Codex thread mapping");
        }
    }

    void touch(const std::string& name) {
        std::lock_guard<std::mutex> lk(mtx_);
        auto* s = find(name);
        if (s) {
            s->last_used = now_iso();
            save();
        }
    }

    bool remove(const std::string& name, std::string& id_out) {
        std::lock_guard<std::mutex> lk(mtx_);
        for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
            if (!it->hidden && it->name == name) {
                id_out = it->id;
                if (it->discovered) {
                    it->hidden = true;
                    if (save()) return true;
                    it->hidden = false;
                    return false;
                }
                sessions_.erase(it);
                save();
                return true;
            }
        }
        return false;
    }

    // Removes every session whose last_used is older than max_age_days.
    // Returns the removed sessions (name+id) so the caller can delete their
    // transcript files and log what happened.
    std::vector<SessionInfo> evict_older_than(int max_age_days) {
        std::vector<SessionInfo> evicted;
        if (max_age_days <= 0) return evicted;
        long long cutoff = static_cast<long long>(std::time(nullptr)) - static_cast<long long>(max_age_days) * 86400;
        std::lock_guard<std::mutex> lk(mtx_);
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            long long last = parse_iso_to_epoch(it->last_used);
            if (last >= 0 && last < cutoff) {
                evicted.push_back(*it);
                it = sessions_.erase(it);
            } else {
                ++it;
            }
        }
        if (!evicted.empty()) save();
        return evicted;
    }

private:
    SessionInfo* find(const std::string& name) {
        for (auto& s : sessions_)
            if (!s.hidden && s.name == name) return &s;
        return nullptr;
    }

    void load() {
        std::ifstream f(path_);
        if (!f) return;
        json j;
        try {
            f >> j;
        } catch (...) {
            return;
        }
        for (auto& item : j) {
            SessionInfo s;
            s.name = item.value("name", "");
            s.id = item.value("id", "");
            s.created = item.value("created", "");
            s.last_used = item.value("last_used", "");
            s.codex_thread_id = item.value("codex_thread_id", "");
            s.codex_thread_provisional = item.value("codex_thread_provisional", false);
            s.hidden = item.value("codex_hidden", false);
            s.discovered = s.hidden;
            sessions_.push_back(s);
        }
    }

    bool save() {
        json j = json::array();
        for (auto& s : sessions_) {
            if (s.discovered && !s.hidden) continue;
            json entry = {{"name", s.name}, {"id", s.id}, {"created", s.created}, {"last_used", s.last_used}};
            if (!s.codex_thread_id.empty()) {
                entry["codex_thread_id"] = s.codex_thread_id;
                entry["codex_thread_provisional"] = s.codex_thread_provisional;
            }
            if (s.hidden) entry["codex_hidden"] = true;
            j.push_back(std::move(entry));
        }
        const auto tmp = path_ + ".tmp";
        std::ofstream f(tmp, std::ios::trunc);
        f << j.dump(2);
        f.close();
        if (!f) return false;
        std::error_code ec;
        fs::rename(tmp, path_, ec);
        return !ec;
    }

    std::string path_;
    std::vector<SessionInfo> sessions_;
    std::mutex mtx_;
};

// Holds prompt responses keyed by client-chosen req_id until the client
// acknowledges them, so a reply survives the client's connection dying
// while Claude was still working. Persisted as one JSON file, rewritten
// atomically (tmp + rename) on every change.
class ResultStore {
public:
    explicit ResultStore(std::string path) : path_(std::move(path)) {
        load();
        // Anything still pending was cut off by a server restart; its agent
        // process is gone, so close it out with an error the client can show.
        bool changed = false;
        for (auto& [id, e] : entries_) {
            if (e.value("state", "") == "pending") {
                e["state"] = "done";
                e["finished"] = now_iso();
                e["response"] = {{"ok", false}, {"error", "server restarted while the prompt was running"}};
                changed = true;
            }
        }
        if (changed) save();
    }

    // Returns false (and fills existing) if req_id is already known.
    bool begin(const std::string& req_id, const std::string& session, json& existing) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (g_cfg.backend == "codex") expire_locked(g_cfg.results_max_age_hours);
        auto it = entries_.find(req_id);
        if (it != entries_.end()) {
            existing = it->second;
            return false;
        }
        entries_[req_id] = {{"req_id", req_id}, {"session", session}, {"state", "pending"}, {"started", now_iso()}};
        save();
        return true;
    }

    void finish(const std::string& req_id, const json& response) {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = entries_.find(req_id);
        if (it == entries_.end()) return;  // session deleted meanwhile
        it->second["state"] = "done";
        it->second["finished"] = now_iso();
        it->second["response"] = response;
        save();
    }

    json all(int max_age_hours) {
        std::lock_guard<std::mutex> lk(mtx_);
        expire_locked(max_age_hours);
        json arr = json::array();
        for (auto& [id, e] : entries_)
            if (e.value("state", "") != "acked") arr.push_back(e);
        return arr;
    }

    void ack(const std::vector<std::string>& ids) {
        std::lock_guard<std::mutex> lk(mtx_);
        bool changed = false;
        for (auto& id : ids) {
            auto it = entries_.find(id);
            if (it == entries_.end()) continue;
            if (g_cfg.backend == "codex") {
                if (it->second.value("state", "") != "done") continue;
                it->second["state"] = "acked";
                it->second.erase("response");
            } else {
                entries_.erase(it);
            }
            changed = true;
        }
        if (changed) save();
    }

    void remove_session(const std::string& session) {
        std::lock_guard<std::mutex> lk(mtx_);
        bool changed = false;
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (it->second.value("session", "") == session) {
                it = entries_.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        if (changed) save();
    }

    void expire(int max_age_hours) {
        std::lock_guard<std::mutex> lk(mtx_);
        expire_locked(max_age_hours);
    }

private:
    void expire_locked(int max_age_hours) {
        if (max_age_hours <= 0) return;
        long long cutoff = static_cast<long long>(std::time(nullptr)) - static_cast<long long>(max_age_hours) * 3600;
        bool changed = false;
        for (auto it = entries_.begin(); it != entries_.end();) {
            const json& e = it->second;
            long long fin = parse_iso_to_epoch(e.value("finished", ""));
            if (fin >= 0 && fin < cutoff) {
                it = entries_.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        if (changed) save();
    }

    void load() {
        std::ifstream f(path_);
        if (!f) return;
        json j;
        try {
            f >> j;
        } catch (...) {
            return;
        }
        if (!j.is_array()) return;
        for (auto& e : j)
            if (e.is_object() && e.contains("req_id")) entries_[e.value("req_id", "")] = e;
    }

    void save() {
        json j = json::array();
        for (auto& [id, e] : entries_) j.push_back(e);
        const std::string tmp = path_ + ".tmp";
        {
            std::ofstream f(tmp, std::ios::trunc);
            f << j.dump(2);
            if (!f) return;
        }
        std::error_code ec;
        fs::rename(tmp, path_, ec);
    }

    std::string path_;
    std::map<std::string, json> entries_;
    std::mutex mtx_;
};

ResultStore* g_results = nullptr;

// Serializes concurrent prompts against the *same* session id, so two
// overlapping requests can't race on the same transcript file.
std::mutex g_locks_mtx;
std::map<std::string, std::shared_ptr<std::mutex>> g_session_locks;

std::shared_ptr<std::mutex> get_session_lock(const std::string& id) {
    std::lock_guard<std::mutex> lk(g_locks_mtx);
    auto it = g_session_locks.find(id);
    if (it != g_session_locks.end()) return it->second;
    auto m = std::make_shared<std::mutex>();
    g_session_locks[id] = m;
    return m;
}

fs::path codex_workdir_in_scope(const fs::path& root, const fs::path& saved) {
    if (!saved.is_absolute()) return {};
    std::error_code ec;
    const auto resolved = fs::canonical(saved, ec);
    if (ec || !fs::is_directory(resolved, ec) || ec) return {};
    const auto relative = resolved.lexically_relative(root);
    if (relative.empty() || *relative.begin() == "..") return {};
    return resolved;
}

void refresh_codex_sessions(Registry& reg) {
    static std::mutex refresh_mutex;
    std::lock_guard<std::mutex> lk(refresh_mutex);
    codex_backend::Connection connection(g_cfg.codex_binary, 5);
    connection.initialize();
    const auto root = fs::current_path();
    json options = {{"currentAccountOnly", true}, {"sortKey", "updated_at"}};
    std::map<std::string, std::string> titles;
    std::vector<SessionInfo> threads;
    const bool discover = g_cfg.codex_discover_sessions;
    while (true) {
        const auto page = codex_backend::Connection::result(connection.request("thread/list", options));
        for (const auto& thread : page.at("data")) {
            const auto id = thread.at("id").get<std::string>();
            const auto& name = thread.at("name");
            const auto title = name.is_string() ? name.get<std::string>() : std::string{};
            titles.emplace(id, title);
            if (!discover) continue;
            const auto saved = thread.at("cwd").get<std::string>();
            SessionInfo session;
            if (g_cfg.codex_discover_recursively) {
                const auto workdir = codex_workdir_in_scope(root, saved);
                if (workdir.empty()) continue;
                session.workdir = workdir.string();
            } else if (fs::path(saved) != root) {
                continue;
            }
            session.id = id;
            session.codex_thread_id = session.id;
            session.discovered = true;
            session.name = "Codex thread " + session.id;
            session.title = title;
            if (session.title.empty()) session.title = "Untitled Codex session";
            session.created = time_iso(thread.at("createdAt").get<std::time_t>());
            session.last_used = time_iso(thread.at("updatedAt").get<std::time_t>());
            threads.push_back(std::move(session));
        }
        const auto& cursor = page.at("nextCursor");
        if (cursor.is_null()) break;
        if (options.contains("cursor") && options.at("cursor") == cursor)
            throw std::runtime_error("Codex returned the same thread cursor twice");
        options["cursor"] = cursor;
    }
    reg.refresh_codex_sessions(titles, std::move(threads));
}

json handle_list(Registry& reg) {
    if (g_cfg.backend == "codex") {
        try {
            refresh_codex_sessions(reg);
        } catch (const std::exception& e) {
            g_logger->log({{"event", "codex_discovery_failed"}, {"error", e.what()}});
        }
    }
    json arr = json::array();
    for (const auto& s : reg.list()) {
        json entry = {{"name", s.name}, {"id", s.id}, {"created", s.created}, {"last_used", s.last_used}};
        if (!s.title.empty()) entry["title"] = s.title;
        if (s.discovered) entry["discovered"] = true;
        if (g_cfg.backend == "codex") entry["history"] = true;
        arr.push_back(std::move(entry));
    }
    return {{"ok", true}, {"sessions", arr}};
}

json handle_create(Registry& reg, const std::string& name) {
    if (name.empty()) return {{"ok", false}, {"error", "name required"}};
    std::string id, err;
    if (!reg.create(name, id, err)) return {{"ok", false}, {"error", err}};
    return {{"ok", true}, {"name", name}, {"id", id}};
}

json codex_chat_messages(const json& turns) {
    json messages = json::array();
    for (const auto& turn : turns) {
        std::string reply;
        const auto flush_reply = [&] {
            if (reply.empty()) return;
            messages.push_back({{"role", "assistant"}, {"text", reply}});
            reply.clear();
        };
        for (const auto& item : turn.at("items")) {
            const auto type = item.value("type", "");
            if (type == "userMessage") {
                flush_reply();
                std::string text;
                for (const auto& part : item.at("content")) {
                    if (part.value("type", "") != "text") continue;
                    if (!text.empty()) text += '\n';
                    text += part.value("text", "");
                }
                if (!text.empty()) messages.push_back({{"role", "user"}, {"text", text}});
            } else if (type == "agentMessage" && item.value("phase", json()) != "commentary") {
                const auto text = item.value("text", "");
                if (text.empty()) continue;
                if (!reply.empty()) reply += "\n\n";
                reply += text;
            }
        }
        flush_reply();
    }
    return messages;
}

json handle_history(Registry& reg, const std::string& name) {
    if (g_cfg.backend != "codex") return {{"ok", false}, {"error", "history unavailable"}};
    const auto session = reg.get_session(name);
    if (session.id.empty()) return {{"ok", false}, {"error", "no such session"}};
    json messages = json::array();
    if (session.codex_thread_id.empty() || session.codex_thread_provisional)
        return {{"ok", true}, {"messages", messages}};

    try {
        codex_backend::Connection connection(g_cfg.codex_binary, 10);
        connection.initialize();
        const auto response = codex_backend::Connection::result(connection.request("thread/read",
            {{"threadId", session.codex_thread_id}, {"includeTurns", true}}));
        messages = codex_chat_messages(response.at("thread").at("turns"));
        return {{"ok", true}, {"messages", messages}};
    } catch (const std::exception& e) {
        return {{"ok", false}, {"error", std::string("Codex history: ") + e.what()}};
    }
}

json handle_delete(Registry& reg, const std::string& name) {
    std::string id;
    if (!reg.get_id(name, id)) return {{"ok", false}, {"error", "no such session"}};
    auto lock = get_session_lock(id);
    std::lock_guard<std::mutex> lk(*lock);
    const auto session = reg.get_session(name);
    if (session.id != id) return {{"ok", false}, {"error", "no such session"}};
    if (g_cfg.backend == "codex" && !session.discovered && !session.codex_thread_id.empty()) {
        try {
            codex_backend::Connection connection(g_cfg.codex_binary, g_cfg.codex_timeout_sec);
            connection.initialize();
            const auto response = connection.request("thread/delete", {{"threadId", session.codex_thread_id}});
            if (!codex_backend::Connection::missing_thread(response))
                codex_backend::Connection::result(response);
        } catch (const std::exception& e) {
            return {{"ok", false}, {"error", std::string("Codex: ") + e.what()}};
        }
    }
    if (!reg.remove(name, id)) return {{"ok", false}, {"error", "no such session"}};
    if (g_cfg.backend == "claude") {
        std::error_code ec;
        fs::remove(transcript_path(id), ec);
    }
    g_results->remove_session(name);
    return {{"ok", true}};
}

json handle_results() {
    return {{"ok", true}, {"results", g_results->all(g_cfg.results_max_age_hours)}};
}

json handle_ack(const json& req) {
    std::vector<std::string> ids;
    if (req.contains("req_ids") && req["req_ids"].is_array())
        for (auto& v : req["req_ids"])
            if (v.is_string()) ids.push_back(v.get<std::string>());
    g_results->ack(ids);
    return {{"ok", true}};
}

json prompt_codex(Registry& reg, SessionInfo session, const std::string& text) {
    try {
        codex_backend::Connection connection(g_cfg.codex_binary, g_cfg.codex_timeout_sec);
        connection.initialize();
        const auto root = fs::current_path();
        auto cwd = root.string();
        std::string thread_id = session.codex_thread_id;
        bool needs_title = false;
        if (g_cfg.codex_discover_recursively && !thread_id.empty()) {
            auto saved = session.workdir;
            if (saved.empty()) {
                const auto response = connection.request("thread/read",
                    {{"threadId", thread_id}, {"includeTurns", false}});
                if (session.codex_thread_provisional && codex_backend::Connection::missing_thread(response))
                    saved = cwd;
                else
                    saved = codex_backend::Connection::result(response).at("thread").at("cwd").get<std::string>();
            }
            const auto workdir = codex_workdir_in_scope(root, saved);
            if (workdir.empty()) throw std::runtime_error("saved working directory is outside the profile or unavailable");
            cwd = workdir.string();
        }
        json options = {{"cwd", cwd}, {"approvalPolicy", "never"}, {"sandbox", "workspace-write"},
                        {"developerInstructions", "This conversation is running through remclaude. "
                         "Skip the local interactive Codex session naming prompts here."}};
        if (!thread_id.empty()) {
            auto resume = options;
            resume["threadId"] = thread_id;
            const auto response = connection.request("thread/resume", resume);
            if (session.codex_thread_provisional && codex_backend::Connection::missing_thread(response))
                thread_id.clear();
            else {
                const auto resumed = codex_backend::Connection::result(response);
                const auto name = resumed.at("thread").value("name", json());
                needs_title = !session.discovered &&
                              (!name.is_string() || name.get<std::string>().empty());
            }
        }
        if (thread_id.empty()) {
            const auto started = codex_backend::Connection::result(connection.request("thread/start", options));
            thread_id = started.at("thread").at("id").get<std::string>();
            reg.set_codex_thread(session.name, thread_id, true);
            session.codex_thread_provisional = true;
            needs_title = true;
        }
        auto response = connection.prompt(thread_id, cwd, text, g_cfg.codex_network_access);
        if (needs_title && response.value("ok", false)) {
            try {
                codex_backend::Connection::result(connection.request("thread/name/set",
                    {{"threadId", thread_id}, {"name", session.name}}));
            } catch (const std::exception& e) {
                g_logger->log({{"event", "codex_title_sync_failed"}, {"error", e.what()}});
            }
        }
        if (session.codex_thread_provisional)
            reg.set_codex_thread(session.name, thread_id, false);
        reg.touch(session.name);
        return response;
    } catch (const std::exception& e) {
        return {{"ok", false}, {"error", std::string("Codex: ") + e.what()}};
    }
}

json handle_prompt(Registry& reg, const std::string& name, const std::string& text) {
    std::string id;
    if (!reg.get_id(name, id)) return {{"ok", false}, {"error", "no such session"}};
    if (text.empty()) return {{"ok", false}, {"error", "prompt text required"}};

    auto lock = get_session_lock(id);
    std::lock_guard<std::mutex> lk(*lock);
    const auto session = reg.get_session(name);
    if (session.id != id) return {{"ok", false}, {"error", "no such session"}};
    if (g_cfg.backend == "codex") return prompt_codex(reg, session, text);

    bool is_first = !fs::exists(transcript_path(id));
    std::vector<std::string> args = {"-p", text, "--output-format", "json", "--dangerously-skip-permissions"};
    if (is_first) {
        args.push_back("--session-id");
        args.push_back(id);
    } else {
        args.push_back("--resume");
        args.push_back(id);
    }

    RunResult r = run_claude(args);
    if (r.exit_code != 0)
        return {{"ok", false}, {"error", "claude exited with code " + std::to_string(r.exit_code) + ": " + r.err}};

    json cj;
    try {
        cj = json::parse(r.out);
    } catch (...) {
        return {{"ok", false}, {"error", "failed to parse claude output"}};
    }

    reg.touch(name);
    return {{"ok", true},
            {"result", cj.value("result", "")},
            {"is_error", cj.value("is_error", false)},
            {"cost_usd", cj.value("total_cost_usd", 0.0)}};
}

// RAII guard so the active-connection counter is decremented on every exit
// path (return, exception, thread end) without repeating the decrement.
class ConnGuard {
public:
    explicit ConnGuard(std::atomic<int>& counter) : counter_(counter) {}
    ~ConnGuard() { counter_.fetch_sub(1); }

private:
    std::atomic<int>& counter_;
};

void handle_client(int fd, Registry* reg, std::string peer, std::atomic<int>* active) {
    ConnGuard guard(*active);

    if (g_cfg.read_timeout_sec > 0) {
        struct timeval tv{};
        tv.tv_sec = g_cfg.read_timeout_sec;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }

    std::string buf;
    char tmp[4096];
    while (true) {
        ssize_t n = read(fd, tmp, sizeof(tmp));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                g_logger->log({{"event", "timeout"}, {"peer", peer}});
            }
            break;
        }
        if (n == 0) break;
        buf.append(tmp, n);

        if (buf.size() > g_cfg.max_line_bytes && buf.find('\n') == std::string::npos) {
            json resp = {{"ok", false}, {"error", "line too long"}};
            send_line(fd, resp.dump() + "\n");
            g_logger->log({{"event", "line_too_long"}, {"peer", peer}});
            close(fd);
            return;
        }

        size_t pos;
        while ((pos = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, pos);
            buf.erase(0, pos + 1);
            if (line.empty()) continue;

            json req;
            try {
                req = json::parse(line);
            } catch (...) {
                send_line(fd, json({{"ok", false}, {"error", "invalid json"}}).dump() + "\n");
                continue;
            }

            if (req.value("token", "") != g_cfg.token) {
                send_line(fd, json({{"ok", false}, {"error", "unauthorized"}}).dump() + "\n");
                g_logger->log({{"event", "unauthorized"}, {"peer", peer}});
                close(fd);
                return;
            }

            std::string cmd = req.value("cmd", "");
            std::string name = req.value("name", "");
            json resp;
            if (cmd == "list") {
                resp = handle_list(*reg);
            } else if (cmd == "history") {
                resp = handle_history(*reg, name);
            } else if (cmd == "create") {
                resp = handle_create(*reg, name);
            } else if (cmd == "delete") {
                resp = handle_delete(*reg, name);
            } else if (cmd == "results") {
                resp = handle_results();
            } else if (cmd == "ack") {
                resp = handle_ack(req);
            } else if (cmd == "prompt") {
                std::string text = req.value("text", "");
                std::string req_id = req.contains("req_id") && req["req_id"].is_string()
                                         ? req["req_id"].get<std::string>() : "";
                if (req_id.size() > 128) {
                    resp = {{"ok", false}, {"error", "req_id too long"}};
                } else if (req_id.empty()) {
                    resp = handle_prompt(*reg, name, text);
                } else {
                    json existing;
                    if (!g_results->begin(req_id, name, existing)) {
                        const auto state = existing.value("state", "");
                        if (state == "done") resp = existing["response"];
                        else if (state == "acked")
                            resp = {{"ok", false}, {"error", "request already acknowledged"}};
                        else resp = {{"ok", false}, {"error", "request is still running"}};
                    } else {
                        resp = handle_prompt(*reg, name, text);
                        // Stored before the send below, so it survives a dead peer.
                        g_results->finish(req_id, resp);
                    }
                }
                g_logger->log({{"event", "prompt"},
                                {"peer", peer},
                                {"session", name},
                                {"prompt_bytes", text.size()},
                                {"ok", resp.value("ok", false)},
                                {"cost_usd", resp.value("cost_usd", 0.0)}});
            } else {
                resp = {{"ok", false}, {"error", "unknown cmd"}};
            }

            if (cmd == "create" || cmd == "delete")
                g_logger->log({{"event", cmd}, {"peer", peer}, {"session", name}, {"ok", resp.value("ok", false)}});

            send_line(fd, resp.dump() + "\n");
        }
    }
    close(fd);
}

bool load_config(const std::string& path, std::string& err) {
    std::ifstream f(path);
    if (!f) {
        err = "cannot open config file: " + path;
        return false;
    }
    json j;
    try {
        f >> j;
    } catch (std::exception& e) {
        err = std::string("invalid config json: ") + e.what();
        return false;
    }
    if (!j.contains("bind_ip") || !j.contains("port") || !j.contains("token")) {
        err = "config must set bind_ip, port, and token";
        return false;
    }
    g_cfg.bind_ip = j.value("bind_ip", "");
    g_cfg.port = j.value("port", 0);
    g_cfg.token = j.value("token", "");
    g_cfg.backend = j.value("backend", g_cfg.backend);
    g_cfg.codex_binary = j.value("codex_binary", g_cfg.codex_binary);
    g_cfg.codex_timeout_sec = j.value("codex_timeout_sec", g_cfg.codex_timeout_sec);
    g_cfg.codex_network_access = j.value("codex_network_access", g_cfg.codex_network_access);
    g_cfg.codex_discover_sessions = j.value("codex_discover_sessions", g_cfg.codex_discover_sessions);
    g_cfg.codex_discover_recursively = j.value("codex_discover_recursively", g_cfg.codex_discover_recursively);
    if (g_cfg.backend != "claude" && g_cfg.backend != "codex") {
        err = "backend must be claude or codex";
        return false;
    }
    if (g_cfg.backend == "codex" && (g_cfg.codex_binary.empty() ||
        g_cfg.codex_timeout_sec < 1 || g_cfg.codex_timeout_sec > 86400)) {
        err = "Codex requires a binary and a timeout between 1 and 86400 seconds";
        return false;
    }
    g_cfg.project_workdir = j.value("project_workdir", g_cfg.project_workdir);
    g_cfg.registry_path = j.value("registry_path", g_cfg.registry_path);
    g_cfg.log_path = j.value("log_path", g_cfg.log_path);
    g_cfg.max_connections = j.value("max_connections", g_cfg.max_connections);
    g_cfg.read_timeout_sec = j.value("read_timeout_sec", g_cfg.read_timeout_sec);
    g_cfg.max_line_bytes = j.value("max_line_bytes", g_cfg.max_line_bytes);
    g_cfg.session_max_age_days = j.value("session_max_age_days", g_cfg.session_max_age_days);
    g_cfg.max_sessions = j.value("max_sessions", g_cfg.max_sessions);
    g_cfg.results_path = j.value("results_path", g_cfg.results_path);
    if (g_cfg.results_path.empty()) g_cfg.results_path = g_cfg.registry_path + ".results.json";
    g_cfg.results_max_age_hours = j.value("results_max_age_hours", g_cfg.results_max_age_hours);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: " << argv[0] << " <config.json>\n";
        std::cerr << "see config.example.json for the format\n";
        return 1;
    }

    std::string err;
    if (!load_config(argv[1], err)) {
        std::cerr << "FATAL: " << err << "\n";
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);

    if (!g_cfg.project_workdir.empty()) {
        std::error_code ec;
        fs::current_path(g_cfg.project_workdir, ec);
        if (ec) {
            std::cerr << "FATAL: cannot chdir to project_workdir '" << g_cfg.project_workdir << "': " << ec.message()
                       << "\n";
            return 1;
        }
    }

    g_logger = std::make_unique<Logger>(g_cfg.log_path);

    if (g_cfg.backend == "claude") {
        std::cerr << "Calibrating project directory (one-time throwaway claude call)...\n";
        if (!discover_project_dir(err)) {
            std::cerr << "FATAL: " << err << "\n";
            return 1;
        }
        std::cerr << "Project directory: " << g_project_dir << "\n";
    } else {
        try {
            codex_backend::Connection connection(g_cfg.codex_binary, 10);
            connection.initialize();
        } catch (const std::exception& e) {
            std::cerr << "FATAL: Codex: " << e.what() << "\n";
            return 1;
        }
    }

    Registry reg(g_cfg.registry_path);
    ResultStore results(g_cfg.results_path);
    g_results = &results;
    results.expire(g_cfg.results_max_age_hours);

    if (g_cfg.backend == "codex" && g_cfg.session_max_age_days > 0) {
        const auto cutoff = std::time(nullptr) - static_cast<long long>(g_cfg.session_max_age_days) * 86400;
        for (const auto& session : reg.list()) {
            const auto last = parse_iso_to_epoch(session.last_used);
            if (last < 0 || last >= cutoff) continue;
            const auto response = handle_delete(reg, session.name);
            g_logger->log({{"event", "eviction"}, {"session", session.name}, {"response", response}});
        }
    } else if (g_cfg.session_max_age_days > 0) {
        auto evicted = reg.evict_older_than(g_cfg.session_max_age_days);
        for (auto& s : evicted) {
            std::error_code ec;
            fs::remove(transcript_path(s.id), ec);
            g_logger->log({{"event", "evicted"}, {"session", s.name}, {"last_used", s.last_used}});
            std::cerr << "Evicted stale session '" << s.name << "' (last used " << s.last_used << ")\n";
        }
    }

    int sock = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(g_cfg.port);
    if (inet_pton(AF_INET, g_cfg.bind_ip.c_str(), &addr.sin_addr) != 1) {
        std::cerr << "invalid bind ip: " << g_cfg.bind_ip << "\n";
        return 1;
    }
    if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        perror("bind");
        return 1;
    }
    if (listen(sock, 16) != 0) {
        perror("listen");
        return 1;
    }
    std::cerr << "Listening on " << g_cfg.bind_ip << ":" << g_cfg.port << "\n";
    g_logger->log({{"event", "startup"}, {"bind_ip", g_cfg.bind_ip}, {"port", g_cfg.port}});

    std::atomic<int> active_connections{0};

    while (true) {
        sockaddr_in client_addr{};
        socklen_t len = sizeof(client_addr);
        int cfd = accept4(sock, reinterpret_cast<sockaddr*>(&client_addr), &len, SOCK_CLOEXEC);
        if (cfd < 0) continue;

        char ipbuf[INET_ADDRSTRLEN] = {0};
        inet_ntop(AF_INET, &client_addr.sin_addr, ipbuf, sizeof(ipbuf));
        std::string peer = std::string(ipbuf) + ":" + std::to_string(ntohs(client_addr.sin_port));

        if (active_connections.load() >= g_cfg.max_connections) {
            send_line(cfd, json({{"ok", false}, {"error", "server busy, try again"}}).dump() + "\n");
            g_logger->log({{"event", "rejected_busy"}, {"peer", peer}});
            close(cfd);
            continue;
        }

        active_connections.fetch_add(1);
        g_logger->log({{"event", "connect"}, {"peer", peer}});
        std::thread(handle_client, cfd, &reg, peer, &active_connections).detach();
    }
}
