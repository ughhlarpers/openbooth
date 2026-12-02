#pragma once
#include "EngineFileHost.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <vector>
namespace syzygy {
// Session times and offsets are milliseconds. Device/native nanoseconds are
// calibrated separately by LiveEngine; no recording-buffer clock enters here.
class SessionClock {
    struct Sample {double offset,rtt,at;};
    struct Minimum {double at,rtt;};
    static double median(const std::vector<double>& sorted){const auto n=sorted.size();return n%2?sorted[(n-1)/2]:(sorted[n/2-1]+sorted[n/2])*.5;}
public:
    double offset=0,targetOffset=0,carriedMs=0,congestedSince=0;
    double lastStepAt=-std::numeric_limits<double>::infinity();
    bool isHost=false,audioLive=false,held=false,congested=false,referenceFresh=false;
    int peerCount=0;
    std::deque<Sample> samples;
    std::deque<Minimum> rttMins;
    std::deque<double> targetLog;
    std::function<void(double)> onStep,onReference;
    double now(double localMs)const{return localMs+offset;}
    double toLocal(double sessionMs)const{return sessionMs-offset;}
    double rttFloor()const{double value=std::numeric_limits<double>::infinity();for(const auto& m:rttMins)value=std::min(value,m.rtt);return value;}
    double rtt()const{if(isHost)return 0;double value=std::numeric_limits<double>::infinity();for(const auto& s:samples)value=std::min(value,s.rtt);return value;}
    double jitter()const{if(isHost||samples.size()<2)return 0;std::vector<double> offsets;for(const auto& s:samples)offsets.push_back(s.offset);std::sort(offsets.begin(),offsets.end());const auto centre=median(offsets);for(auto& v:offsets)v=std::abs(v-centre);std::sort(offsets.begin(),offsets.end());return median(offsets)*1.4826;}
    double targetSpreadMs()const{if(isHost)return 0;if(targetLog.size()<4)return std::numeric_limits<double>::infinity();const auto [lo,hi]=std::minmax_element(targetLog.begin(),targetLog.end());return *hi-*lo;}
    double pendingCorrectionMs()const{return isHost?0:std::abs(targetOffset-offset);}
    bool stepPending()const{return !isHost&&std::abs(targetOffset-offset)>400;}
    bool synced()const{return isHost||samples.size()>=5;}
    bool settled()const{if(isHost)return true;if(samples.size()<15||targetLog.size()<5)return false;const auto [lo,hi]=std::minmax_element(targetLog.end()-5,targetLog.end());return *hi-*lo<=.6;}
    double horizonWanted()const{if(!peerCount)return 4;return std::max(15.,(std::isfinite(rtt())?rtt()/2:30)+std::max(8.,jitter()*3)+6);}
    double horizon()const{return std::min(900.,horizonWanted());}
    void referenceChanged(bool host){const auto pending=isHost?0:std::abs(targetOffset-offset);isHost=host;carriedMs=host?pending:0;samples.clear();targetLog.clear();targetOffset=offset;referenceFresh=!host;}
    void noteRtt(double roundTrip,double at){if(!rttMins.empty()&&at-rttMins.back().at<10000)rttMins.back().rtt=std::min(roundTrip,rttMins.back().rtt);else rttMins.push_back({at,roundTrip});while(!rttMins.empty()&&at-rttMins.front().at>300000)rttMins.pop_front();}
    void addSample(double t0,double t1,double t2,double t3,bool authority=true);
    void slew(double elapsedMs=100);
};
inline juce::var clockNumber(double value){return std::isfinite(value)?juce::var(value):juce::var(value<0?"-Infinity":"Infinity");}

}
