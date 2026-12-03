#include "ui_model.hpp"
#include <cassert>

int main() {
    using namespace shell;
    assert(parentPath("sdmc:/") == "sdmc:/");
    assert(parentPath("sdmc:/switch/downloads/") == "sdmc:/switch");
    assert(parentPath("/") == "/");
    assert(parentPath("/home") == "/");
    assert(parentPath("relative") == ".");
    assert(joinPath("sdmc:/", "file") == "sdmc:/file");
    assert(joinPath("/home/tester", "file") == "/home/tester/file");

    FileRefresh refresh;
    SSH::Files files;
    assert(!refresh.update(SSH::State::Connecting, files).remote);
    assert(refresh.update(SSH::State::Connected, files).remote);
    files.busy = true;
    assert(!refresh.update(SSH::State::Connected, files).local);
    files.busy = false;
    files.path = "/home/tester";
    files.status = "Directory loaded";
    auto update = refresh.update(SSH::State::Connected, files);
    assert(update.local && !update.remote);
    assert(!refresh.update(SSH::State::Connected, files).local);
    files.busy = true;
    refresh.update(SSH::State::Connected, files);
    files.busy = false;
    files.status = "Transfer complete";
    update = refresh.update(SSH::State::Connected, files);
    assert(update.local && update.remote);
    files.busy = true;
    refresh.update(SSH::State::Connected, files);
    files.busy = false;
    files.status = "Operation failed";
    files.error = "Disconnected";
    update = refresh.update(SSH::State::Error, files);
    assert(update.local && !update.remote);
}
