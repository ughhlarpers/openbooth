#pragma once
#include "DeckRenderHost.h"
#include "ThreeBandChannelStrip.h"
#include "StereoMasterLimiter.h"
#include "BeatDelay.h"
#include "Crossfader.h"
#include <limits>

namespace syzygy::experimental {
// One existing native DSP quantum, not a sound-card callback adapter. The
// controller supplies resolved plans/shared controls and a PRIVATE monitor
// snapshot. FX/isolator processing and device routing are separate stages.
class ProgrammeRenderStage {
public:
    static constexpr std::size_t quantum=128;
    struct SharedMix {
        std::array<ThreeBandChannelStrip::Parameters,4> channels;
        BeatDelay::Settings fx;
        CrossfaderGains crossfader = bypassCrossfader;
    };
    struct PrivateMonitor {std::array<bool,4> cue{};double master=1,phones=1,mix=0;};
    struct Output {std::span<float> left,right;};
    struct Buses {Output programme,mains,phones;};
private:
    using Block=std::array<float,quantum>;
    std::array<std::array<Block,2>,4> raw;
    Block channelL,channelR,preL,preR,sumL,sumR,cueL,cueR,phoneL,phoneR;
    Block sendL,sendR;
    std::array<ThreeBandChannelStrip,4> strips{
        ThreeBandChannelStrip{0},ThreeBandChannelStrip{1},ThreeBandChannelStrip{2},ThreeBandChannelStrip{3}};
    std::unique_ptr<BeatDelay> delay;
    struct GainRamp {
        double current = 1, target = 1, step = 0;
        std::size_t remaining = 0;
        void aim(double value, std::size_t frames) noexcept {
            if (target == value) return;
            target = value;
            remaining = frames;
            step = (target - current) / static_cast<double>(frames);
        }
        double advance(std::size_t frames = 1) noexcept {
            if (frames >= remaining) {
                current = target;
                remaining = 0;
            } else {
                current += step * static_cast<double>(frames);
                remaining -= frames;
            }
            return current;
        }
    };
    std::array<GainRamp,4> crossfade;
    std::array<float,4> channelPeaks{},channelInputs{};
    std::array<std::uint64_t,4> epochs{},identities{};
    StereoMasterLimiter programmeLimiter,phonesLimiter;
    DeckRenderHost* const owner;
    const double rate;
    const std::size_t crossfadeFrames;
    std::atomic_flag rendering=ATOMIC_FLAG_INIT;
    static bool add(float& into,float value)noexcept{
        const double next=static_cast<double>(into)+value;
        if(!std::isfinite(next)||std::abs(next)>std::numeric_limits<float>::max())return false;
        into=static_cast<float>(next);return true;
    }
public:
    // The bound host must outlive this stage. Reconstruct both on backend restart.
    explicit ProgrammeRenderStage(DeckRenderHost& host,bool liveFx=false)
        :owner(&host),rate(host.sampleRate()),crossfadeFrames(static_cast<std::size_t>(std::round(rate*.008))){
        if(liveFx)delay=std::make_unique<BeatDelay>(rate);
        if(!programmeLimiter.reset(rate)||!phonesLimiter.reset(rate))throw std::invalid_argument("Invalid programme sample rate");
        for(auto& strip:strips){
            if(liveFx)strip.enableAmbience(rate);
            strip.reset(rate);
        }
    }
    ProgrammeRenderStage(const ProgrammeRenderStage&)=delete;
    const auto& postLevelPeaks() const noexcept { return channelPeaks; }
    const auto& preLevelPeaks() const noexcept { return channelInputs; }
    template<class BuildPlan>
    bool render(DeckRenderHost& host,const SharedMix& shared,const PrivateMonitor& local,
                Buses out,BuildPlan&& build,std::size_t count=quantum,std::uint64_t firstFrame=0)noexcept{
        const std::array<std::span<float>,6> outputs{out.programme.left,out.programme.right,out.mains.left,out.mains.right,out.phones.left,out.phones.right};
        const auto quiet=[&]{for(auto stream:outputs)std::fill_n(stream.begin(),std::min(quantum,stream.size()),0.f);};
        if(rendering.test_and_set(std::memory_order_acquire)){quiet();return false;}
        struct Exit{std::atomic_flag& flag;~Exit(){flag.clear(std::memory_order_release);}}exit{rendering};
        if(&host!=owner||host.sampleRate()!=rate||count==0||count>quantum){quiet();return false;}
        for(auto stream:outputs)if(stream.size()<count){quiet();return false;}
        for(std::size_t i=0;i<outputs.size();++i)for(std::size_t j=i+1;j<outputs.size();++j){
            const auto x=reinterpret_cast<std::uintptr_t>(outputs[i].data()),y=reinterpret_cast<std::uintptr_t>(outputs[j].data());
            if(x<=y?y-x<count*sizeof(float):x-y<count*sizeof(float)){quiet();return false;}
        }
        for(const auto& p:shared.channels)if(!p.valid()){quiet();return false;}
        for(double v:shared.crossfader)if(!std::isfinite(v)||v<0||v>1){quiet();return false;}
        for(double v:{local.master,local.phones,local.mix})if(!std::isfinite(v)||v<0||v>1){quiet();return false;}
        std::array<DeckRenderHost::Output,4> deckOutputs;
        for(std::size_t d=0;d<4;++d)deckOutputs[d]={raw[d][0],raw[d][1]};
        std::array<bool,4> scoped{};
        const bool rendered=host.render(count,deckOutputs,[&](const auto& info,auto& plans)noexcept{
            static_assert(noexcept(build(info,plans)),"Programme plan builder must not throw");
            build(info,plans);
            for(std::size_t d=0;d<4;++d){
                if(epochs[d]!=info[d].epoch||identities[d]!=info[d].identity){strips[d].reset(rate);epochs[d]=info[d].epoch;identities[d]=info[d].identity;}
                scoped[d]=info[d].epoch&&plans[d].epoch==info[d].epoch&&(!plans[d].renderSamples||plans[d].frames.size()>=count);
                if(!scoped[d])strips[d].reset(rate);
            }
        });
        if(!rendered){quiet();return false;}
        sumL.fill(0);sumR.fill(0);cueL.fill(0);cueR.fill(0);
        const bool effects=delay&&delay->prepare(shared.fx,firstFrame);
        if(effects){sendL.fill(0);sendR.fill(0);}
        channelPeaks.fill(0.f);
        channelInputs.fill(0.f);
        for(std::size_t d=0;d<4;++d){
            auto& fade=crossfade[d];
            fade.aim(shared.crossfader[d],crossfadeFrames);
            if(!scoped[d]){fade.advance(count);continue;}
            // A valid paused plan supplies zero raw PCM, not an EQ reset.
            // Preserve native filter decay; stale/replaced scope resets above.
            if(!strips[d].process({std::span(raw[d][0]).first(count),std::span(raw[d][1]).first(count)},{channelL,channelR},{preL,preR},shared.channels[d])){quiet();return false;}
            for(std::size_t i=0;i<count;++i){
                channelPeaks[d]=std::max({channelPeaks[d],std::abs(channelL[i]),std::abs(channelR[i])});
                channelInputs[d]=std::max({channelInputs[d],std::abs(preL[i]),std::abs(preR[i])});
                const auto gain=fade.remaining ? fade.advance() : fade.target;
                const auto dryL=static_cast<float>(channelL[i]*gain);
                const auto dryR=static_cast<float>(channelR[i]*gain);
                if(!add(sumL[i],dryL)||!add(sumR[i],dryR)
                    ||(local.cue[d]&&(!add(cueL[i],preL[i])||!add(cueR[i],preR[i])))){quiet();return false;}
                if(effects){
                    const auto send=delay->channelSend(d);
                    sendL[i]+=static_cast<float>(dryL*send);
                    sendR[i]+=static_cast<float>(dryR*send);
                }
            }
        }
        const double cueBlend=std::cos(local.mix*1.5707963267948966),masterBlend=std::sin(local.mix*1.5707963267948966);
        for(std::size_t i=0;i<count;++i){
            if(effects)delay->addReturn(sumL[i],sumR[i],sendL[i],sendR[i]);
            // Graph order matters: phones master is BEFORE the programme
            // limiter/local speaker gain. Both limiters have separate state.
            const float cL=static_cast<float>(cueL[i]*cueBlend),cR=static_cast<float>(cueR[i]*cueBlend);
            float mixL=cL,mixR=cR;
            if(!add(mixL,static_cast<float>(sumL[i]*masterBlend))||!add(mixR,static_cast<float>(sumR[i]*masterBlend))){quiet();return false;}
            phoneL[i]=static_cast<float>(mixL*local.phones);phoneR[i]=static_cast<float>(mixR*local.phones);
        }
        if(!programmeLimiter.process(std::span(sumL).first(count),std::span(sumR).first(count),out.programme.left,out.programme.right)
            ||!phonesLimiter.process(std::span(phoneL).first(count),std::span(phoneR).first(count),out.phones.left,out.phones.right)){quiet();return false;}
        for(std::size_t i=0;i<count;++i){out.mains.left[i]=static_cast<float>(out.programme.left[i]*local.master);out.mains.right[i]=static_cast<float>(out.programme.right[i]*local.master);}
        return true;
    }
};
}
