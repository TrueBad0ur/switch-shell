#pragma once
#include "profile.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace shell {
class SSH {
public:
    enum class State { Idle, Connecting, Trust, Connected, Closed, Error };
    ~SSH();
    void start(Profile profile, std::string secret, std::string proxyPassword, std::string directory, int cols, int rows);
    void stop();
    void trust(bool accept);
    void send(const std::string& data);
    std::string receive();
    void resize(int cols, int rows);
    State state();
    std::string message();
private:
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
