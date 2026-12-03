#include "profile.hpp"
#include "ssh.hpp"
#include "terminal.hpp"
#include <switch.h>
#include <SDL.h>
#include <SDL_ttf.h>
#include <libssh2.h>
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
constexpr int W = 1280, H = 720, CW = 12, CH = 24, COLS = 106;
const std::string directory = "sdmc:/switch/switch-shell";
SDL_Color ink{220,226,238,255}, muted{148,163,184,255}, accent{94,234,212,255};
SDL_Renderer* renderer;
TTF_Font *font, *japanese = nullptr;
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
    while (std::getline(lines, line)) {
        if (line.empty()) y += 28;
        for (size_t pos = 0; pos < line.size(); pos += width) { text(x,y,line.substr(pos,width),color); y += 28; }
    }
}
void glyph(int x, int y, uint32_t cp, SDL_Color color, int width) {
    if (!cp || cp == ' ' || cp == UINT32_MAX) return;
    auto found = glyphs.find(cp);
    if (found == glyphs.end()) {
        if (glyphs.size() >= 2048) { for (auto& item : glyphs) SDL_DestroyTexture(item.second.texture); glyphs.clear(); }
        TTF_Font* face = japanese && !TTF_GlyphIsProvided32(font, cp) ? japanese : font;
        auto* surface = TTF_RenderUTF8_Blended(face, utf8(cp).c_str(), {255,255,255,255});
        if (!surface) return;
        Glyph g{SDL_CreateTextureFromSurface(renderer,surface),surface->w,surface->h};
        SDL_FreeSurface(surface); found = glyphs.emplace(cp,g).first;
    }
    auto& g = found->second;
    SDL_SetTextureColorMod(g.texture,color.r,color.g,color.b);
    SDL_Rect rect{x,y,std::min(g.w,CW * std::max(width,1)),std::min(g.h,CH)};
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
    SSH ssh;
    std::unique_ptr<Terminal> terminal;
    std::vector<Profile> profiles = loadProfiles(directory + "/profiles.ini");
    Profile editing;
    int selected = 0, field = 0, keySelected = 0;
    bool running = true, form = false, session = false, keyboard = true, shift = false, ctrl = false, alt = false;
    bool confirmClose = false, confirmDelete = false;
    bool keyAuth = false, pickingKey = false;
    int fileSelected = 0;
    std::vector<std::string> keyFiles;
    std::string notice;
    const std::array<std::string,10> labels = {"Name","Host / IP","SSH port","Login","Authentication","Private key file","HTTP proxy host (optional)","HTTP proxy port","HTTP proxy login (optional)","Save profile"};
    std::string value(int n) {
        switch (n) {
        case 0: return editing.name; case 1: return editing.host; case 2: return std::to_string(editing.port);
        case 3: return editing.user; case 4: return keyAuth ? "SSH key  (A: switch to Password)" : "Password  (A: switch to SSH key)";
        case 5: return keyAuth ? (editing.key.empty() ? "A: Choose from SD card..." : editing.key) : "Not used";
        case 6: return editing.proxyHost;
        case 7: return std::to_string(editing.proxyPort); case 8: return editing.proxyUser;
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
        if (header != "-----BEGIN RSA PRIVATE KEY-----") {
            notice = "Requires RSA PEM private key. Convert a copy: ssh-keygen -p -m PEM -f FILE";
            return;
        }
        editing.key = keyFiles[fileSelected]; pickingKey = false; notice.clear();
    }
    void editField() {
        if (field == 4) { keyAuth = !keyAuth; notice.clear(); return; }
        if (field == 5) { if (keyAuth) chooseKey(); return; }
        if (field == 9) {
            if (keyAuth && editing.key.empty()) { notice = "Choose a private key file first"; field = 5; return; }
            if (!keyAuth) editing.key.clear();
            if (!validHost(editing.host) || editing.user.empty() || !validKey(editing.key) ||
                (!editing.proxyHost.empty() && !validHost(editing.proxyHost))) { notice = "Check host, user and key filename"; return; }
            auto next = profiles;
            if (selected == int(next.size())) next.push_back(editing); else next[selected] = editing;
            if (!saveProfiles(directory + "/profiles.ini",next)) { notice = "Cannot save profiles: " + std::string(std::strerror(errno)); return; }
            profiles = std::move(next); form = false; notice.clear(); return;
        }
        std::string s = value(field);
        if (!input(labels[field],s)) return;
        if ((field == 2 || field == 7) && !validPort(s)) { notice = "Port must be 1..65535"; return; }
        if ((field == 1 && !validHost(s)) || (field == 6 && !s.empty() && !validHost(s))) { notice = "Enter hostname/IP without scheme or port"; return; }
        switch (field) {
        case 0: editing.name = s; break; case 1: editing.host = s; break; case 2: editing.port = std::stoi(s); break;
        case 3: editing.user = s; break; case 6: editing.proxyHost = s; break;
        case 7: editing.proxyPort = std::stoi(s); break; case 8: editing.proxyUser = s; break;
        }
        notice.clear();
    }
    void newOrEdit() { editing = selected < int(profiles.size()) ? profiles[selected] : Profile{}; keyAuth = !editing.key.empty(); form = true; field = 0; notice.clear(); }
    void connectSelected() {
        if (selected == int(profiles.size())) { newOrEdit(); return; }
        auto& p = profiles[selected];
        if (!p.key.empty() && !std::ifstream(directory + "/keys/" + p.key).good()) { notice = "Key missing: /switch/switch-shell/keys/" + p.key; return; }
        std::string secret, proxyPassword;
        if (!input(p.key.empty() ? "SSH password" : "Private key passphrase (empty if none)",secret,true)) return;
        if (!p.proxyHost.empty() && !p.proxyUser.empty() && !input("HTTP proxy password",proxyPassword,true)) return;
        terminal = std::make_unique<Terminal>(keyboard ? 15 : 26,COLS);
        terminal->output = [&](const std::string& s) { ssh.send(s); };
        session = true; confirmClose = false;
        ssh.start(p,std::move(secret),std::move(proxyPassword),directory,COLS,terminal->rows);
    }
    void toggleKeyboard() { keyboard = !keyboard; terminal->resize(keyboard ? 15 : 26,COLS); ssh.resize(COLS,terminal->rows); }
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
        for (const auto& pair : specials) if (k.normal == pair.first) { terminal->key(pair.second,mod); special = true; break; }
        if (!special) terminal->character(k.normal == "Space" ? ' ' : (shift ? k.shifted[0] : k.normal[0]),mod);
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
        if (session) {
            auto state = ssh.state();
            if (state == SSH::State::Trust) {
                if (down & HidNpadButton_A) ssh.trust(true);
                if (down & HidNpadButton_B) ssh.trust(false);
                return;
            }
            if (confirmClose) {
                if (down & HidNpadButton_A) { ssh.stop(); session = false; terminal.reset(); confirmClose = false; }
                if (down & HidNpadButton_B) confirmClose = false;
                return;
            }
            if (down & HidNpadButton_Minus) { confirmClose = true; return; }
            if (state == SSH::State::Error || state == SSH::State::Closed) {
                if (down & HidNpadButton_B) { ssh.stop(); session = false; terminal.reset(); }
                return;
            }
            if (state != SSH::State::Connected) {
                if (down & HidNpadButton_B) ssh.stop();
                return;
            }
            if (down & HidNpadButton_Y) toggleKeyboard();
            if (down & HidNpadButton_X) terminal->character('c',VTERM_MOD_CTRL);
            if (down & HidNpadButton_B) terminal->key(VTERM_KEY_BACKSPACE);
            if (down & HidNpadButton_Up) terminal->key(VTERM_KEY_UP);
            if (down & HidNpadButton_Down) terminal->key(VTERM_KEY_DOWN);
            if (down & HidNpadButton_Left) terminal->key(VTERM_KEY_LEFT);
            if (down & HidNpadButton_Right) terminal->key(VTERM_KEY_RIGHT);
            if (down & HidNpadButton_L) terminal->scroll(8);
            if (down & HidNpadButton_R) terminal->scroll(-8);
            if (down & HidNpadButton_ZL) ctrl = !ctrl;
            if (down & HidNpadButton_ZR) alt = !alt;
            if (keyboard) {
                if (down & HidNpadButton_StickLLeft) navigateKeyboard(-1,0);
                if (down & HidNpadButton_StickLRight) navigateKeyboard(1,0);
                if (down & HidNpadButton_StickLUp) navigateKeyboard(0,-1);
                if (down & HidNpadButton_StickLDown) navigateKeyboard(0,1);
                if (down & HidNpadButton_A) activateKey(keySelected);
            } else if (down & HidNpadButton_A) terminal->key(VTERM_KEY_ENTER);
            if (down & HidNpadButton_Plus) { std::string line; if (input("Send text (Enter is a separate key)",line)) ssh.send(line); }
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
            if (down & HidNpadButton_Up) field = (field+9)%10;
            if (down & HidNpadButton_Down) field = (field+1)%10;
            if (down & HidNpadButton_A) editField();
            if (down & HidNpadButton_B) { form = false; notice.clear(); }
            return;
        }
        if (down & HidNpadButton_Up) selected = (selected+int(profiles.size())) % (int(profiles.size())+1);
        if (down & HidNpadButton_Down) selected = (selected+1) % (int(profiles.size())+1);
        if (down & HidNpadButton_A) connectSelected();
        if (down & HidNpadButton_X) newOrEdit();
        if ((down & HidNpadButton_Y) && selected < int(profiles.size())) confirmDelete = true;
        if (down & HidNpadButton_Plus) running = false;
    }
    void tap(int x, int y) {
        if (confirmClose || confirmDelete || (session && ssh.state() == SSH::State::Trust)) {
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
            if (ssh.state() == SSH::State::Error || ssh.state() == SSH::State::Closed) { buttons(HidNpadButton_B); return; }
            if (ssh.state() != SSH::State::Connected) { if (y > 540) ssh.stop(); return; }
            if (y < 42) { toggleKeyboard(); return; }
            if (keyboard) for (int i = 0; i < int(keys.size()); ++i) {
                auto r = keys[i].rect;
                if (x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h) { keySelected = i; activateKey(i); break; }
            }
        } else if (form) {
            int n = (y-100)/50;
            if (y >= 100 && n < 10) { field = n; editField(); }
        } else {
            int start = std::max(0,selected-6), n = (y-110)/62 + start;
            if (y >= 110 && y < 606 && n <= int(profiles.size())) { selected = n; connectSelected(); }
        }
    }
    void drawTerminal() {
        auto state = ssh.state();
        terminal->feed(ssh.receive());
        text(12,10,"SWITCH SHELL  " + ssh.message().substr(0,65),accent);
        text(960,10,keyboard ? "Y: Hide keyboard" : "Y: Show keyboard",muted);
        for (int r = 0; r < terminal->rows; ++r) for (int c = 0; c < terminal->cols; ++c) {
            auto cell = terminal->cell(r,c);
            if (cell.width == 0) continue;
            vterm_screen_convert_color_to_rgb(terminal->screen,&cell.fg);
            vterm_screen_convert_color_to_rgb(terminal->screen,&cell.bg);
            SDL_Color fg{cell.fg.rgb.red,cell.fg.rgb.green,cell.fg.rgb.blue,255};
            SDL_Color bg{cell.bg.rgb.red,cell.bg.rgb.green,cell.bg.rgb.blue,255};
            if (cell.attrs.reverse) std::swap(fg,bg);
            int x = 4+c*CW, y = 44+r*CH;
            box(x,y,CW*cell.width,CH,bg);
            if (!cell.attrs.conceal) for (auto cp : cell.chars) { if (!cp) break; glyph(x,y,cp,fg,cell.width); }
            if (cell.attrs.underline) box(x,y+CH-2,CW*cell.width,1,fg);
        }
        VTermPos cursor; vterm_state_get_cursorpos(vterm_obtain_state(terminal->vt),&cursor);
        if (!terminal->offset && terminal->cursorVisible && SDL_GetTicks()%1000 < 600)
            box(4+cursor.col*CW,44+cursor.row*CH+CH-3,CW,2,accent);
        if (keyboard) {
            text(12,405,"D-pad: arrows | Stick: select key | A: type | X: Ctrl-C | +/-: text/disconnect | L/R: history",muted);
            for (int i = 0; i < int(keys.size()); ++i) {
                auto& k = keys[i];
                bool active = (k.normal == "Shift" && shift) || (k.normal == "Ctrl" && ctrl) || (k.normal == "Alt" && alt);
                box(k.rect.x,k.rect.y,k.rect.w,k.rect.h,active ? SDL_Color{22,110,100,255} : (i == keySelected ? SDL_Color{55,75,97,255} : SDL_Color{29,39,55,255}));
                auto label = shift ? k.shifted : k.normal;
                text(k.rect.x+(k.rect.w-int(label.size())*12)/2,k.rect.y+13,label);
            }
        } else text(12,684,"A: Enter | B: Backspace | X: Ctrl-C | +: Send text | -: Disconnect | L/R: history",muted);
        if (state == SSH::State::Trust) modal("Verify server key",ssh.message()+"\nCompare this fingerprint with your server before accepting.","A: Trust and save","B: Reject");
        else if (confirmClose) modal("Disconnect?","The remote shell will close. Use tmux to keep remote work running.","A: Disconnect","B: Keep session");
        else if (state != SSH::State::Connected) modal(state == SSH::State::Error ? "Connection failed" : "SSH",ssh.message(),"","B: Back / Cancel");
    }
    void modal(const std::string& title, const std::string& message, const std::string& yes, const std::string& no) {
        box(70,140,1140,490,{23,32,47,255});
        text(100,166,title,accent); wrapped(100,220,message,86);
        box(100,540,520,65,{33,66,77,255}); text(120,558,yes);
        box(660,540,520,65,{42,49,65,255}); text(680,558,no);
    }
    void draw() {
        box(0,0,W,H,{12,16,24,255});
        if (session) { drawTerminal(); return; }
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
            for (int i = 0; i < 10; ++i) {
                if (i == field) box(28,100+i*50,1224,46,{32,53,71,255});
                text(40,112+i*50,labels[i],muted); text(470,112+i*50,value(i).substr(0,63));
            }
            text(36,670,"A: Edit / Save | B: Cancel",muted);
        } else {
            text(36,65,"Select a server or add a new connection",muted);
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
    mkdir("sdmc:/switch",0777); mkdir(directory.c_str(),0777); mkdir((directory+"/keys").c_str(),0777);
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS,"0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) || TTF_Init()) return 1;
    auto* window = SDL_CreateWindow("Switch Shell",0,0,W,H,0);
    renderer = SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    font = TTF_OpenFont("romfs:/mono.ttf",20);
    if (!window || !renderer || !font) { consoleInit(nullptr); printf("Switch Shell initialization failed: %s\n",SDL_GetError());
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
            padUpdate(&pad); app.buttons(padGetButtonsDown(&pad));
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_QUIT) app.running = false;
                if (event.type == SDL_FINGERDOWN) app.tap(int(event.tfinger.x*W),int(event.tfinger.y*H));
                if (event.type == SDL_MOUSEBUTTONDOWN && event.button.which != SDL_TOUCH_MOUSEID) app.tap(event.button.x,event.button.y);
            }
            app.draw(); SDL_RenderPresent(renderer);
        }
    }
    for (auto& item : glyphs) SDL_DestroyTexture(item.second.texture);
    for (auto& item : captions) SDL_DestroyTexture(item.second.texture);
    if (japanese) TTF_CloseFont(japanese);
    if (sharedFonts) plExit();
    TTF_CloseFont(font); SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window); TTF_Quit(); SDL_Quit();
    libssh2_exit(); csrngExit(); socketExit(); romfsExit();
    return 0;
}
