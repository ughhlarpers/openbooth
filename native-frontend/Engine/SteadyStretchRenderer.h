#pragma once
#include "StereoGrainSearch.h"
#include "CubicTrackSample.h"

namespace syzygy::experimental {
// Editable reference for the classic steady stretch path. This does not
// replace or claim parity with the separate studio processor. Caller-owned
// raw/wrapped positions preserve the existing transport and clock policy.
class SteadyStretchRenderer {
public:
    struct Frame {double left=0,right=0;bool discontinuity=false;};
    bool reset(StereoGrainSearch::Query source) noexcept {
        ready=false;
        if(source.left.size()<4||(!source.right.empty()&&source.right.size()!=source.left.size())
           ||!std::isfinite(source.trackRate)||source.trackRate<8000||source.trackRate>192000
           ||!std::isfinite(source.outputRate)||source.outputRate<8000||source.outputRate>192000)return false;
        query=source;read=previousRaw=-1;old=0;remaining=length=0;held=0;ready=true;return true;
    }
    Frame process(double raw,double wrapped,double effectiveRate,double pitchRate=1) noexcept {
        if(!ready||!std::isfinite(raw)||!std::isfinite(wrapped)||!std::isfinite(effectiveRate)
           ||!std::isfinite(pitchRate)||pitchRate<=0||pitchRate>4||std::abs(effectiveRate)>64
           ||std::abs(raw)>1e9||std::abs(wrapped)>1e9)return {};
        Frame output;
        const bool jump=previousRaw>=0&&std::abs(raw-previousRaw)>.05;
        previousRaw=raw;
        if(read<0||jump){output.discontinuity=read>=0;remaining=0;read=wrapped;}
        else if(remaining<=0){
            const double lag=wrapped-read;
            if(std::abs(lag)>.007){
                const double offset=lag+(lag>0?.007:-.007);
                if(std::abs(lag)>.022||!hasOnset(read*query.trackRate)){
                    const double shift=search(read*query.trackRate,offset*query.trackRate);
                    old=read;
                    const double difference=std::abs(effectiveRate-pitchRate);
                    const double budget=.007/std::max(.005,difference);
                    const double fade=std::max(.008,std::min({.008*std::max(1.,difference/.035),budget*.8,.032}));
                    length=rounded(fade*query.outputRate);remaining=length;
                    read+=shift/query.trackRate;held=0;
                }else ++held;
            }
        }
        const auto right=query.right.empty()?query.left:query.right;
        const double position=read*query.trackRate;
        // Grain read heads can run ahead of transport. Preserve the final PCM
        // value inside the stretch path until the host stops the deck.
        const auto readEndpoint=[](std::span<const float> samples,double location){
            return cubicTrackSample(samples,std::min(location,static_cast<double>(samples.size()-1)));
        };
        if(remaining>0){
            const double weight=.5-.5*std::cos(3.141592653589793*static_cast<double>(length-remaining)/static_cast<double>(length));
            const double previous=old*query.trackRate;
            output.left=readEndpoint(query.left,previous)*(1-weight)+readEndpoint(query.left,position)*weight;
            output.right=readEndpoint(right,previous)*(1-weight)+readEndpoint(right,position)*weight;
            old+=(1/query.outputRate)*pitchRate;--remaining;
        }else{
            output.left=readEndpoint(query.left,position);output.right=readEndpoint(right,position);
        }
        read+=(1/query.outputRate)*pitchRate;
        return output;
    }
    double readPosition()const noexcept{return read;}
    double rawPosition()const noexcept{return previousRaw;}
    int fadeRemaining()const noexcept{return remaining;}
private:
    StereoGrainSearch::Query query;
    double read=-1,previousRaw=-1,old=0;
    int remaining=0,length=0,held=0;
    bool ready=false;
    static int rounded(double value)noexcept{return static_cast<int>(std::floor(value+.5));}
    bool hasOnset(double position)const noexcept {
        if(!std::isfinite(position)||std::abs(position)>1e15)return false;
        const int hop=std::max(16,rounded(.0025*query.trackRate));
        const int blocks=std::clamp(static_cast<int>(std::floor(.016*query.trackRate/hop)),2,16);
        const auto start=static_cast<long long>(position);
        if(start<0||static_cast<double>(start+blocks*hop+2)>=static_cast<double>(query.left.size()))return false;
        double previous=-1;
        for(int block=0;block<blocks;++block){
            double energy=0;
            for(int i=0;i<hop;++i){const double sample=query.left[static_cast<std::size_t>(start+block*hop+i)];energy+=sample*sample;}
            const double rms=std::sqrt(energy/hop);
            if(previous>=0&&rms>.02&&rms>previous*3.2)return true;
            previous=rms;
        }
        return false;
    }
    double search(double position,double desired)const noexcept {
        if(!std::isfinite(position)||!std::isfinite(desired)||std::abs(position)>1e15||std::abs(desired)>1e8)return desired;
        const double reach=.0125*query.trackRate;
        const int window=rounded(.008*query.trackRate),first=rounded(desired-reach),last=rounded(desired+reach);
        const auto start=static_cast<long long>(std::floor(position+.5));
        if(start<0||static_cast<double>(start+window+2)>=static_cast<double>(query.left.size())
           ||start+first<0||static_cast<double>(start+last+window+2)>=static_cast<double>(query.left.size()))return desired;
        double energy=1e-9;
        for(int i=0;i<window;++i){const double sample=query.left[static_cast<std::size_t>(start+i)];energy+=sample*sample;}
        const double reference=std::sqrt(energy);
        double best=-INFINITY;int winner=rounded(desired);
        const auto consider=[&](int shift){
            double dot=0,power=1e-9;
            for(int i=0;i<window;++i){const double sample=query.left[static_cast<std::size_t>(start+shift+i)];dot+=query.left[static_cast<std::size_t>(start+i)]*sample;power+=sample*sample;}
            const double score=dot/(std::sqrt(power)*reference)-.02*(std::abs(shift-desired)/reach);
            if(score>best){best=score;winner=shift;}
        };
        for(int shift=first;shift<=last;shift+=8)consider(shift);
        const int low=std::max(first,winner-7),high=std::min(last,winner+7);
        for(int shift=low;shift<=high;++shift)consider(shift);
        return best<=0?desired:winner;
    }
};
}
