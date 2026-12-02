#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace syzygy::experimental {

// Octave-spaced saws fade in at the bottom of the sweep and out at the top.
// Carry oscillator phase across the wrap so the same pitches continue.
class Mobius {
    static constexpr auto pi=std::numbers::pi_v<double>;
    std::array<double,6> voices{};
    double previousPhase=0,low=0,filtered=0;
    const double baseIncrement,lowStep,highPole;

public:
    explicit Mobius(double rate) noexcept
        : baseIncrement(55/rate),lowStep(1-std::exp(-2*pi*5000/rate)),
          highPole(std::exp(-2*pi*40/rate)) {}

    void reset() noexcept {
        voices={};
        previousPhase=low=filtered=0;
    }

    double process(double phase) noexcept {
        if(phase<previousPhase-.5)
            std::rotate(voices.begin(),voices.end()-1,voices.end());
        else if(phase>previousPhase+.5)
            std::rotate(voices.begin(),voices.begin()+1,voices.end());
        previousPhase=phase;

        double increment=baseIncrement*std::exp2(phase),sum=0;
        for(std::size_t i=0;i<voices.size();++i){
            auto& position=voices[i];
            position+=increment;
            position-=std::floor(position);
            const auto window=std::sin(pi*(i+phase)/voices.size());
            sum+=(2*position-1)*(.16*window*window);
            increment*=2;
        }

        const auto oldLow=low;
        low+=lowStep*(sum-low);
        filtered=highPole*(filtered+low-oldLow);
        return filtered;
    }
};

}
