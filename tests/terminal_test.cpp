#include "terminal.hpp"
#include <cassert>
int main() {
    shell::Terminal t(4, 20);
    t.feed("hello\r\n\x1b[31mred\x1b[0m");
    assert(t.cell(0, 0).chars[0] == 'h');
    auto red = t.cell(1, 0); vterm_screen_convert_color_to_rgb(t.screen, &red.fg);
    assert(red.fg.rgb.red > red.fg.rgb.green);
    t.feed("\r\n\xe6\x97"); t.feed("\xa5");
    assert(t.cell(2, 0).chars[0] == 0x65e5 && t.cell(2, 0).width == 2);
    t.feed("\x1b[?1049hALT"); t.feed("\x1b[?1049l");
    assert(t.cell(0, 0).chars[0] == 'h');
    t.resize(8, 40); assert(t.rows == 8 && t.cols == 40);
    std::string output; t.output = [&](const std::string& s) { output += s; };
    t.character('c', VTERM_MOD_CTRL); assert(output == "\x03");
    output.clear(); t.key(VTERM_KEY_UP); assert(output == "\x1b[A");
    t.feed("\r\n1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7\r\n8\r\n9");
    assert(!t.history.empty()); t.scroll(2); assert(t.offset == 2);
}
