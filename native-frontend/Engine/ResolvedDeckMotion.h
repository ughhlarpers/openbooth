#pragma once
#include "DeckSampleRenderer.h"

namespace syzygy::experimental {
// Motion after the existing controller has resolved action timing. This owns
// no session clock, future-event queue, conflict ordering, PCM or sample history.
// The caller supplies context seconds and applies due commands at a quantum
// boundary. Bind one instance per active deck; rebind on load-epoch changes.
// All methods run on that render consumer; snapshot() is not a cross-thread API.
// Current contract: positive 0.5..2x playback, vinyl silence or CDJ paused
// frame repeat (independent mixer tails remain),
// standard jog feel and refreshed or decaying hand input within +/-7.5.
// Jog feel here uses the standard mass, sensitivity and brake settings.
// Ramps, alternate feel settings and event queues are separate paths.
class ResolvedDeckMotion {
public:
    enum class PauseSound { silence, repeatFrame };
    struct State {
        double position=0,omega=1,bend=0,anchorPosition=0,anchorTime=0,handAge=0;
        bool active=false,scratch=false,settling=false,playing=true;
    };
    struct Anchor {bool available=false;double position=0,time=0;};
private:
    State state;
    double rate=0,duration=0,effectiveRate=1,hand=0,blockTime=0;
    double scratchAlpha=0,bendAlpha=0,releaseAlpha=0,bendDecay=0,scratchHandDecay=0,bendHandDecay=0;
    std::size_t next=0,count=0;
    LoopSampleWindow loop;
    bool ready=false,blockGesture=false;
    double pausedReleaseAlpha=0,searchOrigin=0;
    bool searching=false,steadyEngaged=false;
    double restVelocity()const noexcept{return state.playing?effectiveRate:0;}
    double searchPosition()const noexcept{
        if(state.position<=0)return 0;
        if(state.position>=duration)return duration;
        constexpr double step=1./150.;
        const double steps=(state.position-searchOrigin)/step;
        const double lower=std::floor(steps);
        const double rounded=steps-lower<.5?lower:lower+1;
        return std::clamp(searchOrigin+rounded*step,0.,duration);
    }
    PauseSound pauseSound=PauseSound::silence;
    bool validContext(double context)const noexcept{
        if(!std::isfinite(context)||context<0)return false;
        const auto end=blockTime+static_cast<double>(count)/rate;
        return !count||context>=std::nextafter(std::nextafter(end,-INFINITY),-INFINITY);
    }
    static bool finite(const State& s)noexcept{
        return std::isfinite(s.position)&&std::isfinite(s.omega)&&std::isfinite(s.bend)
            &&std::isfinite(s.anchorPosition)&&std::isfinite(s.anchorTime)&&s.anchorTime>=0
            &&std::isfinite(s.handAge)&&s.handAge>=0;
    }
public:
    // This is an already resolved motion state, not a user/network command.
    bool reset(double outputRate,double trackDuration,double resolvedRate,const State& initial,
               LoopSampleWindow geometry={},PauseSound sound=PauseSound::silence)noexcept{
        ready=false;
        if(!std::isfinite(outputRate)||outputRate<8000||outputRate>192000
            ||!std::isfinite(trackDuration)||trackDuration<=0
            ||!std::isfinite(resolvedRate)||resolvedRate<.5||resolvedRate>2||!finite(initial)
            ||!std::isfinite(geometry.start)||!std::isfinite(geometry.end)
            ||(geometry.enabled&&(geometry.start<0||geometry.end<=geometry.start||geometry.end>trackDuration)))return false;
        pauseSound=sound;state=initial;rate=outputRate;duration=trackDuration;effectiveRate=resolvedRate;
        const double dt=1./rate;
        scratchAlpha=1-std::exp(-dt/.0035);bendAlpha=1-std::exp(-dt/.02);
        pausedReleaseAlpha=1-std::exp(-dt/(.02/3.));
        releaseAlpha=1-std::exp(-dt/.07);bendDecay=std::exp(-dt/.12);
        scratchHandDecay=std::exp(-dt/.06);bendHandDecay=std::exp(-dt/.1);
        loop=geometry;loop.nominalRate=resolvedRate;hand=0;next=count=0;searching=false;searchOrigin=0;steadyEngaged=false;ready=true;return true;
    }
    bool setPauseSound(PauseSound sound)noexcept{
        if(!ready||next<count)return false;
        pauseSound=sound;return true;
    }
    void updateGestureLoop(LoopSampleWindow geometry) noexcept {
        if(state.active||state.settling)state.position=loop.wrap(state.position);
        loop=geometry;
        loop.nominalRate=effectiveRate;
    }
    // Commands here are already due. The caller supplies the same absolute
    // context used by beginQuantum; no host/session time conversion occurs.
    bool jog(double context,bool active,bool scratch,double value,bool deadStop=false)noexcept{
        if(!ready||next<count||!validContext(context)||!std::isfinite(value)||std::abs(value)>7.5)return false;
        if(active&&!state.active){
            if(!state.settling)state.position=state.anchorPosition+(context-state.anchorTime)*restVelocity();
            state.omega=restVelocity();state.settling=false;
        }
        if(!active&&state.active){
            state.settling=true;
            if(deadStop||searching){state.bend=0;state.omega=restVelocity();}
            if(searching)state.position=searchPosition();
        }
        state.active=active;state.scratch=scratch;hand=value;state.handAge=0;return true;
    }
    bool beginQuantum(double context,std::size_t frames,Anchor& anchor)noexcept{
        anchor={};
        if(!ready||next<count||!validContext(context)||!frames||frames>128)return false;
        blockTime=context;next=0;count=frames;blockGesture=state.active||state.settling;
        if(state.active){
            const bool search=!state.playing&&!state.scratch&&pauseSound==PauseSound::repeatFrame;
            if(search&&!searching)searchOrigin=state.position;
            searching=search;
        }else if(!state.settling)searching=false;
        const bool endpoint=state.playing&&!loop.enabled&&state.position>=duration;
        if(state.settling&&!state.active&&(std::abs(state.omega-restVelocity())<.001||endpoint)){
            state.anchorPosition=state.position;state.anchorTime=blockTime;state.omega=restVelocity();state.settling=false;
            searching=false;
            // A landed paused deck immediately returns to silence or cue audition.
            if(!state.playing)blockGesture=false;
            anchor={true,state.anchorPosition,state.anchorTime};
        }
        if(blockGesture)steadyEngaged=false;
        else if(state.playing){const double difference=std::abs(effectiveRate-1);
            if(!steadyEngaged&&difference>.005)steadyEngaged=true;
            else if(steadyEngaged&&difference<.0025)steadyEngaged=false;}
        return true;
    }
    bool nextFrame(DeckSampleRenderer::Input& input)noexcept{
        if(!ready||next>=count)return false;
        const double before=state.position,dt=1./rate;
        if(blockGesture){
            state.handAge+=dt;
            if(state.active){
                if(state.scratch||searching)state.omega=scratchAlpha*(hand-state.omega)+state.omega;
                else{state.bend=bendAlpha*(.08*hand-state.bend)+state.bend;state.omega=(1+state.bend)*restVelocity();}
                if(state.handAge>.05)hand*=(state.scratch||searching)?scratchHandDecay:bendHandDecay;
            }else{
                const double alpha=state.playing?releaseAlpha:pausedReleaseAlpha;
                state.omega=alpha*(restVelocity()-state.omega)+state.omega;
                state.bend*=bendDecay;
            }
            state.position+=dt*state.omega;
            if(!loop.enabled){
                if(state.position<0){state.position=0;if(state.omega<0)state.omega=0;}
                else if(state.position>duration){state.position=duration;if(state.omega>0)state.omega=0;}
            }
        }
        input={};input.beforeStep=before;
        input.position=blockGesture?state.position:state.playing?state.anchorPosition+(blockTime+static_cast<double>(next)*dt-state.anchorTime)*effectiveRate:state.anchorPosition;
        input.velocity=state.omega;input.bend=state.playing&&blockGesture&&!state.scratch;
        input.scratchHeld=state.active&&(state.scratch||!state.playing);
        input.repeatPausedFrame=!state.playing&&pauseSound==PauseSound::repeatFrame&&(!blockGesture||searching);
        if(searching)input.position=searchPosition();
        input.steady=state.playing&&steadyEngaged;input.effectiveRate=effectiveRate;input.loop=loop;
        ++next;return true;
    }
    State snapshot()const noexcept{return state;}
    bool renderSamples()const noexcept{return ready&&(state.playing||blockGesture||pauseSound==PauseSound::repeatFrame);}
};
}
