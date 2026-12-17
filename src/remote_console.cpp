#include "hnpch.h"
#include "remote_console.h"

#include "Honey/core/log.h"
#include "Honey/core/task_system.h"
#include "Honey/utils/string_utils.h"

#include <tinygltf/json.hpp>

#if !defined(HN_PLATFORM_WINDOWS)
    #include <cerrno>
    #include <csignal>
    #include <cstring>
    #include <fcntl.h>
    #include <poll.h>
    #include <sys/socket.h>
    #include <sys/stat.h>
    #include <sys/un.h>
    #include <unistd.h>
#endif

namespace Honey {

    namespace {
        // One reply line of the protocol.
        std::string encode_reply(bool ok, const std::string& output) {
            const nlohmann::json json = {{"ok", ok}, {"output", output}};
            // File names needn't be valid UTF-8, and dump() throws on that by default.
            return json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
        }
    }

    void RemoteConsole::post_reply(uint64_t client, const ConsoleResult& result) {
        {
            std::scoped_lock lock(m_replies_mutex);
            m_replies.push_back({ client, encode_reply(result.status == ConsoleResult::Status::success, result.text) });
        }
        wake();
    }

#if defined(HN_PLATFORM_WINDOWS)

    void RemoteConsole::start() { HN_INFO("Remote console: not supported on Windows yet"); }
    void RemoteConsole::stop() {}
    void RemoteConsole::wake() const {}

#else

    namespace {
        constexpr size_t max_line_length = 64 * 1024;
        constexpr size_t max_clients = 16;
        constexpr std::string_view socket_prefix = "honey-editor-";
        constexpr std::string_view socket_extension = ".sock";

#if defined(MSG_NOSIGNAL)
        constexpr int send_flags = MSG_NOSIGNAL;
#else
        constexpr int send_flags = 0; // macOS: SO_NOSIGPIPE is set on the socket instead
#endif

        std::string last_error(const std::string& what) {
            return what + ": " + std::strerror(errno);
        }

        // Non-blocking, and closed in child processes: a script build must not keep a connection open.
        void configure(int fd) {
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        }

        void close_fd(int& fd) {
            if (fd >= 0)
                close(fd);
            fd = -1;
        }

        // The folder is what keeps other users out, so it must belong to this user alone. tools/honeyctl looks
        // in the same two places. Empty and an error message on failure.
        std::filesystem::path socket_folder(std::string& error) {
            if (const char* runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime)
                return runtime;

            const std::filesystem::path folder = "/tmp/honey-editor-" + std::to_string(getuid());
            if (mkdir(folder.c_str(), 0700) != 0 && errno != EEXIST) {
                error = last_error("couldn't create " + folder.string());
                return {};
            }
            struct stat info{};
            if (lstat(folder.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != getuid() ||
                (info.st_mode & 077) != 0) {
                error = folder.string() + " isn't a private folder of this user";
                return {};
            }
            return folder;
        }

        // Crashed editors leave their socket file behind.
        void remove_stale_sockets(const std::filesystem::path& folder) {
            std::error_code ec;
            for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                const std::string name = it->path().filename().string();
                if (!name.starts_with(socket_prefix) || !name.ends_with(socket_extension) ||
                    name.size() <= socket_prefix.size() + socket_extension.size())
                    continue;
                const std::optional<int> pid = StringUtils::parse_int(std::string_view(name).substr(
                    socket_prefix.size(), name.size() - socket_prefix.size() - socket_extension.size()));
                if (pid && *pid > 0 && kill(*pid, 0) != 0 && errno == ESRCH)
                    unlink(it->path().c_str());
            }
        }
    }

    void RemoteConsole::start() {
        if (m_thread.joinable())
            return;

        std::string error;
        if (!open_socket(error)) {
            close_socket();
            HN_WARN("Remote console unavailable: {}", error);
            return;
        }
        m_stopping = false;
        m_thread = std::thread(&RemoteConsole::run, this);
        HN_INFO("Remote console listening on {}", m_socket_path.string());
    }

    void RemoteConsole::stop() {
        if (!m_thread.joinable())
            return;
        m_stopping = true;
        wake();
        m_thread.join();
        close_socket();
    }

