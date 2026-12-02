#pragma once
#include <array>

namespace syzygy {
struct BeatJumpSize {
    double beats;
    const char* label;
    const char* argument;
};
inline constexpr std::array<BeatJumpSize,9> beatJumpSizes{{
    {.25,"1/4","0.25"}, {.5,"1/2","0.5"}, {1,"1","1"}, {2,"2","2"}, {4,"4","4"},
    {8,"8","8"}, {16,"16","16"}, {32,"32","32"}, {64,"64","64"}
}};
// CDJ fixed-jump notes begin at 56. The application's quarter-beat
// selector is available through MIDI Learn as well as the GUI.
inline constexpr int firstFixedBeatJumpNote=0x38;
}
