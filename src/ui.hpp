#pragma once
#include <SDL.h>
#include <SDL_ttf.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

    namespace shell::ui {
    constexpr int W = 1280, H = 720, TERMINAL_TOP = 88;
    constexpr int keyboardTop = 428, keyboardRowStep = 56, keyboardKeyHeight = 50;
    constexpr int profileTop = 100, profileRowStep = 46;
    constexpr int minFontSize = 12, maxFontSize = 36;
    constexpr size_t maxSessions = 8;

    extern const std::string directory;
    extern SDL_Color ink, muted, accent;
    extern SDL_Renderer* renderer;
    extern TTF_Font *font, *terminalFont, *japanese;
    extern int renderedFontSize;
    struct Glyph {
        SDL_Texture* texture;
        int w, h;
    };
    struct GlyphStyle {
        SDL_Color color;
        int width, cellWidth, cellHeight;
    };
    struct Key {
        std::string normal, shifted;
        SDL_Rect rect;
    };
    extern std::unordered_map<uint32_t, Glyph> glyphs;
    extern std::unordered_map<std::string, Glyph> captions;
    extern std::vector<Key> keys;
    void box(int x, int y, int w, int h, SDL_Color color);
    void text(int x, int y, const std::string& value, SDL_Color color = ink);
    void wrapped(int x, int y, const std::string& value, int width = 90, SDL_Color color = ink);
    void glyph(int x, int y, uint32_t codepoint, const GlyphStyle& style);
    bool input(const std::string& guide, std::string& value, bool password = false);
    void makeKeys();

    // Owns SDL, fonts and texture caches for one application lifetime.
    class Graphics {
    public:
        bool initialize();
        ~Graphics();
        Graphics() = default;
        Graphics(const Graphics&) = delete;
        Graphics& operator=(const Graphics&) = delete;
    private:
        SDL_Window* window_ = nullptr;
        bool video_ = false, ttf_ = false, sharedFonts_ = false;
    };
}
