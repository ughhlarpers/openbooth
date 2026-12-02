#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace syzygy::experimental {
// Modulated plate topology from Dattorro, JAES 45(9), 1997, Fig. 1 and Table 2.
// Delay lengths are expressed at the paper's 29,761 Hz design rate.
class PlateReverb {
    class Delay {
        std::vector<float> samples;
        std::size_t cursor=0,history=0;

        float sample(std::size_t age) const noexcept {
            if(age>history)return 0;
            return samples[cursor>=age?cursor-age:samples.size()+cursor-age];
        }
    public:
        explicit Delay(double maxFrames)
            : samples(static_cast<std::size_t>(std::ceil(maxFrames))+2) {}

        void reset() noexcept { history=0; }
        double read(double frames) const noexcept {
            const auto whole=static_cast<std::size_t>(frames);
            return std::lerp(static_cast<double>(sample(whole)),
                             static_cast<double>(sample(whole+1)),frames-whole);
        }
        void push(double value) noexcept {
            samples[cursor]=std::abs(value)<1e-20?0:static_cast<float>(value);
            if(++cursor==samples.size())cursor=0;
            history=std::min(samples.size(),history+1);
        }
        double diffuse(double input,double frames,double gain) noexcept {
            const auto output=read(frames)-gain*input;
            push(input+gain*output);
            return output;
        }
    };

    struct Tank {
        Delay modulator,first,second,last;
        const double modulatorFrames,firstFrames,secondFrames,lastFrames;
        double damping=0,cross=0;

        Tank(double scale,double nominal,double a,double b,double c)
            : modulator((nominal+12)*scale),first(a*scale),second(b*scale),last(c*scale),
              modulatorFrames(nominal*scale),firstFrames(a*scale),secondFrames(b*scale),lastFrames(c*scale) {}

        void reset() noexcept {
            modulator.reset();first.reset();second.reset();last.reset();
            damping=cross=0;
        }
        void process(double input,double modulation,double reflectionGain) noexcept {
            first.push(modulator.diffuse(input,modulatorFrames+modulation,.7));
            damping=.6*damping+.4*first.read(firstFrames);
            last.push(second.diffuse(reflectionGain*damping,secondFrames,.414213562373095));
            cross=last.read(lastFrames);
        }
    };

    const double rate,scale,rotationCos,rotationSin;
    const std::size_t quietLimit;
    std::size_t quietFrames;
    std::array<Delay,4> diffusion;
    Tank left,right;
    double bandwidth=0,oscSin=0,oscCos=1,feedback=0,reflectionGain=0,wetGain=0;

public:
    using Stereo=std::array<double,2>;

    explicit PlateReverb(double sampleRate)
        : rate(sampleRate),scale(rate/29761.),
          rotationCos(std::cos(2*std::numbers::pi*.9/rate)),
          rotationSin(std::sin(2*std::numbers::pi*.9/rate)),
          quietLimit(static_cast<std::size_t>(rate*.75)),quietFrames(quietLimit),
          diffusion{Delay(142*scale),Delay(107*scale),Delay(379*scale),Delay(277*scale)},
          left(scale,672,4453,1800,3720),right(scale,908,4217,2656,3163) {}

    void reset() noexcept {
        for(auto& line:diffusion)line.reset();
        left.reset();right.reset();
        bandwidth=0;
        quietFrames=quietLimit;
    }

    void beginBlock(std::uint64_t frame,double time) noexcept {
        const double phase=2*std::numbers::pi*.9*static_cast<double>(frame)/rate;
        oscSin=std::sin(phase);oscCos=std::cos(phase);
        // TIME trades early return level for a longer decay.
        wetGain=.5493744-.1411344*time;
        reflectionGain=.669148+.525759*time;
        feedback=.4541+.3609*time;
    }

    bool hasTail() const noexcept { return quietFrames<quietLimit; }

    Stereo process(double input) noexcept {
        bandwidth=.35*bandwidth+.65*input;
        if(std::abs(bandwidth)<1e-20)bandwidth=0;
        auto diffused=diffusion[0].diffuse(bandwidth,142*scale,.75);
        diffused=diffusion[1].diffuse(diffused,107*scale,.75);
        diffused=diffusion[2].diffuse(diffused,379*scale,.625);
        diffused=diffusion[3].diffuse(diffused,277*scale,.625);

        left.process(diffused+feedback*right.cross,12*scale*oscSin,reflectionGain);
        right.process(diffused+feedback*left.cross,12*scale*oscCos,reflectionGain);
        const auto sin=oscSin*rotationCos+oscCos*rotationSin;
        oscCos=oscCos*rotationCos-oscSin*rotationSin;
        oscSin=sin;

        const double l=right.first.read(266*scale)+right.first.read(2974*scale)
                     -right.second.read(1913*scale)+right.last.read(1996*scale)
                     -left.first.read(1990*scale)-left.second.read(187*scale)-left.last.read(1066*scale);
        const double r=left.first.read(353*scale)+left.first.read(3627*scale)
                     -left.second.read(1228*scale)+left.last.read(2673*scale)
                     -right.first.read(2111*scale)-right.second.read(335*scale)-right.last.read(121*scale);
        if(std::max({std::abs(input),std::abs(l),std::abs(r)})>1e-7)quietFrames=0;
        else if(quietFrames<quietLimit)++quietFrames;
        return {wetGain*l,wetGain*r};
    }
};
}
