#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace syzygy::experimental {
// Stereo comb diffusion with an octave-up return. History is bounded and
// allocated during graph setup. Reset invalidates reads without zeroing PCM.
class Shimmer {
    class Delay {
        std::vector<float> data;
        std::size_t cursor=0,history=0;
    public:
        explicit Delay(double frames)
            : data(std::max<std::size_t>(1,static_cast<std::size_t>(std::round(frames)))) {}
        void reset() noexcept { history=0; }
        double read() const noexcept { return history==data.size()?data[cursor]:0; }
        void push(double value) noexcept {
            data[cursor]=std::abs(value)<1e-20?0:static_cast<float>(value);
            if(++cursor==data.size())cursor=0;
            history=std::min(data.size(),history+1);
        }
        double diffuse(double input) noexcept {
            const double output=read()-.5*input;
            push(input+.5*output);
            return output;
        }
    };

    static constexpr std::size_t grain=2048,pitchCapacity=2*grain;

    class Channel {
        std::array<Delay,4> combs;
        std::array<Delay,2> diffusers;
        std::array<double,4> damped{};
        std::array<float,pitchCapacity> pitch{};
        std::size_t cursor=0,history=0;
        double lastShifted=0,highPassed=0;

        double tap(std::size_t age) const noexcept {
            return age<history?pitch[(cursor-1-age)&(pitchCapacity-1)]:0;
        }
    public:
        Channel(double rate,double spread)
            : combs{Delay((.0297+spread)*rate),Delay((.0371+spread)*rate),
                    Delay((.0411+spread)*rate),Delay((.0437+spread)*rate)},
              diffusers{Delay(.0017*rate),Delay(.005*rate)} {}

        void reset() noexcept {
            for(auto& comb:combs)comb.reset();
            for(auto& diffuser:diffusers)diffuser.reset();
            damped={};
            cursor=history=0;
            lastShifted=highPassed=0;
        }

        double process(double input,double feedback,double octaveSend,std::size_t phase) noexcept {
            double wet=0;
            for(std::size_t i=0;i<combs.size();++i){
                const auto delay=combs[i].read();
                damped[i]=.55*damped[i]+.45*delay;
                if(std::abs(damped[i])<1e-20)damped[i]=0;
                wet+=delay;
            }
            for(auto& diffuser:diffusers)wet=diffuser.diffuse(wet);
            pitch[cursor]=static_cast<float>(wet);
            cursor=(cursor+1)&(pitchCapacity-1);
            history=std::min(history+1,pitchCapacity);
            const auto age=grain-1-phase;
            const double weight=static_cast<double>(phase)/grain;
            const double shifted=.49*std::lerp(tap(age),tap(age+grain),weight);
            highPassed=shifted-lastShifted+(63./64.)*highPassed;
            if(std::abs(highPassed)<1e-20)highPassed=0;
            lastShifted=shifted;

            // Insert the octave signal in the same render frame. A ceiling
            // on the extra send keeps extreme sustained inputs bounded.
            const auto excitation=input+std::clamp(octaveSend*highPassed,-4.,4.);
            for(std::size_t i=0;i<combs.size();++i)
                combs[i].push(excitation+feedback*damped[i]);
            return wet+highPassed;
        }
    };

    std::array<Channel,2> channels;
    const std::size_t quietLimit;
    std::size_t phase=0,quietFrames;
    double feedback=0,octaveSend=0,wetGain=0;

public:
    using Stereo=std::array<double,2>;

    explicit Shimmer(double rate)
        : channels{Channel(rate,0),Channel(rate,.0009)},
          quietLimit(static_cast<std::size_t>(rate*.5)),quietFrames(quietLimit) {}

    void reset() noexcept {
        for(auto& channel:channels)channel.reset();
        quietFrames=quietLimit;
    }

    void beginBlock(std::uint64_t frame,double time) noexcept {
        phase=static_cast<std::size_t>(frame%grain);
        feedback=.652+.198*time;
        octaveSend=.2+.1*time;
        wetGain=.7656-.4356*time;
    }

    bool hasTail() const noexcept { return quietFrames<quietLimit; }

    Stereo process(Stereo input) noexcept {
        const double left=channels[0].process(input[0],feedback,octaveSend,phase);
        const double right=channels[1].process(input[1],feedback,octaveSend,phase);
        phase=(phase+1)&(grain-1);
        if(std::max({std::abs(input[0]),std::abs(input[1]),std::abs(left),std::abs(right)})>1e-7)
            quietFrames=0;
        else if(quietFrames<quietLimit)++quietFrames;
        return {wetGain*left,wetGain*right};
    }
};
}
