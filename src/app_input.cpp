#include "app.hpp"
#include <switch.h>
#include <algorithm>
#include <cerrno>
#include <cstring>

namespace shell {
using namespace ui;
void App::activateKey(int index) {
    const auto& k = keys[index];
    if (k.normal == "Shift") {
        shift = !shift;
        return;
    }
    if (k.normal == "Ctrl") {
        ctrl = !ctrl;
        return;
    }
    if (k.normal == "Alt") {
        alt = !alt;
        return;
    }
    VTermModifier mod = VTermModifier((ctrl ? VTERM_MOD_CTRL : 0) | (alt ? VTERM_MOD_ALT : 0));
        const std::vector<std::pair<std::string, VTermKey>> specials = {
        {
            "Back", VTERM_KEY_BACKSPACE
        }, {"Tab", VTERM_KEY_TAB}, {"Enter", VTERM_KEY_ENTER}, {"Esc", VTERM_KEY_ESCAPE},
        {"Left", VTERM_KEY_LEFT}, {"Right", VTERM_KEY_RIGHT}, {"Up", VTERM_KEY_UP}, {"Down", VTERM_KEY_DOWN},
        {"Home", VTERM_KEY_HOME}, {"End", VTERM_KEY_END}, {"PgUp", VTERM_KEY_PAGEUP}, {"PgDn", VTERM_KEY_PAGEDOWN},
        {"Del", VTERM_KEY_DEL}, {"F1", VTermKey(VTERM_KEY_FUNCTION(1))}, {"F2", VTermKey(VTERM_KEY_FUNCTION(2))}
    };
    bool special = false;
    for (const auto& pair : specials) {
        if (k.normal == pair.first) {
            terminal()->key(pair.second, mod);
            special = true;
            break;
        }
    }
    if (!special) {
        terminal()->character(k.normal == "Space" ? ' ' : (shift ? k.shifted[0] : k.normal[0]), mod);
    }
    ctrl = false;
    alt = false;
}

void App::navigateKeyboard(int dx, int dy) {
    auto rect = keys[keySelected].rect;
    if (dx) {
        int next = keySelected + dx;
        if (next >= 0 && next < int(keys.size()) && keys[next].rect.y == rect.y) {
            keySelected = next;
        }
    } else {
        int distance = 10000, next = keySelected;
        for (int i = 0; i < int(keys.size()); ++i) {
            auto r = keys[i].rect;
            if (r.y == rect.y + dy*keyboardRowStep && std::abs((r.x+r.w/2)-(rect.x+rect.w/2)) < distance) {
                next = i;
                distance = std::abs((r.x+r.w/2)-(rect.x+rect.w/2));
            }
        }
        keySelected = next;
    }
}

void App::sessionButtons(uint64_t down) {
    auto state = ssh().state();
    if (state == SSH::State::Trust) {
        if (down & HidNpadButton_A) {
            ssh().trust(true);
        }
        if (down & HidNpadButton_B) {
            ssh().trust(false);
        }
        return;
    }
    if (confirmClose) {
        if (down & HidNpadButton_A) {
            closeTab();
        }
        if (down & HidNpadButton_B) {
            confirmClose = false;
        }
        return;
    }
    if (down & HidNpadButton_Minus) {
        confirmClose = true;
        return;
    }
    if (state == SSH::State::Error || state == SSH::State::Closed) {
        if (down & HidNpadButton_B) {
            closeTab();
        }
        return;
    }
    if (state != SSH::State::Connected) {
        if (down & HidNpadButton_B) {
            ssh().stop();
        }
        return;
    }
    if (overwrite) {
        if (down & HidNpadButton_A) {
            startTransfer(*overwrite, true);
            overwrite.reset();
        }
        if (down & HidNpadButton_B) {
            overwrite.reset();
        }
        return;
    }
    if (filesView) {
        fileButtons(down);
        return;
    }
    if (confirmPaste) {
        if (down & HidNpadButton_A) {
            terminal()->paste(clipboard);
            confirmPaste = false;
        }
        if (down & HidNpadButton_B) {
            confirmPaste = false;
        }
        return;
    }
    terminalButtons(down);
}

void App::terminalButtons(uint64_t down) {
    if (down & HidNpadButton_Y) {
        toggleKeyboard();
    }
    if (down & HidNpadButton_X) {
        terminal()->character('c', VTERM_MOD_CTRL);
    }
    if (down & HidNpadButton_B) {
        terminal()->key(VTERM_KEY_BACKSPACE);
    }
    if (down & HidNpadButton_Up) {
        terminal()->key(VTERM_KEY_UP);
    }
    if (down & HidNpadButton_Down) {
        terminal()->key(VTERM_KEY_DOWN);
    }
    if (down & HidNpadButton_Left) {
        terminal()->key(VTERM_KEY_LEFT);
    }
    if (down & HidNpadButton_Right) {
        terminal()->key(VTERM_KEY_RIGHT);
    }
    if (down & HidNpadButton_L) {
        terminal()->scroll(8);
    }
    if (down & HidNpadButton_R) {
        terminal()->scroll(-8);
    }
    if (down & HidNpadButton_ZL) {
        ctrl = !ctrl;
    }
    if (down & HidNpadButton_ZR) {
        alt = !alt;
    }
    if (keyboard) {
        if (down & HidNpadButton_StickLLeft) {
            navigateKeyboard(-1, 0);
        }
        if (down & HidNpadButton_StickLRight) {
            navigateKeyboard(1, 0);
        }
        if (down & HidNpadButton_StickLUp) {
            navigateKeyboard(0, -1);
        }
        if (down & HidNpadButton_StickLDown) {
            navigateKeyboard(0, 1);
        }
        if (down & HidNpadButton_A) {
            activateKey(keySelected);
        }
    } else if (down & HidNpadButton_A) {
        terminal()->key(VTERM_KEY_ENTER);
    }
    if (down & HidNpadButton_Plus) {
        std::string line;
        if (input("Send text (Enter is a separate key)", line)) {
            terminal()->paste(line);
        }
    }

}

void App::buttons(uint64_t down) {
    if (confirmExit) {
        if (down & HidNpadButton_A) {
            running = false;
        }
        if (down & HidNpadButton_B) {
            confirmExit = false;
        }
        return;
    }
    if (session) {
        sessionButtons(down);
        return;
    }
    if (confirmDelete) {
        deleteButtons(down);
        return;
    }
    if (pickingKey) {
        keyPickerButtons(down);
        return;
    }
    if (form) {
        formButtons(down);
        return;
    }
    profileButtons(down);
}

void App::tap(int x, int y) {
    if (session && y < 40 && !confirmClose && !confirmPaste && !overwrite) {
        active = std::clamp(x/(W/int(tabs.size())), 0, int(tabs.size())-1);
        filesView = false;
        return;
    }
    if (confirmClose || confirmDelete || confirmPaste || confirmExit || overwrite || (session && (ssh().state() == SSH::State::Trust || (filesView && tab().files.state() == SSH::State::Trust)))) {
        if (y >= 540 && y <= 620) {
            buttons(x < 640 ? HidNpadButton_A : HidNpadButton_B);
        }
        return;
    }
    if (pickingKey) {
        if (y >= 660) {
            pickingKey = false;
            notice.clear();
            return;
        }
        int n = (y-110)/62 + std::max(0, fileSelected-6);
        if (y >= 110 && y < 606 && n < int(keyFiles.size())) {
            fileSelected = n;
            selectKey();
        }
        return;
    }
    if (session) {
        sessionTap(x, y);
    } else if (form) {
        int n = (y-profileTop)/profileRowStep;
        if (y >= profileTop && n < ProfileFieldCount) {
            field = n;
            editField();
        }
    } else {
        if (y < 100 && !tabs.empty()) {
            session = true;
            filesView = false;
            return;
        }
        int start = std::max(0, selected-6), n = (y-110)/62 + start;
        if (y >= 110 && y < 606 && n <= int(profiles.size())) {
            selected = n;
            connectSelected();
        }
    }
}

void App::fileButtons(uint64_t down) {
    if (down) {
        notice.clear();
    }
    if (tab().files.state() == SSH::State::Trust) {
        if (down & HidNpadButton_A) {
            tab().files.trust(true);
        }
        if (down & HidNpadButton_B) {
            tab().files.trust(false);
        }
        return;
    }
    if (down & HidNpadButton_B) {
        filesView = false;
        notice.clear();
        return;
    }
    if (down & HidNpadButton_Y) {
        tab().localPane = !tab().localPane;
    }
    auto remote = tab().files.files();
    int count = int(tab().localPane ? tab().localFiles.size() : remote.entries.size());
    int& index = tab().localPane ? tab().localIndex : tab().remoteIndex;
    if (count) {
        index = std::clamp(index, 0, count-1);
        if (down & HidNpadButton_Up) {
            index = (index+count-1)%count;
        }
        if (down & HidNpadButton_Down) {
            index = (index+1)%count;
        }
    }
    if (down & HidNpadButton_A) {
        fileEnter();
    }
    if (down & HidNpadButton_X) {
        transferSelected();
    }
    if (down & HidNpadButton_L) {
        tab().localPath = parentPath(tab().localPath);
        localListing();
    }
    if (down & HidNpadButton_R) {
        tab().files.list(parentPath(remote.path));
        tab().remoteIndex = 0;
    }
}

void App::fileTap(int x, int y) {
    notice.clear();
    auto& files = tab().files;
    const auto remote = files.files();
    if (y < 88) {
        if (x < 165) {
            filesView = false;
            notice.clear();
        } else if (x < 330) {
            tab().localPath = parentPath(tab().localPath);
            localListing();
        } else if (x < 500) {
            tab().files.list(parentPath(remote.path));
            tab().remoteIndex = 0;
        } else if (x < 710) {
            localListing();
            if (tab().files.state() == SSH::State::Connected) {
                files.list(remote.path);
            } else {
                openFiles();
            }
        }
        return;
    }
    if (y >= 650) {
        if (x < 300) {
            tab().localPane = false;
            transferSelected();
        } else if (x < 600) {
            tab().localPane = true;
            transferSelected();
        } else if (x < 920) {
            notice.clear();
            if (remote.busy) {
                files.cancelFile();
            } else {
                notice = "No operation to cancel. Tap Terminal or press B to return.";
            }
        }
        return;
    }
    if (y < 155 || y >= 635) {
        return;
    }
    tab().localPane = x < 640;
    int& index = tab().localPane ? tab().localIndex : tab().remoteIndex;
    int count = int(tab().localPane ? tab().localFiles.size() : remote.entries.size());
    int next = (y-155)/40+std::max(0, index-9);
    if (next < count) {
        bool repeat = next == index;
        index = next;
        if (repeat) {
            fileEnter();
        }
    }
}

void App::move(int x, int y) {
    if (!session || filesView || !tab().selecting || !tab().dragging) {
        return;
    }
    tab().extent = {std::clamp((y-TERMINAL_TOP)/tab().cellHeight, 0, terminal()->rows()-1), std::clamp((x-4)/tab().cellWidth, 0, terminal()->cols()-1)};
}

void App::release() {
    if (session) {
        tab().dragging = false;
    }
}

void App::toolbar(int x) {
    if (x < 128) {
        session = false;
        filesView = false;
        return;
    }
    if (x < 184) {
        zoom(-2);
        return;
    }
    if (x < 240) {
        zoom(2);
        return;
    }
    if (x < 334) {
        selectionMode();
        return;
    }
    if (x < 410) {
        if (tab().hasSelection) {
            clipboard = terminal()->selection(tab().anchor, tab().extent, &tab().frozen);
            selectionMode();
            tab().copiedAt = SDL_GetTicks();
        }
        return;
    }
    if (x < 496) {
        if (!clipboard.empty()) {
            confirmPaste = true;
        }
        return;
    }
    if (x < 582) {
        openFiles();
        return;
    }
    if (x < 728) {
        toggleKeyboard();
        return;
    }
    if (x >= 1120) {
        confirmClose = true;
    }
}

void App::deleteButtons(uint64_t down) {

    if (down & HidNpadButton_A) {
        auto next = profiles;
        next.erase(next.begin()+selected);
        if (saveProfiles(directory + "/profiles.ini", next)) {
            profiles = std::move(next);
        } else {
            notice = "Cannot save profiles: " + std::string(std::strerror(errno));
        }
        confirmDelete = false;
    }
    if (down & HidNpadButton_B) {
        confirmDelete = false;
    }
    return;
}

void App::keyPickerButtons(uint64_t down) {

    if (down & HidNpadButton_Up) {
        fileSelected = (fileSelected+int(keyFiles.size())-1)%int(keyFiles.size());
    }
    if (down & HidNpadButton_Down) {
        fileSelected = (fileSelected+1)%int(keyFiles.size());
    }
    if (down & HidNpadButton_A) {
        selectKey();
    }
    if (down & HidNpadButton_B) {
        pickingKey = false;
        notice.clear();
    }
    return;
}

void App::formButtons(uint64_t down) {

    if (down & HidNpadButton_Up) {
        field = (field+ProfileFieldCount-1)%ProfileFieldCount;
    }
    if (down & HidNpadButton_Down) {
        field = (field+1)%ProfileFieldCount;
    }
    if (down & HidNpadButton_A) {
        editField();
    }
    if (down & HidNpadButton_B) {
        form = false;
        notice.clear();
    }
    return;
}

void App::profileButtons(uint64_t down) {
    if (down & HidNpadButton_Up) {
        selected = (selected+int(profiles.size())) % (int(profiles.size())+1);
    }
    if (down & HidNpadButton_Down) {
        selected = (selected+1) % (int(profiles.size())+1);
    }
    if (down & HidNpadButton_A) {
        connectSelected();
    }
    if (down & HidNpadButton_X) {
        newOrEdit();
    }
    if ((down & HidNpadButton_Y) && selected < int(profiles.size())) {
        confirmDelete = true;
    }
    if (down & HidNpadButton_Minus && !tabs.empty()) {
        session = true;
        filesView = false;
    }
    if (down & HidNpadButton_Plus) {
        if (tabs.empty()) {
            running = false;
        } else {
            confirmExit = true;
        }
    }
}

void App::sessionTap(int x, int y) {

    if (filesView) {
        fileTap(x, y);
        return;
    }
    if (ssh().state() == SSH::State::Error || ssh().state() == SSH::State::Closed) {
        buttons(HidNpadButton_B);
        return;
    }
    if (ssh().state() != SSH::State::Connected) {
        if (y > 540) {
            ssh().stop();
        }
        return;
    }
    if (y < TERMINAL_TOP) {
        toolbar(x);
        return;
    }
    if (tab().selecting && y < TERMINAL_TOP+terminal()->rows()*tab().cellHeight) {
        tab().dragging = true;
        tab().hasSelection = true;
        tab().anchor = {std::clamp((y-TERMINAL_TOP)/tab().cellHeight, 0, terminal()->rows()-1), std::clamp((x-4)/tab().cellWidth, 0, terminal()->cols()-1)};
        tab().extent = tab().anchor;
        return;
    }
    if (keyboard) {
        for (int i = 0; i < int(keys.size()); ++i) {
            auto r = keys[i].rect;
            if (x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h) {
                keySelected = i;
                activateKey(i);
                break;
            }
        }
    }

}
}
