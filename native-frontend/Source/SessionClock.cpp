#include "SessionClock.h"
namespace syzygy {
void SessionClock::addSample(double t0,double t1,double t2,double t3,bool authority){
        if(isHost||!authority||!std::isfinite(t0)||!std::isfinite(t1)||!std::isfinite(t2)||!std::isfinite(t3))return;
        const auto roundTrip=t3-t0-(t2-t1);if(roundTrip<0)return;
        const auto sampleOffset=(t1-t0+(t2-t3))/2;samples.push_back({sampleOffset,roundTrip,t3});if(samples.size()>40)samples.pop_front();
        std::vector<Sample> recent,filtered;for(const auto& s:samples)if(t3-s.at<30000)recent.push_back(s);noteRtt(roundTrip,t3);const auto floor=rttFloor();for(const auto& s:recent)if(s.rtt<=floor*2+150)filtered.push_back(s);
        if(samples.size()>=5&&recent.size()>=3&&filtered.size()<2){if(!congested)congestedSince=t3;congested=true;return;}
        congested=false;congestedSince=0;auto selected=filtered.size()>=3?filtered:recent.size()>=3?recent:std::vector<Sample>(samples.begin(),samples.end());
        std::stable_sort(selected.begin(),selected.end(),[](const auto& a,const auto& b){return a.rtt<b.rtt;});if(selected.size()>5)selected.resize(5);std::vector<double> values;for(const auto& s:selected)values.push_back(s.offset);std::sort(values.begin(),values.end());targetOffset=values[values.size()>>1];
        targetLog.push_back(targetOffset);if(targetLog.size()>24)targetLog.pop_front();if(referenceFresh&&samples.size()>=5){referenceFresh=false;if(onReference)onReference(targetOffset-offset);}
        if(samples.size()<=3&&!audioLive){offset=targetOffset;return;}
        const auto delta=targetOffset-offset;if(std::abs(delta)>400&&samples.size()>=5&&t3-lastStepAt>2000){lastStepAt=t3;offset=targetOffset;if(onStep)onStep(delta);}
    }
void SessionClock::slew(double elapsedMs){
        if(isHost)return;const auto delta=targetOffset-offset;
        const auto step=(!audioLive||held)&&std::abs(delta)>3?std::min(10.,std::abs(delta)*.5)*elapsedMs/1000:(std::abs(delta)>3?.15:.5)*std::min(1.,3/std::max(3.,jitter()))*elapsedMs/1000;
        if(std::abs(delta)<=step)offset=targetOffset;else offset+=(delta<0?-1:delta>0?1:0)*step;
    }
}
