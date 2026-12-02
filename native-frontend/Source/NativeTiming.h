#pragma once
#include "EngineFileHost.h"
#include <optional>
#include <limits>
namespace syzygy {
struct NativeFrameAnchor {juce::int64 hostNs=0;double frame=0,rate=0;bool valid=false;};
// A process/time-probe response is not evidence that an audio device has
// begun rendering. Fresh shared placements require a positive render counter.
inline bool nativeRenderClockReady(const NativeFrameAnchor& a){return a.valid&&a.hostNs>=0&&std::isfinite(a.frame)&&a.frame>0&&std::isfinite(a.rate)&&a.rate>0;}
// The engine's per-deck ctxTime is seconds on its render frame counter, not
// wall time and not a programme-recorder offset. This is the preserved mapping.
inline std::optional<double> nativeRenderHostNs(const NativeFrameAnchor& a,double contextSeconds){
    if(!a.valid||a.hostNs<0||!std::isfinite(a.frame)||a.frame<0||!std::isfinite(a.rate)||a.rate<=0||!std::isfinite(contextSeconds)||contextSeconds<0)return {};
    const double value=a.hostNs+(contextSeconds*a.rate-a.frame)/a.rate*1e9;
    if(!std::isfinite(value)||value<0)return {};return value;
}
struct NativeServoSample {
    int deck=0,trackId=0;
    uint64_t sequence=0;
    double position=0,rawPosition=0,contextSeconds=0,trim=std::numeric_limits<double>::quiet_NaN(),renderHostNs=0;
    juce::int64 receivedMonoNs=0;
    bool jogging=false,correlated=false;
    struct SourcePlacement {
        uint64_t requested=0,applied=0,rendered=0;
        double target=0,landed=0,preStartSeconds=0;
        bool immediate=false;
    } sourcePlacement;
};
inline std::optional<NativeServoSample> nativeServoSample(const juce::var& event,const NativeFrameAnchor& anchor,int trackId,uint64_t sequence,juce::int64 received){
    if(event["t"].toString()!="deck"||event["r"].toString()!="pos")return {};
    const auto number=[](const juce::var& v){return (v.isInt()||v.isInt64()||v.isDouble())&&std::isfinite(static_cast<double>(v));};
    if(!number(event["deck"])||static_cast<double>(event["deck"])!=std::floor(static_cast<double>(event["deck"]))||static_cast<double>(event["deck"])<0||static_cast<double>(event["deck"])>3||!number(event["pos"])||!number(event["ctxTime"]))return {};
    const auto raw=event["rawPos"].isVoid()?event["pos"]:event["rawPos"];if(!number(raw))return {};
    NativeServoSample s;s.deck=event["deck"];s.trackId=trackId;s.sequence=sequence;s.position=event["pos"];s.rawPosition=raw;s.contextSeconds=event["ctxTime"];s.jogging=static_cast<bool>(event["jog"]);s.receivedMonoNs=received;
    if(number(event["trim"])&&static_cast<double>(event["trim"])>0)s.trim=event["trim"];
    if(const auto host=nativeRenderHostNs(anchor,s.contextSeconds)){s.correlated=true;s.renderHostNs=*host;}return s;
}
struct NativeAnchorSample {
    int deck=0,trackId=0;uint64_t sequence=0;
    double position=0,contextSeconds=0,renderHostNs=0;
    juce::int64 receivedMonoNs=0;bool correlated=false;
};
// The anchor is an engine render result after jog settling. It is not the
// current GUI position, arrival time, or a programme-recorder offset.
inline std::optional<NativeAnchorSample> nativeAnchorSample(const juce::var& event,const NativeFrameAnchor& clock,int trackId,uint64_t sequence,juce::int64 received){
    if(event["t"].toString()!="deck"||event["r"].toString()!="anchored")return {};
    const auto finite=[](const juce::var& v){return (v.isInt()||v.isInt64()||v.isDouble())&&std::isfinite(static_cast<double>(v));};
    if(!finite(event["deck"])||static_cast<double>(event["deck"])!=std::floor(static_cast<double>(event["deck"]))||static_cast<double>(event["deck"])<0||static_cast<double>(event["deck"])>3||!finite(event["pos"])||!finite(event["ctxTime"])||static_cast<double>(event["ctxTime"])<0)return {};
    NativeAnchorSample s;s.deck=event["deck"];s.trackId=trackId;s.sequence=sequence;s.position=event["pos"];s.contextSeconds=event["ctxTime"];s.receivedMonoNs=received;
    if(const auto at=nativeRenderHostNs(clock,s.contextSeconds)){s.correlated=true;s.renderHostNs=*at;}return s;
}

}
