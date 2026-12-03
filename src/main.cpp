#include "profile.hpp"
#include "ssh.hpp"
#include "terminal.hpp"
#include "session.hpp"
#include "storage.hpp"
#include <switch.h>
#include <SDL.h>
#include <SDL_ttf.h>
#include <libssh2.h>
#include <openssl/rand.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <memory>
#include <sstream>
#include <sys/stat.h>
#include <unordered_map>

namespace {
using namespace shell;
constexpr int W = 1280, H = 720, TERMINAL_TOP = 88;
const std::string directory = "sdmc:/switch/switch-shell";
SDL_Color ink{220,226,238,255}, muted{148,163,184,255}, accent{94,234,212,255};
SDL_Renderer* renderer;
TTF_Font *font, *terminalFont, *japanese = nullptr;
int renderedFontSize = 20;
struct Glyph { SDL_Texture* texture; int w, h; };
std::unordered_map<uint32_t, Glyph> glyphs;
std::unordered_map<std::string, Glyph> captions;

void box(int x, int y, int w, int h, SDL_Color c) {
    SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
    SDL_Rect rect{x,y,w,h}; SDL_RenderFillRect(renderer, &rect);
}
void text(int x, int y, const std::string& value, SDL_Color color = ink) {
    if (value.empty()) return;
    auto found = captions.find(value);
    if (found == captions.end()) {
        if (captions.size() >= 256) { for (auto& item : captions) SDL_DestroyTexture(item.second.texture); captions.clear(); }
        auto* surface = TTF_RenderUTF8_Blended(font,value.c_str(),{255,255,255,255});
        if (!surface) return;
        Glyph g{SDL_CreateTextureFromSurface(renderer,surface),surface->w,surface->h};
        SDL_FreeSurface(surface); found = captions.emplace(value,g).first;
    }
    auto& g = found->second;
    SDL_SetTextureColorMod(g.texture,color.r,color.g,color.b);
    SDL_Rect rect{x,y,g.w,g.h};
    SDL_RenderCopy(renderer,g.texture,nullptr,&rect);
}
void wrapped(int x, int y, const std::string& value, int width = 90, SDL_Color color = ink) {
    std::istringstream lines(value); std::string line;
    while (y < 510 && std::getline(lines, line)) {
        if (line.empty()) y += 28;
        for (size_t pos = 0; pos < line.size() && y < 510; pos += width) { text(x,y,line.substr(pos,width),color); y += 28; }
    }
}
void glyph(int x, int y, uint32_t cp, SDL_Color color, int width, int cw, int ch) {
    if (!cp || cp == ' ' || cp == UINT32_MAX) return;
    auto found = glyphs.find(cp);
    if (found == glyphs.end()) {
        if (glyphs.size() >= 2048) { for (auto& item : glyphs) SDL_DestroyTexture(item.second.texture); glyphs.clear(); }
        TTF_Font* face = japanese && !TTF_GlyphIsProvided32(terminalFont, cp) ? japanese : terminalFont;
        auto* surface = TTF_RenderUTF8_Blended(face, utf8(cp).c_str(), {255,255,255,255});
        if (!surface) return;
        Glyph g{SDL_CreateTextureFromSurface(renderer,surface),surface->w,surface->h};
        SDL_FreeSurface(surface); found = glyphs.emplace(cp,g).first;
    }
    auto& g = found->second;
    SDL_SetTextureColorMod(g.texture,color.r,color.g,color.b);
    SDL_Rect rect{x,y,std::min(g.w,cw * std::max(width,1)),std::min(g.h,ch)};
    SDL_RenderCopy(renderer,g.texture,nullptr,&rect);
}
bool input(const std::string& guide, std::string& value, bool password = false) {
    SwkbdConfig keyboard;
    if (R_FAILED(swkbdCreate(&keyboard,0))) return false;
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetType(&keyboard,SwkbdType_QWERTY);
    swkbdConfigSetGuideText(&keyboard,guide.c_str());
    swkbdConfigSetStringLenMax(&keyboard,253);
    swkbdConfigSetStringLenMin(&keyboard,0);
    swkbdConfigSetInitialText(&keyboard,value.c_str());
    swkbdConfigSetPasswordFlag(&keyboard,password ? 1 : 0);
    std::array<char,1024> buffer{};
    auto result = swkbdShow(&keyboard,buffer.data(),buffer.size());
    swkbdClose(&keyboard);
    if (R_SUCCEEDED(result)) value = buffer.data();
    volatile char* bytes = buffer.data(); for (size_t i = 0; i < buffer.size(); ++i) bytes[i] = 0;
    return R_SUCCEEDED(result);
}
struct Key { std::string normal, shifted; SDL_Rect rect; };
std::vector<Key> keys;
void makeKeys() {
    const std::vector<std::vector<std::string>> layout = {
        {"`","1","2","3","4","5","6","7","8","9","0","-","=","Back"},
        {"Tab","q","w","e","r","t","y","u","i","o","p","[","]","\\"},
        {"Ctrl","a","s","d","f","g","h","j","k","l",";","'","Enter"},
        {"Shift","z","x","c","v","b","n","m",",",".","/","Up","Esc"},
        {"Alt","Space","Left","Down","Right","Home","End","PgUp","PgDn","Del","F1","F2"}
    };
    const std::string plain = "`1234567890-=[]\\;',./";
    const std::string shifted = "~!@#$%^&*()_+{}|:\"<>?";
    for (size_t r = 0; r < layout.size(); ++r) {
        int step = 1264 / int(layout[r].size());
        for (size_t c = 0; c < layout[r].size(); ++c) {
            std::string s = layout[r][c], upper = s;
            if (s.size() == 1) {
                auto pos = plain.find(s);
                upper = pos != std::string::npos ? std::string(1,shifted[pos]) : std::string(1,char(std::toupper(s[0])));
            }
            keys.push_back({s,upper,{8+int(c)*step,428+int(r)*56,step-5,50}});
        }
    }
}
class App {
public:
    std::vector<std::unique_ptr<Session>> tabs;
    int active = -1, defaultFontSize = 20;
    bool filesView = false, confirmPaste = false, confirmExit = false;
    std::string clipboard;
    struct Transfer { bool download; std::string remote, local; };
    std::unique_ptr<Transfer> overwrite;
    Session& tab() { return *tabs[active]; }
    SSH& ssh() { return tab().shell; }
    Terminal* terminal() { return tab().terminal.get(); }
    App() {
        std::ifstream settings(directory+"/settings.ini");
        int size; if (settings >> size && size >= 12 && size <= 36) defaultFontSize = size;
    }
    std::vector<Profile> profiles = loadProfiles(directory + "/profiles.ini");
    Profile editing;
    int selected = 0, field = 0, keySelected = 0;
    bool running = true, form = false, session = false, keyboard = true, shift = false, ctrl = false, alt = false;
    bool confirmClose = false, confirmDelete = false;
    bool keyAuth = false, pickingKey = false;
    int fileSelected = 0;
    std::vector<std::string> keyFiles;
    std::string notice;
    const std::array<std::string,11> labels = {"Name","Host / IP","SSH port","Login","Authentication","Private key file","Key passphrase","HTTP proxy host (optional)","HTTP proxy port","HTTP proxy login (optional)","Save profile"};
    std::string value(int n) {
        switch (n) {
        case 0: return editing.name; case 1: return editing.host; case 2: return std::to_string(editing.port);
        case 3: return editing.user; case 4: return keyAuth ? "SSH key  (A: switch to Password)" : "Password  (A: switch to SSH key)";
        case 5: return keyAuth ? (editing.key.empty() ? "A: Choose from SD card..." : editing.key) : "Not used";
        case 6: return keyAuth ? (editing.noPassphrase ? "None  (A: ask when connecting)" : "Ask  (A: no passphrase)") : "Not used";
        case 7: return editing.proxyHost;
        case 8: return std::to_string(editing.proxyPort); case 9: return editing.proxyUser;
        default: return "A: Save    B: Cancel";
        }
    }
    void chooseKey() {
        keyFiles.clear(); fileSelected = 0;
        auto path = directory + "/keys/";
        DIR* folder = opendir(path.c_str());
        if (folder) {
            while (auto* entry = readdir(folder)) {
                std::string name = entry->d_name;
                if (!validKey(name) || name.empty() || (name.size() >= 4 && name.compare(name.size()-4,4,".pub") == 0)) continue;
                struct stat info{};
                if (!stat((path+name).c_str(),&info) && S_ISREG(info.st_mode)) keyFiles.push_back(name);
            }
            closedir(folder);
        }
        std::sort(keyFiles.begin(),keyFiles.end());
        if (keyFiles.empty()) { notice = "Copy private key files into /switch/switch-shell/keys/ first"; return; }
        auto current = std::find(keyFiles.begin(),keyFiles.end(),editing.key);
        if (current != keyFiles.end()) fileSelected = int(current-keyFiles.begin());
        pickingKey = true; notice.clear();
    }
    void selectKey() {
        std::ifstream file(directory + "/keys/" + keyFiles[fileSelected]);
        std::string header; std::getline(file,header);
        if (!header.empty() && header.back() == '\r') header.pop_back();
        if (header != "-----BEGIN RSA PRIVATE KEY-----" && header != "-----BEGIN EC PRIVATE KEY-----" && header != "-----BEGIN OPENSSH PRIVATE KEY-----" && header != "-----BEGIN PRIVATE KEY-----" && header != "-----BEGIN ENCRYPTED PRIVATE KEY-----") {
            notice = "Select a PEM or OpenSSH private key, not a public key";
            return;
        }
        if (editing.key != keyFiles[fileSelected]) editing.noPassphrase = false;
        editing.key = keyFiles[fileSelected]; pickingKey = false; notice.clear();
    }
    void editField() {
        if (field == 4) { keyAuth = !keyAuth; notice.clear(); return; }
        if (field == 5) { if (keyAuth) chooseKey(); return; }
        if (field == 6) { if (keyAuth) editing.noPassphrase = !editing.noPassphrase; return; }
        if (field == 10) {
            if (keyAuth && editing.key.empty()) { notice = "Choose a private key file first"; field = 5; return; }
            if (!keyAuth) { editing.key.clear(); editing.noPassphrase = false; }
            if (!validHost(editing.host) || editing.user.empty() || !validKey(editing.key) ||
                (!editing.proxyHost.empty() && !validHost(editing.proxyHost))) { notice = "Check host, user and key filename"; return; }
            auto next = profiles;
            if (selected == int(next.size())) next.push_back(editing); else next[selected] = editing;
            if (!saveProfiles(directory + "/profiles.ini",next)) { notice = "Cannot save profiles: " + std::string(std::strerror(errno)); return; }
            profiles = std::move(next); form = false; notice.clear(); return;
        }
        std::string s = value(field);
        if (!input(labels[field],s)) return;
        if ((field == 2 || field == 8) && !validPort(s)) { notice = "Port must be 1..65535"; return; }
        if ((field == 1 && !validHost(s)) || (field == 7 && !s.empty() && !validHost(s))) { notice = "Enter hostname/IP without scheme or port"; return; }
        switch (field) {
        case 0: editing.name = s; break; case 1: editing.host = s; break; case 2: editing.port = std::stoi(s); break;
        case 3: editing.user = s; break; case 7: editing.proxyHost = s; break;
        case 8: editing.proxyPort = std::stoi(s); break; case 9: editing.proxyUser = s; break;
        }
        notice.clear();
    }
    void newOrEdit() { editing = selected < int(profiles.size()) ? profiles[selected] : Profile{}; keyAuth = !editing.key.empty(); form = true; field = 0; notice.clear(); }
    void setFont(int size) {
        if (renderedFontSize == size) return;
        TTF_SetFontSize(terminalFont,size);
        if (japanese) TTF_SetFontSize(japanese,size);
        for (auto& item : glyphs) SDL_DestroyTexture(item.second.texture);
        glyphs.clear(); renderedFontSize = size;
    }
    void layout(Session& current) {
        setFont(current.fontSize);
        int height; TTF_SizeUTF8(terminalFont,"M",&current.cellWidth,&height);
        current.cellHeight = std::max(current.fontSize+4,TTF_FontLineSkip(terminalFont));
        int rows = ((keyboard ? 400 : 670)-TERMINAL_TOP)/current.cellHeight;
        int cols = (W-8)/current.cellWidth;
        if (current.terminal) current.terminal->resize(rows,cols);
        else current.terminal = std::make_unique<Terminal>(rows,cols);
        current.shell.resize(cols,rows);
        current.selecting = false; current.hasSelection = false; current.frozen.clear();
    }
    void connectSelected() {
        if (selected == int(profiles.size())) { newOrEdit(); return; }
        if (tabs.size() >= 8) { notice = "Close a session before opening another (maximum 8)"; return; }
        auto p = profiles[selected];
        if (!p.key.empty() && !std::ifstream(directory + "/keys/" + p.key).good()) { notice = "Key missing: /switch/switch-shell/keys/" + p.key; return; }
        std::string secret, proxyPassword;
        if (p.key.empty() || !p.noPassphrase) {
            if (!input(p.key.empty() ? "SSH password" : "Private key passphrase (empty = remember no passphrase)",secret,true)) return;
            if (!p.key.empty() && secret.empty()) {
                auto next = profiles; next[selected].noPassphrase = true;
                if (!saveProfiles(directory+"/profiles.ini",next)) { notice = "Cannot save passphrase choice"; return; }
                profiles = std::move(next); p.noPassphrase = true;
            }
        }
        if (!p.proxyHost.empty() && !p.proxyUser.empty() && !input("HTTP proxy password",proxyPassword,true)) return;
        auto current = std::make_unique<Session>(); current->profile = p;
        current->secret = std::move(secret); current->proxyPassword = std::move(proxyPassword);
        current->fontSize = defaultFontSize; layout(*current);
        auto* stable = current.get();
        current->terminal->output = [stable](const std::string& data) { stable->shell.send(data); };
        current->shell.start(p,current->secret,current->proxyPassword,directory,current->terminal->cols,current->terminal->rows);
        tabs.push_back(std::move(current)); active = int(tabs.size())-1;
        session = true; filesView = false; confirmClose = false;
    }
    void closeTab() {
        tabs.erase(tabs.begin()+active); active = std::min(active,int(tabs.size())-1);
        session = active >= 0; filesView = false; confirmClose = false; confirmPaste = false; overwrite.reset();
    }
    void pump() {
        for (auto& current : tabs) current->terminal->feed(current->shell.receive());
    }
    void zoom(int delta) {
        auto size = std::clamp(tab().fontSize+delta,12,36);
        if (size == tab().fontSize) return;
        tab().fontSize = size; defaultFontSize = size; layout(tab());
        auto path = directory+"/settings.ini", temp = path+".tmp";
        std::ofstream settings(temp); settings << size << '\n'; settings.close();
        if (!settings || !replaceFile(temp,path)) notice = "Cannot save font size";
    }
    void toggleKeyboard() { keyboard = !keyboard; for (auto& current : tabs) layout(*current); }
    void activateKey(int index) {
        const auto& k = keys[index];
        if (k.normal == "Shift") { shift = !shift; return; }
        if (k.normal == "Ctrl") { ctrl = !ctrl; return; }
        if (k.normal == "Alt") { alt = !alt; return; }
        VTermModifier mod = VTermModifier((ctrl ? VTERM_MOD_CTRL : 0) | (alt ? VTERM_MOD_ALT : 0));
        const std::vector<std::pair<std::string,VTermKey>> specials = {
            {"Back",VTERM_KEY_BACKSPACE},{"Tab",VTERM_KEY_TAB},{"Enter",VTERM_KEY_ENTER},{"Esc",VTERM_KEY_ESCAPE},
            {"Left",VTERM_KEY_LEFT},{"Right",VTERM_KEY_RIGHT},{"Up",VTERM_KEY_UP},{"Down",VTERM_KEY_DOWN},
            {"Home",VTERM_KEY_HOME},{"End",VTERM_KEY_END},{"PgUp",VTERM_KEY_PAGEUP},{"PgDn",VTERM_KEY_PAGEDOWN},
            {"Del",VTERM_KEY_DEL},{"F1",VTermKey(VTERM_KEY_FUNCTION(1))},{"F2",VTermKey(VTERM_KEY_FUNCTION(2))}
        };
        bool special = false;
        for (const auto& pair : specials) if (k.normal == pair.first) { terminal()->key(pair.second,mod); special = true; break; }
        if (!special) terminal()->character(k.normal == "Space" ? ' ' : (shift ? k.shifted[0] : k.normal[0]),mod);
        ctrl = false; alt = false;
    }
    void navigateKeyboard(int dx, int dy) {
        auto rect = keys[keySelected].rect;
        if (dx) {
            int next = keySelected + dx;
            if (next >= 0 && next < int(keys.size()) && keys[next].rect.y == rect.y) keySelected = next;
        } else {
            int distance = 10000, next = keySelected;
            for (int i = 0; i < int(keys.size()); ++i) {
                auto r = keys[i].rect;
                if (r.y == rect.y + dy*56 && std::abs((r.x+r.w/2)-(rect.x+rect.w/2)) < distance) {
                    next = i; distance = std::abs((r.x+r.w/2)-(rect.x+rect.w/2));
                }
            }
            keySelected = next;
        }
    }
    void buttons(u64 down) {
        if (confirmExit) { if (down & HidNpadButton_A) running = false; if (down & HidNpadButton_B) confirmExit = false; return; }
        if (session) {
            auto state = ssh().state();
            if (state == SSH::State::Trust) {
                if (down & HidNpadButton_A) ssh().trust(true);
                if (down & HidNpadButton_B) ssh().trust(false);
                return;
            }
            if (confirmClose) {
                if (down & HidNpadButton_A) { closeTab(); }
                if (down & HidNpadButton_B) confirmClose = false;
                return;
            }
            if (down & HidNpadButton_Minus) { confirmClose = true; return; }
            if (state == SSH::State::Error || state == SSH::State::Closed) {
                if (down & HidNpadButton_B) { closeTab(); }
                return;
            }
            if (state != SSH::State::Connected) {
                if (down & HidNpadButton_B) ssh().stop();
                return;
            }
            if (overwrite) {
                if (down & HidNpadButton_A) { startTransfer(*overwrite,true); overwrite.reset(); }
                if (down & HidNpadButton_B) overwrite.reset();
                return;
            }
            if (filesView) { fileButtons(down); return; }
            if (confirmPaste) { if (down & HidNpadButton_A) { terminal()->paste(clipboard); confirmPaste = false; } if (down & HidNpadButton_B) confirmPaste = false; return; }
            if (down & HidNpadButton_Y) toggleKeyboard();
            if (down & HidNpadButton_X) terminal()->character('c',VTERM_MOD_CTRL);
            if (down & HidNpadButton_B) terminal()->key(VTERM_KEY_BACKSPACE);
            if (down & HidNpadButton_Up) terminal()->key(VTERM_KEY_UP);
            if (down & HidNpadButton_Down) terminal()->key(VTERM_KEY_DOWN);
            if (down & HidNpadButton_Left) terminal()->key(VTERM_KEY_LEFT);
            if (down & HidNpadButton_Right) terminal()->key(VTERM_KEY_RIGHT);
            if (down & HidNpadButton_L) terminal()->scroll(8);
            if (down & HidNpadButton_R) terminal()->scroll(-8);
            if (down & HidNpadButton_ZL) ctrl = !ctrl;
            if (down & HidNpadButton_ZR) alt = !alt;
            if (keyboard) {
                if (down & HidNpadButton_StickLLeft) navigateKeyboard(-1,0);
                if (down & HidNpadButton_StickLRight) navigateKeyboard(1,0);
                if (down & HidNpadButton_StickLUp) navigateKeyboard(0,-1);
                if (down & HidNpadButton_StickLDown) navigateKeyboard(0,1);
                if (down & HidNpadButton_A) activateKey(keySelected);
            } else if (down & HidNpadButton_A) terminal()->key(VTERM_KEY_ENTER);
            if (down & HidNpadButton_Plus) { std::string line; if (input("Send text (Enter is a separate key)",line)) terminal()->paste(line); }
            return;
        }
        if (confirmDelete) {
            if (down & HidNpadButton_A) {
                auto next = profiles; next.erase(next.begin()+selected);
                if (saveProfiles(directory + "/profiles.ini",next)) profiles = std::move(next); else notice = "Cannot save profiles: " + std::string(std::strerror(errno));
                confirmDelete = false;
            }
            if (down & HidNpadButton_B) confirmDelete = false;
            return;
        }
        if (pickingKey) {
            if (down & HidNpadButton_Up) fileSelected = (fileSelected+int(keyFiles.size())-1)%int(keyFiles.size());
            if (down & HidNpadButton_Down) fileSelected = (fileSelected+1)%int(keyFiles.size());
            if (down & HidNpadButton_A) selectKey();
            if (down & HidNpadButton_B) { pickingKey = false; notice.clear(); }
            return;
        }
        if (form) {
            if (down & HidNpadButton_Up) field = (field+10)%11;
            if (down & HidNpadButton_Down) field = (field+1)%11;
            if (down & HidNpadButton_A) editField();
            if (down & HidNpadButton_B) { form = false; notice.clear(); }
            return;
        }
        if (down & HidNpadButton_Up) selected = (selected+int(profiles.size())) % (int(profiles.size())+1);
        if (down & HidNpadButton_Down) selected = (selected+1) % (int(profiles.size())+1);
        if (down & HidNpadButton_A) connectSelected();
        if (down & HidNpadButton_X) newOrEdit();
        if ((down & HidNpadButton_Y) && selected < int(profiles.size())) confirmDelete = true;
        if (down & HidNpadButton_Minus && !tabs.empty()) { session = true; filesView = false; }
        if (down & HidNpadButton_Plus) { if (tabs.empty()) running = false; else confirmExit = true; }
    }
    void tap(int x, int y) {
        if (session && y < 40 && !confirmClose && !confirmPaste && !overwrite) {
            active = std::clamp(x/(W/int(tabs.size())),0,int(tabs.size())-1); filesView = false; return;
        }
        if (confirmClose || confirmDelete || confirmPaste || confirmExit || overwrite || (session && (ssh().state() == SSH::State::Trust || (filesView && tab().files.state() == SSH::State::Trust)))) {
            if (y >= 540 && y <= 620) buttons(x < 640 ? HidNpadButton_A : HidNpadButton_B);
            return;
        }
        if (pickingKey) {
            if (y >= 660) { pickingKey = false; notice.clear(); return; }
            int n = (y-110)/62 + std::max(0,fileSelected-6);
            if (y >= 110 && y < 606 && n < int(keyFiles.size())) { fileSelected = n; selectKey(); }
            return;
        }
        if (session) {
            if (filesView) { fileTap(x,y); return; }
            if (ssh().state() == SSH::State::Error || ssh().state() == SSH::State::Closed) { buttons(HidNpadButton_B); return; }
            if (ssh().state() != SSH::State::Connected) { if (y > 540) ssh().stop(); return; }
            if (y < TERMINAL_TOP) { toolbar(x); return; }
            if (tab().selecting && y < TERMINAL_TOP+terminal()->rows*tab().cellHeight) {
                tab().dragging = true; tab().hasSelection = true;
                tab().anchor = {std::clamp((y-TERMINAL_TOP)/tab().cellHeight,0,terminal()->rows-1),std::clamp((x-4)/tab().cellWidth,0,terminal()->cols-1)};
                tab().extent = tab().anchor; return;
            }
            if (keyboard) for (int i = 0; i < int(keys.size()); ++i) {
                auto r = keys[i].rect;
                if (x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h) { keySelected = i; activateKey(i); break; }
            }
        } else if (form) {
            int n = (y-100)/46;
            if (y >= 100 && n < 11) { field = n; editField(); }
        } else {
            if (y < 100 && !tabs.empty()) { session = true; filesView = false; return; }
            int start = std::max(0,selected-6), n = (y-110)/62 + start;
            if (y >= 110 && y < 606 && n <= int(profiles.size())) { selected = n; connectSelected(); }
        }
    }
    static std::string joinPath(const std::string& base,const std::string& name) {
        return base+(base.empty() || base.back() != '/' ? "/" : "")+name;
    }
    static std::string parentPath(std::string path) {
        while (path.size() > 1 && path.back() == '/') path.pop_back();
        auto split = path.rfind('/');
        if (split == std::string::npos) return ".";
        if (!split) return "/";
        if (path[split-1] == ':') return path.substr(0,split+1);
        return path.substr(0,split);
    }
    void localListing() {
        auto& current = tab();
        std::string selectedName = current.localFiles.empty() ? "" : current.localFiles[current.localIndex].name;
        current.localFiles.clear(); current.localIndex = 0;
        DIR* folder = opendir(current.localPath.c_str());
        if (!folder) { notice = "Cannot read local directory"; return; }
        while (auto* entry = readdir(folder)) {
            std::string name = entry->d_name;
            if (name == "." || name == "..") continue;
            struct stat info{};
            if (!stat(joinPath(current.localPath,name).c_str(),&info))
                current.localFiles.push_back({name,bool(S_ISDIR(info.st_mode)),uint64_t(info.st_size)});
        }
        closedir(folder);
        std::sort(current.localFiles.begin(),current.localFiles.end(),[](const SSH::File& a,const SSH::File& b) { return a.directory != b.directory ? a.directory > b.directory : a.name < b.name; });
        for (int i = 0; i < int(current.localFiles.size()); ++i) if (current.localFiles[i].name == selectedName) current.localIndex = i;
    }
    void openFiles() {
        filesView = true; notice.clear(); localListing();
        auto& current = tab();
        if (current.files.state() != SSH::State::Connected && current.files.state() != SSH::State::Connecting && current.files.state() != SSH::State::Trust)
            current.files.start(current.profile,current.secret,current.proxyPassword,directory,80,24,SSH::Mode::Files);
        else if (current.files.state() == SSH::State::Connected && !current.files.files().busy && !current.files.files().path.empty()) current.files.list(current.files.files().path);
    }
    void startTransfer(const Transfer& transfer,bool replace) {
        if (tab().files.state() != SSH::State::Connected || tab().files.files().busy) return;
        if (transfer.download) tab().files.download(transfer.remote,transfer.local,replace);
        else tab().files.upload(transfer.local,transfer.remote,replace);
    }
    void transferSelected() {
        auto remote = tab().files.files();
        if (remote.busy || tab().files.state() != SSH::State::Connected) return;
        if (tab().localPane) {
            if (tab().localFiles.empty()) return;
            auto file = tab().localFiles[tab().localIndex];
            if (file.directory) { notice = "Open the directory and select a file to upload"; return; }
            Transfer transfer{false,joinPath(remote.path,file.name),joinPath(tab().localPath,file.name)};
            auto existing = std::find_if(remote.entries.begin(),remote.entries.end(),[&](const SSH::File& item) { return item.name == file.name; });
            if (existing != remote.entries.end()) {
                if (existing->directory) { notice = "Cannot overwrite a remote directory"; return; }
                overwrite = std::make_unique<Transfer>(std::move(transfer));
            } else startTransfer(transfer,false);
        } else {
            if (remote.entries.empty()) return;
            tab().remoteIndex = std::clamp(tab().remoteIndex,0,int(remote.entries.size())-1);
            auto file = remote.entries[tab().remoteIndex];
            if (file.directory) { notice = "Open the directory and select a file to download"; return; }
            Transfer transfer{true,joinPath(remote.path,file.name),joinPath(tab().localPath,file.name)};
            struct stat info{};
            if (!stat(transfer.local.c_str(),&info)) {
                if (S_ISDIR(info.st_mode)) { notice = "Cannot overwrite a local directory"; return; }
                overwrite = std::make_unique<Transfer>(std::move(transfer));
            } else startTransfer(transfer,false);
        }
    }
    void fileEnter() {
        if (tab().localPane) {
            if (!tab().localFiles.empty() && tab().localFiles[tab().localIndex].directory) {
                tab().localPath = joinPath(tab().localPath,tab().localFiles[tab().localIndex].name); localListing();
            }
        } else {
            auto remote = tab().files.files();
            if (!remote.entries.empty()) {
                tab().remoteIndex = std::clamp(tab().remoteIndex,0,int(remote.entries.size())-1);
                if (remote.entries[tab().remoteIndex].directory) { tab().files.list(joinPath(remote.path,remote.entries[tab().remoteIndex].name)); tab().remoteIndex = 0; }
            }
        }
    }
    void fileButtons(u64 down) {
        if (down) notice.clear();
        if (tab().files.state() == SSH::State::Trust) {
            if (down & HidNpadButton_A) tab().files.trust(true);
            if (down & HidNpadButton_B) tab().files.trust(false);
            return;
        }
        if (down & HidNpadButton_B) { filesView = false; notice.clear(); return; }
        if (down & HidNpadButton_Y) tab().localPane = !tab().localPane;
        auto remote = tab().files.files();
        int count = int(tab().localPane ? tab().localFiles.size() : remote.entries.size());
        int& index = tab().localPane ? tab().localIndex : tab().remoteIndex;
        if (count) {
            index = std::clamp(index,0,count-1);
            if (down & HidNpadButton_Up) index = (index+count-1)%count;
            if (down & HidNpadButton_Down) index = (index+1)%count;
        }
        if (down & HidNpadButton_A) fileEnter();
        if (down & HidNpadButton_X) transferSelected();
        if (down & HidNpadButton_L) { tab().localPath = parentPath(tab().localPath); localListing(); }
        if (down & HidNpadButton_R) { tab().files.list(parentPath(remote.path)); tab().remoteIndex = 0; }
    }
    void fileTap(int x,int y) {
        notice.clear();
        if (y < 88) {
            if (x < 165) { filesView = false; notice.clear(); }
            else if (x < 330) { tab().localPath = parentPath(tab().localPath); localListing(); }
            else if (x < 500) { tab().files.list(parentPath(tab().files.files().path)); tab().remoteIndex = 0; }
            else if (x < 710) { localListing(); if (tab().files.state() == SSH::State::Connected) tab().files.list(tab().files.files().path); else openFiles(); }
            return;
        }
        if (y >= 650) {
            if (x < 300) { tab().localPane = false; transferSelected(); }
            else if (x < 600) { tab().localPane = true; transferSelected(); }
            else if (x < 920) {
                notice.clear();
                if (tab().files.files().busy) tab().files.cancelFile();
                else notice = "No operation to cancel. Tap Terminal or press B to return.";
            }
            return;
        }
        if (y < 155 || y >= 635) return;
        tab().localPane = x < 640;
        auto remote = tab().files.files();
        int& index = tab().localPane ? tab().localIndex : tab().remoteIndex;
        int count = int(tab().localPane ? tab().localFiles.size() : remote.entries.size());
        int next = (y-155)/40+std::max(0,index-9);
        if (next < count) { bool repeat = next == index; index = next; if (repeat) fileEnter(); }
    }
    void drawFiles() {
        drawTabs();
        text(12,50,"Terminal",accent); text(180,50,"Local up",accent); text(345,50,"Remote up",accent); text(515,50,"Refresh",accent);
        auto& current = tab(); auto remote = current.files.files();
        auto state = current.files.state();
        if (current.fileWasBusy && !remote.busy) {
            localListing();
            if (remote.error.empty() && remote.status == "Transfer complete") current.files.list(remote.path);
        }
        if (state == SSH::State::Connected && remote.path.empty() && !remote.busy && remote.error.empty()) { current.files.list("."); remote = current.files.files(); }
        current.fileWasBusy = remote.busy;
        if (!remote.entries.empty()) current.remoteIndex = std::clamp(current.remoteIndex,0,int(remote.entries.size())-1);
        text(16,98,"SD: "+current.localPath.substr(0,47),current.localPane ? accent : muted);
        text(656,98,"SFTP: "+remote.path.substr(0,44),current.localPane ? muted : accent);
        text(16,128,"A: Open | X: Transfer | Y: Switch pane | L/R: Up | B: Terminal",muted);
        for (int pane = 0; pane < 2; ++pane) {
            const auto& entries = pane ? remote.entries : current.localFiles;
            int selectedFile = pane ? current.remoteIndex : current.localIndex;
            int start = std::max(0,selectedFile-9);
            for (int n = start; n < int(entries.size()) && n < start+12; ++n) {
                int x = pane ? 650 : 10, y = 155+(n-start)*40;
                if (n == selectedFile) box(x,y,620,37,current.localPane == (pane == 0) ? SDL_Color{32,66,77,255} : SDL_Color{29,39,55,255});
                auto& file = entries[n]; text(x+8,y+7,(file.directory ? "[DIR] " : "      ")+file.name.substr(0,42));
            }
        }
        text(16,654,"Download selected",remote.busy ? muted : accent); text(320,654,"Upload selected",remote.busy ? muted : accent); text(620,654,"Cancel operation",remote.busy ? accent : muted);
        std::string status = remote.status;
        if (remote.busy && (remote.done || remote.total)) status += " "+std::to_string(remote.done)+" / "+std::to_string(remote.total)+" bytes";
        if (!remote.error.empty()) status = remote.error;
        if (!notice.empty()) status = notice;
        text(16,690,status.substr(0,102),muted);
        if (confirmClose) modal("Close this session?","The file connection will also close. Other tabs remain connected.","A: Close session","B: Keep session");
        else if (overwrite) modal("Replace existing file?",overwrite->download ? overwrite->local : overwrite->remote,"A: Replace","B: Cancel");
        else if (state == SSH::State::Trust) modal("Verify server key",current.files.message(),"A: Trust and save","B: Reject");
        else if (state != SSH::State::Connected) modal("SFTP",current.files.message()+"\nUse Refresh to reconnect, or B to return to the terminal.","","B: Terminal");
    }
    void drawTabs() {
        int width = W / std::max(1,int(tabs.size()));
        for (int i = 0; i < int(tabs.size()); ++i) {
            box(i*width,0,width-2,38,i == active ? SDL_Color{32,66,77,255} : SDL_Color{24,32,46,255});
            auto color = tabs[i]->shell.state() == SSH::State::Connected ? accent : muted;
            text(i*width+10,8,std::to_string(i+1)+": "+tabs[i]->profile.name.substr(0,std::max(1,width/12-5)),color);
        }
    }
    void selectionMode() {
        auto& current = tab(); current.selecting = !current.selecting; current.hasSelection = false; current.dragging = false; current.copiedAt = 0;
        current.frozen.clear();
        if (current.selecting) for (int r = 0; r < terminal()->rows; ++r)
            for (int c = 0; c < terminal()->cols; ++c) current.frozen.push_back(terminal()->cell(r,c));
    }
    void move(int x,int y) {
        if (!session || filesView || !tab().selecting || !tab().dragging) return;
        tab().extent = {std::clamp((y-TERMINAL_TOP)/tab().cellHeight,0,terminal()->rows-1),std::clamp((x-4)/tab().cellWidth,0,terminal()->cols-1)};
    }
    void release() { if (session) tab().dragging = false; }
    void toolbar(int x) {
        if (x < 128) { session = false; filesView = false; return; }
        if (x < 184) { zoom(-2); return; }
        if (x < 240) { zoom(2); return; }
        if (x < 334) { selectionMode(); return; }
        if (x < 410) {
            if (tab().hasSelection) {
                clipboard = terminal()->selection(tab().anchor,tab().extent,&tab().frozen);
                selectionMode();
                tab().copiedAt = SDL_GetTicks();
            }
            return;
        }
        if (x < 496) { if (!clipboard.empty()) confirmPaste = true; return; }
        if (x < 582) { openFiles(); return; }
        if (x < 728) { toggleKeyboard(); return; }
        if (x >= 1120) confirmClose = true;
    }
    void drawTerminal() {
        auto state = ssh().state(); auto& current = tab(); setFont(current.fontSize);
        drawTabs();
        bool copied = current.copiedAt && SDL_GetTicks()-current.copiedAt < 2000;
        const std::array<std::pair<int,std::string>,9> tools = {{{8,"Servers"},{136,"A-"},{192,"A+"},{248,current.selecting ? "Done" : "Select"},{342,copied ? "Copied" : "Copy"},{418,"Paste"},{504,"Files"},{590,"Keyboard"},{1128,"Close"}}};
        for (const auto& item : tools) {
            bool disabled = (item.first == 342 && !current.hasSelection && !copied) || (item.first == 418 && clipboard.empty());
            text(item.first,50,item.second,disabled ? muted : accent);
        }
        text(750,50,std::to_string(current.fontSize)+" px",muted);
        auto start = current.anchor, end = current.extent;
        if (vterm_pos_cmp(start,end) > 0) std::swap(start,end);
        for (int r = 0; r < terminal()->rows; ++r) for (int c = 0; c < terminal()->cols; ++c) {
            auto cell = current.selecting ? current.frozen[r*terminal()->cols+c] : terminal()->cell(r,c);
            if (cell.width == 0 || cell.chars[0] == UINT32_MAX) continue;
            vterm_screen_convert_color_to_rgb(terminal()->screen,&cell.fg);
            vterm_screen_convert_color_to_rgb(terminal()->screen,&cell.bg);
            SDL_Color fg{cell.fg.rgb.red,cell.fg.rgb.green,cell.fg.rgb.blue,255};
            SDL_Color bg{cell.bg.rgb.red,cell.bg.rgb.green,cell.bg.rgb.blue,255};
            if (cell.attrs.reverse) std::swap(fg,bg);
            bool selectedCell = current.selecting && current.hasSelection &&
                vterm_pos_cmp({r,c},start) >= 0 && vterm_pos_cmp({r,c},end) <= 0;
            if (selectedCell) { fg = {12,16,24,255}; bg = accent; }
            int x = 4+c*current.cellWidth, y = TERMINAL_TOP+r*current.cellHeight;
            box(x,y,current.cellWidth*cell.width,current.cellHeight,bg);
            if (!cell.attrs.conceal) for (auto cp : cell.chars) { if (!cp) break; glyph(x,y,cp,fg,cell.width,current.cellWidth,current.cellHeight); }
            if (cell.attrs.underline) box(x,y+current.cellHeight-2,current.cellWidth*cell.width,1,fg);
        }
        VTermPos cursor; vterm_state_get_cursorpos(vterm_obtain_state(terminal()->vt),&cursor);
        if (!current.selecting && !terminal()->offset && terminal()->cursorVisible && SDL_GetTicks()%1000 < 600)
            box(4+cursor.col*current.cellWidth,TERMINAL_TOP+cursor.row*current.cellHeight+current.cellHeight-3,current.cellWidth,2,accent);
        if (keyboard) {
            text(12,405,current.selecting ? "Drag to select | Copy | Done to resume live output | Paste works across sessions" : "D-pad: arrows | Stick: select key | A: type | X: Ctrl-C | +/-: text/disconnect | L/R: history",muted);
            for (int i = 0; i < int(keys.size()); ++i) {
                auto& k = keys[i];
                bool enabled = (k.normal == "Shift" && shift) || (k.normal == "Ctrl" && ctrl) || (k.normal == "Alt" && alt);
                box(k.rect.x,k.rect.y,k.rect.w,k.rect.h,enabled ? SDL_Color{22,110,100,255} : (i == keySelected ? SDL_Color{55,75,97,255} : SDL_Color{29,39,55,255}));
                auto label = shift ? k.shifted : k.normal;
                text(k.rect.x+(k.rect.w-int(label.size())*12)/2,k.rect.y+13,label);
            }
        } else text(12,684,"A: Enter | B: Backspace | X: Ctrl-C | +: Send text | -: Disconnect | L/R: history",muted);
        if (state == SSH::State::Trust) modal("Verify server key",ssh().message()+"\nCompare this fingerprint with your server before accepting.","A: Trust and save","B: Reject");
        else if (confirmClose) modal("Close this session?","Other sessions will remain connected.","A: Close session","B: Keep session");
        else if (confirmPaste) modal("Paste into "+current.profile.name+"?",clipboard.substr(0,500),"A: Send clipboard","B: Cancel");
        else if (state != SSH::State::Connected) modal(state == SSH::State::Error ? "Connection failed" : "SSH",ssh().message(),"","B: Back / Cancel");
    }
    void modal(const std::string& title, const std::string& message, const std::string& yes, const std::string& no) {
        box(70,140,1140,490,{23,32,47,255});
        text(100,166,title,accent); wrapped(100,220,message,86);
        box(100,540,520,65,{33,66,77,255}); text(120,558,yes);
        box(660,540,520,65,{42,49,65,255}); text(680,558,no);
    }
    void draw() {
        box(0,0,W,H,{12,16,24,255});
        if (session) { if (filesView) drawFiles(); else drawTerminal(); return; }
        text(36,28,"SWITCH SHELL",accent);
        if (pickingKey) {
            text(36,65,"Choose private key: /switch/switch-shell/keys/",muted);
            int start = std::max(0,fileSelected-6);
            for (int n = start; n < int(keyFiles.size()) && n < start+8; ++n) {
                int y = 110+(n-start)*62;
                if (n == fileSelected) box(28,y,1224,56,{32,53,71,255});
                text(42,y+16,keyFiles[n].substr(0,98));
            }
            text(36,670,"A: Select private key | B: Back",muted);
        } else if (form) {
            text(36,65,"Profile | Keys: /switch/switch-shell/keys/ | Empty proxy host = direct",muted);
            for (int i = 0; i < 11; ++i) {
                if (i == field) box(28,100+i*46,1224,43,{32,53,71,255});
                text(40,110+i*46,labels[i],muted); text(470,110+i*46,value(i).substr(0,63));
            }
            text(36,670,"A: Edit / Save | B: Cancel",muted);
        } else {
            text(36,65,tabs.empty() ? "Select a server or add a new connection" : std::to_string(tabs.size())+" live sessions | Tap here or press - to resume",muted);
            int start = std::max(0,selected-6);
            for (int n = start; n <= int(profiles.size()) && n < start+8; ++n) {
                int y = 110+(n-start)*62;
                if (n == selected) box(28,y,1224,56,{32,53,71,255});
                if (n == int(profiles.size())) text(42,y+16,"+ New server",accent);
                else { auto& p = profiles[n]; text(42,y+7,p.name.substr(0,45));
                    text(650,y+7,(p.user+"@"+p.host+":"+std::to_string(p.port)).substr(0,48),muted);
                    text(650,y+31,p.proxyHost.empty() ? "Direct SSH" : "Via HTTP proxy",muted); }
            }
            text(36,670,"A: Connect | X: Edit | Y: Delete | +: Exit",muted);
        }
        if (!notice.empty()) text(36,628,notice.substr(0,100),{255,185,120,255});
        if (confirmExit) modal("Exit Switch Shell?","All open sessions will disconnect.","A: Exit","B: Keep working");
        if (confirmDelete) modal("Delete profile?","Only this connection profile will be deleted. Key files stay on SD.","A: Delete","B: Cancel");
    }
};
}
int main(int, char**) {
    romfsInit();
    if (R_FAILED(socketInitializeDefault())) return 1;
    Result rngResult = csrngInitialize();
    if (R_SUCCEEDED(rngResult)) {
        std::array<unsigned char,32> probe{};
        rngResult = csrngGetRandomBytes(probe.data(),probe.size());
        if (R_SUCCEEDED(rngResult) && RAND_bytes(probe.data(),int(probe.size())) != 1)
            rngResult = MAKERESULT(Module_Libnx,LibnxError_IoError);
        if (R_FAILED(rngResult)) csrngExit();
    }
    if (R_FAILED(rngResult)) {
        consoleInit(nullptr);
        printf("Cannot initialize secure random service: 0x%08x\nPress + to exit\n",rngResult);
        PadState pad; padConfigureInput(1,HidNpadStyleSet_NpadStandard); padInitializeDefault(&pad);
        while (appletMainLoop()) { padUpdate(&pad); if (padGetButtonsDown(&pad)&HidNpadButton_Plus) break; consoleUpdate(nullptr); }
        consoleExit(nullptr); socketExit(); romfsExit(); return 1;
    }
    if (libssh2_init(0)) { csrngExit(); socketExit(); romfsExit(); return 1; }
    mkdir("sdmc:/switch",0777); mkdir(directory.c_str(),0777); mkdir((directory+"/keys").c_str(),0777); mkdir((directory+"/downloads").c_str(),0777);
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS,"0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) || TTF_Init()) return 1;
    auto* window = SDL_CreateWindow("Switch Shell",0,0,W,H,0);
    renderer = SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    font = TTF_OpenFont("romfs:/mono.ttf",20);
    terminalFont = TTF_OpenFont("romfs:/mono.ttf",20);
    if (!window || !renderer || !font || !terminalFont) { consoleInit(nullptr); printf("Switch Shell initialization failed: %s\n",SDL_GetError());
        printf("%s\nPress + to exit\n",TTF_GetError()); PadState pad; padConfigureInput(1,HidNpadStyleSet_NpadStandard); padInitializeDefault(&pad);
        while (appletMainLoop()) { padUpdate(&pad); if (padGetButtonsDown(&pad)&HidNpadButton_Plus) break; consoleUpdate(nullptr); }
        consoleExit(nullptr); return 1; }
    SDL_RenderSetLogicalSize(renderer,W,H);
    bool sharedFonts = R_SUCCEEDED(plInitialize(PlServiceType_User));
    if (sharedFonts) {
        PlFontData data;
        if (R_SUCCEEDED(plGetSharedFontByType(&data,PlSharedFontType_Standard)))
            japanese = TTF_OpenFontRW(SDL_RWFromConstMem(data.address,int(data.size)),1,20);
    }
    padConfigureInput(1,HidNpadStyleSet_NpadStandard); PadState pad; padInitializeDefault(&pad);
    makeKeys();
    {
        App app;
        while (app.running && appletMainLoop()) {
            app.pump();
            padUpdate(&pad); app.buttons(padGetButtonsDown(&pad));
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_QUIT) app.running = false;
                if (event.type == SDL_FINGERDOWN) app.tap(int(event.tfinger.x*W),int(event.tfinger.y*H));
                if (event.type == SDL_MOUSEBUTTONDOWN && event.button.which != SDL_TOUCH_MOUSEID) app.tap(event.button.x,event.button.y);
                if (event.type == SDL_FINGERMOTION) app.move(int(event.tfinger.x*W),int(event.tfinger.y*H));
                if (event.type == SDL_MOUSEMOTION && event.motion.which != SDL_TOUCH_MOUSEID) app.move(event.motion.x,event.motion.y);
                if (event.type == SDL_FINGERUP || event.type == SDL_MOUSEBUTTONUP) app.release();
            }
            app.draw(); SDL_RenderPresent(renderer);
        }
    }
    for (auto& item : glyphs) SDL_DestroyTexture(item.second.texture);
    for (auto& item : captions) SDL_DestroyTexture(item.second.texture);
    if (japanese) TTF_CloseFont(japanese);
    if (sharedFonts) plExit();
    TTF_CloseFont(terminalFont); TTF_CloseFont(font); SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window); TTF_Quit(); SDL_Quit();
    libssh2_exit(); csrngExit(); socketExit(); romfsExit();
    return 0;
}