    bool RemoteConsole::open_socket(std::string& error) {
        const std::filesystem::path folder = socket_folder(error);
        if (folder.empty())
            return false;
        remove_stale_sockets(folder);

        const std::filesystem::path path =
            folder / (std::string(socket_prefix) + std::to_string(getpid()) + std::string(socket_extension));
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        if (path.native().size() >= sizeof(address.sun_path)) {
            error = "socket path is too long: " + path.string();
            return false;
        }
        std::memcpy(address.sun_path, path.c_str(), path.native().size() + 1);

        if (pipe(m_wake_fds) != 0) {
            error = last_error("pipe");
            return false;
        }
        configure(m_wake_fds[0]);
        configure(m_wake_fds[1]);

        m_listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (m_listen_fd < 0) {
            error = last_error("socket");
            return false;
        }
        configure(m_listen_fd);

        unlink(path.c_str()); // left by a crashed editor that had the same process id
        if (bind(m_listen_fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
            error = last_error("couldn't create " + path.string());
            return false;
        }
        m_socket_path = path; // from here on it's ours to remove
        if (chmod(path.c_str(), 0600) != 0 || listen(m_listen_fd, 8) != 0) {
            error = last_error("couldn't listen on " + path.string());
            return false;
        }
        return true;
    }

    void RemoteConsole::close_socket() {
        if (!m_socket_path.empty())
            unlink(m_socket_path.c_str());
        m_socket_path.clear();
        close_fd(m_listen_fd);
        close_fd(m_wake_fds[0]);
        close_fd(m_wake_fds[1]);
    }

    void RemoteConsole::wake() const {
        const char byte = 0;
        // A full pipe is fine: the thread is already due to wake up.
        [[maybe_unused]] const ssize_t written = write(m_wake_fds[1], &byte, 1);
    }

    void RemoteConsole::run() {
        std::vector<Client> clients;
        std::vector<pollfd> fds;
        while (true) {
            // Read before the replies are collected, so the last round includes everything posted before stop().
            const bool stopping = m_stopping;
            deliver_replies(clients);
            if (stopping)
                break;

            fds.clear();
            fds.push_back({ m_wake_fds[0], POLLIN, 0 });
            fds.push_back({ m_listen_fd, static_cast<short>(clients.size() < max_clients ? POLLIN : 0), 0 });
            for (const Client& client : clients) {
                const int events = (client.input_closed ? 0 : POLLIN) | (client.out.empty() ? 0 : POLLOUT);
                fds.push_back({ client.fd, static_cast<short>(events), 0 });
            }
            if (poll(fds.data(), static_cast<nfds_t>(fds.size()), -1) < 0)
                continue; // EINTR

            if (fds[0].revents) {
                char drained[64];
                while (read(m_wake_fds[0], drained, sizeof(drained)) > 0) {}
            }
            for (size_t i = 0; i < clients.size(); ++i) {
                if (fds[i + 2].revents & (POLLIN | POLLHUP | POLLERR))
                    receive(clients[i]);
            }
            if (fds[1].revents & POLLIN) // last: it adds to `clients`
                accept_client(clients);
        }
        for (Client& client : clients)
            close_fd(client.fd);
    }

    void RemoteConsole::accept_client(std::vector<Client>& clients) {
        const int fd = accept(m_listen_fd, nullptr, nullptr);
        if (fd < 0)
            return;
        configure(fd);
#if defined(SO_NOSIGPIPE)
        const int on = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
        clients.push_back({ .id = m_next_client_id++, .fd = fd });
    }

    void RemoteConsole::receive(Client& client) {
        if (client.input_closed) { // only a hangup wakes us now: nobody is left to read the replies
            client.dead = true;
            return;
        }

        char buffer[4096];
        const ssize_t count = recv(client.fd, buffer, sizeof(buffer), 0);
        if (count < 0) {
            client.dead = errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR;
            return;
        }
        if (count == 0) { // it may still be reading, so it stays until its replies are sent
            client.input_closed = true;
            return;
        }
        client.in.append(buffer, static_cast<size_t>(count));

        size_t start = 0;
        for (size_t end; (end = client.in.find('\n', start)) != std::string::npos; start = end + 1) {
            ++client.awaiting;
            TaskSystem::enqueue_main([this, id = client.id, line = client.in.substr(start, end - start)]() {
                ConsoleCommands::submit(line, [this, id](const ConsoleResult& result) { post_reply(id, result); });
            });
        }
        client.in.erase(0, start);

        if (client.in.size() > max_line_length) {
            client.in.clear();
            client.out += encode_reply(false, "Command line is too long");
            client.input_closed = true;
        }
    }

    void RemoteConsole::deliver_replies(std::vector<Client>& clients) {
        std::vector<Reply> replies;
        {
            std::scoped_lock lock(m_replies_mutex);
            replies.swap(m_replies);
        }
        for (const Reply& reply : replies) {
            const auto it = std::ranges::find(clients, reply.client, &Client::id);
            if (it == clients.end())
                continue; // disconnected meanwhile
            it->out += reply.text;
            --it->awaiting;
        }

        for (Client& client : clients) {
            while (!client.dead && !client.out.empty()) {
                const ssize_t count = send(client.fd, client.out.data(), client.out.size(), send_flags);
                if (count > 0) {
                    client.out.erase(0, static_cast<size_t>(count));
                } else {
                    client.dead = errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR;
                    break; // poll() reports when there's room again
                }
            }
            if (client.dead || (client.input_closed && client.awaiting == 0 && client.out.empty()))
                close_fd(client.fd);
        }
        std::erase_if(clients, [](const Client& client) { return client.fd < 0; });
    }

#endif

}
