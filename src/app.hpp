#pragma once
#include "session.hpp"
#include "ui.hpp"
#include <array>
#include <memory>

namespace shell {
class App {
public:
    App();
    bool isRunning() const;
    void quit();
    void pump();
    void buttons(uint64_t down);
    void tap(int x, int y);
    void move(int x, int y);
    void release();
    void draw();
private:
    std::vector<std::unique_ptr<Session>> tabs;
    int active = -1, defaultFontSize = 20;
    bool filesView = false, confirmPaste = false, confirmExit = false;
    std::string clipboard;
    struct Transfer {
        bool download;
        std::string remote, local;
    };
    std::unique_ptr<Transfer> overwrite;
    Session& tab();
    SSH& ssh();
    Terminal* terminal();
    std::vector<Profile> profiles = loadProfiles(ui::directory + "/profiles.ini");
    Profile editing;
    int selected = 0, field = Name, keySelected = 0;
    bool running = true, form = false, session = false, keyboard = true, shift = false, ctrl = false, alt = false;
    bool confirmClose = false, confirmDelete = false;
    bool keyAuth = false, pickingKey = false;
    int fileSelected = 0;
    std::vector<std::string> keyFiles;
    std::string notice;
        const std::array<std::string, ProfileFieldCount> labels = {
        "Name", "Host / IP", "SSH port", "Login", "Authentication", "Private key file",
        "Key passphrase", "HTTP proxy host (optional)", "HTTP proxy port",
        "HTTP proxy login (optional)", "Save profile"
    };
    std::string value(int n);
    void chooseKey();
    void selectKey();
    void editField();
    void saveEditedProfile();
    void newOrEdit();
    void setFont(int size);
    void layout(Session& current);
    void connectSelected();
    void closeTab();
    void zoom(int delta);
    void toggleKeyboard();
    void activateKey(int index);
    void navigateKeyboard(int dx, int dy);
    void deleteButtons(uint64_t down);
    void keyPickerButtons(uint64_t down);
    void formButtons(uint64_t down);
    void profileButtons(uint64_t down);
    void sessionTap(int x, int y);
    void sessionButtons(uint64_t down);
    void terminalButtons(uint64_t down);
    void localListing();
    void openFiles();
    void startTransfer(const Transfer& transfer, bool replace);
    void transferSelected();
    void fileEnter();
    void fileButtons(uint64_t down);
    void fileTap(int x, int y);
    void updateFiles();
    void drawFiles();
    void drawTabs();
    void selectionMode();
    void toolbar(int x);
    void drawTerminal();
    void drawTerminalCells();
    void drawKeyboard();
    void modal(const std::string& title, const std::string& message, const std::string& yes, const std::string& no);
};
}
