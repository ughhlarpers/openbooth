#include "ServoPolicy.h"
namespace syzygy {
ServoAction servo(ServoState& deck,const ServoInput& clock){
    if(!deck.playing||!deck.hasTrack)return ServoAction::none;
    deck.engineSeen=ServoState::Seen{clock.renderedPosition,clock.renderedContextTime,std::isfinite(clock.renderedTrim)&&clock.renderedTrim>0?clock.renderedTrim:deck.clockTrim};
    const auto errorSeconds=deck.anchorPos+(clock.sessionAtRender-deck.anchorSession)/1000*deck.rate-clock.renderedPosition;
    deck.driftMs=errorSeconds*1000;deck.servoAt=clock.localNow;
    const bool recent=deck.placedAt&&clock.localNow-*deck.placedAt<10000;
    const bool stable=clock.correlated&&clock.settled&&!clock.stepPending&&clock.localNow-clock.lastClockStep>=3000;
    const auto spreadSeconds=clock.targetSpreadMs/1000;
    const auto uncertaintyMs=std::max(8.,clock.targetSpreadMs*1.5)+20;
    const auto threshold=clock.held||recent?std::max(.006,spreadSeconds):stable?std::max(.008,1.5*spreadSeconds):std::max(.03,2*uncertaintyMs/1000);
    const auto persistence=clock.held?400.:recent?300.:stable?1500.:3000.;
    if(std::abs(errorSeconds)>threshold){
        if(!deck.bigErrSince)deck.bigErrSince=clock.sessionNow;
        if(clock.sessionNow-deck.bigErrSince>persistence){
            if(!clock.correlated||clock.localNow-clock.lastClockStep<3000||clock.stepPending){deck.snapDeferredNoted=true;return ServoAction::deferred;}
            deck.bigErrSince=0;deck.snapDeferredNoted=false;return ServoAction::snap;
        }return ServoAction::none;
    }
    deck.bigErrSince=0;deck.servoErr+=(errorSeconds-deck.servoErr)*.03;
    const auto deadband=(std::max(1.,clock.jitterMs)/6+1)/1000;
    const auto correction=std::abs(deck.servoErr)<=deadband?0:deck.servoErr-(deck.servoErr<0?-1:1)*deadband;
    const auto trim=std::min(1.0003,std::max(.9997,1+.08*correction*(deck.rate<0?-1:1)));
    if(std::abs(trim-deck.clockTrim)<.000002)return ServoAction::none;
    deck.clockTrim=trim;return ServoAction::trim;
}
}
