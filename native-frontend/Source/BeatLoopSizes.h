#pragma once
#include <array>

namespace syzygy {
struct BeatLoopSize {
    double beats;
    const char* label;
    const char* midiAction;
    int note;
};

// Numbers match the CDJ's loop selection messages. The 4 and 8
// hardware notes have a separate start/halve/double operation.
inline constexpr std::array<BeatLoopSize,18> beatLoopSizes{{
    {1./16,"1/16","screen/loop=0.0625",0x26},
    {1./8,"1/8","screen/loop=0.125",0x27},
    {1./4,"1/4","screen/loop=0.25",0x28},
    {1./3,"1/3","screen/loop=0.3333333333333333",0x30},
    {1./2,"1/2","screen/loop=0.5",0x29},
    {3./4,"3/4","screen/loop=0.75",0x31},
    {1,"1","screen/loop=1",0x2a},
    {1.5,"1 1/2","screen/loop=1.5",0x4c},
    {2,"2","screen/loop=2",0x2b},
    {3,"3","screen/loop=3",0x32},
    {4,"4","screen/loop=4",-1},
    {5,"5","screen/loop=5",0x4d},
    {6,"6","screen/loop=6",0x33},
    {7,"7","screen/loop=7",0x4e},
    {8,"8","screen/loop=8",-1},
    {9,"9","screen/loop=9",0x34},
    {16,"16","screen/loop=16",0x2e},
    {32,"32","screen/loop=32",0x2f}
}};
}
