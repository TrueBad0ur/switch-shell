#pragma once
#include <vterm.h>
#include <algorithm>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace shell {
inline std::string utf8(uint32_t c);
class Terminal {
public:
    VTerm* vt;
    VTermScreen* screen;
    int rows, cols, offset = 0;
    bool cursorVisible = true;
    std::function<void(const std::string&)> output;
    std::deque<std::vector<VTermScreenCell>> history;
    Terminal(int r, int c) : rows(r), cols(c) {
        vt = vterm_new(r, c);
        vterm_set_utf8(vt, 1);
        vterm_output_set_callback(vt, [](const char* s, size_t n, void* user) {
            auto* self = static_cast<Terminal*>(user);
            if (self->output) self->output(std::string(s, n));
        }, this);
        screen = vterm_obtain_screen(vt);
        vterm_screen_enable_altscreen(screen, 1);
        static const VTermScreenCallbacks callbacks = {
            nullptr, nullptr, nullptr,
            [](VTermProp p, VTermValue* v, void* user) -> int {
                auto* t = static_cast<Terminal*>(user);
                if (p == VTERM_PROP_CURSORVISIBLE) t->cursorVisible = v->boolean;
                if (p == VTERM_PROP_ALTSCREEN) t->offset = 0;
                return 1;
            }, nullptr, nullptr,
            [](int count, const VTermScreenCell* cells, void* user) -> int {
                auto* t = static_cast<Terminal*>(user);
                t->history.emplace_back(cells, cells + count);
                if (t->history.size() > 2000) t->history.pop_front();
                if (t->offset) t->offset = std::min(int(t->history.size()), t->offset + 1);
                return 1;
            }, nullptr,
            [](void* user) -> int {
                auto* t = static_cast<Terminal*>(user); t->history.clear(); t->offset = 0; return 1;
            }
        };
        vterm_screen_set_callbacks(screen, &callbacks, this);
        VTermColor fg, bg;
        vterm_color_rgb(&fg, 220, 226, 238); vterm_color_rgb(&bg, 12, 16, 24);
        vterm_state_set_default_colors(vterm_obtain_state(vt), &fg, &bg);
        vterm_screen_reset(screen, 1);
    }
    ~Terminal() { vterm_free(vt); }
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;
    void feed(const std::string& s) { vterm_input_write(vt, s.data(), s.size()); vterm_screen_flush_damage(screen); }
    void resize(int r, int c) { rows = r; cols = c; offset = 0; vterm_set_size(vt, r, c); }
    void key(VTermKey k, VTermModifier mod = VTERM_MOD_NONE) { offset = 0; vterm_keyboard_key(vt, k, mod); }
    void character(uint32_t c, VTermModifier mod = VTERM_MOD_NONE) { offset = 0; vterm_keyboard_unichar(vt, c, mod); }
    void scroll(int lines) { offset = std::clamp(offset + lines, 0, int(history.size())); }
    std::string selection(VTermPos a, VTermPos b, const std::vector<VTermScreenCell>* snapshot = nullptr) {
        a.row = std::clamp(a.row, 0, rows-1); b.row = std::clamp(b.row, 0, rows-1);
        a.col = std::clamp(a.col, 0, cols-1); b.col = std::clamp(b.col, 0, cols-1);
        if (vterm_pos_cmp(a,b) > 0) std::swap(a,b);
        std::string result;
        for (int r = a.row; r <= b.row; ++r) {
            std::string line;
            for (int c = r == a.row ? a.col : 0; c <= (r == b.row ? b.col : cols-1); ++c) {
                auto item = snapshot ? (*snapshot)[r*cols+c] : cell(r,c);
                if (item.width == 0 || item.chars[0] == UINT32_MAX) continue;
                if (!item.chars[0]) line += ' ';
                else for (auto cp : item.chars) { if (!cp) break; line += utf8(cp); }
            }
            while (!line.empty() && line.back() == ' ') line.pop_back();
            if (r != a.row) result += '\n';
            result += line;
        }
        return result;
    }
    void paste(const std::string& value) {
        offset = 0;
        vterm_keyboard_start_paste(vt);
        if (output) output(value);
        vterm_keyboard_end_paste(vt);
    }
    VTermScreenCell cell(int r, int c) {
        VTermScreenCell result{};
        int index = int(history.size()) - offset + r;
        if (index < int(history.size())) {
            if (index >= 0 && c < int(history[index].size())) result = history[index][c];
        } else vterm_screen_get_cell(screen, {index - int(history.size()), c}, &result);
        return result;
    }
};
inline std::string utf8(uint32_t c) {
    std::string s;
    if (c < 0x80) s += char(c);
    else if (c < 0x800) { s += char(0xc0 | (c >> 6)); s += char(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += char(0xe0 | (c >> 12)); s += char(0x80 | ((c >> 6) & 63)); s += char(0x80 | (c & 63)); }
    else { s += char(0xf0 | (c >> 18)); s += char(0x80 | ((c >> 12) & 63)); s += char(0x80 | ((c >> 6) & 63)); s += char(0x80 | (c & 63)); }
    return s;
}
}
