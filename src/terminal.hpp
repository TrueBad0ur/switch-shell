#pragma once
#include <vterm.h>
#include <algorithm>
#include <deque>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace shell {
inline std::string utf8(uint32_t c);
class Terminal {
    static constexpr size_t historyLimit = 2000;
    VTerm* vt_;
    VTermScreen* screen_;
    int rows_, cols_, offset_ = 0;
    bool cursorVisible_ = true;
    std::deque<std::vector<VTermScreenCell>> history_;
    std::string pasteBytes_;
    bool batchingPaste_ = false;
public:
    std::function<void(const std::string&)> output;
    int rows() const {
        return rows_;
    }
    int cols() const {
        return cols_;
    }
    int scrollOffset() const {
        return offset_;
    }
    bool cursorVisible() const {
        return cursorVisible_;
    }
    size_t historySize() const {
        return history_.size();
    }
    VTermPos cursor() const {
        VTermPos position{};
        vterm_state_get_cursorpos(vterm_obtain_state(vt_), &position);
        return position;
    }
    void rgb(VTermColor& color) const {
        vterm_screen_convert_color_to_rgb(screen_, &color);
    }
    std::vector<VTermScreenCell> snapshot() {
        std::vector<VTermScreenCell> cells;
        cells.reserve(size_t(rows_) * size_t(cols_));
        for (int row = 0; row < rows_; ++row) {
            for (int col = 0; col < cols_; ++col) {
                cells.push_back(cell(row, col));
            }
        }
        return cells;
    }
    Terminal(int r, int c) : rows_(std::max(1, r)), cols_(std::max(1, c)) {
        vt_ = vterm_new(rows_, cols_);
        if (!vt_) {
            throw std::runtime_error("Terminal allocation failed");
        }
        vterm_set_utf8(vt_, 1);
        vterm_output_set_callback(vt_, [](const char* s, size_t n, void* user) {
            auto* self = static_cast<Terminal*>(user);
            if (self->batchingPaste_) {
                self->pasteBytes_.append(s, n);
            } else if (self->output) {
                self->output(std::string(s, n));
            }
        }, this);
        screen_ = vterm_obtain_screen(vt_);
        vterm_screen_enable_altscreen(screen_, 1);
        installCallbacks();
        VTermColor fg, bg;
        vterm_color_rgb(&fg, 220, 226, 238);
        vterm_color_rgb(&bg, 12, 16, 24);
        vterm_state_set_default_colors(vterm_obtain_state(vt_), &fg, &bg);
        vterm_screen_reset(screen_, 1);
    }
private:
    void installCallbacks() {
        static const VTermScreenCallbacks callbacks = {
            nullptr, nullptr, nullptr,
            [](VTermProp p, VTermValue* v, void* user) -> int {
                auto* t = static_cast<Terminal*>(user);
                if (p == VTERM_PROP_CURSORVISIBLE) {
                    t->cursorVisible_ = v->boolean;
                }
                if (p == VTERM_PROP_ALTSCREEN) {
                    t->offset_ = 0;
                }
                return 1;
            }, nullptr, nullptr,
            [](int count, const VTermScreenCell* cells, void* user) -> int {
                auto* t = static_cast<Terminal*>(user);
                t->history_.emplace_back(cells, cells + count);
                if (t->history_.size() > historyLimit) {
                    t->history_.pop_front();
                }
                if (t->offset_) {
                    t->offset_ = std::min(int(t->history_.size()), t->offset_ + 1);
                }
                return 1;
            }, nullptr,
            [](void* user) -> int {
                auto* t = static_cast<Terminal*>(user);
                t->history_.clear();
                t->offset_ = 0;
                return 1;
            }
        };
        vterm_screen_set_callbacks(screen_, &callbacks, this);
    }
public:
    ~Terminal() {
        vterm_free(vt_);
    }
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;
    void feed(const std::string& s) {
        vterm_input_write(vt_, s.data(), s.size());
        vterm_screen_flush_damage(screen_);
    }
    void resize(int r, int c) {
        rows_ = std::max(1, r);
        cols_ = std::max(1, c);
        offset_ = 0;
        vterm_set_size(vt_, rows_, cols_);
    }
    void key(VTermKey k, VTermModifier mod = VTERM_MOD_NONE) {
        offset_ = 0;
        vterm_keyboard_key(vt_, k, mod);
    }
    void character(uint32_t c, VTermModifier mod = VTERM_MOD_NONE) {
        offset_ = 0;
        vterm_keyboard_unichar(vt_, c, mod);
    }
    void scroll(int lines) {
        offset_ = int(std::clamp(int64_t(offset_) + lines, int64_t(0), int64_t(history_.size())));
    }
    std::string selection(VTermPos a, VTermPos b, const std::vector<VTermScreenCell>* snapshot = nullptr) {
        if (snapshot && snapshot->size() != size_t(rows_) * size_t(cols_)) {
            return {};
        }
        a.row = std::clamp(a.row, 0, rows_-1);
        b.row = std::clamp(b.row, 0, rows_-1);
        a.col = std::clamp(a.col, 0, cols_-1);
        b.col = std::clamp(b.col, 0, cols_-1);
        if (vterm_pos_cmp(a, b) > 0) {
            std::swap(a, b);
        }
        std::string result;
        for (int r = a.row; r <= b.row; ++r) {
            std::string line;
            for (int c = r == a.row ? a.col : 0; c <= (r == b.row ? b.col : cols_-1); ++c) {
                auto item = snapshot ? (*snapshot)[r*cols_+c] : cell(r, c);
                if (item.width == 0 || item.chars[0] == UINT32_MAX) {
                    continue;
                }
                if (!item.chars[0]) {
                    line += ' ';
                } else {
                    for (auto cp : item.chars) {
                        if (!cp) {
                            break;
                        }
                        line += utf8(cp);
                    }
                }
            }
            while (!line.empty() && line.back() == ' ') {
                line.pop_back();
            }
            if (r != a.row) {
                result += '\n';
            }
            result += line;
        }
        return result;
    }
    void paste(const std::string& value) {
        offset_ = 0;
        // Queue the delimiters and payload together, so rejection cannot leave
        // the remote terminal inside an incomplete bracketed paste.
        pasteBytes_.clear();
        batchingPaste_ = true;
        vterm_keyboard_start_paste(vt_);
        pasteBytes_ += value;
        vterm_keyboard_end_paste(vt_);
        batchingPaste_ = false;
        if (output) {
            output(pasteBytes_);
        }
        pasteBytes_.clear();
    }
    VTermScreenCell cell(int r, int c) {
        VTermScreenCell result{};
        if (r < 0 || r >= rows_ || c < 0 || c >= cols_) {
            return result;
        }
        int index = int(history_.size()) - offset_ + r;
        if (index < int(history_.size())) {
            if (index >= 0 && c < int(history_[index].size())) {
                result = history_[index][c];
            }
        } else {
            vterm_screen_get_cell(screen_, {index - int(history_.size()), c}, &result);
        }
        return result;
    }
};
inline std::string utf8(uint32_t c) {
    std::string s;
    if (c < 0x80) {
        s += char(c);
    } else if (c < 0x800) {
        s += char(0xc0 | (c >> 6));
        s += char(0x80 | (c & 63));
    } else if (c < 0x10000) {
        s += char(0xe0 | (c >> 12));
        s += char(0x80 | ((c >> 6) & 63));
        s += char(0x80 | (c & 63));
    } else {
        s += char(0xf0 | (c >> 18));
        s += char(0x80 | ((c >> 12) & 63));
        s += char(0x80 | ((c >> 6) & 63));
        s += char(0x80 | (c & 63));
    }
    return s;
}
}
