#pragma once

#include "Honey/core/console_commands.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Honey {

    // Lets local programs run console commands in this editor, through a Unix domain socket that only the
    // current user can reach (`tools/honeyctl` is the client). One command per line in, one JSON object per
    // line out, in order: {"ok": true, "output": "..."}.
    //
    // A single thread does all the socket I/O. It only moves text: commands go to the main thread through
    // TaskSystem::enqueue_main(), results come back through m_replies. Not implemented on Windows yet.
    class RemoteConsole {
    public:
        RemoteConsole() = default;
        ~RemoteConsole() { stop(); }
        RemoteConsole(const RemoteConsole&) = delete;
        RemoteConsole& operator=(const RemoteConsole&) = delete;

        void start(); // on failure, logs a warning and the editor runs without remote access

        // Sends the replies posted so far, then disconnects everyone. Call it after ConsoleCommands::shutdown(),
        // which answers every unfinished command, and before TaskSystem::shutdown().
        void stop();

    private:
        struct Client {
            uint64_t id = 0;
            int fd = -1;
            std::string in;           // received, no complete line yet
            std::string out;          // not sent yet
            size_t awaiting = 0;      // commands submitted but not answered
            bool input_closed = false;
            bool dead = false;
        };
        struct Reply {
            uint64_t client = 0;
            std::string text;
        };

        bool open_socket(std::string& error);
        void close_socket();

        // Socket thread
        void run();
        void accept_client(std::vector<Client>& clients);
        void receive(Client& client);
        void deliver_replies(std::vector<Client>& clients);

        // Main thread
        void post_reply(uint64_t client, const ConsoleResult& result);

        void wake() const;

        std::filesystem::path m_socket_path;
        int m_listen_fd = -1;
        int m_wake_fds[2] = {-1, -1}; // pipe: a byte here ends the thread's poll()
        uint64_t m_next_client_id = 1;

        std::thread m_thread;
        std::atomic<bool> m_stopping{false};
        std::mutex m_replies_mutex;
        std::vector<Reply> m_replies;
    };

}
