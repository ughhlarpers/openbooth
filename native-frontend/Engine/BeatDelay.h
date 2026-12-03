#pragma once
#include "Mobius.h"
#include "PlateReverb.h"
#include "Shimmer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace syzygy::experimental {
// Stereo beat delay with one post-fader send and a wet-only return. Timing,
// smoothing and feedback follow the retained beat effect reference.
class BeatDelay {
public:
    enum class Mode { bypass, delay, echo, pingPong, spiral, helix, reverb, shimmer, flanger, phaser, filter, trans, roll, pitch, vinylBrake, tripletFilter, tripletRoll, mobius };
    struct Settings {
        Mode mode = Mode::bypass;
        bool on = false;
        unsigned assignments = 16; // Decks A-D, then master.
        unsigned bands = 7;          // Low, mid, high.
        double beatSeconds = .5, beats = 1, time = .5, depth = .5;
        double phase = 0; // Beats at gridFrame.
        std::uint64_t gridFrame = 0;
    };

    explicit BeatDelay(double sampleRate)
        : rate(sampleRate), ringSize(static_cast<std::size_t>(std::ceil(4*rate))+2),
          delayLines{std::vector<float>(ringSize),std::vector<float>(ringSize)},
          onStep(1-std::exp(-1/(.005*rate))), routeStep(1-std::exp(-1/(.008*rate))),
          spiralStep(1-std::exp(-1/(.15*rate))), transStep(1-std::exp(-1/(.002*rate))), plate(rate), shimmer(rate), mobius(rate) {
        for(auto& channel:split){
            channel[0].set(250,rate);
            channel[1].set(3500,rate);
        }
    }

    bool prepare(Settings next,std::uint64_t firstFrame=0) noexcept {
        const bool modeChanged=next.mode!=settings.mode;
        const bool engaged=next.on&&!settings.on;
        const bool routeChanged=next.assignments!=settings.assignments||next.bands!=settings.bands;
        if(modeChanged){
            history=0;
            pitchPhase=0;
            plate.reset();
            shimmer.reset();
            mobius.reset();
            lowFeedback={};
            distance=0;
            crossfade=1;
            transLevel=1;
            allPassHistory={};
            phaseFeedback={};
            for(auto& filter:modulationFilter)filter.reset();
            for(auto& channel:split)for(auto& filter:channel)filter.reset();
        }
        if(!modeChanged&&next.mode==Mode::vinylBrake&&settings.on&&!next.on)
            brakeOffFrame=firstFrame;
        settings=next;
        const bool braking=settings.mode==Mode::vinylBrake;
        if(braking&&(modeChanged||routeChanged))brakeGate=0;
        if(braking&&(!settings.on||settings.assignments==0||settings.bands==0))return false;
        if(settings.mode==Mode::reverb){
            if(!settings.on&&!plate.hasTail()&&gate<1e-6)return false;
            plate.beginBlock(firstFrame,settings.time);
            return true;
        }
        if(settings.mode==Mode::shimmer){
            if(!settings.on&&!shimmer.hasTail()&&gate<1e-6)return false;
            shimmer.beginBlock(firstFrame,settings.time);
            return true;
        }
        if(settings.mode==Mode::pitch){
            const auto semitones=std::round(settings.time*18)-6;
            pitchStep=1-std::exp2(semitones/12);
            return true; // Keep the history warm while the selected effect is off.
        }
        const bool repeating=repeatEffect();
        if(repeating&&(engaged||modeChanged)){
            cursor=history=repeatCaptured=0;
            repeatElapsed=0;
            heldLength=0;
            heldPosition=0;
            // At capture start the programme is still dry. Seed the current
            // route so capture does not fade in from an uninitialized send.
            seedSends();
        }
        const bool generating=settings.mode==Mode::mobius;
        if(settings.mode==Mode::bypass||(!generating&&!settings.on&&((phaseEffect()||repeating)?gate<1e-6:history==0)))return false;
        // Match the sweep rate defined by the engine's Float32 TIME parameter.
        const double time=generating?static_cast<float>(settings.time):settings.time;
        const double seconds=settings.beatSeconds*settings.beats*std::exp2((time-.5)*2);
        if(braking){
            if(engaged||modeChanged||routeChanged){
                brakeCaptured=0;
                brakeSpeed=1;
                brakePosition=0;
                // The bypass is dry, but the attack state decays while off.
                if(engaged&&!modeChanged&&!routeChanged&&firstFrame>=brakeOffFrame)
                    brakeGate*=std::exp(-static_cast<double>(firstFrame-brakeOffFrame)/(.005*rate));
                seedSends();
            }
            brakeStep=1/(std::clamp(seconds,.001,4.)*rate);
            return true;
        }
        if(repeating){
            const auto triplets=settings.mode==Mode::tripletRoll?2./3:1.;
            repeatLength=static_cast<std::size_t>(std::clamp(seconds*triplets,.001,4.)*rate);
            if(!heldLength)heldLength=repeatLength;
            return true;
        }
        if(generating){
            mobiusDurationSeconds=std::max(.025,seconds);
            mobiusStartFrame=static_cast<double>(firstFrame)-static_cast<double>(settings.gridFrame);
            mobiusGridPhaseSeconds=settings.phase*settings.beatSeconds;
            sampleInBlock=0;
            return true;
        }
        if(phaseEffect()){
            const auto triplets=settings.mode==Mode::tripletFilter?2./3:1.;
            cycleFrames=std::max(1.,seconds*triplets*rate);
            const auto anchor=static_cast<double>(firstFrame)-static_cast<double>(settings.gridFrame);
            cycleStart=std::fmod(anchor+settings.phase*settings.beatSeconds*rate,cycleFrames);
            sampleInBlock=0;
            return true;
        }
        const auto minimum=settings.mode==Mode::pingPong||settings.mode==Mode::spiral?.01:.001;
        target=std::clamp(seconds,minimum,4.)*rate;
        if(distance==0)distance=target;
        return true;
    }

