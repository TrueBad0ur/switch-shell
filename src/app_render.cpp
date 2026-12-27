#include "app.hpp"
#include <algorithm>
#include <utility>

namespace shell {
using namespace ui;
void App::drawFiles() {
    drawTabs();
    text(12, 50, "Terminal", accent);
    text(180, 50, "Local up", accent);
    text(345, 50, "Remote up", accent);
    text(515, 50, "Refresh", accent);
    auto& current = tab();
    auto remote = current.files.files();
    auto state = current.files.state();
    text(16, 98, "SD: "+current.localPath.substr(0, 47), current.localPane ? accent : muted);
    text(656, 98, "SFTP: "+remote.path.substr(0, 44), current.localPane ? muted : accent);
    text(16, 128, "A: Open | X: Transfer | Y: Switch pane | L/R: Up | B: Terminal", muted);
    for (int pane = 0; pane < 2; ++pane) {
        const auto& entries = pane ? remote.entries : current.localFiles;
        int selectedFile = pane ? current.remoteIndex : current.localIndex;
        int start = std::max(0, selectedFile-9);
        for (int n = start; n < int(entries.size()) && n < start+12; ++n) {
            int x = pane ? 650 : 10, y = 155+(n-start)*40;
            if (n == selectedFile) {
                box(x, y, 620, 37, current.localPane == (pane == 0) ? SDL_Color{32, 66, 77, 255} : SDL_Color{29, 39, 55, 255});
            }
            auto& file = entries[n];
            text(x+8, y+7, (file.directory ? "[DIR] " : "      ")+file.name.substr(0, 42));
        }
    }
    text(16, 654, "Download selected", remote.busy ? muted : accent);
    text(320, 654, "Upload selected", remote.busy ? muted : accent);
    text(620, 654, "Cancel operation", remote.busy ? accent : muted);
    std::string status = remote.status;
    if (remote.busy && (remote.done || remote.total)) {
        status += " "+std::to_string(remote.done)+" / "+std::to_string(remote.total)+" bytes";
    }
    if (!remote.error.empty()) {
        status = remote.error;
    }
    if (!notice.empty()) {
        status = notice;
    }
    text(16, 690, status.substr(0, 102), muted);
    if (confirmClose) {
        modal("Close this session?", "The file connection will also close. Other tabs remain connected.", "A: Close session", "B: Keep session");
    } else if (overwrite) {
        modal("Replace existing file?", overwrite->download ? overwrite->local : overwrite->remote, "A: Replace", "B: Cancel");
    } else if (state == SSH::State::Trust) {
        const bool changed = current.files.hostKeyChanged();
        modal(changed ? "Server key changed" : "Verify server key",
            current.files.message()+(changed ? "\nCompare the new fingerprint with your server before replacing the saved key."
            : "\nCompare this fingerprint with your server before accepting."),
            changed ? "A: Update and continue" : "A: Trust and save", "B: Reject");
    } else if (state != SSH::State::Connected) {
        modal("SFTP", current.files.message()+"\nUse Refresh to reconnect, or B to return to the terminal.", "", "B: Terminal");
    }
}

void App::drawTabs() {
    int width = W / std::max(1, int(tabs.size()));
    for (int i = 0; i < int(tabs.size()); ++i) {
        box(i*width, 0, width-2, 38, i == active ? SDL_Color{32, 66, 77, 255} : SDL_Color{24, 32, 46, 255});
        auto color = tabs[i]->shell.state() == SSH::State::Connected ? accent : muted;
        text(i*width+10, 8, std::to_string(i+1)+": "+tabs[i]->profile.name.substr(0, std::max(1, width/12-5)), color);
    }
}

void App::drawTerminal() {
    auto state = ssh().state();
    auto& current = tab();
    setFont(current.fontSize);
    drawTabs();
    bool copied = current.copiedAt && SDL_GetTicks()-current.copiedAt < 2000;
        const std::array<std::pair<int, std::string>, 9> tools = {{
        {8, "Servers"}, {136, "A-"}, {192, "A+"},
        {248, current.selecting ? "Done" : "Select"},
        {342, copied ? "Copied" : "Copy"}, {418, "Paste"},
        {504, "Files"}, {590, "Keyboard"}, {1128, "Close"}
    }};
    for (const auto& item : tools) {
        bool disabled = (item.first == 342 && !current.hasSelection && !copied) || (item.first == 418 && clipboard.empty());
        text(item.first, 50, item.second, disabled ? muted : accent);
    }
    text(750, 50, std::to_string(current.fontSize)+" px", muted);
    drawTerminalCells();
    drawKeyboard();
    if (state == SSH::State::Trust) {
        const bool changed = ssh().hostKeyChanged();
        modal(changed ? "Server key changed" : "Verify server key",
            ssh().message()+(changed ? "\nCompare the new fingerprint with your server before replacing the saved key."
            : "\nCompare this fingerprint with your server before accepting."),
            changed ? "A: Update and continue" : "A: Trust and save", "B: Reject");
    } else if (confirmClose) {
        modal("Close this session?", "Other sessions will remain connected.", "A: Close session", "B: Keep session");
    } else if (confirmPaste) {
        modal("Paste into "+current.profile.name+"?", clipboard.substr(0, 500), "A: Send clipboard", "B: Cancel");
    } else if (state != SSH::State::Connected) {
        modal(state == SSH::State::Error ? "Connection failed" : "SSH", ssh().message(), "", "B: Back / Cancel");
    }
}

void App::modal(const std::string& title, const std::string& message, const std::string& yes, const std::string& no) {
    box(70, 140, 1140, 490, {23, 32, 47, 255});
    text(100, 166, title, accent);
    wrapped(100, 220, message, 86);
    box(100, 540, 520, 65, {33, 66, 77, 255});
    text(120, 558, yes);
    box(660, 540, 520, 65, {42, 49, 65, 255});
    text(680, 558, no);
}

void App::draw() {
    box(0, 0, W, H, {12, 16, 24, 255});
    if (session) {
        if (filesView) {
            drawFiles();
        } else {
            drawTerminal();
        }
        return;
    }
    text(36, 28, "SWITCH SHELL", accent);
    if (pickingKey) {
        text(36, 65, "Choose private key: /switch/switch-shell/keys/", muted);
        int start = std::max(0, fileSelected-6);
        for (int n = start; n < int(keyFiles.size()) && n < start+8; ++n) {
            int y = 110+(n-start)*62;
            if (n == fileSelected) {
                box(28, y, 1224, 56, {32, 53, 71, 255});
            }
            text(42, y+16, keyFiles[n].substr(0, 98));
        }
        text(36, 670, "A: Select private key | B: Back", muted);
    } else if (form) {
        text(36, 65, "Profile | Keys: /switch/switch-shell/keys/ | Empty proxy host = direct", muted);
        for (int i = 0; i < ProfileFieldCount; ++i) {
            if (i == field) {
                box(28, profileTop+i*profileRowStep, 1224, 43, {32, 53, 71, 255});
            }
            text(40, profileTop+10+i*profileRowStep, labels[i], muted);
            text(470, profileTop+10+i*profileRowStep, value(i).substr(0, 63));
        }
        text(36, 670, "A: Edit / Save | B: Cancel", muted);
    } else {
        text(36, 65, tabs.empty() ? "Select a server or add a new connection" : std::to_string(tabs.size())+" live sessions | Tap here or press - to resume", muted);
        int start = std::max(0, selected-6);
        for (int n = start; n <= int(profiles.size()) && n < start+8; ++n) {
            int y = 110+(n-start)*62;
            if (n == selected) {
                box(28, y, 1224, 56, {32, 53, 71, 255});
            }
            if (n == int(profiles.size())) {
                text(42, y+16, "+ New server", accent);
            } else {
                auto& p = profiles[n];
                text(42, y+7, p.name.substr(0, 45));
                text(650, y+7, (p.user+"@"+p.host+":"+std::to_string(p.port)).substr(0, 48), muted);
                text(650, y+31, p.proxyHost.empty() ? "Direct SSH" : "Via HTTP proxy", muted);
            }
        }
        text(36, 670, "A: Connect | X: Edit | Y: Delete | +: Exit", muted);
    }
    if (!notice.empty()) {
        text(36, 628, notice.substr(0, 100), {255, 185, 120, 255});
    }
    if (confirmExit) {
        modal("Exit Switch Shell?", "All open sessions will disconnect.", "A: Exit", "B: Keep working");
    }
    if (confirmDelete) {
        modal("Delete profile?", "Only this connection profile will be deleted. Key files stay on SD.", "A: Delete", "B: Cancel");
    }
}

void App::drawTerminalCells() {
    auto& current = tab();
    auto start = current.anchor, end = current.extent;
    if (vterm_pos_cmp(start, end) > 0) {
        std::swap(start, end);
    }
    for (int r = 0; r < terminal()->rows(); ++r) {
        for (int c = 0; c < terminal()->cols(); ++c) {
            auto cell = current.selecting ? current.frozen[r*terminal()->cols()+c] : terminal()->cell(r, c);
            if (cell.width == 0 || cell.chars[0] == UINT32_MAX) {
                continue;
            }
            terminal()->rgb(cell.fg);
            terminal()->rgb(cell.bg);
            SDL_Color fg{cell.fg.rgb.red, cell.fg.rgb.green, cell.fg.rgb.blue, 255};
            SDL_Color bg{cell.bg.rgb.red, cell.bg.rgb.green, cell.bg.rgb.blue, 255};
            if (cell.attrs.reverse) {
                std::swap(fg, bg);
            }
            bool selectedCell = current.selecting && current.hasSelection &&
            vterm_pos_cmp({r, c}, start) >= 0 && vterm_pos_cmp({r, c}, end) <= 0;
            if (selectedCell) {
                fg = {12, 16, 24, 255};
                bg = accent;
            }
            int x = 4+c*current.cellWidth, y = TERMINAL_TOP+r*current.cellHeight;
            box(x, y, current.cellWidth*cell.width, current.cellHeight, bg);
            if (!cell.attrs.conceal) {
                for (auto cp : cell.chars) {
                    if (!cp) {
                        break;
                    }
                    glyph(x, y, cp, {fg, cell.width, current.cellWidth, current.cellHeight});
                }
            }
            if (cell.attrs.underline) {
                box(x, y+current.cellHeight-2, current.cellWidth*cell.width, 1, fg);
            }
        }
    }
    auto cursor = terminal()->cursor();
    if (!current.selecting && !terminal()->scrollOffset() && terminal()->cursorVisible() && SDL_GetTicks()%1000 < 600) {
        box(4+cursor.col*current.cellWidth, TERMINAL_TOP+cursor.row*current.cellHeight+current.cellHeight-3, current.cellWidth, 2, accent);
    }
}

void App::drawKeyboard() {
    const auto& current = tab();
    if (keyboard) {
        text(12, 405, !current.inputError.empty() ? current.inputError : current.selecting ? "Drag to select | Copy | Done to resume live output | Paste works across sessions" : "D-pad: arrows | Stick: select key | A: type | X: Ctrl-C | +/-: text/disconnect | L/R: history", muted);
        for (int i = 0; i < int(keys.size()); ++i) {
            auto& k = keys[i];
            bool enabled = (k.normal == "Shift" && shift) || (k.normal == "Ctrl" && ctrl) || (k.normal == "Alt" && alt);
            box(k.rect.x, k.rect.y, k.rect.w, k.rect.h, enabled ? SDL_Color{22, 110, 100, 255} : (i == keySelected ? SDL_Color{55, 75, 97, 255} : SDL_Color{29, 39, 55, 255}));
            auto label = shift ? k.shifted : k.normal;
            text(k.rect.x+(k.rect.w-int(label.size())*12)/2, k.rect.y+13, label);
        }
    } else {
        text(12, 684, !current.inputError.empty() ? current.inputError : "A: Enter | B: Backspace | X: Ctrl-C | +: Send text | -: Disconnect | L/R: history", muted);
    }
}
}
