#include "app.hpp"
#include "storage.hpp"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>

namespace shell {
using namespace ui;
Session& App::tab() {
    assert(active >= 0 && active < int(tabs.size()));
    return *tabs[active];
}

SSH& App::ssh() {
    return tab().shell;
}

Terminal* App::terminal() {
    return tab().terminal.get();
}

bool App::isRunning() const {
    return running;
}

App::App() {
    std::ifstream settings(directory+"/settings.ini");
    int size;
    if (settings >> size && size >= minFontSize && size <= maxFontSize) {
        defaultFontSize = size;
    }
}

std::string App::value(int n) {
    switch (n) {
    case Name: return editing.name;
    case Host: return editing.host;
    case Port: return std::to_string(editing.port);
    case User: return editing.user;
    case Authentication: return keyAuth ? "SSH key  (A: switch to Password)" : "Password  (A: switch to SSH key)";
    case PrivateKey: return keyAuth ? (editing.key.empty() ? "A: Choose from SD card..." : editing.key) : "Not used";
    case Passphrase: return keyAuth ? (editing.noPassphrase ? "None  (A: ask when connecting)" : "Ask  (A: no passphrase)") : "Not used";
    case ProxyHost: return editing.proxyHost;
    case ProxyPort: return std::to_string(editing.proxyPort);
    case ProxyUser: return editing.proxyUser;
    default: return "A: Save    B: Cancel";
    }
}

void App::chooseKey() {
    keyFiles.clear();
    fileSelected = 0;
    auto path = directory + "/keys/";
    DIR* folder = opendir(path.c_str());
    if (folder) {
        while (auto* entry = readdir(folder)) {
            std::string name = entry->d_name;
            if (!validKey(name) || name.empty() || (name.size() >= 4 && name.compare(name.size()-4, 4, ".pub") == 0)) {
                continue;
            }
            struct stat info{};
            if (!stat((path+name).c_str(), &info) && S_ISREG(info.st_mode)) {
                keyFiles.push_back(name);
            }
        }
        closedir(folder);
    }
    std::sort(keyFiles.begin(), keyFiles.end());
    if (keyFiles.empty()) {
        notice = "Copy private key files into /switch/switch-shell/keys/ first";
        return;
    }
    auto current = std::find(keyFiles.begin(), keyFiles.end(), editing.key);
    if (current != keyFiles.end()) {
        fileSelected = int(current-keyFiles.begin());
    }
    pickingKey = true;
    notice.clear();
}

void App::selectKey() {
    std::ifstream file(directory + "/keys/" + keyFiles[fileSelected]);
    std::string header;
    std::getline(file, header);
    if (!header.empty() && header.back() == '\r') {
        header.pop_back();
    }
    if (header != "-----BEGIN RSA PRIVATE KEY-----" && header != "-----BEGIN EC PRIVATE KEY-----" && header != "-----BEGIN OPENSSH PRIVATE KEY-----" && header != "-----BEGIN PRIVATE KEY-----" && header != "-----BEGIN ENCRYPTED PRIVATE KEY-----") {
        notice = "Select a PEM or OpenSSH private key, not a public key";
        return;
    }
    if (editing.key != keyFiles[fileSelected]) {
        editing.noPassphrase = false;
    }
    editing.key = keyFiles[fileSelected];
    pickingKey = false;
    notice.clear();
}

void App::saveEditedProfile() {

    if (keyAuth && editing.key.empty()) {
        notice = "Choose a private key file first";
        field = PrivateKey;
        return;
    }
    if (!keyAuth) {
        editing.key.clear();
        editing.noPassphrase = false;
    }
    if (!validHost(editing.host) || editing.user.empty() || !validKey(editing.key) ||
    (!editing.proxyHost.empty() && !validHost(editing.proxyHost))) {
        notice = "Check host, user and key filename";
        return;
    }
    auto next = profiles;
    if (selected == int(next.size())) {
        next.push_back(editing);
    } else {
        next[selected] = editing;
    }
    if (!saveProfiles(directory + "/profiles.ini", next)) {
        notice = "Cannot save profiles: " + std::string(std::strerror(errno));
        return;
    }
    profiles = std::move(next);
    form = false;
    notice.clear();
    return;
}

void App::editField() {
    if (field == Authentication) {
        keyAuth = !keyAuth;
        notice.clear();
        return;
    }
    if (field == PrivateKey) {
        if (keyAuth) {
            chooseKey();
        }
        return;
    }
    if (field == Passphrase) {
        if (keyAuth) {
            editing.noPassphrase = !editing.noPassphrase;
        }
        return;
    }
    if (field == SaveProfile) {
        saveEditedProfile();
        return;
    }
    std::string s = value(field);
    if (!input(labels[field], s)) {
        return;
    }
    if ((field == Port || field == ProxyPort) && !validPort(s)) {
        notice = "Port must be 1..65535";
        return;
    }
    if ((field == Host && !validHost(s)) || (field == ProxyHost && !s.empty() && !validHost(s))) {
        notice = "Enter hostname/IP without scheme or port";
        return;
    }
    switch (field) {
    case Name: editing.name = s;
        break;
    case Host: editing.host = s;
        break;
    case Port: editing.port = std::stoi(s);
        break;
    case User: editing.user = s;
        break;
    case ProxyHost: editing.proxyHost = s;
        break;
    case ProxyPort: editing.proxyPort = std::stoi(s);
        break;
    case ProxyUser: editing.proxyUser = s;
        break;
    }
    notice.clear();
}

void App::newOrEdit() {
    editing = selected < int(profiles.size()) ? profiles[selected] : Profile{};
    keyAuth = !editing.key.empty();
    form = true;
    field = Name;
    notice.clear();
}

void App::setFont(int size) {
    if (renderedFontSize == size) {
        return;
    }
    TTF_SetFontSize(terminalFont, size);
    if (japanese) {
        TTF_SetFontSize(japanese, size);
    }
    for (auto& item : glyphs) {
        SDL_DestroyTexture(item.second.texture);
    }
    glyphs.clear();
    renderedFontSize = size;
}

void App::layout(Session& current) {
    setFont(current.fontSize);
    int height;
    TTF_SizeUTF8(terminalFont, "M", &current.cellWidth, &height);
    current.cellHeight = std::max(current.fontSize+4, TTF_FontLineSkip(terminalFont));
    int rows = ((keyboard ? 400 : 670)-TERMINAL_TOP)/current.cellHeight;
    int cols = (W-8)/current.cellWidth;
    if (current.terminal) {
        current.terminal->resize(rows, cols);
    } else {
        current.terminal = std::make_unique<Terminal>(rows, cols);
    }
    current.shell.resize(cols, rows);
    current.selecting = false;
    current.hasSelection = false;
    current.frozen.clear();
}

void App::connectSelected() {
    if (selected == int(profiles.size())) {
        newOrEdit();
        return;
    }
    if (tabs.size() >= maxSessions) {
        notice = "Close a session before opening another (maximum 8)";
        return;
    }
    auto p = profiles[selected];
    if (!p.key.empty() && !std::ifstream(directory + "/keys/" + p.key).good()) {
        notice = "Key missing: /switch/switch-shell/keys/" + p.key;
        return;
    }
    std::string secret, proxyPassword;
    if (p.key.empty() || !p.noPassphrase) {
        if (!input(p.key.empty() ? "SSH password" : "Private key passphrase (empty = remember no passphrase)", secret, true)) {
            return;
        }
        if (!p.key.empty() && secret.empty()) {
            auto next = profiles;
            next[selected].noPassphrase = true;
            if (!saveProfiles(directory+"/profiles.ini", next)) {
                notice = "Cannot save passphrase choice";
                return;
            }
            profiles = std::move(next);
            p.noPassphrase = true;
        }
    }
    if (!p.proxyHost.empty() && !p.proxyUser.empty() && !input("HTTP proxy password", proxyPassword, true)) {
        return;
    }
    auto current = std::make_unique<Session>();
    current->profile = p;
    current->secret = std::move(secret);
    current->proxyPassword = std::move(proxyPassword);
    current->fontSize = defaultFontSize;
    layout(*current);
    auto* stable = current.get();
    current->terminal->output = [stable](const std::string& data) {
        stable->inputError = stable->shell.send(data) ? "" : "Input not sent: disconnected or send buffer full. Retry.";
    };
    current->shell.start({p, current->secret, current->proxyPassword, directory, current->terminal->cols(), current->terminal->rows()});
    tabs.push_back(std::move(current));
    active = int(tabs.size())-1;
    session = true;
    filesView = false;
    confirmClose = false;
}

void App::closeTab() {
    tabs.erase(tabs.begin()+active);
    active = std::min(active, int(tabs.size())-1);
    session = active >= 0;
    filesView = false;
    confirmClose = false;
    confirmPaste = false;
    overwrite.reset();
}

void App::quit() {
    running = false;
}

void App::pump() {
    for (auto& current : tabs) {
        current->terminal->feed(current->shell.receive());
    }
    if (session && filesView) {
        updateFiles();
    }
}

void App::zoom(int delta) {
    auto size = std::clamp(tab().fontSize+delta, minFontSize, maxFontSize);
    if (size == tab().fontSize) {
        return;
    }
    tab().fontSize = size;
    defaultFontSize = size;
    layout(tab());
    auto path = directory+"/settings.ini", temp = path+".tmp";
    std::ofstream settings(temp);
    settings << size << '\n';
    settings.close();
    if (!settings || !replaceFile(temp, path)) {
        notice = "Cannot save font size";
    }
}

void App::toggleKeyboard() {
    keyboard = !keyboard;
    for (auto& current : tabs) {
        layout(*current);
    }
}

void App::localListing() {
    auto& current = tab();
    std::string selectedName = current.localFiles.empty() ? "" : current.localFiles[current.localIndex].name;
    current.localFiles.clear();
    current.localIndex = 0;
    DIR* folder = opendir(current.localPath.c_str());
    if (!folder) {
        notice = "Cannot read local directory";
        return;
    }
    while (auto* entry = readdir(folder)) {
        std::string name = entry->d_name;
        if (name == "." || name == "..") {
            continue;
        }
        struct stat info{};
        if (!stat(joinPath(current.localPath, name).c_str(), &info)) {
            current.localFiles.push_back({name, bool(S_ISDIR(info.st_mode)), uint64_t(info.st_size)});
        }
    }
    closedir(folder);
    std::sort(current.localFiles.begin(), current.localFiles.end(), [](const SSH::File& a, const SSH::File& b) {
        return a.directory != b.directory ? a.directory > b.directory : a.name < b.name;
    });
    for (int i = 0; i < int(current.localFiles.size()); ++i) {
        if (current.localFiles[i].name == selectedName) {
            current.localIndex = i;
        }
    }
}

void App::openFiles() {
    filesView = true;
    notice.clear();
    localListing();
    auto& current = tab();
    auto& files = current.files;
    const auto state = files.state();
    const auto remote = files.files();
    if (state != SSH::State::Connected && state != SSH::State::Connecting && state != SSH::State::Trust) {
        current.files.start({current.profile, current.secret, current.proxyPassword, directory, 80, 24, SSH::Mode::Files});
    } else if (state == SSH::State::Connected && !remote.busy && !remote.path.empty()) {
        files.list(remote.path);
    }
}

void App::startTransfer(const Transfer& transfer, bool replace) {
    if (tab().files.state() != SSH::State::Connected || tab().files.files().busy) {
        return;
    }
    if (transfer.download) {
        tab().files.download(transfer.remote, transfer.local, replace);
    } else {
        tab().files.upload(transfer.local, transfer.remote, replace);
    }
}

void App::transferSelected() {
    auto remote = tab().files.files();
    if (remote.busy || tab().files.state() != SSH::State::Connected) {
        return;
    }
    if (tab().localPane) {
        if (tab().localFiles.empty()) {
            return;
        }
        auto file = tab().localFiles[tab().localIndex];
        if (file.directory) {
            notice = "Open the directory and select a file to upload";
            return;
        }
        Transfer transfer{false, joinPath(remote.path, file.name), joinPath(tab().localPath, file.name)};
        auto existing = std::find_if(remote.entries.begin(), remote.entries.end(), [&](const SSH::File& item) {
            return item.name == file.name;
        });
        if (existing != remote.entries.end()) {
            if (existing->directory) {
                notice = "Cannot overwrite a remote directory";
                return;
            }
            overwrite = std::make_unique<Transfer>(std::move(transfer));
        } else {
            startTransfer(transfer, false);
        }
    } else {
        if (remote.entries.empty()) {
            return;
        }
        tab().remoteIndex = std::clamp(tab().remoteIndex, 0, int(remote.entries.size())-1);
        auto file = remote.entries[tab().remoteIndex];
        if (file.directory) {
            notice = "Open the directory and select a file to download";
            return;
        }
        Transfer transfer{true, joinPath(remote.path, file.name), joinPath(tab().localPath, file.name)};
        struct stat info{};
        if (!stat(transfer.local.c_str(), &info)) {
            if (S_ISDIR(info.st_mode)) {
                notice = "Cannot overwrite a local directory";
                return;
            }
            overwrite = std::make_unique<Transfer>(std::move(transfer));
        } else {
            startTransfer(transfer, false);
        }
    }
}

void App::fileEnter() {
    if (tab().localPane) {
        if (!tab().localFiles.empty() && tab().localFiles[tab().localIndex].directory) {
            tab().localPath = joinPath(tab().localPath, tab().localFiles[tab().localIndex].name);
            localListing();
        }
    } else {
        auto remote = tab().files.files();
        if (!remote.entries.empty()) {
            tab().remoteIndex = std::clamp(tab().remoteIndex, 0, int(remote.entries.size())-1);
            if (remote.entries[tab().remoteIndex].directory) {
                tab().files.list(joinPath(remote.path, remote.entries[tab().remoteIndex].name));
                tab().remoteIndex = 0;
            }
        }
    }
}

void App::updateFiles() {
    auto& current = tab();
    const auto remote = current.files.files();
    const auto update = current.fileRefresh.update(current.files.state(), remote);
    if (update.local) {
        localListing();
    }
    if (update.remote) {
        current.files.list(remote.path.empty() ? "." : remote.path);
    }
    if (!remote.entries.empty()) {
        current.remoteIndex = std::clamp(current.remoteIndex, 0, int(remote.entries.size())-1);
    }
}

void App::selectionMode() {
    auto& current = tab();
    current.selecting = !current.selecting;
    current.hasSelection = false;
    current.dragging = false;
    current.copiedAt = 0;
    current.frozen.clear();
    if (current.selecting) {
        current.frozen = terminal()->snapshot();
    }
}
}
