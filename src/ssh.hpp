#pragma once
#include "profile.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <deque>
#include <vector>
struct _LIBSSH2_SESSION;

namespace shell {
class SSH {
public:
    enum class State { Idle, Connecting, Trust, Connected, Closed, Error };
    enum class Mode { Shell, Files };
    struct File { std::string name; bool directory = false; uint64_t size = 0; };
    struct Files {
        bool busy = false;
        std::string path, status, error;
        std::vector<File> entries;
        uint64_t done = 0, total = 0;
    };
    ~SSH();
    void start(Profile profile, std::string secret, std::string proxyPassword, std::string directory, int cols, int rows, Mode mode = Mode::Shell);
    void stop();
    void trust(bool accept);
    void send(const std::string& data);
    std::string receive();
    void resize(int cols, int rows);
    State state();
    std::string message();
    void list(const std::string& path);
    void download(const std::string& remote, const std::string& local, bool overwrite = false);
    void upload(const std::string& local, const std::string& remote, bool overwrite);
    void cancelFile();
    Files files();
private:
    struct Job { enum Type { List, Download, Upload } type; std::string remote, local; bool overwrite = false; };
    std::deque<Job> jobs_;
    Files files_;
    std::atomic<bool> cancelFile_{false};
    Mode mode_ = Mode::Shell;
    void queue(Job job);
    void runFiles(_LIBSSH2_SESSION* session, int socket);
    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::atomic<bool> cancel_{false};
    State state_ = State::Idle;
    std::string message_, incoming_, outgoing_;
    int approval_ = 0, cols_ = 80, rows_ = 24;
    void setState(State value, const std::string& message);
    void run(Profile profile, std::string secret, std::string proxyPassword, std::string directory);
};
}
