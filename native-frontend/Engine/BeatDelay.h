#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace syzygy::experimental {
// Stereo beat delay with one post-fader send and a wet-only return. Timing,
// smoothing and feedback follow the retained mixer reference for Delay/Echo.
class BeatDelay {
public:
    enum class Mode { bypass, delay, echo };
    struct Settings {
        Mode mode = Mode::bypass;
        bool on = false;
        unsigned assignments = 16; // Decks A-D, then master.
        unsigned bands = 7;          // Low, mid, high.
        double beatSeconds = .5, beats = 1, time = .5, depth = .5;
    };

    explicit BeatDelay(double sampleRate)
        : rate(sampleRate), ringSize(static_cast<std::size_t>(std::ceil(4*rate))+2),
          delayLines{std::vector<float>(ringSize),std::vector<float>(ringSize)},
          onStep(1-std::exp(-1/(.005*rate))), routeStep(1-std::exp(-1/(.008*rate))) {
        for(auto& channel:split){
            channel[0].set(250,rate);
            channel[1].set(3500,rate);
        }
    }

    bool prepare(Settings next) noexcept {
        if(next.mode!=settings.mode){
            history=0;
            lowFeedback={};
            distance=0;
            crossfade=1;
            for(auto& channel:split)for(auto& filter:channel)filter.reset();
        }
        settings=next;
        if(settings.mode==Mode::bypass||(!settings.on&&history==0))return false;
        const double seconds=settings.beatSeconds*settings.beats*std::exp2((settings.time-.5)*2);
        target=std::clamp(seconds,.001,4.)*rate;
        if(distance==0)distance=target;
        return true;
    }

    double channelSend(std::size_t deck) noexcept { return route(deck); }

    void addReturn(float& left,float& right,float sentLeft,float sentRight) noexcept {
        const double master=route(4);
        const std::array<double,2> sent{sentLeft+master*left,sentRight+master*right};
        const auto difference=target-distance;
        if(std::abs(difference)>96){
            prior=distance;
            distance=target;
            crossfade=0;
        }else distance+=difference*.0015;
        crossfade=std::min(1.,crossfade+1/(.03*rate));
        gate+=((settings.on?1.:0.)-gate)*onStep;
        for(std::size_t side=0;side<2;++side){
            const double selected=bandInput(side,sent[side]);
            const double delayed=read(side,distance);
            const auto wet=crossfade<1?std::lerp(read(side,prior),delayed,crossfade):delayed;
            double feedback=0;
            if(settings.mode==Mode::echo){
                lowFeedback[side]+=(wet-lowFeedback[side])*.35;
                if(std::abs(lowFeedback[side])<1e-20)lowFeedback[side]=0;
                feedback=lowFeedback[side]*.6;
            }
            delayLines[side][cursor]=static_cast<float>(selected*gate+feedback);
            (side?right:left)+=static_cast<float>(wet*settings.depth);
        }
        if(++cursor==ringSize)cursor=0;
        history=std::min(ringSize,history+1);
    }

private:
    struct LowPass {
        double b0=0,b1=0,b2=0,a1=0,a2=0,z1=0,z2=0;
        void set(double hz,double rate) noexcept {
            const double w=6.283185307179586*std::min(hz,rate*.49)/rate;
            const double c=std::cos(w), a=std::sin(w)/(2*.707), den=1+a;
            b0=(1-c)/(2*den);b1=2*b0;b2=b0;a1=-2*c/den;a2=(1-a)/den;
        }
        void reset() noexcept { z1=z2=0; }
        double run(double x) noexcept {
            const auto y=b0*x+z1;
            z1=b1*x-a1*y+z2;z2=b2*x-a2*y;
            if(std::abs(z1)<1e-20)z1=0;
            if(std::abs(z2)<1e-20)z2=0;
            return y;
        }
    };
    const double rate;
    const std::size_t ringSize;
    std::array<std::vector<float>,2> delayLines;
    const double onStep,routeStep;
    Settings settings;
    std::size_t cursor=0,history=0;
    double gate=0,distance=0,target=0,prior=0,crossfade=1;
    std::array<double,5> sends{};
    std::array<double,2> lowFeedback{};
    std::array<std::array<LowPass,2>,2> split;

    double route(std::size_t bus) noexcept {
        auto& level=sends[bus];
        level+=(((settings.assignments&(1u<<bus))?1.:0.)-level)*routeStep;
        return level;
    }

    double bandInput(std::size_t side,double input) noexcept {
        const auto low=split[side][0].run(input);
        const auto mid=split[side][1].run(input-low);
        if(settings.bands==7)return input;
        return ((settings.bands&1)?low:0)+((settings.bands&2)?mid:0)+((settings.bands&4)?input-low-mid:0);
    }

    double read(std::size_t side,double age) const noexcept {
        const auto whole=static_cast<std::size_t>(age);
        const double fraction=age-static_cast<double>(whole);
        const auto at=[&](std::size_t frames){
            if(frames>history)return 0.f;
            return delayLines[side][(cursor+ringSize-frames)%ringSize];
        };
        return std::lerp(static_cast<double>(at(whole)),static_cast<double>(at(whole+1)),fraction);
    }
};
}
