#pragma once
#include <juce_core/juce_core.h>
#include <cmath>
namespace syzygy {
// Control gestures only. Inertia, pitch-preserving bend and release rendering
// remain in the native engine. Times are injected to keep gesture tests exact.
class JogController {
    enum class Mode {idle,nudge,scrub,external};
    Mode mode=Mode::idle;
    double began=0,lastSent=0,lastMove=0,lastDistance=0,releaseAt=0,strength=2;
    int direction=0;
    bool scratching=false;
    void send(double now,bool deadStop=false){lastSent=now;if(command)command(active(),scratching,hand,deadStop);}
public:
    std::function<void(bool,bool,double,bool)> command;
    double hand=0;
    bool active()const{return mode!=Mode::idle;}
    bool scratch()const{return scratching;}
    bool scrubbing()const{return mode==Mode::scrub;}
    bool external()const{return mode==Mode::external;}
    void releaseNudge(int sign,double now){if(mode==Mode::nudge&&direction==(sign<0?-1:1))end(now);}
    void end(double now,bool force=false){if(!active())return;if(!force&&mode==Mode::nudge&&now-began<140){releaseAt=began+140;return;}
        const bool wasScratch=scratching;mode=Mode::idle;hand=0;releaseAt=0;send(now,wasScratch);}
    void nudge(int sign,double now,bool fine=false){end(now,true);mode=Mode::nudge;scratching=false;began=now;direction=sign<0?-1:1;strength=fine?.5:2;hand=direction*.15*strength;send(now);}
    void beginScrub(double now){end(now,true);mode=Mode::scrub;scratching=true;began=lastMove=now;lastDistance=0;hand=0;send(now);}
    void scrubTo(double distanceSec,double now){if(mode!=Mode::scrub||!std::isfinite(distanceSec))return;const auto dt=(now-lastMove)/1000;if(dt<.016)return;
        const auto target=juce::jlimit(-20.,20.,-(distanceSec-lastDistance)/dt);hand+=(target-hand)*(1-std::exp(-dt/.025));lastMove=now;lastDistance=distanceSec;send(now);}
    void input(double velocity,bool scratchMode,double now,bool held=false){if(!std::isfinite(velocity))return;if(mode!=Mode::external||scratching!=scratchMode){end(now,true);mode=Mode::external;scratching=scratchMode;began=now;}
        hand=juce::jlimit(-64.,64.,velocity);lastMove=now;releaseAt=held?0:now+150;send(now);}
    void tick(double now){if(!active())return;if(releaseAt>0&&now>=releaseAt){end(now,true);return;}
        if(mode==Mode::nudge&&now-lastSent>=30){hand=direction*(.15+std::min(.25,(now-began)/1000*.1))*strength;send(now);}
        else if(mode==Mode::scrub&&now-lastMove>50&&hand!=0){hand=0;send(now);}}
};
}
