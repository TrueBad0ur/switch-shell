#pragma once
#include "ssh.hpp"
#include <string>

namespace shell {
enum ProfileField {
    Name, Host, Port, User, Authentication, PrivateKey, Passphrase,
    ProxyHost, ProxyPort, ProxyUser, SaveProfile, ProfileFieldCount
};

inline std::string joinPath(const std::string& base, const std::string& name) {
    return base + (base.empty() || base.back() != '/' ? "/" : "") + name;
}
inline std::string parentPath(std::string path) {
    while (path.size() > 1 && path.back() == '/' && path[path.size() - 2] != ':') {
        path.pop_back();
    }
    const auto split = path.rfind('/');
    if (split == std::string::npos) {
        return ".";
    }
    if (!split) {
        return "/";
    }
    if (path[split - 1] == ':') {
        return path.substr(0, split + 1);
    }
    return path.substr(0, split);
}

// A transfer completion refreshes both panes; a failed operation only refreshes
// local files. Rendering consumes snapshots and never schedules network work.
struct FileRefresh {
    struct Update {
        bool local = false, remote = false;
    };
    Update update(SSH::State state, const SSH::Files& files) {
        const bool finished = wasBusy_ && !files.busy;
            Update next{finished, state == SSH::State::Connected && !files.busy && files.error.empty() &&
        (files.path.empty() || (finished && files.status == "Transfer complete"))};
        wasBusy_ = files.busy || next.remote;
        return next;
    }
private:
    bool wasBusy_ = false;
};
}
