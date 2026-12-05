#pragma once

#include <nlohmann/json.hpp>

#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <deque>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>

extern char** environ;

namespace codex_backend {

using json = nlohmann::json;

// One App Server connection per operation. Codex persists threads on disk;
// the remclaude session lock serializes operations on the same thread.
class Connection {
public:
    Connection(const std::string& binary, int timeout_seconds)
        : deadline_(Clock::now() + std::chrono::seconds(timeout_seconds)) {
        int endpoints[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, endpoints) == -1)
            throw std::runtime_error("cannot open Codex App Server transport");

        posix_spawn_file_actions_t actions;
        int error = posix_spawn_file_actions_init(&actions);
        if (!error) {
            error = posix_spawn_file_actions_adddup2(&actions, endpoints[1], STDIN_FILENO);
            if (!error)
                error = posix_spawn_file_actions_adddup2(&actions, endpoints[1], STDOUT_FILENO);
            char* argv[] = {const_cast<char*>(binary.c_str()), const_cast<char*>("app-server"),
                            const_cast<char*>("--listen"), const_cast<char*>("stdio://"), nullptr};
            if (!error)
                error = posix_spawnp(&pid_, binary.c_str(), &actions, nullptr, argv, environ);
            posix_spawn_file_actions_destroy(&actions);
        }
        close(endpoints[1]);
        if (error) {
            close(endpoints[0]);
            throw std::runtime_error("cannot start Codex App Server: " +
                                     std::string(std::generic_category().message(error)));
        }
        fd_ = endpoints[0];
    }

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    ~Connection() {
        close(fd_);
        if (Clock::now() < deadline_) {
            for (int attempt = 0; attempt < 20; ++attempt) {
                if (waitpid(pid_, nullptr, WNOHANG) == pid_) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        if (waitpid(pid_, nullptr, WNOHANG) == pid_) return;
        kill(pid_, SIGKILL);
        while (waitpid(pid_, nullptr, 0) == -1 && errno == EINTR) {}
    }

    void initialize() {
        result(request("initialize", {{"clientInfo", {{"name", "remclaude"}, {"version", "1"}}}}));
        send({{"method", "initialized"}, {"params", json::object()}});
    }

    json request(const std::string& method, const json& params) {
        const int id = next_id_++;
        send({{"id", id}, {"method", method}, {"params", params}});
        while (true) {
            json message = receive();
            if (handle_server_request(message)) continue;
            if (message.value("id", json()) == id) return message;
            if (method == "turn/start" && message.contains("method"))
                early_events_.push_back(std::move(message));
        }
    }

    static json result(const json& message) {
        if (message.contains("error"))
            throw std::runtime_error(message.at("error").at("message").get<std::string>());
        return message.at("result");
    }

    json prompt(const std::string& thread_id, const std::string& cwd, const std::string& text,
                bool network_access) {
        auto initial = result(request("turn/start", {
            {"threadId", thread_id}, {"cwd", cwd}, {"approvalPolicy", "never"},
            {"sandboxPolicy", {{"type", "workspaceWrite"}, {"networkAccess", network_access}}},
            {"input", json::array({{{"type", "text"}, {"text", text}}})}
        }));
        const auto turn_id = initial.at("turn").at("id").get<std::string>();
        std::string reply;
        while (true) {
            const auto message = next_event();
            if (handle_server_request(message) || !message.contains("method")) continue;
            const auto method = message.at("method").get<std::string>();
            const auto& params = message.at("params");
            if (params.value("threadId", "") != thread_id) continue;
            if (method == "item/completed" && params.value("turnId", "") == turn_id) {
                const auto& item = params.at("item");
                if (item.value("type", "") == "agentMessage" &&
                    item.value("phase", json()) != "commentary") {
                    const auto text = item.value("text", "");
                    if (!text.empty()) {
                        if (!reply.empty()) reply += "\n\n";
                        reply += text;
                    }
                }
            }
            if (method == "turn/completed" && params.at("turn").at("id") == turn_id) {
                const auto& turn = params.at("turn");
                const auto status = turn.at("status").get<std::string>();
                if (status != "completed") {
                    const auto error = turn.value("error", json());
                    throw std::runtime_error(error.is_object() ? error.value("message", status) : status);
                }
                return {{"ok", true}, {"result", reply}, {"is_error", false}};
            }
        }
    }

    static bool missing_thread(const json& response) {
        const auto error = response.value("error", json());
        if (!error.is_object()) return false;
        const auto message = error.value("message", "");
        return message.rfind("no rollout found for thread id ", 0) == 0;
    }

private:
    using Clock = std::chrono::steady_clock;

    json next_event() {
        if (early_events_.empty()) return receive();
        auto message = std::move(early_events_.front());
        early_events_.pop_front();
        return message;
    }

    void ready(short events) const {
        while (true) {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline_ - Clock::now()).count();
            if (remaining <= 0) throw std::runtime_error("Codex App Server timed out");
            pollfd fd{fd_, events, 0};
            const int status = poll(&fd, 1, static_cast<int>(remaining));
            if (status > 0) return;
            if (status == -1 && errno != EINTR)
                throw std::runtime_error("Codex App Server transport failed");
        }
    }

    void send(const json& message) const {
        const auto line = message.dump() + '\n';
        size_t offset = 0;
        while (offset < line.size()) {
            ready(POLLOUT);
            const auto written = ::send(fd_, line.data() + offset, line.size() - offset,
                                        MSG_DONTWAIT | MSG_NOSIGNAL);
            if (written < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (written <= 0) throw std::runtime_error("Codex App Server closed its input");
            offset += static_cast<size_t>(written);
        }
    }

    json receive() {
        constexpr size_t max_message_bytes = 16 * 1024 * 1024;
        while (true) {
            const auto end = buffer_.find('\n');
            if (end != std::string::npos) {
                auto message = json::parse(buffer_.substr(0, end));
                buffer_.erase(0, end + 1);
                return message;
            }
            if (buffer_.size() >= max_message_bytes)
                throw std::runtime_error("Codex App Server message too large");
            ready(POLLIN);
            char data[8192];
            const auto count = recv(fd_, data, sizeof(data), MSG_DONTWAIT);
            if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (count <= 0) throw std::runtime_error("Codex App Server exited before replying");
            buffer_.append(data, static_cast<size_t>(count));
        }
    }

    bool handle_server_request(const json& message) const {
        if (!message.contains("method") || !message.contains("id")) return false;
        // Legacy remclaude clients cannot answer interactive requests.
        send({{"id", message.at("id")}, {"error", {
            {"code", -32601}, {"message", "Interactive Codex requests are unavailable"}
        }}});
        return true;
    }

    Clock::time_point deadline_;
    pid_t pid_ = -1;
    int fd_ = -1;
    int next_id_ = 1;
    std::string buffer_;
    std::deque<json> early_events_;
};

}  // namespace codex_backend
