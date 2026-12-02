#pragma once
// Native Booth definitions; the correction math remains in ServoPolicy.cpp.
void Booth::resetSharedServo(size_t i){
    auto& s=sharedServo[i];const auto trim=s.policy.clockTrim;s.policy={};s.policy.clockTrim=trim;s.trackId=0;s.notBeforeHostNs=0;
}
void Booth::tickSharedServo(){
    const auto reports=engine.takeServoSamples();
    if(!sharedTrackMode()){
        if(servoWasShared){for(size_t i=0;i<4;++i){if(engine.running())engine.command(syzygy::object({{"t","trim"},{"deck",static_cast<int>(i)},{"value",1.}}));resetSharedServo(i);sharedServo[i].policy.clockTrim=1;}servoWasShared=false;}return;
    }
    servoWasShared=true;const auto local=syzygy::SharedSession::localNow();const auto nativeNow=engine.nowNs(),receivedNow=syzygy::LiveEngine::monoNs();
    for(const auto& report:reports){
        const auto i=static_cast<size_t>(report.deck);auto& rt=sharedServo[i];auto& d=decks[i];const auto load=shared->timelines.load(report.deck);const double sessionAtRender=shared->clock.now(local+(report.renderHostNs-nativeNow)*1e-6);const auto transport=shared->timelines.transportAt(report.deck,sessionAtRender);
        if(!audioReady||!d.engineReady||!d.track||!d.playing||installedAsset[i]!=assetKey(load)||!transport.isObject()||appliedTransport[i]!=loadStamp(transport)||localPreparing[i]){++rt.ignoredReadiness;continue;}
        if(report.jogging||d.jog.active()||sharedJogBusy(i)){++rt.ignoredJog;continue;}
        rt.lastSampleAgeMs=(receivedNow-report.receivedMonoNs)*1e-6;
        if(report.trackId<=0||report.trackId!=engine.expectedTrackId(i)||report.renderHostNs<rt.notBeforeHostNs||rt.lastSampleAgeMs>500){++rt.ignoredOld;continue;}
        if(!report.correlated||!shared->clock.synced()){++rt.ignoredClock;continue;}
        rt.trackId=report.trackId;rt.reportedTrim=report.trim;auto& policy=rt.policy;policy.hasTrack=true;policy.playing=d.playing;policy.anchorPos=transport["pos"];policy.anchorSession=transport["at"];policy.rate=transport["rate"];
        syzygy::ServoInput input;input.renderedPosition=report.rawPosition;input.renderedContextTime=report.contextSeconds;input.renderedTrim=report.trim;
        input.sessionAtRender=sessionAtRender;input.sessionNow=shared->clock.now(local);input.localNow=local;input.lastClockStep=shared->lastClockStepPerf;input.targetSpreadMs=shared->clock.targetSpreadMs();input.jitterMs=shared->clock.jitter();input.pendingCorrectionMs=shared->clock.pendingCorrectionMs();input.correlated=report.correlated;input.settled=shared->clock.settled();input.stepPending=shared->clock.stepPending();input.held=shared->clock.held;
        const auto action=syzygy::servo(policy,input);++rt.samples;rt.maxDriftMs=std::max(rt.maxDriftMs,std::abs(policy.driftMs));
        if(action==syzygy::ServoAction::trim){++rt.trims;engine.command(syzygy::object({{"t","trim"},{"deck",report.deck},{"value",policy.clockTrim}}));}
        else if(action==syzygy::ServoAction::snap){
            ++rt.snaps;
            const auto& p=report.sourcePlacement;
            if(p.rendered&&rt.sourceSnaps.size()<8){
                rt.sourceSnaps.add(syzygy::object({{"transport",transport.clone()},{"driftMs",policy.driftMs},
                    {"sessionAtRender",sessionAtRender},{"rawPosition",report.rawPosition},{"trim",report.trim},
                    {"requestedFrame",static_cast<int64>(p.requested)},{"appliedFrame",static_cast<int64>(p.applied)},
                    {"renderedFrame",static_cast<int64>(p.rendered)},{"targetPosition",p.target},
                    {"landedPosition",p.landed},{"preStartSeconds",p.preStartSeconds},{"immediate",p.immediate}}));
            }
            applySharedTransport(i,true);
        }
        else if(action==syzygy::ServoAction::deferred)++rt.deferred;
    }
}
var Booth::sharedServoDiagnostics()const{
    Array<var> rows;for(size_t i=0;i<4;++i){const auto& rt=sharedServo[i];rows.add(syzygy::object({{"deck",static_cast<int>(i)},{"trackId",rt.trackId},{"samples",static_cast<int64>(rt.samples)},{"trims",static_cast<int64>(rt.trims)},{"snaps",static_cast<int64>(rt.snaps)},{"deferred",static_cast<int64>(rt.deferred)},{"driftMs",rt.policy.driftMs},{"maximumDriftMs",rt.maxDriftMs},{"trim",rt.policy.clockTrim},{"reportedTrim",std::isfinite(rt.reportedTrim)?var(rt.reportedTrim):var{}},{"renderedTrim",rt.policy.engineSeen?var(rt.policy.engineSeen->trim):var{}},{"ignoredReadiness",static_cast<int64>(rt.ignoredReadiness)},{"ignoredJog",static_cast<int64>(rt.ignoredJog)},{"ignoredLoop",static_cast<int64>(rt.ignoredLoop)},{"ignoredOld",static_cast<int64>(rt.ignoredOld)},{"ignoredClock",static_cast<int64>(rt.ignoredClock)},{"sampleAgeMs",rt.lastSampleAgeMs},{"sourceSnaps",rt.sourceSnaps}}));}return rows;
}
