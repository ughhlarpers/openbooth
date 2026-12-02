#include "SourceOutputRouter.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <vector>

using namespace syzygy::experimental;
namespace {
using Clock=std::chrono::steady_clock;
constexpr std::size_t deckCount=DeckRenderHost::deckCount;
constexpr double trackSeconds=9;
enum class Motion { unity, keyLock, bend };
struct Workload {
    const char* name;
    Motion motion;
    BeatDelay::Mode effect;
    bool color;
};
constexpr std::array workloads{
    Workload{"unity",Motion::unity,BeatDelay::Mode::bypass,false},
    Workload{"key-lock",Motion::keyLock,BeatDelay::Mode::bypass,false},
    Workload{"key-lock-fx",Motion::keyLock,BeatDelay::Mode::shimmer,true},
    Workload{"bend-fx",Motion::bend,BeatDelay::Mode::mobius,true}
};

void require(bool condition,const char* text){
    if(!condition)throw std::runtime_error(text);
}

std::unique_ptr<PreparedDeckPcm> makeDeck(std::size_t deck,double rate){
    auto pcm=std::make_unique<PreparedDeckPcm>();
    pcm->identity=deck+1;
    pcm->sampleRate=rate;
    const auto count=static_cast<std::size_t>(rate*trackSeconds);
    pcm->left.resize(count);
    pcm->right.resize(count);
    for(std::size_t i=0;i<count;++i){
        const double t=static_cast<double>(i)/rate;
        const auto beat=t-std::floor(t*2)*.5;
        const auto transient=.12*std::exp(-beat*34)*std::sin(2*std::numbers::pi*91*t);
        const auto drift=.004*std::sin(2*std::numbers::pi*1.3*t);
        pcm->left[i]=static_cast<float>(.07*std::sin(2*std::numbers::pi*(195+57*deck)*t)+transient+drift+.011);
        pcm->right[i]=static_cast<float>(.05*std::cos(2*std::numbers::pi*(289+44*deck)*t)-.6*transient+drift-.008);
    }
    return pcm;
}

void measure(const Workload& workload,double rate,bool mixedRate,int bufferFrames){
    const auto bytes=static_cast<std::size_t>(rate*trackSeconds)*2*sizeof(float)*deckCount;
    SourcePlayback source(rate,bytes);
    SourceOutputRouter router(source,4);
    std::array<std::uint64_t,deckCount> epochs{};
    constexpr std::array speeds{.87,.95,1.08,1.17};
    constexpr std::array colors{ThreeBandChannelStrip::Color::space,ThreeBandChannelStrip::Color::dubEcho,
                               ThreeBandChannelStrip::Color::filter,ThreeBandChannelStrip::Color::sweep};
    SourcePlayback::Monitor monitor;
    monitor.master=.65;
    monitor.phones=.7;
    monitor.mix=.25;
    monitor.cue={true,false,false,true};
    require(source.monitor(monitor),"Monitor setup rejected");
    for(std::size_t i=0;i<deckCount;++i){
        const auto trackRate=mixedRate&&i%2==1?rate/2:rate;
        epochs[i]=source.load(i,makeDeck(i,trackRate));
        require(epochs[i]!=0,"Deck setup rejected");
        SourcePlayback::Strip strip;
        strip.trim=.6;
        strip.low=.35+.1*i;
        strip.mid=.65-.1*i;
        strip.high=.35+.1*i;
        strip.fader=.7;
        strip.color=workload.color?colors[i]:ThreeBandChannelStrip::Color::off;
        strip.colorAmount=.7;
        strip.colorOn=workload.color;
        require(source.channel(i,strip),"Channel setup rejected");
        require(source.setMasterTempo(i,epochs[i],workload.motion!=Motion::unity),"Master Tempo setup rejected");
        require(source.transport(i,epochs[i],{1.,workload.motion==Motion::keyLock?speeds[i]:1.,true}),"Transport setup rejected");
    }

    SourcePlayback::Fx fx;
    fx.mode=workload.effect;
    fx.on=workload.effect!=BeatDelay::Mode::bypass;
    fx.depth=.5;
    require(source.effect(fx),"Effect setup rejected");

    std::array<std::vector<float>,4> device;
    std::array<float*,4> lanes{};
    for(std::size_t i=0;i<device.size();++i){
        device[i].resize(static_cast<std::size_t>(bufferFrames));
        lanes[i]=device[i].data();
    }
    const auto callbacks=static_cast<std::size_t>(3*rate/bufferFrames);
    const auto warmup=static_cast<std::size_t>(.25*rate/bufferFrames);
    std::vector<double> durations;
    durations.reserve(callbacks);
    std::array<double,3> energies{};
    std::uint64_t checksum=14695981039346656037ull;
    for(std::size_t i=0;i<callbacks+warmup;++i){
        // The source engine consumes the normal jog commands. All four jog
        // streams deliberately share the same callback boundary.
        if(workload.motion==Motion::bend&&i%8==0)
            for(std::size_t d=0;d<deckCount;++d)
                require(source.jog(d,epochs[d],true,false,d%2==0?.17:-.17,false),"Jog setup rejected");
        const auto before=Clock::now();
        const auto ok=router.process(lanes.data(),4,bufferFrames);
        const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-before).count();
        require(ok,"Source callback failed");
        if(i<warmup)continue;
        durations.push_back(elapsed);
        const std::array<const float*,6> samples{router.programme(0),router.programme(1),lanes[0],lanes[1],lanes[2],lanes[3]};
        for(std::size_t lane=0;lane<samples.size();++lane)
            for(int frame=0;frame<bufferFrames;++frame){
                const auto sample=samples[lane][frame];
                require(std::isfinite(sample),"Non-finite callback sample");
                energies[lane/2]+=static_cast<double>(sample)*sample;
                checksum^=std::bit_cast<std::uint32_t>(sample);
                checksum*=1099511628211ull;
            }
    }
    require(std::all_of(energies.begin(),energies.end(),[](double v){return v>0;}),"Missing audio in one of the three buses");

    const auto budget=1000*bufferFrames/rate;
    const auto overruns=std::count_if(durations.begin(),durations.end(),[budget](double duration){return duration>budget;});
    std::sort(durations.begin(),durations.end());
    const auto percentile=[&](double p){return durations[static_cast<std::size_t>(p*(durations.size()-1))];};
    std::printf("%s,%.0f,%s,%d,%zu,%.9f,%.9f,%.9f,%.9f,%zu,%016llx\n",workload.name,rate,mixedRate?"mixed":"same",
        bufferFrames,callbacks,budget,percentile(.5),percentile(.99),durations.back(),
        static_cast<std::size_t>(overruns),static_cast<unsigned long long>(checksum));
}
}

int main(int argc,char* argv[]){
    try{
        const std::string_view selection=argc==2?argv[1]:"all";
        if(argc>2||(selection!="all"&&std::none_of(workloads.begin(),workloads.end(),[&](const auto& w){return selection==w.name;})))
            throw std::runtime_error("Usage: SyzygySourcePlaybackBenchmark [all|unity|key-lock|key-lock-fx|bend-fx]");
        std::puts("workload,rate,sourceRates,frames,callbacks,nominalMs,p50Ms,p99Ms,maxMs,overBudget,pcmHash");
        for(const auto& workload:workloads)
            if(selection=="all"||selection==workload.name)
                for(double rate:{44100.,48000.,96000.,192000.})
                    for(bool mixedRate:{false,true})
                        for(int frames:{128,480})measure(workload,rate,mixedRate,frames);
        return 0;
    }catch(const std::exception& e){
        std::fprintf(stderr,"%s\n",e.what());return 1;
    }
}
