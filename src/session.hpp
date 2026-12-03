#pragma once
#include "ssh.hpp"
#include "ui_model.hpp"
#include "terminal.hpp"
#include <memory>

namespace shell {
struct Session {
    Profile profile;
    SSH shell, files;
    std::unique_ptr<Terminal> terminal;
    std::string secret, proxyPassword;
    std::string inputError;
    int fontSize = 20, cellWidth = 12, cellHeight = 24;
    bool selecting = false, dragging = false, hasSelection = false;
    uint32_t copiedAt = 0;
    VTermPos anchor{}, extent{};
    std::vector<VTermScreenCell> frozen;
    std::string localPath = "sdmc:/switch/switch-shell/downloads";
    std::vector<SSH::File> localFiles;
    int localIndex = 0, remoteIndex = 0;
    bool localPane = false;
    FileRefresh fileRefresh;
    ~Session() {
        files.stop();
        shell.stop();
        for (auto* value : {&secret, &proxyPassword}) {
            volatile char* bytes = value->empty() ? nullptr : &(*value)[0];
            for (size_t i = 0; i < value->size(); ++i) {
                bytes[i] = 0;
            }
        }
    }
};
}
