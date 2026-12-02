#pragma once
#include "ChannelAmbience.h"
#include <memory>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

namespace syzygy::experimental {
// Trim, three-band EQ and Sound Color processing precede the private cue tap.
// Channel fader and output routing follow that tap.
class ThreeBandChannelStrip {
public:
    enum class Color { off, space, dubEcho, crush, sweep, noise, filter };
    struct Parameters {
        double trim=.5,low=.5,mid=.5,high=.5,fader=0,curve=0;
        Color color = Color::off;
        double colorAmount=.5,colorParameter=.5;
        bool colorOn=true;

        bool valid() const noexcept {
            for(double value:{trim,low,mid,high,fader,curve,colorAmount,colorParameter})
                if(!std::isfinite(value)||value<0||value>1)return false;
            return true;
        }
    };
    explicit ThreeBandChannelStrip(std::uint32_t deckSeed=0) noexcept : salt(deckSeed) {}
    void enableAmbience(double sampleRate) { ambience=std::make_unique<ChannelAmbience>(sampleRate); }
    struct Input {std::span<const float> left,right;};
    struct Output {std::span<float> left,right;};
    bool reset(double sampleRate)noexcept{
        if(!std::isfinite(sampleRate)||sampleRate<8000||sampleRate>192000)return false;
        rate=sampleRate;filters={};resetColor();colorMode=Color::off;colorMix=0;
        initialized=false;previousTrim=previousFader=-1;return true;
    }
    bool process(Input input,Output programme,Output preFader,const Parameters& p)noexcept{
        const auto count=input.left.size();
        const auto quiet=[&]{for(auto stream:{programme.left,programme.right,preFader.left,preFader.right})std::fill(stream.begin(),stream.end(),0.f);};
        if(!count||count>8192||(!input.right.empty()&&input.right.size()!=count)||programme.left.size()<count||programme.right.size()<count||preFader.left.size()<count||preFader.right.size()<count){quiet();return false;}
        // Four output streams must be disjoint: aliasing programme/CUE could
        // otherwise silently replace private monitoring with the fader output.
        const std::array<std::span<float>,4> outputs{programme.left.first(count),programme.right.first(count),preFader.left.first(count),preFader.right.first(count)};
        const auto overlaps=[](const auto a,const auto b){
            const auto x=reinterpret_cast<std::uintptr_t>(a.data()),y=reinterpret_cast<std::uintptr_t>(b.data());
            return x<=y?y-x<a.size_bytes():x-y<b.size_bytes();
        };
        for(std::size_t i=0;i<outputs.size();++i){
            for(std::size_t j=i+1;j<outputs.size();++j)if(overlaps(outputs[i],outputs[j])){quiet();return false;}
            // Exact in-place processing is safe: both inputs are captured
            // before writing a frame. Shifted overlap can destroy future PCM.
            for(const auto source:{input.left,input.right})if(!source.empty()&&overlaps(outputs[i],source)&&outputs[i].data()!=source.data()){quiet();return false;}
        }
        if(!p.valid()){quiet();return false;}
        const auto right=input.right.empty()?input.left:input.right;
        for(std::size_t i=0;i<count;++i)if(!std::isfinite(input.left[i])||!std::isfinite(right[i])){reset(rate);quiet();return false;}
        if(!initialized){smooth={p.low,p.mid,p.high};smoothAlpha=1-std::exp(-static_cast<double>(count)/(.012*rate));initialized=true;}
        const std::array<double,3> target{p.low,p.mid,p.high};
        std::array<double,3> db;
        for(std::size_t band=0;band<3;++band){double next=smooth[band]+(target[band]-smooth[band])*smoothAlpha;if(std::abs(next-target[band])<1e-4)next=target[band];smooth[band]=next;db[band]=next>=.5?(next-.5)/.5*6:(1-next/.5)*-26;}
        for(std::size_t channel=0;channel<2;++channel){filters[0][channel].shelf(180,db[0],rate,false);filters[1][channel].peak(1000,.7,db[1],rate);filters[2][channel].shelf(5000,db[2],rate,true);}
        prepareColor(p);
        const double trim=p.trim<=.001?0:p.trim>=.5?std::pow(10,(p.trim-.5)*18/20):std::pow(10,-70*std::pow(1-p.trim/.5,2)/20);
        const double fade=p.fader<=0?0:std::pow(p.fader,1.9-p.curve*1.45);
        if(previousTrim<0){previousTrim=trim;previousFader=fade;}
        const double trimStep=(trim-previousTrim)/static_cast<double>(count),fadeStep=(fade-previousFader)/static_cast<double>(count);
        const double oldTrim=previousTrim,oldFade=previousFader;previousTrim=trim;previousFader=fade;
        for(std::size_t i=0;i<count;++i){
            // Capture both inputs before writes, including mono/in-place use.
            ChannelAmbience::Stereo sample{input.left[i],right[i]};
            for(std::size_t channel=0;channel<2;++channel){
                auto& value=sample[channel];
                value*=oldTrim+trimStep*static_cast<double>(i+1);
                for(std::size_t band=0;band<3;++band){
                    const double filtered=filters[band][channel].run(value);
                    if(db[band]!=0)value=filtered;
                }
                if(colorMix>0&&colorMode!=Color::space&&colorMode!=Color::dubEcho)
                    value=applyColor(channel,value);
            }
            if(colorMix>0&&colorMode==Color::space){
                const auto wet=ambience->space(sample);
                for(std::size_t channel=0;channel<2;++channel)
                    sample[channel]+=colorMix*colorFilters[channel].run(wet[channel]);
            }
            const double gain=oldFade+fadeStep*static_cast<double>(i+1);
            for(std::size_t channel=0;channel<2;++channel){
                const double value=sample[channel];
                if(!std::isfinite(value)||std::abs(value)>std::numeric_limits<float>::max()){reset(rate);quiet();return false;}
                (channel?preFader.right:preFader.left)[i]=static_cast<float>(value);
                sample[channel]*=gain;
            }
            if(colorMix>0&&colorMode==Color::dubEcho){
                auto wet=ambience->dubTap();
                for(std::size_t channel=0;channel<2;++channel){
                    wet[channel]=colorFilters[channel].run(wet[channel]);
                    if(!colorPositive)wet[channel]=dubLow[channel].run(wet[channel]);
                    if(!std::isfinite(wet[channel])){reset(rate);quiet();return false;}
                }
                ambience->writeDub(sample,wet);
                for(std::size_t channel=0;channel<2;++channel)sample[channel]+=colorMix*wet[channel];
            }
            programme.left[i]=static_cast<float>(std::clamp(sample[0],-1.5,1.5));
            programme.right[i]=static_cast<float>(std::clamp(sample[1],-1.5,1.5));
            if(colorMode==Color::crush&&++crushPhase>=crushPeriod)crushPhase=0;
            if(colorMode==Color::noise)noiseFade+=(1-noiseFade)*noiseFadeStep;
        }
        return true;
    }
private:
    struct Biquad {
        double b0=1,b1=0,b2=0,a1=0,a2=0,x1=0,x2=0,y1=0,y2=0;
        double run(double x)noexcept{const double y=b0*x+b1*x1+b2*x2-a1*y1-a2*y2;x2=x1;x1=x;y2=y1;y1=y+1e-24-1e-24;return y;}
        void pass(double hz,bool high,double sr) noexcept {
            const double w=6.283185307179586*std::min(hz,sr*.49)/sr;
            const double c=std::cos(w),alpha=std::sin(w)/(2*.707),norm=1/(1+alpha);
            b0=b2=(1+(high?c:-c))*.5*norm;
            b1=(high?-2:2)*b0;
            a1=-2*c*norm;
            a2=(1-alpha)*norm;
        }
        void peak(double hz,double q,double db,double sr)noexcept{
            const double gain=std::pow(10,db/40),angle=6.283185307179586*std::min(hz,sr*.49)/sr,c=std::cos(angle),alpha=std::sin(angle)/(2*q),denom=1+alpha/gain;
            b0=(1+alpha*gain)/denom;b1=-2*c/denom;b2=(1-alpha*gain)/denom;a1=-2*c/denom;a2=(1-alpha/gain)/denom;
        }
        void shelf(double hz,double db,double sr,bool high)noexcept{
            const double gain=std::pow(10,db/40),angle=6.283185307179586*std::min(hz,sr*.49)/sr,c=std::cos(angle),alpha=std::sin(angle)/2*std::sqrt(2.),beta=2*std::sqrt(gain)*alpha;
            if(high){const double d=gain+1-(gain-1)*c+beta;b0=gain*(gain+1+(gain-1)*c+beta)/d;b1=-2*gain*(gain-1+(gain+1)*c)/d;b2=gain*(gain+1+(gain-1)*c-beta)/d;a1=2*(gain-1-(gain+1)*c)/d;a2=(gain+1-(gain-1)*c-beta)/d;}
            else{const double d=gain+1+(gain-1)*c+beta;b0=gain*(gain+1-(gain-1)*c+beta)/d;b1=2*gain*(gain-1-(gain+1)*c)/d;b2=gain*(gain+1-(gain-1)*c-beta)/d;a1=-2*(gain-1+(gain+1)*c)/d;a2=(gain+1+(gain-1)*c-beta)/d;}
        }
    };
    void resetColor() noexcept {
        colorFilters={};
        dubLow={};
        if(ambience)ambience->reset();
        held={};
        crushPhase=0;
        noiseFade=0;
        noiseState={0x9e3779b9u+salt*67u,0x85ebca6bu+salt*101u};
    }