    double channelSend(std::size_t deck) noexcept { return route(deck); }

    void addReturn(float& left,float& right,float sentLeft,float sentRight) noexcept {
        const double master=route(4);
        const std::array<double,2> sent{sentLeft+master*left,sentRight+master*right};
        const std::array<double,2> selected{bandInput(0,sent[0]),bandInput(1,sent[1])};
        if(settings.mode==Mode::vinylBrake){
            const auto correction=brake(selected);
            left+=static_cast<float>(correction[0]);
            right+=static_cast<float>(correction[1]);
            return;
        }
        gate+=((settings.on?1.:0.)-gate)*onStep;
        if(settings.mode==Mode::reverb){
            const auto wet=plate.process(.5*(selected[0]+selected[1])*gate);
            left+=static_cast<float>(settings.depth*(wet[0]-.55*gate*selected[0]));
            right+=static_cast<float>(settings.depth*(wet[1]-.55*gate*selected[1]));
            return;
        }
        if(settings.mode==Mode::shimmer){
            const auto wet=shimmer.process({gate*selected[0],gate*selected[1]});
            left+=static_cast<float>(settings.depth*(wet[0]-.5*gate*selected[0]));
            right+=static_cast<float>(settings.depth*(wet[1]-.5*gate*selected[1]));
            return;
        }
        if(settings.mode==Mode::pitch){
            if(gate>=.001&&pitchStep!=0){
                pitchPhase+=pitchStep;
                if(pitchPhase<0)pitchPhase+=2*pitchHalfWindow;
                if(pitchPhase>=2*pitchHalfWindow)pitchPhase-=2*pitchHalfWindow;
                const auto otherPhase=pitchPhase<pitchHalfWindow
                    ?pitchPhase+pitchHalfWindow:pitchPhase-pitchHalfWindow;
                const auto weight=1-std::abs(pitchPhase-pitchHalfWindow)/pitchHalfWindow;
                const auto correction=[&](std::size_t side){
                    const auto wet=std::lerp(read(side,1+otherPhase),read(side,1+pitchPhase),weight);
                    return static_cast<float>((wet-selected[side])*settings.depth*gate);
                };
                left+=correction(0);
                right+=correction(1);
            }
            for(std::size_t side=0;side<2;++side)
                delayLines[side][cursor]=static_cast<float>(selected[side]);
            advanceHistory();
            return;
        }
        if(settings.mode==Mode::mobius){
            // The sweep is a generated return, independent of input bands.
            // Convert the complete frame distance once. Converting a block's
            // start and offset separately can round the same sample differently.
            const auto elapsedFrames=mobiusStartFrame+sampleInBlock++;
            const auto cycles=(elapsedFrames/rate+mobiusGridPhaseSeconds)/mobiusDurationSeconds;
            if(!settings.on&&gate<1e-20)gate=0;
            const auto wet=static_cast<float>(mobius.process(cycles-std::floor(cycles))*settings.depth*gate);
            left+=wet;
            right+=wet;
            return;
        }
        if(phaseEffect()){
            const auto correction=modulate(selected);
            left+=static_cast<float>(correction[0]);
            right+=static_cast<float>(correction[1]);
            return;
        }
        if(repeatEffect()){
            const auto correction=repeat(selected);
            left+=static_cast<float>(correction[0]);
            right+=static_cast<float>(correction[1]);
            return;
        }
        const auto difference=target-distance;
        if(settings.mode==Mode::spiral)distance+=difference*spiralStep;
        else if(std::abs(difference)>96){
            prior=distance;
            distance=target;
            crossfade=0;
        }else distance+=difference*.0015;
        crossfade=std::min(1.,crossfade+1/(.03*rate));
        const std::array<double,2> wet{readWet(0,1),readWet(1,settings.mode==Mode::pingPong?.5:1)};
        if(settings.mode==Mode::pingPong){
            const auto mono=.5*(selected[0]+selected[1])*gate;
            delayLines[0][cursor]=static_cast<float>(mono+.55*wet[1]);
            delayLines[1][cursor]=static_cast<float>(.55*wet[0]);
        }else for(std::size_t side=0;side<2;++side){
            double feedback=0;
            if(settings.mode==Mode::echo)feedback=.6*lowPassFeedback(side,wet[side],.35);
            else if(settings.mode==Mode::spiral)
                feedback=(.7+.28*settings.depth)*(wet[side]-lowPassFeedback(side,wet[side],.03));
            delayLines[side][cursor]=static_cast<float>(selected[side]*gate+feedback);
        }
        left+=static_cast<float>(wet[0]*settings.depth);
        right+=static_cast<float>(wet[1]*settings.depth);
        advanceHistory();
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
    const double onStep,routeStep,spiralStep,transStep;
    PlateReverb plate;
    Shimmer shimmer;
    Mobius mobius;
    double mobiusStartFrame=0,mobiusDurationSeconds=1,mobiusGridPhaseSeconds=0;
    Settings settings;
    // Two complementary triangular taps one half-window apart. The phase
    // advances by the difference between write and pitch-adjusted read speed.
    static constexpr double pitchHalfWindow=1536;
    double pitchPhase=0,pitchStep=0;
    std::size_t cursor=0,history=0;
    double gate=0,distance=0,target=0,prior=0,crossfade=1;
    std::array<double,5> sends{};
    std::array<double,2> lowFeedback{};
    std::array<std::array<LowPass,2>,2> split;
    struct SweepHistory {
        double x1=0,x2=0,y1=0,y2=0;
        void reset() noexcept { *this={}; }
        double run(double input,double b0,double a1,double a2) noexcept {
            const double out=b0*(input+2*x1+x2)-a1*y1-a2*y2;
            x2=x1;x1=input;
            y2=y1;y1=std::abs(out)<1e-20?0:out;
            return out;
        }
    };
    std::array<SweepHistory,2> modulationFilter;
    struct AllPassHistory {
        double input=0,output=0;
        double process(double sample,double coefficient) noexcept {
            const double filtered=input+coefficient*(output-sample);
            input=sample;
            output=std::abs(filtered)<1e-20?0:filtered;
            return filtered;
        }
    };
    std::array<std::array<AllPassHistory,4>,2> allPassHistory{};
    std::array<double,2> phaseFeedback{};
    double cycleFrames=1,cycleStart=0,transLevel=1;
    unsigned sampleInBlock=0;

    std::uint64_t repeatElapsed=0;
    std::size_t repeatCaptured=0,repeatLength=1,heldLength=0;
    double heldPosition=0;
    std::size_t brakeCaptured=0;
    std::uint64_t brakeOffFrame=0;
    double brakeSpeed=0,brakePosition=0,brakeStep=0,brakeGate=0;

    void seedSends() noexcept {
        for(std::size_t bus=0;bus<sends.size();++bus)
            sends[bus]=(settings.assignments&(1u<<bus))?1.:0.;
    }

    std::array<double,2> brake(const std::array<double,2>& input) noexcept {
        std::array<double,2> wet{};
        if(brakeSpeed>0&&brakeCaptured<ringSize){
            for(std::size_t side=0;side<2;++side)
                delayLines[side][brakeCaptured]=static_cast<float>(input[side]);
            brakeSpeed=std::max(0.,brakeSpeed-brakeStep);
            brakePosition+=brakeSpeed;
            const auto position=std::max(0.,brakePosition-1);
            const auto first=std::min(brakeCaptured,static_cast<std::size_t>(position));
            const auto next=std::min(brakeCaptured,first+1);
            // Fade the final 2.5% of speed to silence without freezing DC.
            const auto level=std::min(1.,brakeSpeed/.025);
            for(std::size_t side=0;side<2;++side)
                wet[side]=level*std::lerp(static_cast<double>(delayLines[side][first]),
                                         static_cast<double>(delayLines[side][next]),position-first);
            ++brakeCaptured;
        }
        brakeGate+=(1-brakeGate)*onStep;
        return {(wet[0]-input[0])*brakeGate,(wet[1]-input[1])*brakeGate};
    }

    bool repeatEffect() const noexcept {
        return settings.mode==Mode::helix||settings.mode==Mode::roll||settings.mode==Mode::tripletRoll;
    }

    void advanceHistory() noexcept {
        if(++cursor==ringSize)cursor=0;
        history=std::min(ringSize,history+1);
    }

    std::array<double,2> repeat(const std::array<double,2>& input) noexcept {
        std::array<double,2> wet=input;
        if(settings.mode==Mode::helix){
            if(repeatCaptured<heldLength){
                if(settings.on){
                    for(std::size_t side=0;side<2;++side)
                        delayLines[side][repeatCaptured]=static_cast<float>(input[side]);
                    ++repeatCaptured;
                }
            }else{
                const auto current=static_cast<std::size_t>(heldPosition);
                const auto next=current+1==heldLength?0:current+1;
                const double fraction=heldPosition-current;
                for(std::size_t side=0;side<2;++side){
                    auto& stored=delayLines[side][current];
                    wet[side]=std::lerp(static_cast<double>(stored),static_cast<double>(delayLines[side][next]),fraction);
                    stored=static_cast<float>(std::lerp(input[side],static_cast<double>(stored),settings.depth));
                }
                // Retiming changes playback speed without repositioning the
                // read head. Feedback updates the underlying capture slot.
                heldPosition+=static_cast<double>(heldLength)/repeatLength;
                if(heldPosition>=heldLength)heldPosition-=heldLength;
            }
        }else{
            // Capture once at engagement. Retiming Roll reindexes the same
            // recording, including the material beyond the first cycle.
            const auto offset=static_cast<std::size_t>(repeatElapsed%repeatLength);
            if(repeatElapsed>=repeatLength&&offset<repeatCaptured)
                wet={delayLines[0][offset],delayLines[1][offset]};
            if(settings.on&&repeatCaptured<ringSize){
                for(std::size_t side=0;side<2;++side)
                    delayLines[side][repeatCaptured]=static_cast<float>(input[side]);
                ++repeatCaptured;
            }
            ++repeatElapsed;
        }
        const double mix=settings.depth*gate;
        return {(wet[0]-input[0])*mix,(wet[1]-input[1])*mix};
    }

    bool phaseEffect() const noexcept {
        return settings.mode==Mode::filter||settings.mode==Mode::trans||settings.mode==Mode::tripletFilter||
               settings.mode==Mode::flanger||settings.mode==Mode::phaser;
    }

    std::array<double,2> modulate(const std::array<double,2>& selected) noexcept {
        const double normalized=(cycleStart+sampleInBlock++)/cycleFrames;
        const double phase=normalized-std::floor(normalized);
        if(settings.mode==Mode::trans){
            const double targetLevel=phase>=1-.5*settings.depth?1-settings.depth:1;
            transLevel+=(targetLevel-transLevel)*transStep;
            const double delta=(transLevel-1)*gate;
            return {selected[0]*delta,selected[1]*delta};
        }
        const double sweep=.5-.5*std::cos(6.283185307179586*phase);
        const double wet=settings.depth*gate;
        if(settings.mode==Mode::flanger){
            const double tap=(.0008+.0035*sweep)*rate;
            const std::array<double,2> delayed{read(0,tap),read(1,tap)};
            for(std::size_t side=0;side<2;++side)
                delayLines[side][cursor]=static_cast<float>(selected[side]+.45*delayed[side]);
            advanceHistory();
            return {delayed[0]*wet,delayed[1]*wet};
        }
        if(settings.mode==Mode::phaser){
            const double g=3.14159265358979323846*200*std::pow(20.,sweep)/rate;
            const double coefficient=(1-g)/(1+g);
            for(std::size_t side=0;side<2;++side){
                double signal=selected[side]+.2*phaseFeedback[side];
                for(auto& state:allPassHistory[side])
                    signal=state.process(signal,coefficient);
                phaseFeedback[side]=signal;
            }
            return {phaseFeedback[0]*wet,phaseFeedback[1]*wet};
        }
        const double cutoff=120*std::pow(66.,sweep);
        const double angle=6.283185307179586*std::min(cutoff,rate*.49)/rate;
        const double c=std::cos(angle),alpha=std::sin(angle)/(2*2.7),norm=1/(1+alpha);
        const double b0=(1-c)*norm*.5,a1=-2*c*norm,a2=(1-alpha)*norm;
        return {(modulationFilter[0].run(selected[0],b0,a1,a2)-selected[0])*wet,
                (modulationFilter[1].run(selected[1],b0,a1,a2)-selected[1])*wet};
    }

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

    double lowPassFeedback(std::size_t side,double wet,double step) noexcept {
        auto& state=lowFeedback[side];
        state+=(wet-state)*step;
        if(std::abs(state)<1e-20)state=0;
        return state;
    }

    double readWet(std::size_t side,double ratio) const noexcept {
        const auto current=read(side,distance*ratio);
        return crossfade<1?std::lerp(read(side,prior*ratio),current,crossfade):current;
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
