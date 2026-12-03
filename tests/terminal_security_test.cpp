#include "terminal.hpp"
#include <cassert>
#include <climits>
#include <random>

int main() {
    shell::Terminal empty(-1, 0);
    assert(empty.rows() == 1 && empty.cols() == 1);
    empty.feed("\x1b[10b");
    shell::Terminal t(8, 40);
    // A server can send arbitrarily many CSI parameters, even across reads.
    t.feed("\x1b[" + std::string(200, ';') + "mOK");
    t.feed("\x1b[" + std::string(100, '9') + "C");
    t.feed("\x1b[2147483647;2147483647H");
    t.feed("\x1b[2147483647b");
    std::vector<VTermScreenCell> snapshot(1);
    assert(t.selection({0,0},{7,39},&snapshot).empty());
    assert(t.cell(0,-1).chars[0] == 0);
    t.feed("\r\n1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7\r\n8\r\n9");
    t.scroll(2);
    assert(t.cell(0,-1).chars[0] == 0);
    t.scroll(INT_MAX); t.scroll(INT_MAX); t.scroll(INT_MIN);
    t.resize(0,0); assert(t.rows() > 0 && t.cols() > 0);
    t.resize(8, 40);
    t.feed("\x1b[8;40H\x1b" "7");
    t.resize(2, 10);
    t.feed("\x1b" "8X");
    assert(t.cell(1,9).chars[0] == 'X');
    t.feed("\x1b[" + std::string(40, ';'));
    t.feed("m\rOK");
    assert(t.cell(1,0).chars[0] == 'O');
    t.feed("\x1b]" + std::string(100, '9') + ";ignored\a");
    // Deterministic parser exercise, not a claim of exhaustive fuzzing.
    std::mt19937 rng(0x535348);
    for (int i = 0; i < 3000; ++i) {
        std::string data;
        for (int j = 0; j < 80; ++j) data += char(rng() & 255);
        t.feed(data);
        if (i % 31 == 0) t.resize(4+int(rng()%20),10+int(rng()%80));
    }
}