    double applyColor(std::size_t channel,double value) noexcept {
        auto& filter=colorFilters[channel];
        if(colorMode==Color::crush){
            if(crushPhase==0)held[channel]=std::round(value*quantization)/quantization;
            return colorPositive?filter.run(held[channel]):held[channel];
        }
        if(colorMode==Color::noise){
            auto& state=noiseState[channel];
            state^=state<<13;
            state^=state>>17;
            state^=state<<5;
            const double white=static_cast<double>(state)/2147483648.-1;
            return value+filter.run(white)*colorMix*noiseFade;
        }
        return value+(filter.run(value)-value)*colorMix;
    }

    void prepareColor(const Parameters& p) noexcept {
        const bool positive=p.colorAmount>.5;
        const double strength=std::abs(2*p.colorAmount-1);
        const auto mode=p.colorOn&&strength>.0021?p.color:Color::off;
        if(mode!=colorMode||positive!=colorPositive)resetColor();
        else if(p.colorAmount==colorAmount&&p.colorParameter==colorParameter)return;
        colorMode=mode;
        colorPositive=positive;
        colorAmount=p.colorAmount;
        colorParameter=p.colorParameter;
        colorMix=0;
        if(mode==Color::off)return;
        if(mode==Color::dubEcho||mode==Color::space){
            if(!ambience)return;
            if(mode==Color::dubEcho){
                ambience->dubSettings(positive,strength,colorParameter);
                for(auto& filter:colorFilters)filter.pass(positive?2500:250,true,rate);
                for(auto& filter:dubLow)filter.pass(2500,false,rate);
                colorMix=.9*strength;
            }else if(strength>.025){
                ambience->spaceSettings(positive,colorParameter);
                for(auto& filter:colorFilters)filter.pass(positive?3300:700,positive,rate);
                colorMix=(positive?.11:.035)*std::pow(strength,.7);
            }
            return;
        }

        // Crush uses a sample hold and a quantizer on both sides, with a
        // high-pass on the clockwise side for the thinner digital sound.
        if(mode==Color::crush){
            // Keep decimal knob steps at their intended integer hold boundaries.
            crushPeriod=1+static_cast<unsigned>(strength*(8+32*colorParameter)+1e-9);
            const int lostBits=static_cast<int>(std::round(strength*(3+std::floor(7*colorParameter))));
            quantization=static_cast<double>(1u<<(15-lostBits));
            colorMix=1;
            if(!positive)return;
        }

        const bool sweep=mode==Color::sweep;
        double hz=0,q=.707;
        switch(mode){
            case Color::filter:
                hz=(positive?20.:20000.)*std::pow(1000.,positive?strength:-strength);
                q+=1.543*std::pow(colorParameter,2.4);
                colorMix=1;
                break;
            case Color::sweep:
                hz=80*std::pow(125.,colorParameter);
                q=positive?.7*std::pow(8/.7,strength):.35*std::pow(6/.35,1-strength);
                colorMix=std::min(1.,8*strength);
                break;
            case Color::crush:
                hz=100*std::pow(120.,strength);
                break;
            case Color::noise:
                hz=positive?90+19910*strength*strength*strength:40*std::pow(60.,1-strength);
                colorMix=(positive?.5:.38)*strength*colorParameter;
                noiseFadeStep=1-std::exp(-1/(.012*rate));
                break;
            default:return;
        }
        const double angle=6.283185307179586*std::min(hz,rate*.49)/rate;
        const double c=std::cos(angle),alpha=std::sin(angle)/(2*q),norm=1/(1+alpha);
        const double edge=(1+(positive?c:-c))*.5;
        for(auto& biquad:colorFilters){
            biquad.a1=-2*c*norm;
            biquad.a2=(1-alpha)*norm;
            if(sweep){
                biquad.b0=(positive?alpha:1)*norm;
                biquad.b1=(positive?0:-2*c)*norm;
                biquad.b2=(positive?-alpha:1)*norm;
            }else{
                biquad.b0=biquad.b2=edge*norm;
                biquad.b1=(positive?-2:2)*biquad.b0;
            }
        }

    }

    std::array<std::array<Biquad,2>,3> filters;
    std::array<Biquad,2> colorFilters,dubLow;
    std::unique_ptr<ChannelAmbience> ambience;
    Color colorMode=Color::off;
    double colorAmount=.5,colorParameter=.5,colorMix=0;
    bool colorPositive=false;
    const std::uint32_t salt;
    std::array<std::uint32_t,2> noiseState{};
    std::array<double,2> held{};
    unsigned crushPhase=0,crushPeriod=1;
    double quantization=32768,noiseFade=0,noiseFadeStep=0;
    std::array<double,3> smooth{.5,.5,.5};
    double rate=48000,smoothAlpha=0,previousTrim=-1,previousFader=-1;
    bool initialized=false;
};
}
