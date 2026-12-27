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
    enum class State {
        Idle, Connecting, Trust, Connected, Closed, Error
    };
    enum class Mode {
        Shell, Files
    };
    struct File {
        std::string name;
        bool directory = false;
        uint64_t size = 0;
    };
    struct Files {
        bool busy = false;
        std::string path, status, error;
        std::vector<File> entries;
        uint64_t done = 0, total = 0;
    };
    struct Options {
        Profile profile;
        std::string secret, proxyPassword, directory;
        int cols = 80, rows = 24;
        Mode mode = Mode::Shell;
    };
    ~SSH();
    // Stops the previous worker, then starts a joinable connection worker.
    void start(Options options);
    void stop();
    void trust(bool accept);
    // False means no bytes were queued (disconnected or outgoing buffer full).
    bool send(const std::string& data);
    std::string receive();
    void resize(int cols, int rows);
    State state();
    std::string message();
    bool hostKeyChanged();
    void list(const std::string& path);
    void download(const std::string& remote, const std::string& local, bool overwrite = false);
    void upload(const std::string& local, const std::string& remote, bool overwrite);
    void cancelFile();
    // Thread-safe value snapshot; reuse it within an update/render operation.
    Files files();
private:
    struct Connection;
    struct FileWorker;
    void connectTCP(Connection& connection, const Profile& profile);
    void connectProxy(Connection& connection, const Profile& profile, std::string& password);
    void verifyHost(Connection& connection, const Profile& profile, const std::string& directory);
    void authenticate(Connection& connection, const Options& options);
    void openShell(Connection& connection);
    void runShell(Connection& connection);
    void resizeShell(Connection& connection);
    void writeShell(Connection& connection);
    void readShell(Connection& connection);
    struct Job {
        enum Type {
            List, Download, Upload
        }
        type;
        std::string remote, local;
        bool overwrite = false;
    };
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
    bool keyChanged_ = false;
    void setState(State value, const std::string& message);
    void run(Options options);
};
}
