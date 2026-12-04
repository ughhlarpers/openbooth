#pragma once
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>
namespace syzygy {
struct GridJump {double position=0;std::optional<double> loopStart,loopEnd;};
// Beat/time conversion is independent of widgets, audio buffers and clocks.
struct Grid {
    double bpm=0, origin=0;
    std::vector<double> beats;
    bool variable=false;
    size_t intervalAt(double time)const{
        const auto it=std::upper_bound(beats.begin(),beats.end(),time);
        return it==beats.begin()?size_t{0}:std::min(beats.size()-2,static_cast<size_t>(it-beats.begin()-1));
    }
    double beatAt(double time)const{if(variable&&beats.size()>1){const auto i=intervalAt(time);const auto period=beats[i+1]-beats[i];return period>0?static_cast<double>(i)+(time-beats[i])/period:0;}return bpm>0?(time-origin)*bpm/60:0;}
    double tempoAt(double time)const{
        if(variable&&beats.size()>1){
            const auto i=intervalAt(time);
            const auto period=beats[i+1]-beats[i];
            if(period>=.15&&period<=3.)return 60./period;
        }
        return bpm;
    }
    double timeAt(double beat)const{if(variable&&beats.size()>1){const auto i=static_cast<size_t>(std::clamp(std::floor(beat),0.,static_cast<double>(beats.size()-2)));return beats[i]+(beat-i)*(beats[i+1]-beats[i]);}return bpm>0?origin+beat*60/bpm:origin;}
    std::optional<double> nearestMeasured(double position,double division,double duration) const {
        if(!variable||beats.size()<2||division<=0)return {};
        // Bound the subdivision index before converting it back to time.
        // Clamping a beat afterwards can turn a bar snap into an ordinary beat.
        const auto start=std::max(0.,beatAt(0))/division;
        const auto end=std::min(static_cast<double>(beats.size()-1),beatAt(duration))/division;
        const auto first=std::ceil(start-1e-9), last=std::floor(end+1e-9);
        if(first>last)return {};
        const auto index=std::clamp(std::floor(beatAt(position)/division+.5),first,last);
        return std::clamp(timeAt(index*division),0.,duration);
    }
    double next(double position)const{
        if(variable&&!beats.empty()){auto at=std::lower_bound(beats.begin(),beats.end(),position-1e-6);if(at!=beats.end())return *at;}
        return bpm>0?origin+std::ceil((position-origin)/(60/bpm)-1e-7)*(60/bpm):position;
    }
    std::optional<GridJump> jump(double position,bool playing,double rate,double leadMs,double count,std::optional<double> start={},std::optional<double> end={})const{
        for(double n:{bpm,origin,position,rate,leadMs,count})if(!std::isfinite(n))return {};
        if(bpm<=0||start.has_value()!=end.has_value()||(start&&(!std::isfinite(*start)||!std::isfinite(*end)||*start<0||*end<=*start)))return {};
        const double projected=position+(playing?leadMs*.001*rate:0.);if(!std::isfinite(projected))return {};
        GridJump result;
        if(!variable||beats.size()<2){
            const double offset=std::max(count*60/bpm,-(start?std::min(*start,projected):projected));if(offset==0)return {};
            result.position=projected+offset;if(start){result.loopStart=*start+offset;result.loopEnd=*end+offset;}
        }else{
            for(size_t i=0;i<beats.size();++i)if(!std::isfinite(beats[i])||(i&&beats[i]<=beats[i-1]))return {};
            double audible=projected,cycles=0;
            if(start&&((rate>=0&&projected>=*end)||(rate<0&&projected<*start))){const auto length=*end-*start;double rest=std::fmod(projected-*start,length);if(rest<0)rest+=length;audible=*start+rest;cycles=std::round((projected-audible)/length);}
            const double minimum=start?std::min(*start,audible):audible;
            const double delta=std::max(count,beatAt(0)-beatAt(minimum));if(delta==0)return {};
            const double landed=std::max(0.,timeAt(beatAt(audible)+delta));result.position=landed;
            if(start){result.loopStart=std::max(0.,timeAt(beatAt(*start)+delta));result.loopEnd=timeAt(beatAt(*end)+delta);result.position=landed+cycles*(*result.loopEnd-*result.loopStart);if(result.position<0)result.position=landed;}
        }
        if(!std::isfinite(result.position)||result.position<0||(result.loopStart&&(!std::isfinite(*result.loopStart)||!std::isfinite(*result.loopEnd)||*result.loopEnd<=*result.loopStart)))return {};
        return result;
    }
};
}
