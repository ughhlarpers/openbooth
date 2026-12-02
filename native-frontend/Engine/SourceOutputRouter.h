#pragma once
#include "SourcePlayback.h"

namespace syzygy::experimental {
// One render consumer. All six lanes are allocated with the router, before
// the device starts. Only the local mains and headphone lanes reach a device.
class SourceOutputRouter {
public:
    static constexpr auto maxFrames = ProgrammeCallbackAdapter::maximumFrames;
    explicit SourceOutputRouter(SourcePlayback& playback, int outputs)
        : engine(playback), channels(outputs) {
        if(outputs != 2 && outputs != 4) throw std::invalid_argument("Choose two or four source outputs");
    }

    bool process(float* const* output, int outputs, int frames) noexcept {
        if(!output || (outputs != channels) || frames <= 0 || static_cast<std::size_t>(frames) > maxFrames) {
            clear(output, outputs, frames);
            return false;
        }
        for(int ch = 0; ch < outputs; ++ch) {
            if(!output[ch]) {
                clear(output, outputs, frames);
                return false;
            }
            for(int earlier = 0; earlier < ch; ++earlier) {
                const auto a = reinterpret_cast<std::uintptr_t>(output[ch]);
                const auto b = reinterpret_cast<std::uintptr_t>(output[earlier]);
                if((a > b ? a - b : b - a) < static_cast<std::size_t>(frames) * sizeof(float)) {
                    clear(output, outputs, frames);
                    return false;
                }
            }
        }

        const SourcePlayback::Buses buses{{lanes[0], lanes[1]}, {lanes[2], lanes[3]}, {lanes[4], lanes[5]}};
        if(engine.process(static_cast<std::size_t>(frames), buses) != ProgrammeCallbackAdapter::Result::ok) {
            clear(output, outputs, frames);
            return false;
        }
        for(int ch = 0; ch < outputs; ++ch)
            std::copy_n(lanes[static_cast<std::size_t>(ch + 2)].begin(), frames, output[ch]);
        return true;
    }

    const float* programme(int side) const noexcept { return lanes[static_cast<std::size_t>(side)].data(); }
    static void clear(float* const* output, int channels, int frames) noexcept {
        if(output && frames > 0)
            for(int ch = 0; ch < channels; ++ch)
                if(output[ch]) std::fill_n(output[ch], frames, 0.f);
    }

private:
    SourcePlayback& engine;
    const int channels;
    std::array<std::array<float, maxFrames>, 6> lanes;
};
}
