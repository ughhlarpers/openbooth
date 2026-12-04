#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace syzygy::experimental {
// Buffers are sized when the live graph is constructed. Clearing history
// invalidates old reads without clearing memory on the render thread.
class ChannelAmbience {
public:
    using Stereo=std::array<double,2>;

    explicit ChannelAmbience(double sampleRate)
        : rate(sampleRate), line(.2,rate),
          combs{Delay(.066,rate),Delay(.066,rate),Delay(.066,rate),Delay(.066,rate)},
          damping(1-std::exp(-6.283185307179586*4800/rate)) {
        for(std::size_t side=0;side<2;++side){
            earlyFrames[side]=std::round(rate*(428+140*side)/48000);
            shortReflection[side]=std::round(rate*(.02165+.001*side));
            longReflection[side]=std::round(rate*(.03411+.001*side));
            for(std::size_t i=0;i<combs.size();++i)
                combFrames[i][side]=std::round(rate*combSeconds(i,side));
        }
    }

    void reset() noexcept {
        line.reset();
        for(auto& comb:combs)comb.reset();
        low={};
    }

    void dubSettings(bool bright,double amount,double parameter) noexcept {
        distance=(.055+(bright?.095:.135)*amount)*rate;
        feedback=.50+.48*parameter;
    }

    Stereo dubTap() const noexcept {
        return {line.read(0,distance),line.read(1,distance)};
    }

    void writeDub(Stereo dry,const Stereo& filtered) noexcept {
        for(std::size_t side=0;side<2;++side)dry[side]+=feedback*filtered[side];
        line.push(dry);
    }

    void spaceSettings(bool bright,double parameter) noexcept {
        const double tail=1.5+6.5*std::pow(parameter,1.6);
        roomLevel=bright?2.1:4.0;
        for(std::size_t i=0;i<combs.size();++i)
            for(std::size_t side=0;side<2;++side)
                gains[i][side]=std::pow(.001,combSeconds(i,side)/tail);
    }

    Stereo space(Stereo input) noexcept {
        Stereo early{line.read(0,earlyFrames[0]),line.read(1,earlyFrames[1])};
        Stereo output{-early[0],-early[1]};
        std::array<Stereo,4> damped;
        Stereo sum{};
        for(std::size_t i=0;i<combs.size();++i){
            for(std::size_t side=0;side<2;++side){
                const double reflected=combs[i].read(side,combFrames[i][side]);
                low[i][side]+=damping*(reflected-low[i][side]);
                low[i][side]=low[i][side]+1e-24-1e-24;
                damped[i][side]=.97*reflected+.03*low[i][side];
                sum[side]+=damped[i][side];
                output[side]+=reflected*(i%2?roomLevel:-roomLevel);
            }
        }
        // An orthogonal reflection distributes energy between delay lengths
        // without amplifying the feedback vector.
        for(std::size_t i=0;i<combs.size();++i){
            Stereo fed;
            for(std::size_t side=0;side<2;++side)
                fed[side]=early[side]+gains[i][side]*(damped[i][side]-.5*sum[side]);
            combs[i].push(fed);
        }
        // Additional early reflections fill the interval before the comb tails.
        for(std::size_t side=0;side<2;++side){
            output[side]+=.46*line.read(side,shortReflection[side]);
            output[side]-=.32*line.read(side,longReflection[side]);
        }
        line.push(input);
        return output;
    }

private:
    class Delay {
    public:
        Delay(double seconds,double rate) : pcm(static_cast<std::size_t>(std::ceil(seconds*rate))+2) {}
        void reset() noexcept { history=0; }
        double read(std::size_t side,double distance) const noexcept {
            const auto step=static_cast<std::size_t>(distance);
            const double fraction=distance-step;
            const double newer=sample(side,step);
            return newer+(sample(side,step+1)-newer)*fraction;
        }
        void push(const Stereo& frame) noexcept {
            pcm[cursor]={static_cast<float>(frame[0]),static_cast<float>(frame[1])};
            if(++cursor==pcm.size())cursor=0;
            history=std::min(pcm.size(),history+1);
        }
    private:
        double sample(std::size_t side,std::size_t age) const noexcept {
            if(!age||age>history)return 0;
            const auto index=cursor>=age?cursor-age:pcm.size()+cursor-age;
            return pcm[index][side];
        }
        std::vector<std::array<float,2>> pcm;
        std::size_t cursor=0,history=0;
    };

    static double combSeconds(std::size_t i,std::size_t side) noexcept {
        constexpr std::array lengths{.02971,.03711,.04113,.04373};
        return lengths[i]+.00137*side;
    }

    const double rate;
    Delay line;
    std::array<Delay,4> combs;
    const double damping;
    Stereo earlyFrames,shortReflection,longReflection;
    std::array<Stereo,4> low{},gains{},combFrames;
    double distance=1,feedback=0,roomLevel=0;
};
}
