#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <notaker/tools.hpp>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace notaker {
namespace {
struct Fd {
    int value{-1};
    Fd() = default;

    explicit Fd(int v) : value(v) {}

    ~Fd() { close(); }

    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;

    void close() {
        if (value >= 0) {
            ::close(value);
            value = -1;
        }
    }
};

// A closed tool stdin must not deliver SIGPIPE to the UI process. Change only the
// calling worker's signal mask, and consume only a newly generated pending signal.
struct PipeSignalGuard {
    sigset_t original{}, blocked{};
    bool pending_before{}, changed{};

    PipeSignalGuard() {
        sigemptyset(&blocked);
        sigaddset(&blocked, SIGPIPE);
        sigset_t pending{};
        sigpending(&pending);
        pending_before = sigismember(&pending, SIGPIPE) == 1;
        changed = pthread_sigmask(SIG_BLOCK, &blocked, &original) == 0;
    }

    ~PipeSignalGuard() {
        if (!changed)
            return;
        if (!pending_before && sigismember(&original, SIGPIPE) != 1) {
            timespec zero{};
            while (sigtimedwait(&blocked, nullptr, &zero) < 0 && errno == EINTR) {
            }
        }
        pthread_sigmask(SIG_SETMASK, &original, nullptr);
    }
};

void nonblock(int fd) {
    const auto flags = fcntl(fd, F_GETFL);
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}
}  // namespace

ProcessResult run_process(const ProcessRequest& request, std::stop_token stop) {
    ProcessResult result;
    if (request.argv.empty() || request.argv.front().empty()) {
        result.error = "No tool executable configured";
        return result;
    }
    for (const auto& arg : request.argv)
        if (arg.find('\0') != arg.npos) {
            result.error = "Tool argument contains a NUL byte";
            return result;
        }
    if (stop.stop_requested()) {
        result.cancelled = true;
        result.error = "Cancelled";
        return result;
    }
    int in[2], out[2], err[2];
    if (pipe2(in, O_CLOEXEC) < 0) {
        result.error = std::strerror(errno);
        return result;
    }
    Fd in_read(in[0]), in_write(in[1]);
    if (pipe2(out, O_CLOEXEC) < 0) {
        result.error = std::strerror(errno);
        return result;
    }
    Fd out_read(out[0]), out_write(out[1]);
    if (pipe2(err, O_CLOEXEC) < 0) {
        result.error = std::strerror(errno);
        return result;
    }
    Fd err_read(err[0]), err_write(err[1]);
    std::vector<char*> argv;
    for (const auto& arg : request.argv)
        argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in_read.value, STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, out_write.value, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err_write.value, STDERR_FILENO);
    for (int fd : {in_read.value, in_write.value, out_read.value, out_write.value, err_read.value,
                   err_write.value})
        if (fd > STDERR_FILENO)
            posix_spawn_file_actions_addclose(&actions, fd);
    const auto cwd = request.working_directory.string();
    if (!cwd.empty())
        posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str());
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    pid_t pid{};
    const int error = posix_spawnp(&pid, argv[0], &actions, &attributes, argv.data(), environ);
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    if (error) {
        result.error = request.argv.front() + ": " + std::strerror(error);
        return result;
    }
    in_read.close();
    out_write.close();
    err_write.close();
    nonblock(in_write.value);
    nonblock(out_read.value);
    nonblock(err_read.value);
    PipeSignalGuard guard;
    const auto deadline = std::chrono::steady_clock::now() + request.timeout;
    std::chrono::steady_clock::time_point killed_at{};
    bool killed = false, reaped = false;
    int status = 0;
    std::size_t sent = 0;
    auto terminate = [&] {
        if (!killed) {
            kill(-pid, SIGKILL);
            killed = true;
            killed_at = std::chrono::steady_clock::now();
            in_write.close();
        }
    };
    auto read_output = [&](Fd& fd, std::string& dest) {
        std::array<char, 8192> buffer{};
        // Bounded per iteration so a producer cannot starve timeout/cancel checks.
        for (int reads = 0; reads < 32 && fd.value >= 0; ++reads) {
            const auto count = read(fd.value, buffer.data(), buffer.size());
            if (count > 0) {
                const auto remaining = request.output_limit -
                                       std::min(request.output_limit,
                                                result.output.size() + result.error_output.size());
                dest.append(buffer.data(), std::min(remaining, static_cast<std::size_t>(count)));
                if (static_cast<std::size_t>(count) > remaining) {
                    result.output_limit_exceeded = true;
                    result.error = "Tool output exceeded the configured limit";
                    terminate();
                    fd.close();
                }
            } else if (count == 0)
                fd.close();
            else if (errno == EINTR)
                continue;
            else if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            else {
                result.error = std::strerror(errno);
                terminate();
                fd.close();
            }
        }
    };
    while (!reaped || out_read.value >= 0 || err_read.value >= 0) {
        const auto now = std::chrono::steady_clock::now();
        if (!killed && stop.stop_requested()) {
            result.cancelled = true;
            result.error = "Cancelled";
            terminate();
        }
        if (!killed && now >= deadline) {
            result.timed_out = true;
            result.error = "Tool timed out";
            terminate();
        }
        if (sent == request.input.size())
            in_write.close();
        std::array<pollfd, 3> fds{{{out_read.value, POLLIN, 0},
                                   {err_read.value, POLLIN, 0},
                                   {in_write.value, POLLOUT, 0}}};
        const auto poll_result = poll(fds.data(), fds.size(), 20);
        if (poll_result < 0 && errno != EINTR) {
            result.error = std::strerror(errno);
            terminate();
        }
        read_output(out_read, result.output);
        read_output(err_read, result.error_output);
        if (in_write.value >= 0 && (fds[2].revents & (POLLOUT | POLLERR | POLLHUP))) {
            const auto count = write(in_write.value, request.input.data() + sent,
                                     std::min<std::size_t>(65536, request.input.size() - sent));
            if (count > 0)
                sent += static_cast<std::size_t>(count);
            else if (count < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
                in_write.close();
        }
        if (!reaped) {
            const auto waited = waitpid(pid, &status, WNOHANG);
            if (waited == pid) {
                reaped = true;
                in_write.close();
            } else if (waited < 0 && errno != EINTR) {
                reaped = true;
                result.error = std::strerror(errno);
            }
        }
        if (killed &&
            std::chrono::steady_clock::now() - killed_at > std::chrono::milliseconds(250)) {
            out_read.close();
            err_read.close();
        }
    }
    if (WIFEXITED(status))
        result.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        result.exit_code = 128 + WTERMSIG(status);
    return result;
}
}  // namespace notaker
