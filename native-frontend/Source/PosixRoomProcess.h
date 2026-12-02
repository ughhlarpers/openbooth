#pragma once

#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <string>
#include <system_error>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char** environ;
#endif

namespace syzygy {
// The owner starts and reaps the child. I/O threads may use the socket until
// shutdown, and the owner closes its descriptor only after joining them.
class PosixRoomProcess {
public:
    PosixRoomProcess() = default;
    PosixRoomProcess(const PosixRoomProcess&) = delete;
    PosixRoomProcess& operator=(const PosixRoomProcess&) = delete;
    ~PosixRoomProcess() { interrupt(); terminate(); closeSocket(); }

    void start(const std::string& executable, const std::string& script) {
        int sockets[2];
#ifdef __linux__
        constexpr int socketType = SOCK_STREAM | SOCK_CLOEXEC;
#else
        constexpr int socketType = SOCK_STREAM;
#endif
        if (::socketpair(AF_UNIX, socketType, 0, sockets) < 0)
            fail(errno, "Cannot create room helper socket");

        try {
            for (auto& fd : sockets) {
                if (fd <= STDERR_FILENO) {
                    const int duplicate = ::fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
                    if (duplicate < 0) fail(errno, "Cannot reserve room helper descriptor");
                    ::close(fd);
                    fd = duplicate;
                } else if (::fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
                    fail(errno, "Cannot protect room helper descriptor");
                }
            }
#ifdef __APPLE__
            const int enabled = 1;
            if (::setsockopt(sockets[0], SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) < 0)
                fail(errno, "Cannot configure room helper socket");
#endif

            posix_spawn_file_actions_t actions;
            int error = ::posix_spawn_file_actions_init(&actions);
            if (error) fail(error, "Cannot initialize room helper process");
            error = ::posix_spawn_file_actions_adddup2(&actions, sockets[1], STDIN_FILENO);
            if (!error) error = ::posix_spawn_file_actions_adddup2(&actions, sockets[1], STDOUT_FILENO);
            if (!error) {
                char* args[] = {const_cast<char*>(executable.c_str()), const_cast<char*>(script.c_str()), nullptr};
#ifdef __APPLE__
                auto* environment = *_NSGetEnviron();
#else
                auto* environment = environ;
#endif
                pid_t child = -1;
                error = ::posix_spawn(&child, executable.c_str(), &actions, nullptr, args, environment);
                if (!error) pid = child;
            }
            ::posix_spawn_file_actions_destroy(&actions);
            if (error) fail(error, "Cannot launch room helper");
        } catch (...) {
            ::close(sockets[0]);
            ::close(sockets[1]);
            throw;
        }
        ::close(sockets[1]);
        socket = sockets[0];
    }

    size_t readSome(char* data, size_t bytes) const {
        ssize_t count;
        do { count = ::recv(socket, data, bytes, 0); } while (count < 0 && errno == EINTR);
        return count > 0 ? static_cast<size_t>(count) : 0;
    }

    size_t writeSome(const char* data, size_t bytes) const {
#ifdef __APPLE__
        constexpr int flags = 0;
#else
        constexpr int flags = MSG_NOSIGNAL;
#endif
        ssize_t count;
        do { count = ::send(socket, data, bytes, flags); } while (count < 0 && errno == EINTR);
        return count > 0 ? static_cast<size_t>(count) : 0;
    }

    void interrupt() const {
        if (socket >= 0) ::shutdown(socket, SHUT_RDWR);
    }

    bool waitForExit(std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (pid > 0) {
            if (reap(WNOHANG)) return true;
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return true;
    }

    void terminate() {
        if (!reap(WNOHANG)) {
            ::kill(pid, SIGKILL);
            reap(0);
        }
    }

    void closeSocket() {
        if (socket >= 0) ::close(socket);
        socket = -1;
    }

private:
    int socket = -1;
    pid_t pid = -1;

    static void fail(int error, const char* message) {
        throw std::system_error(error, std::generic_category(), message);
    }

    bool reap(int options) {
        if (pid <= 0) return true;
        pid_t result;
        do { result = ::waitpid(pid, nullptr, options); } while (result < 0 && errno == EINTR);
        if (result == pid || (result < 0 && errno == ECHILD)) pid = -1;
        return pid <= 0;
    }
};
}
