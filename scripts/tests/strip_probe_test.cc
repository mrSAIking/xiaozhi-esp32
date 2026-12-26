#include "strip_probe.h"
#include <cassert>
using namespace aura::strip_probe;

int main() {
    static_assert(Bytes == 3200 && DmaBytes == 4800);
    uint16_t words[1602]{};
    for (int stop = 0; stop <= 96; ++stop) {
        Cursor cursor;
        assert(!requested && Start() && !Start());
        int y = 0;
        for (int n = 0; n < stop; ++n) {
            assert(cursor.Step(words+1, [&](int row) {
                assert(row == y && !words[0] && !words[1601]);
                for (int i=0; i<1600; ++i)
                    assert(words[i+1] == Pixel(i%320, row+i/320));
                y += 5;
            }));
        }
        if (stop == 96) {
            assert(y == 480);
            for (int i=0; i<500; ++i) assert(!cursor.Step(words+1, [](int){ assert(false); }));
        }
        Cancel();
        assert(!cursor.Step(words+1, [](int){ assert(false); }));
    }
    assert(Pixel(10,10)==0xf800 && Pixel(310,10)==0x07e0);
    assert(Pixel(10,470)==0x001f && Pixel(310,470)==0xffe0);
    assert(Pixel(10,410)!=Pixel(11,410));
    assert(Pixel(20,170)!=Pixel(300,170));
}
