#pragma once
#include <algorithm>

namespace avatar {
constexpr int kPanelWidth=320;
constexpr int kStripRows=16;
constexpr int kDmaPixels=kPanelWidth*kStripRows;

// Split the existing DMA strip. Only conversion overlaps a transfer.
// Never issue another address window or return to LVGL before completion.
template<class Convert,class Queue,class Join>
void Pipeline(int width,int height,Convert convert,Queue queue,Join join) {
    constexpr int half=kDmaPixels/2;
    int slot=0;
    for(int y=0;y<height;) {
        int rows=std::min(height-y,half/width);
        convert(y,rows,slot*half);
        if(y) join();
        queue(y,rows,slot*half);
        slot^=1;
        y+=rows;
    }
    if(height) join();
}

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
