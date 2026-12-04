#pragma once
#include <algorithm>

namespace avatar {
constexpr int kPanelWidth=320;
constexpr int kStripRows=16;
constexpr int kDmaPixels=kPanelWidth*kStripRows;

// submit() must finish the transfer before returning control to the caller.
// The same strip boundaries are used for boot, LVGL and the host DMA model.
template<class Convert,class Submit>
void TransferRows(int y,int width,int height,Convert convert,Submit submit) {
    int done=0;
    while(done<height) {
        const int rows=std::min(height-done,kDmaPixels/width);
        convert(done,rows);
        submit(y+done,rows);
        done+=rows;
    }
}
}
