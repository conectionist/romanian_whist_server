#ifndef WHIST_TESTS_SERVERPROCESS_H
#define WHIST_TESTS_SERVERPROCESS_H

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <csignal>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace whist::test
{

using namespace std::chrono_literals;

// The environment of a server under test: this process's, with `variables`, each NAME=value, added.
// Analytics settings the test process was started with are left out, so a server has only the ones
// its test gives.
inline std::vector<char*> serverEnvironment(std::vector<std::string>& variables)
{
    std::vector<char*> entries;
    for(char** entry = environ ; *entry != nullptr ; entry++)
    {
        const std::string_view name(*entry);
        if(!name.starts_with("RYBBIT_"))
            entries.push_back(*entry);
    }
    for(std::string& variable : variables)
        entries.push_back(variable.data());
    entries.push_back(nullptr);
    return entries;
}

// whist_server as a child process, with its standard output read through a pipe.
class ServerProcess
{
public:
    explicit ServerProcess(const std::string& configPath, std::vector<std::string> variables = {})
    {
        int fds[2];
        REQUIRE(::pipe(fds) == 0);

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
        posix_spawn_file_actions_addclose(&actions, fds[0]);
        posix_spawn_file_actions_addclose(&actions, fds[1]);

        std::string path = WHIST_SERVER_PATH;
        std::string flag = "--config";
        std::string config = configPath;
        char* argv[] = {path.data(), flag.data(), config.data(), nullptr};
        std::vector<char*> environment = serverEnvironment(variables);
        const int spawned = posix_spawn(&pid_, path.c_str(), &actions, nullptr, argv, environment.data());
        posix_spawn_file_actions_destroy(&actions);
        ::close(fds[1]);
        output_ = fds[0];
        REQUIRE(spawned == 0);
    }

    ~ServerProcess()
    {
        if(pid_ > 0)
        {
            ::kill(pid_, SIGKILL);
            ::waitpid(pid_, nullptr, 0);
        }
        ::close(output_);
    }

    ServerProcess(const ServerProcess&) = delete;
    ServerProcess& operator=(const ServerProcess&) = delete;

    // Reads output until a line contains `text`, and returns the rest of that line after it.
    std::optional<std::string> waitForLine(const std::string& text, std::chrono::milliseconds timeout)
    {
        const auto end = std::chrono::steady_clock::now() + timeout;
        for(;;)
        {
            for(std::size_t lineEnd ; (lineEnd = pending_.find('\n')) != std::string::npos ; )
            {
                const std::string line = pending_.substr(0, lineEnd);
                pending_.erase(0, lineEnd + 1);
                log_ += line + "\n";
                if(const std::size_t at = line.find(text) ; at != std::string::npos)
                    return line.substr(at + text.size());
            }

            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
            if(left <= 0ms)
                return std::nullopt;

            pollfd readable{output_, POLLIN, 0};
            if(::poll(&readable, 1, static_cast<int>(left.count())) <= 0)
                continue;

            char buffer[4096];
            const ssize_t got = ::read(output_, buffer, sizeof buffer);
            if(got <= 0)
                return std::nullopt;
            pending_.append(buffer, static_cast<std::size_t>(got));
        }
    }

    void signal(int number)
    {
        REQUIRE(::kill(pid_, number) == 0);
    }

    // The exit status, or nothing if the process is still running after the timeout.
    std::optional<int> waitForExit(std::chrono::milliseconds timeout)
    {
        const auto end = std::chrono::steady_clock::now() + timeout;
        while(std::chrono::steady_clock::now() < end)
        {
            int status = 0;
            const pid_t done = ::waitpid(pid_, &status, WNOHANG);
            if(done == pid_)
            {
                pid_ = -1;
                return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            }
            std::this_thread::sleep_for(20ms);
        }
        return std::nullopt;
    }

    // Stops the server and reads its output to the end. log() then holds all it printed, what it
    // said while answering requests included.
    void stopAndReadLog()
    {
        signal(SIGTERM);
        // No line holds a newline, so this reads until the server closes its output.
        waitForLine("\n", 10s);
        log_ += pending_;
        pending_.clear();
        REQUIRE(waitForExit(5s) == 0);
    }

    // The lines read so far: by waitForLine, or all of them after stopAndReadLog.
    const std::string& log() const { return log_; }

private:
    pid_t pid_ = -1;
    int output_ = -1;
    std::string pending_;
    std::string log_;
};

// whist_server run to its end with these arguments, such as `--health-check --config <file>`: what it
// printed, and its exit status. It is killed if it takes more than ten seconds.
struct RunResult
{
    int status = -1;
    std::string output;
};

inline RunResult runServer(const std::vector<std::string>& arguments, std::vector<std::string> variables = {})
{
    int fds[2];
    REQUIRE(::pipe(fds) == 0);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_addclose(&actions, fds[1]);

    std::string path = WHIST_SERVER_PATH;
    std::vector<std::string> owned = arguments;
    std::vector<char*> argv{path.data()};
    for(std::string& argument : owned)
        argv.push_back(argument.data());
    argv.push_back(nullptr);

    pid_t pid = -1;
    std::vector<char*> environment = serverEnvironment(variables);
    const int spawned = posix_spawn(&pid, path.c_str(), &actions, nullptr, argv.data(), environment.data());
    posix_spawn_file_actions_destroy(&actions);
    ::close(fds[1]);
    REQUIRE(spawned == 0);

    RunResult result;
    const auto end = std::chrono::steady_clock::now() + 10s;
    for(;;)
    {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
        pollfd readable{fds[0], POLLIN, 0};
        if(left <= 0ms || ::poll(&readable, 1, static_cast<int>(left.count())) <= 0)
        {
            ::kill(pid, SIGKILL);
            break;
        }

        char buffer[1024];
        const ssize_t got = ::read(fds[0], buffer, sizeof buffer);
        if(got <= 0)
            break;
        result.output.append(buffer, static_cast<std::size_t>(got));
    }
    ::close(fds[0]);

    int status = 0;
    ::waitpid(pid, &status, 0);
    result.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return result;
}

} // namespace whist::test

#endif
