#include "ui.hpp"
#include "terminal.hpp"
#include <switch.h>
#include <array>
#include <sstream>
    namespace shell::ui {
    const std::string directory = "sdmc:/switch/switch-shell";
    SDL_Color ink{220, 226, 238, 255}, muted{148, 163, 184, 255}, accent{94, 234, 212, 255};
    SDL_Renderer* renderer;
    TTF_Font *font, *terminalFont, *japanese = nullptr;
    int renderedFontSize = 20;

    std::unordered_map<uint32_t, Glyph> glyphs;
    std::unordered_map<std::string, Glyph> captions;

    void box(int x, int y, int w, int h, SDL_Color c) {
        SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
        SDL_Rect rect{x, y, w, h};
        SDL_RenderFillRect(renderer, &rect);
    }
    void text(int x, int y, const std::string& value, SDL_Color color) {
        if (value.empty()) {
            return;
        }
        auto found = captions.find(value);
        if (found == captions.end()) {
            if (captions.size() >= 256) {
                for (auto& item : captions) {
                    SDL_DestroyTexture(item.second.texture);
                }
                captions.clear();
            }
            auto* surface = TTF_RenderUTF8_Blended(font, value.c_str(), {255, 255, 255, 255});
            if (!surface) {
                return;
            }
            Glyph g{SDL_CreateTextureFromSurface(renderer, surface), surface->w, surface->h};
            SDL_FreeSurface(surface);
            if (!g.texture) {
                return;
            }
            found = captions.emplace(value, g).first;
        }
        auto& g = found->second;
        SDL_SetTextureColorMod(g.texture, color.r, color.g, color.b);
        SDL_Rect rect{x, y, g.w, g.h};
        SDL_RenderCopy(renderer, g.texture, nullptr, &rect);
    }
    void wrapped(int x, int y, const std::string& value, int width, SDL_Color color) {
        std::istringstream lines(value);
        std::string line;
        while (y < 510 && std::getline(lines, line)) {
            if (line.empty()) {
                y += 28;
            }
            for (size_t pos = 0; pos < line.size() && y < 510; pos += width) {
                text(x, y, line.substr(pos, width), color);
                y += 28;
            }
        }
    }

    void glyph(int x, int y, uint32_t cp, const GlyphStyle& style) {
        const auto color = style.color;
        const int width = style.width, cw = style.cellWidth, ch = style.cellHeight;
        if (!cp || cp == ' ' || cp == UINT32_MAX) {
            return;
        }
        auto found = glyphs.find(cp);
        if (found == glyphs.end()) {
            if (glyphs.size() >= 2048) {
                for (auto& item : glyphs) {
                    SDL_DestroyTexture(item.second.texture);
                }
                glyphs.clear();
            }
            TTF_Font* face = japanese && !TTF_GlyphIsProvided32(terminalFont, cp) ? japanese : terminalFont;
            auto* surface = TTF_RenderUTF8_Blended(face, utf8(cp).c_str(), {255, 255, 255, 255});
            if (!surface) {
                return;
            }
            Glyph g{SDL_CreateTextureFromSurface(renderer, surface), surface->w, surface->h};
            SDL_FreeSurface(surface);
            if (!g.texture) {
                return;
            }
            found = glyphs.emplace(cp, g).first;
        }
        auto& g = found->second;
        SDL_SetTextureColorMod(g.texture, color.r, color.g, color.b);
        SDL_Rect rect{x, y, std::min(g.w, cw * std::max(width, 1)), std::min(g.h, ch)};
        SDL_RenderCopy(renderer, g.texture, nullptr, &rect);
    }
    bool input(const std::string& guide, std::string& value, bool password) {
        SwkbdConfig keyboard;
        if (R_FAILED(swkbdCreate(&keyboard, 0))) {
            return false;
        }
        swkbdConfigMakePresetDefault(&keyboard);
        swkbdConfigSetType(&keyboard, SwkbdType_QWERTY);
        swkbdConfigSetGuideText(&keyboard, guide.c_str());
        swkbdConfigSetStringLenMax(&keyboard, 253);
        swkbdConfigSetStringLenMin(&keyboard, 0);
        swkbdConfigSetInitialText(&keyboard, value.c_str());
        swkbdConfigSetPasswordFlag(&keyboard, password ? 1 : 0);
        std::array<char, 1024> buffer{};
        auto result = swkbdShow(&keyboard, buffer.data(), buffer.size());
        swkbdClose(&keyboard);
        if (R_SUCCEEDED(result)) {
            value = buffer.data();
        }
        volatile char* bytes = buffer.data();
        for (size_t i = 0; i < buffer.size(); ++i) {
            bytes[i] = 0;
        }
        return R_SUCCEEDED(result);
    }

    std::vector<Key> keys;
    void makeKeys() {
            const std::vector<std::vector<std::string>> layout = {
            {
                "`", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", "Back"
            },
            {"Tab", "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "[", "]", "\\"},
            {"Ctrl", "a", "s", "d", "f", "g", "h", "j", "k", "l", ";", "'", "Enter"},
            {"Shift", "z", "x", "c", "v", "b", "n", "m", ",", ".", "/", "Up", "Esc"},
            {"Alt", "Space", "Left", "Down", "Right", "Home", "End", "PgUp", "PgDn", "Del", "F1", "F2"}
        };
        const std::string plain = "`1234567890-=[]\\;',./";
        const std::string shifted = "~!@#$%^&*()_+{}|:\"<>?";
        for (size_t r = 0; r < layout.size(); ++r) {
            int step = 1264 / int(layout[r].size());
            for (size_t c = 0; c < layout[r].size(); ++c) {
                std::string s = layout[r][c], upper = s;
                if (s.size() == 1) {
                    auto pos = plain.find(s);
                    upper = pos != std::string::npos ? std::string(1, shifted[pos]) : std::string(1, char(std::toupper(s[0])));
                }
                keys.push_back({s, upper, {8+int(c)*step, keyboardTop+int(r)*keyboardRowStep, step-5, keyboardKeyHeight}});
            }
        }
    }

    bool Graphics::initialize() {
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
            return false;
        }
        video_ = true;
        if (TTF_Init()) {
            return false;
        }
        ttf_ = true;
        window_ = SDL_CreateWindow("Switch Shell", 0, 0, W, H, 0);
        if (!window_) {
            return false;
        }
        renderer = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        font = TTF_OpenFont("romfs:/mono.ttf", 20);
        terminalFont = TTF_OpenFont("romfs:/mono.ttf", 20);
        if (!renderer || !font || !terminalFont) {
            return false;
        }
        SDL_RenderSetLogicalSize(renderer, W, H);
        sharedFonts_ = R_SUCCEEDED(plInitialize(PlServiceType_User));
        if (sharedFonts_) {
            PlFontData data;
            if (R_SUCCEEDED(plGetSharedFontByType(&data, PlSharedFontType_Standard))) {
                japanese = TTF_OpenFontRW(SDL_RWFromConstMem(data.address, int(data.size)), 1, 20);
            }
        }
        return true;
    }
    Graphics::~Graphics() {
        for (auto& item : glyphs) {
            SDL_DestroyTexture(item.second.texture);
        }
        for (auto& item : captions) {
            SDL_DestroyTexture(item.second.texture);
        }
        glyphs.clear();
        captions.clear();
        if (japanese) {
            TTF_CloseFont(japanese);
        }
        if (terminalFont) {
            TTF_CloseFont(terminalFont);
        }
        if (font) {
            TTF_CloseFont(font);
        }
        japanese = terminalFont = font = nullptr;
        if (sharedFonts_) {
            plExit();
        }
        if (renderer) {
            SDL_DestroyRenderer(renderer);
        }
        renderer = nullptr;
        if (window_) {
            SDL_DestroyWindow(window_);
        }
        if (ttf_) {
            TTF_Quit();
        }
        if (video_) {
            SDL_Quit();
        }
    }
}
