#include "SourceOutputRouter.h"
#include "SourceFrameClock.h"
#include <barrier>
#include <cstdio>
#include <stdexcept>
#include <thread>

using namespace syzygy::experimental;
namespace {
constexpr double sampleRate = 32768;
constexpr std::size_t trackFrames = 8192;
using Lanes = std::array<std::array<float, 480>, 6>;

void require(bool ok, const char* description) {
    if(!ok) throw std::runtime_error(description);
}

std::unique_ptr<PreparedDeckPcm> track(std::uint64_t id, float left, float right, bool steps = false) {
    auto pcm = std::make_unique<PreparedDeckPcm>();
    pcm->identity = id;
    pcm->sampleRate = sampleRate;
    pcm->left.resize(trackFrames, left);
    pcm->right.resize(trackFrames, right);
    if(steps)
        for(std::size_t i = 512; i < trackFrames; ++i) pcm->left[i] = left / 2;
    return pcm;
}

// A separately running software consumer. The barriers are outside the
// callback and make changes while its carry still holds previously mixed PCM.
class Sink {
    SourcePlayback& playback;
    std::barrier<> ready{2}, returned{2};
    std::size_t count = 0;
    bool done = false;
    std::thread worker;
public:
    Lanes lanes{};
    ProgrammeCallbackAdapter::Result result{};
    explicit Sink(SourcePlayback& engine) : playback(engine), worker([this] {
        for(;;) {
            ready.arrive_and_wait();
            if(done) return;
            result = playback.process(count, {{lanes[0],lanes[1]}, {lanes[2],lanes[3]}, {lanes[4],lanes[5]}});
            returned.arrive_and_wait();
        }
    }) {}
    ~Sink() {
        done = true;
        ready.arrive_and_wait();
        worker.join();
    }
    void request(std::size_t frames) {
        count = frames;
        ready.arrive_and_wait();
        returned.arrive_and_wait();
    }
    void expect(std::size_t start, std::size_t end, std::array<float, 6> expected) const {
        for(std::size_t lane = 0; lane < lanes.size(); ++lane)
            for(std::size_t i = start; i < end; ++i)
                if(!std::isfinite(lanes[lane][i]) || std::abs(lanes[lane][i] - expected[lane]) > 1e-6f) {
                    std::fprintf(stderr, "lane %zu frame %zu: %.8f instead of %.8f\n",
                                 lane, i, lanes[lane][i], expected[lane]);
                    throw std::runtime_error("software tap samples differ");
                }
    }
};

void packedGrainSearch() {
    std::vector<float> left(18000),right(left.size());
    for(std::size_t i=0;i<left.size();++i){
        left[i]=static_cast<float>(.25*std::sin(i*.011)+.05*std::cos(i*.017)+.10);
        right[i]=static_cast<float>(.18*std::cos(i*.019)-.27);
    }
    StereoGrainSearch::Workspace workspace;
    const auto compare=[&](StereoGrainSearch::Query query){
        const auto scalar=StereoGrainSearch::find(query,true,false);
        const auto unpacked=StereoGrainSearch::find(query,true,true);
        query.workspace=&workspace;
        const auto packed=StereoGrainSearch::find(query,true,true);
        const auto exact=[&](const StereoGrainSearch::Result& result){
            require(scalar.status==result.status&&scalar.channelsUsed==result.channelsUsed&&
                    scalar.candidateCount==result.candidateCount&&scalar.shiftFrames==result.shiftFrames&&
                    scalar.startSeconds==result.startSeconds&&scalar.score==result.score,
                    "Packed grain search preserves scalar scores and candidate ordering");
        };
        exact(unpacked);
        exact(packed);
#if defined(_M_X64) && defined(_MSC_VER) && !defined(__clang__)
        const bool available=workspace.avxPairs;
        workspace.avxPairs=false;
        exact(StereoGrainSearch::find(query,true,true));
        workspace.avxPairs=available;
#endif
    };
    for(double input:{22050.,24000.,44100.,48000.,96000.,192000.})
        for(double output:{44100.,48000.,96000.,192000.})
            for(double target:{10999.,std::nextafter(11000.,0.),11000.25,
                               std::nextafter(11000.5,0.),11000.5,std::nextafter(11000.5,12000.),11000.75})
                compare({left,right,input,output,1900/input,target/input,
                         static_cast<int>(std::round(.0075*output))});
    // 96,067 Hz rounds to a 1,441-frame window. Exercise both half-rate
    // phases, including the unpaired final sample and initial sample.
    constexpr double oddWindowRate=96067., halfRate=oddWindowRate/2;
    for(double target:{11000.25,11000.75})
        compare({left,right,halfRate,oddWindowRate,1900./halfRate,target/halfRate,720});
    StereoGrainSearch::Query query{left,right,48000,48000,1900./48000,11000./48000};
    left[10900]=std::numeric_limits<float>::quiet_NaN();
    compare(query);
    std::fill(right.begin(),right.end(),.25f);
    compare(query);
    query.right={};
    compare(query);
}

void crossfaderRouting() {
    using syzygy::CrossfaderCurve;
    using syzygy::CrossfaderRoute;
    using syzygy::crossfaderGain;
    const auto a = CrossfaderRoute::a;
    const auto b = CrossfaderRoute::b;
    const auto through = CrossfaderRoute::through;
    for (auto curve : {CrossfaderCurve::sharp, CrossfaderCurve::medium, CrossfaderCurve::smooth}) {
        require(crossfaderGain(0,a,curve)==1 && crossfaderGain(1,a,curve)==0
                && crossfaderGain(0,b,curve)==0 && crossfaderGain(1,b,curve)==1, "crossfader endpoints");
        require(crossfaderGain(.82,through,curve)==1, "through ignores the crossfader");
        double previous = 1;
        for (int i=0; i<=128; ++i) {
            const auto point = static_cast<double>(i) / 128;
            const auto gain = crossfaderGain(point,a,curve);
            require(gain<=previous && gain==crossfaderGain(1-point,b,curve), "crossfader curve symmetry and order");
            previous = gain;
        }
    }
    require(std::abs(crossfaderGain(.9,a,CrossfaderCurve::sharp)-std::pow(10.,-.15))<1e-12,
            "sharp reference breakpoint");
    require(std::abs(crossfaderGain(.5,a,CrossfaderCurve::smooth)-std::pow(10.,-.175))<1e-12,
            "smooth reference midpoint");
    require(std::abs(crossfaderGain(.825,a,CrossfaderCurve::medium)-std::pow(10.,-7.25/20))<1e-12,
            "medium interpolates attenuation in dB");

    SourcePlayback engine(sampleRate,8*trackFrames*sizeof(float));
    SourcePlayback::Strip strip;
    strip.fader=1;
    SourcePlayback::Monitor monitor;
    monitor.cue[1]=true;
    require(engine.monitor(monitor) && engine.crossfader({1,0,1,0}), "crossfader settings");
    require(!engine.crossfader({1,1,1,-1}) && !engine.crossfader({1,NAN,1,1}), "invalid gain vector rejected");
    Sink sink(engine);
    for (int i=0; i<3; ++i) sink.request(128); // Finish fade on unloaded decks.
    constexpr std::array<float,4> input{.125f,.0625f,.03125f,.015625f};
    for (std::size_t d=0; d<input.size(); ++d) {
        const auto id=engine.load(d,track(d+1,input[d],-input[d]));
        require(id && engine.channel(d,strip) && engine.transport(d,id,{0,1,true}), "crossfader track setup");
    }
    sink.request(128);
    sink.expect(0,128,{.15625f,-.15625f,.15625f,-.15625f,.0625f,-.0625f});
    require(engine.crossfader({0,1,1,0}), "atomic crossfader throw");
    sink.request(128);
    const auto rampFrames=std::round(sampleRate*.008);
    require(std::abs(sink.lanes[0][0]-(.15625-.0625/rampFrames))<1e-6,
            "crossfader starts at the next render frame");
    require(sink.lanes[0][127]<sink.lanes[0][0] && sink.lanes[0][127]>.09375f,
            "crossfader smooths the throw over multiple quanta");
    require(sink.lanes[4][0]==.0625f && sink.lanes[4][127]==.0625f,
            "crossfader ramp leaves private CUE untouched");
    sink.request(128);
    sink.request(128);
    sink.expect(6,128,{.09375f,-.09375f,.09375f,-.09375f,.0625f,-.0625f});
    require(engine.crossfader(syzygy::bypassCrossfader), "bypass crossfader");
    for (int i=0; i<3; ++i) sink.request(128);
    sink.expect(6,128,{.234375f,-.234375f,.234375f,-.234375f,.0625f,-.0625f});
}

void crossfaderEffectsSend() {
    SourcePlayback engine(sampleRate,4*trackFrames*sizeof(float));
    auto pcm=track(1,0,0);
    pcm->left[0]=.25f;
    pcm->left[2048]=.125f;
    const auto id=engine.load(0,std::move(pcm));
    SourcePlayback::Strip channel;
    channel.fader=1;
    SourcePlayback::Monitor monitor;
    monitor.cue[0]=true;
    SourcePlayback::Fx fx;
    fx.mode=BeatDelay::Mode::echo;
    fx.on=true;
    fx.assignments=1;
    fx.beats=.0625;
    require(id&&engine.channel(0,channel)&&engine.effect(fx)&&engine.monitor(monitor),"crossfader FX fixture");
    Sink sink(engine);
    for(int i=0;i<128;++i)sink.request(128);
    require(engine.transport(0,id,{0,1,true}),"start crossfader FX impulse");
    for(int frame=0;frame<=3072;frame+=128){
        sink.request(128);
        require(sink.result==ProgrammeCallbackAdapter::Result::ok,"crossfader FX render");
        if(frame==0){
            require(sink.lanes[0][0]==.25f,"first impulse enters programme");
            require(engine.crossfader({0,1,1,1}),"close crossfader during Echo tail");
        }
        if(frame==1024)require(std::abs(sink.lanes[0][0]-.125f)<1e-6f,"existing Echo return survives crossfader cut");
        if(frame==2048)require(std::abs(sink.lanes[0][0]-.125f*.21f)<1e-6f&&sink.lanes[4][0]==.125f,
                               "next impulse reaches CUE but does not leak into dry programme");
        if(frame==3072)require(std::abs(sink.lanes[0][0]-.125f*.21f*.21f)<1e-6f,
                               "crossfader cut stops new post-fader Echo input");
    }
}

void colorEffects() {
    using Color=ThreeBandChannelStrip::Color;
    struct Reference {Color mode;double amount;std::array<float,4> response;};
    // Settled 48 kHz impulses from the pinned channel processor at PARAM .5.
    const std::array cases{
        Reference{Color::filter,.25,{.001644457f,.006436341f,.012449580f,.017903114f}},
        Reference{Color::filter,.75,{.958625317f,-.082478426f,-.081687801f,-.080422670f}},
        Reference{Color::sweep,.49,{.998368204f,-.003208142f,-.003077113f,-.002907053f}},
        Reference{Color::sweep,.51,{.851779282f,.021674450f,.018058799f,.014746452f}}
    };
    for(const auto& reference:cases){
        SourcePlayback engine(48000,trackFrames*4*sizeof(float));
        auto pcm=track(1,0,0);
        pcm->sampleRate=48000;
        pcm->left[0]=pcm->left[256]=.5f;
        const auto epoch=engine.load(0,std::move(pcm));
        SourcePlayback::Strip strip;
        strip.color=reference.mode;
        strip.colorAmount=reference.amount;
        strip.fader=1;
        SourcePlayback::Monitor monitor;
        monitor.master=0;
        monitor.cue[0]=true;
        SourcePlayback::Transport play;
        play.playing=true;
        require(epoch&&engine.channel(0,strip)&&engine.monitor(monitor)&&engine.transport(0,epoch,play),"Color setup");
        Sink sink(engine);
        sink.request(128);
        require(sink.result==ProgrammeCallbackAdapter::Result::ok,"Color impulse processed");
        for(std::size_t i=0;i<reference.response.size();++i)
            sink.expect(i,i+1,{reference.response[i]*.5f,0,0,0,reference.response[i]*.5f,0});
        require(engine.channel(0,SourcePlayback::Strip{}),"close fader before next impulse");
        sink.request(128);
        strip.fader=0;
        require(engine.channel(0,strip),"restore Color FX with closed fader");
        sink.request(128);
        for(std::size_t i=0;i<reference.response.size();++i)
            sink.expect(i,i+1,{0,0,0,0,reference.response[i]*.5f,0});
        strip.colorParameter=std::numeric_limits<double>::infinity();
        require(!engine.channel(0,strip),"reject invalid Color parameter");
    }
}

void crushAndNoise() {
    using Color=ThreeBandChannelStrip::Color;
    using Strip=ThreeBandChannelStrip;
    std::array<float,128> left,right{},outL,outR,cueL,cueR;
    for(std::size_t i=0;i<left.size();++i)left[i]=.0007f*static_cast<float>(i)-.03f;
    Strip strip;
    require(strip.reset(48000),"Crush reset");
    Strip::Parameters p;
    p.fader=1;
    p.color=Color::crush;
    p.colorAmount=.25;
    p.colorParameter=0;
    require(strip.process({left,right},{outL,outR},{cueL,cueR},p),"Crush strip");
    for(std::size_t i=0;i<left.size();++i){
        const auto expected=std::round(left[i-i%5]*8192)/8192;
        require(outL[i]==expected&&cueL[i]==expected&&outR[i]==0&&cueR[i]==0,"Crush holds and quantizes each side before fader");
    }
    p.colorAmount=.5;
    require(strip.process({left,right},{outL,outR},{cueL,cueR},p)&&outL==left,"Crush center restores exact dry");
    left.fill(0);
    p.fader=0;
    p.color=Color::noise;
    p.colorAmount=.75;
    p.colorParameter=.5;
    double power=0,stereoDelta=0;
    for(int block=0;block<64;++block){
        require(strip.process({left,right},{outL,outR},{cueL,cueR},p),"Noise strip");
        if(block<32)continue;
        for(std::size_t i=0;i<left.size();++i){
            require(outL[i]==0&&outR[i]==0&&std::abs(cueL[i])<.4f&&std::abs(cueR[i])<.4f,
                    "Noise remains bounded and obeys the programme fader");
            power+=cueL[i]*cueL[i];
            stereoDelta+=std::abs(cueL[i]-cueR[i]);
        }
    }
    const auto rms=std::sqrt(power/4096);
    require(rms>.045&&rms<.09&&stereoDelta>100,"Noise level and separate stereo sources");
    p.colorParameter=0;
    require(strip.process({left,right},{outL,outR},{cueL,cueR},p)&&cueL==left&&cueR==right,"Noise PARAM zero is dry");
}

void spaceAndDubEcho() {
    using Strip=ThreeBandChannelStrip;
    using Color=Strip::Color;
    struct Capture {std::vector<float> programme,cue;};
    const auto capture=[](Color mode,double amount,double parameter,bool closeAfterImpulse){
        Strip strip;
        strip.enableAmbience(48000);
        require(strip.reset(48000),"Colour ambience reset");
        Strip::Parameters p;
        p.fader=1;
        p.color=mode;
        p.colorAmount=amount;
        p.colorParameter=parameter;
        std::array<float,128> left{},right{},outL,outR,cueL,cueR;
        Capture result;
        for(int block=0;block<384;++block){
            left[0]=block==0?.5f:0.f;
            if(closeAfterImpulse&&block>0)p.fader=0;
            require(strip.process({left,right},{outL,outR},{cueL,cueR},p),"Colour ambience processed");
            for(std::size_t i=0;i<left.size();++i)
                require(outR[i]==0&&cueR[i]==0&&std::isfinite(outL[i])&&std::isfinite(cueL[i]),
                        "Colour ambience stays finite and on the selected stereo side");
            result.programme.insert(result.programme.end(),outL.begin(),outL.end());
            result.cue.insert(result.cue.end(),cueL.begin(),cueL.end());
        }
        return result;
    };
    for(bool bright:{false,true}){
        const auto result=capture(Color::dubEcho,bright?1.:0.,.5,true);
        const auto delay=bright?7200:9120;
        const auto first=bright?.35692158f:.009506472f;
        require(result.programme[0]==.5f&&result.cue[0]==.5f,"Dub keeps dry input");
        require(std::abs(result.programme[delay]-first)<1e-6f&&result.cue[delay]==0,
                "Dub matches the first reference repeat and keeps it out of CUE");
        require(std::abs(result.programme[2*delay]-(.74f/.45f)*first*first)<1e-6f,
                "Dub remains in programme after the sending fader closes");
    }
    const auto dry=capture(Color::space,.5,1,false);
    require(std::all_of(dry.programme.begin()+1,dry.programme.end(),[](float v){return v==0;}),
            "Space center bypass");
    const auto room=capture(Color::space,1,.5,true);
    require(room.programme[0]==.5f&&room.programme[428]==0&&std::abs(room.cue[428])>.02f,
            "Space onset reaches private CUE after the fader closes");
    const auto shortRoom=capture(Color::space,1,0,false);
    const auto longRoom=capture(Color::space,1,1,false);
    const auto energy=[](const Capture& r){
        double sum=0;
        for(std::size_t i=12000;i<r.programme.size();++i)sum+=r.programme[i]*r.programme[i];
        return sum;
    };
    require(energy(longRoom)>energy(shortRoom)*2&&energy(shortRoom)>0,
            "Space parameter changes late decay energy");
}

void phaseBeatEffects() {
    using Mode=BeatDelay::Mode;
    for(unsigned assignment:{1u,16u,2u}){
        SourcePlayback engine(sampleRate,trackFrames*4*sizeof(float));
        const auto epoch=engine.load(0,track(1,.125f,-.0625f));
        SourcePlayback::Strip strip;
        strip.fader=1;
        SourcePlayback::Monitor monitor;
        monitor.master=0;
        monitor.cue[0]=true;
        SourcePlayback::Transport active;
        active.playing=true;
        SourcePlayback::Fx fx;
        fx.mode=Mode::trans;
        fx.on=true;
        fx.depth=1;
        fx.beats=.0625;
        fx.assignments=assignment;
        fx.gridFrame=256;
        fx.phase=256/(sampleRate*.5);
        require(epoch&&engine.channel(0,strip)&&engine.monitor(monitor)&&engine.effect(fx)
                &&engine.transport(0,epoch,active),"Trans setup");
        Sink sink(engine);
        std::size_t frame=0;
        while(frame<5120){
            sink.request(128);
            require(sink.result==ProgrammeCallbackAdapter::Result::ok,"Trans render");
            if(frame==3968||frame==4480){
                const float expected=assignment==2||frame==4480?.125f:0.f;
                require(std::abs(sink.lanes[0][127]-expected)<.001f,"Trans follows grid through open/closed phases");
                require(sink.lanes[4][127]==.125f&&sink.lanes[5][127]==-.0625f&&sink.lanes[2][127]==0,
                        "Trans leaves private CUE and muted mains");
            }
            frame+=128;
        }
        fx.bands=0;
        require(engine.effect(fx),"Trans deselect all bands");
        sink.request(128);
        sink.expect(0,128,{.125f,-.0625f,0,0,.125f,-.0625f});
    }
    for(auto mode:{Mode::filter,Mode::tripletFilter}){
        BeatDelay fx(48000);
        BeatDelay::Settings p;
        p.mode=mode;p.on=true;p.depth=1;p.beats=.5;
        const std::uint64_t period=mode==Mode::filter?12000:8000;
        for(int phase:{0,1,2}){
            const auto frame=2*period+phase*period/4;
            require(fx.prepare(p),"Warm Filter");
            for(int i=0;i<6000;++i){float l=0,r=0;fx.addReturn(l,r,0,0);}
            require(fx.prepare(p,frame),"Filter placed on phase");
            float l=.5f,r=0;
            fx.addReturn(l,r,0,0);
            constexpr std::array expected{.0000307524f,.0019860384f,.1058650985f};
            require(std::abs(l-expected[static_cast<std::size_t>(phase)])<1e-6f&&r==0,
                    "Filter and Triplet Filter match reference impulse heads");
        }
    }
}

void repeatBeatEffects() {
    using Mode=BeatDelay::Mode;
    constexpr double rate=48000;
    constexpr std::size_t activation=4096, release=16384, recapture=18432, frames=24576;
    const auto source=[](std::size_t frame){return static_cast<float>(.13*std::sin(frame*.013)+.04);};
    for(auto mode:{Mode::helix,Mode::roll,Mode::tripletRoll}){
        BeatDelay processor(rate);
        BeatDelay::Settings p;
        p.mode=mode;
        p.beats=.125;
        p.depth=.5;
        const std::size_t period=mode==Mode::tripletRoll?2000:3000;
        std::vector<double> history(frames);
        for(std::size_t frame=0;frame<frames;++frame){
            p.on=(frame>=activation&&frame<release)||frame>=recapture;
            if(frame%128==0)processor.prepare(p,frame);
            const auto x=source(frame);
            float left=x,right=-x*.25f;
            if(frame>=activation)processor.addReturn(left,right,0,0);
            const auto origin=frame>=recapture?recapture:activation;
            const auto elapsed=frame>=origin?frame-origin:0;
            const bool captured=frame>=origin+period;
            const double previous=captured?(mode==Mode::helix?history[frame-period]:source(origin+elapsed%period)):x;
            history[frame]=std::lerp(static_cast<double>(x),previous,p.depth);
            const double gate=p.on?1-std::exp(-static_cast<double>(elapsed+1)/(rate*.005)):
                frame<release?0:std::exp(-static_cast<double>(frame-release+1)/(rate*.005));
            const double expected=std::lerp(static_cast<double>(x),previous,gate*p.depth);
            if(std::abs(left-expected)>=.00004||std::abs(right+.25*expected)>=.00004){
                std::fprintf(stderr,"Repeat mode %d frame %zu: %.8f / %.8f instead of %.8f / %.8f\n",
                             static_cast<int>(mode),frame,left,right,expected,-.25*expected);
                throw std::runtime_error("Stereo captured-repeat audio, feedback or release mismatch");
            }
        }
    }
    BeatDelay processor(rate);
    BeatDelay::Settings p;
    p.mode=Mode::roll;p.on=true;p.depth=1;p.beats=.125;
    // The capture retains material beyond the active cycle, so doubling the
    // length during playback exposes the second half of the original capture.
    for(std::size_t frame=0;frame<16384;++frame){
        if(frame==12288)p.beats=.25;
        if(frame%128==0)require(processor.prepare(p,frame),"Roll retime setup");
        float left=source(frame),right=0;
        processor.addReturn(left,right,0,0);
        if(frame>=12288)require(std::abs(left-source(frame%6000))<1e-6f,"Roll doubles the existing captured length");
    }
}

void modulationBeatEffects() {
    using Mode=BeatDelay::Mode;
    constexpr std::size_t impulse=16384;
    for(const auto mode:{Mode::flanger,Mode::phaser}){
        BeatDelay processor(48000);
        BeatDelay::Settings p;
        p.mode=mode;p.assignments=0;p.on=true;p.beats=.5;p.depth=1;
        for(std::size_t frame=0;frame<impulse+2048;++frame){
            if(frame%128==0)require(processor.prepare(p,frame),"Modulation effect setup");
            const float input=frame==impulse?.5f:0.f;
            float left=input,right=0;
            processor.addReturn(left,right,input,0);
            require(std::isfinite(left)&&right==0,"Modulation effect remains finite and stereo isolated");
            if(mode==Mode::flanger){
                if(frame==impulse)require(left==input,"Flanger preserves the original impulse");
                if(frame==impulse+183)require(std::abs(left-.0781457f)<1e-6f,"Flanger fractional tap onset");
                if(frame==impulse+184)require(std::abs(left-.4368452f)<1e-6f,"Flanger fractional tap continuation");
            }else{
                if(frame==impulse)require(std::abs(left-.6397558f)<1e-6f,"Phaser reference impulse head");
                if(frame==impulse+1)require(std::abs(left+.3545252f)<1e-6f,"Phaser reference impulse response");
            }
        }
    }
}

void plateReverb() {
    using Mode=BeatDelay::Mode;
    struct Reference { double rate; unsigned leftFrame,rightFrame; float leftPeak,rightPeak; };
    constexpr std::array cases{
        Reference{44100,393,522,-.01005079f,-.01104361f},
        Reference{48000,428,568,-.011753736f,-.00794976f},
        Reference{96000,857,1137,-.011540214f,-.00393225f}
    };
    constexpr unsigned impulse=8192;
    for(const auto& reference:cases){
        BeatDelay reverb(reference.rate);
        BeatDelay::Settings settings;
        settings.mode=Mode::reverb;
        settings.assignments=0;
        settings.depth=1;
        settings.on=true;
        double releasedEnergy=0;
        for(unsigned frame=0;frame<impulse+24000;++frame){
            if(frame==impulse+1024)settings.on=false;
            if(frame%128==0)require(reverb.prepare(settings,frame),"Keep the Reverb tail after release");
            const float cue=frame==impulse?.5f:0;
            float left=cue,right=0;
            reverb.addReturn(left,right,cue,0);
            require(std::isfinite(left)&&std::isfinite(right),"Reverb output is finite");
            if(frame==impulse)require(std::abs(left-.225f)<1e-7f&&right==0,"Reverb dry blend");
            if(frame==impulse+reference.leftFrame)
                require(std::abs(left-reference.leftPeak)<1e-7f,"Reverb left reflection");
            if(frame==impulse+reference.rightFrame)
                require(std::abs(right-reference.rightPeak)<1e-7f,"Reverb stereo return");
            if(frame>impulse+4096)releasedEnergy+=left*left+right*right;
        }
        require(releasedEnergy>1e-4,"Reverb tail continues with no input");
    }
}

void shimmerBeatEffect() {
    BeatDelay effect(48000);
    BeatDelay::Settings settings;
    settings.mode=BeatDelay::Mode::shimmer;
    settings.assignments=0;
    settings.depth=1;
    settings.on=true;
    constexpr unsigned impulse=8192;
    double tailEnergy=0;
    for(unsigned frame=0;frame<impulse+24000;++frame){
        if(frame==impulse+256)settings.on=false;
        if(frame%128==0)require(effect.prepare(settings,frame),"Keep the Shimmer tail after release");
        float left=frame==impulse?.5f:0,right=0;
        effect.addReturn(left,right,left,right);
        require(std::isfinite(left)&&right==0,"Shimmer stays finite and preserves stereo isolation");
        if(frame==impulse)require(std::abs(left-.25f)<1e-7f,"Shimmer dry blend");
        if(frame==impulse+1426)require(std::abs(left-.068475f)<1e-7f,"Shimmer first return");
        if(frame==impulse+1508)require(std::abs(left+.1027125f)<1e-7f,"Shimmer diffusion");
        if(frame==impulse+1914)require(std::abs(left-.00218803f)<5e-5f,"Shimmer octave return");
        if(frame>=impulse+5000)tailEnergy+=left*left;
    }
    require(tailEnergy>.01,"Shimmer octave feedback keeps a tail");
    settings.on=true;
    settings.time=1;
    for(unsigned frame=impulse+24000;frame<impulse+504000;++frame){
        if(frame%128==0)require(effect.prepare(settings,frame),"Shimmer long feedback");
        const auto t=frame/48000.;
        float left=.16f*static_cast<float>(std::sin(6.283185307179586*(110*t+4*t*t))),right=.04f;
        effect.addReturn(left,right,left,right);
        require(std::isfinite(left)&&std::isfinite(right)&&std::abs(left)<4&&std::abs(right)<4,
                "Shimmer sustained TIME maximum is bounded");
    }
}

void pitchBeatEffect() {
    BeatDelay effect(48000);
    BeatDelay::Settings settings;
    settings.mode=BeatDelay::Mode::pitch;
    settings.assignments=0;
    settings.depth=1;
    settings.on=true;
    settings.time=1;
    constexpr std::array<unsigned,4> taps{8704,9472,10240,11008};
    constexpr std::array<float,4> peaks{.083170573f,.208170573f,.166829427f,.041829427f};
    std::size_t tap=0;
    for(unsigned frame=0;frame<=taps.back();++frame){
        if(frame%128==0)require(effect.prepare(settings,frame),"Prepare Pitch");
        float left=frame==8192?.25f:0,right=-.5f*left;
        effect.addReturn(left,right,left,right);
        const auto expected=tap<taps.size()&&frame==taps[tap]?peaks[tap++]:0.f;
        require(std::abs(left-expected)<1e-7f&&std::abs(right+.5f*expected)<1e-7f,
                "Pitch octave-up tap timing, equal stereo blend and no dry leak");
    }

    // Select Pitch with the effect off, then engage with a full history.
    // Compare against samples from the prepared reference's transition.
    BeatDelay loaded(48000);
    settings.on=false;
    settings.time=.5;
    for(unsigned frame=0;frame<17501;++frame){
        if(frame==8192)settings.on=true;
        if(frame==16384)settings.time=1./3.;
        if(frame%128==0)require(loaded.prepare(settings,frame),"Maintain Pitch history");
        constexpr double tau=6.283185307179586;
        const auto dry=static_cast<float>(.2*std::sin(tau*440*frame/48000)+.03*std::sin(tau*121*frame/48000));
        float left=dry,right=0;
        loaded.addReturn(left,right,left,right);
        require(right==0,"Pitch does not crossfeed stereo");
        if(frame<8192||frame>=16384)require(left==dry,"Pitch is dry when off or set to zero semitones");
        if(frame==8400)require(std::abs(left-.1359142065f)<1e-7f,"Pitch uses warm history on engagement");
    }
}

void mobiusBeatEffect() {
    BeatDelay effect(48000);
    BeatDelay::Settings settings;
    settings.mode=BeatDelay::Mode::mobius;
    settings.assignments=settings.bands=0;
    settings.depth=1;
    settings.on=true;
    constexpr std::array<unsigned,6> points{0,128,23999,24000,24001,48128};
    constexpr std::array<float,6> expected{-.000930644397f,-.03044678085f,
        .04001102597f,.05129107460f,.06251200289f,-.03341900557f};
    std::size_t point=0;
    for(unsigned frame=0;frame<=points.back();++frame){
        if(frame%128==0)require(effect.prepare(settings,frame),"Prepare Mobius without a send");
        float left=0,right=0;
        effect.addReturn(left,right,0,0);
        require(std::isfinite(left)&&left==right&&std::abs(left)<.5f,"Bounded mono sweep on both outputs");
        if(frame==points[point])require(std::abs(left-expected[point++])<1e-7f,
                                        "Reference Mobius samples across two octave handoffs");
    }

    // Match an existing phase supplied relative to a different render origin.
    BeatDelay shifted(48000);
    settings.gridFrame=4096;
    require(shifted.prepare(settings,4096),"Start Mobius on supplied grid");
    float left=.25f,right=-.125f;
    shifted.addReturn(left,right,1,-1);
    require(std::abs(left-.25f-expected.front())<1e-7f&&
            std::abs(right+.125f-expected.front())<1e-7f,
            "Mobius adds its generated return without replacing dry input");
}

void vinylBrake() {
    using Mode=BeatDelay::Mode;
    BeatDelay effect(48000);
    BeatDelay::Settings settings;
    settings.mode=Mode::vinylBrake;
    settings.assignments=1;
    settings.beats=.25;
    settings.depth=.5;
    settings.on=true;
    constexpr std::array<unsigned,6> points{0,2400,4800,5998,6000,7000};
    constexpr std::array<float,6> expected{.040959999f,.045758553f,.048156999f,.000323042f,0,0};
    std::size_t point=0;
    for(unsigned frame=0;frame<=points.back();++frame){
        if(frame%128==0)require(effect.prepare(settings,frame),"Prepare Vinyl Brake");
        const float dry=static_cast<float>((16384+frame)/400000.);
        float left=dry,right=-.5f*dry;
        effect.addReturn(left,right,left,right);
        if(frame==points[point]){
            require(std::abs(left-expected[point])<1e-7f&&std::abs(right+.5f*expected[point])<1e-7f,
                    "Vinyl Brake follows the measured stereo slowdown and stop");
            ++point;
        }
    }
    settings.on=false;
    require(!effect.prepare(settings),"Release Vinyl Brake to dry programme");
    settings.on=true;
    require(effect.prepare(settings),"Re-engage Vinyl Brake");
    float left=-.25f,right=.125f;
    effect.addReturn(left,right,left,right);
    require(left==-.25f&&right==.125f,"Re-engagement captures the new signal");
    settings.bands=0;
    require(!effect.prepare(settings),"No selected bands bypass Vinyl Brake");
    settings.bands=7;
    settings.assignments=0;
    require(!effect.prepare(settings),"An unassigned Vinyl Brake bypasses programme");
}

void outputRouting() {
    for(double rate : {44100.,48000.,96000.}) for(int channels : {2,4}) {
        SourcePlayback engine(rate, trackFrames * 4 * sizeof(float));
        const auto a=engine.load(0,track(1,.25f,-.125f));
        SourcePlayback::Strip open;
        open.fader=1;
        SourcePlayback::Transport play;
        play.playing=true;
        SourcePlayback::Monitor local;
        local.master=.5;
        local.cue[0]=true;
        require(a&&engine.channel(0,open)&&engine.monitor(local)&&engine.transport(0,a,play),"router setup");
        SourceOutputRouter router(engine,channels);
        std::array<std::array<float,480>,4> lanes;
        float* outputs[]{lanes[0].data(),lanes[1].data(),lanes[2].data(),lanes[3].data()};
        for(auto& lane : lanes)lane.fill(8);
        require(!router.process(outputs,channels==2?4:2,127),"reject unexpected channel count");
        require(engine.snapshot().deliveredFrame==0,"invalid device layout consumes no audio");
        for(auto& lane : lanes)lane.fill(8);
        require(router.process(outputs,channels,129),"non-quantum device request");
        for(int i=0;i<129;++i){
            require(router.programme(0)[i]==.25f&&router.programme(1)[i]==-.125f,"programme tap");
            require(lanes[0][i]==.125f&&lanes[1][i]==-.0625f,"mains on 1-2");
            require(lanes[2][i]==(channels==4?.25f:8.f)&&lanes[3][i]==(channels==4?-.125f:8.f),"CUE only on 3-4");
        }
        for(const auto& lane : lanes)require(lane[129]==8,"callback leaves samples past request untouched");
        outputs[1]=nullptr;
        require(!router.process(outputs,channels,127),"missing device pointer");
        require(lanes[0][126]==0&&engine.snapshot().deliveredFrame==129,"missing route mutes without consuming");
        outputs[1]=lanes[0].data();
        require(!router.process(outputs,channels,127),"aliasing device pointers");
    }
}

void liveLoopControl() {
    SourcePlayback engine(sampleRate,trackFrames*4*sizeof(float));
    auto pcm=track(1,0,0);
    for(std::size_t i=0;i<trackFrames;++i){
        pcm->left[i]=static_cast<float>(i)/16384.f;
        pcm->right[i]=-pcm->left[i];
    }
    const auto epoch=engine.load(0,std::move(pcm));
    SourcePlayback::Strip open;
    open.fader=1;
    require(engine.channel(0,open)&&engine.transport(0,epoch,{640/sampleRate,1,true}),"start loop fixture");
    Sink sink(engine);
    sink.request(129);
    require(!engine.setLoop(0,epoch,true,0,(trackFrames+1)/sampleRate),"out-of-track loop rejected");
    require(engine.setLoop(0,epoch,true,256/sampleRate,512/sampleRate),"engage live loop");
    sink.request(255);
    const auto ramp=[&](std::size_t first,std::size_t count,std::size_t frame,std::size_t cycle){
        for(std::size_t i=0;i<count;++i){
            const auto sample=static_cast<float>(frame+i%cycle)/16384.f;
            require(sink.lanes[0][first+i]==sample&&sink.lanes[1][first+i]==-sample,"loop sample address");
        }
    };
    ramp(0,127,769,127); // Previously rendered carry.
    ramp(127,128,384,128);
    require(engine.setLoop(0,epoch,true,256/sampleRate,320/sampleRate),"resize live loop");
    sink.request(128);
    ramp(0,128,256,64);
    require(engine.setLoop(0,epoch,false,0,0),"exit live loop");
    sink.request(128);
    ramp(0,128,256,128);
    require(engine.generatedPositions()[0].seconds==384/sampleRate,"exit keeps wrapped phase");
    require(engine.unload(0)&&!engine.setLoop(0,epoch,false,0,0)&&!engine.setMasterTempo(0,epoch,true),
            "unload rejects old loop and tempo");
    sink.request(128);
    sink.expect(0,128,{});
}

void liveMasterTempo() {
    constexpr double normal=440., spedUp=528., pi=3.14159265358979323846;
    SourcePlayback engine(sampleRate,4*sampleRate*sizeof(float));
    auto pcm=std::make_unique<PreparedDeckPcm>();
    pcm->identity=1;pcm->sampleRate=sampleRate;
    pcm->left.resize(static_cast<std::size_t>(2*sampleRate));
    for(std::size_t i=0;i<pcm->left.size();++i)pcm->left[i]=.2f*static_cast<float>(std::sin(2*pi*normal*i/sampleRate));
    const auto epoch=engine.load(0,std::move(pcm));
    SourcePlayback::Strip open;
    open.fader=1;
    require(engine.channel(0,open)&&engine.transport(0,epoch,{.1,1.2,true}),"start tempo fixture");
    Sink sink(engine);
    const auto spectrum=[&](double a,double b){
        double xa=0,ya=0,xb=0,yb=0;
        for(int q=0;q<64;++q){
            sink.request(128);
            require(sink.result==ProgrammeCallbackAdapter::Result::ok,"tempo render");
            if(q<8)continue; // Skip switch splice and initial stretch settling.
            for(int i=0;i<128;++i){
                const auto sample=sink.lanes[0][i];
                const auto t=(q*128+i)/sampleRate;
                xa+=sample*std::cos(2*pi*a*t);ya+=sample*std::sin(2*pi*a*t);
                xb+=sample*std::cos(2*pi*b*t);yb+=sample*std::sin(2*pi*b*t);
            }
        }
        return std::pair{xa*xa+ya*ya,xb*xb+yb*yb};
    };
    const auto direct=spectrum(spedUp,normal);
    require(direct.first>direct.second*10,"normal speed shifts pitch");
    const auto before=engine.generatedPositions()[0].seconds;
    require(engine.setMasterTempo(0,epoch,true),"enable Master Tempo while playing");
    const auto stretch=spectrum(normal,spedUp);
    const auto position=engine.generatedPositions()[0];
    require(position.playing&&position.classic&&std::abs(position.seconds-before-.3)<1e-10,"tempo preserves live transport");
    require(stretch.first>stretch.second*10,"live Master Tempo preserves pitch");
    require(engine.setMasterTempo(0,epoch,false),"disable Master Tempo while playing");
    const auto restored=spectrum(spedUp,normal);
    require(!engine.generatedPositions()[0].classic&&restored.first>restored.second*10,"live toggle restores direct pitch");
}

void liveJogControl() {
    constexpr auto frames=static_cast<std::size_t>(sampleRate*3);
    SourcePlayback engine(sampleRate,frames*3*sizeof(float));
    auto pcm=std::make_unique<PreparedDeckPcm>();
    pcm->identity=1;pcm->sampleRate=sampleRate;pcm->left.resize(frames);pcm->right.resize(frames);
    for(std::size_t i=0;i<frames;++i){
        pcm->left[i]=static_cast<float>(i)/static_cast<float>(frames);
        pcm->right[i]=-pcm->left[i]/2;
    }
    const auto epoch=engine.load(0,std::move(pcm));
    SourcePlayback::Strip open;
    open.fader=1;
    require(engine.channel(0,open)&&engine.transport(0,epoch,{.7,1,true}),"start jog fixture");
    Sink sink(engine);
    sink.request(128);
    for(auto direction:{1,-1}){
        const auto before=engine.generatedPositions()[0].seconds;
        require(engine.jog(0,epoch,true,false,3.*direction,false),"start nudge");
        for(int i=0;i<12;++i)sink.request(128);
        const auto bend=engine.generatedPositions()[0];
        require(bend.jogging&&bend.playing&&direction*(bend.seconds-before-12*128/sampleRate)>.003,
                "nudge moves playhead in expected direction");
        require(engine.jog(0,epoch,false,false,0,false),"release nudge");
        for(int i=0;i<128&&engine.generatedPositions()[0].jogging;++i)sink.request(128);
        const auto settled=engine.generatedPositions()[0];
        require(!settled.jogging&&settled.jogLanding.has_value(),"nudge reports a render landing");
        const auto landing=*settled.jogLanding;
        require(landing.frame<engine.snapshot().renderedFrame &&
                std::abs(settled.seconds-landing.position-(engine.snapshot().renderedFrame-landing.frame)/sampleRate)<1e-9,
                "nudge anchor is the landing frame, not the end of the quantum");
        sink.request(384);
        const auto retained=engine.generatedPositions()[0].jogLanding;
        require(retained && retained->frame==landing.frame && retained->position==landing.position,
                "landing survives later render quanta");
    }

    require(engine.transport(0,epoch,{1,1,false}),"pause vinyl");
    sink.request(128);
    sink.expect(0,128,{});
    require(engine.jog(0,epoch,true,true,-2,false),"reverse paused scratch");
    for(int i=0;i<8;++i)sink.request(128);
    const auto scratch=engine.generatedPositions()[0];
    require(!scratch.playing&&scratch.jogging&&!scratch.jogLanding&&scratch.seconds<.955,"reverse scratch moves held playhead");
    require(sink.lanes[0][0]>sink.lanes[0][127]&&sink.lanes[0][127]>.2f
            &&std::abs(sink.lanes[1][127]+sink.lanes[0][127]/2)<1e-6,"reverse scratch generates stereo PCM");
    require(engine.jog(0,epoch,false,false,0,true),"stop vinyl scratch");
    sink.request(128);
    const auto paused=engine.generatedPositions()[0];
    require(!paused.jogging && paused.jogLanding && paused.jogLanding->position==paused.seconds,
            "stationary vinyl landing is reported without starting transport");
    sink.expect(0,128,{});

    require(engine.setCdjMode(0,epoch,true)&&engine.transport(0,epoch,{1.25,1,false}),"paused CDJ mode");
    sink.request(128);
    require(sink.lanes[0][0]>.3f,"CDJ pause repeats cue samples");
    require(engine.transport(0,epoch,{.75,1,false}),"edit paused CDJ cue");
    sink.request(128);
    require(sink.lanes[0][0]>.15f&&sink.lanes[0][0]<.25f,"CDJ cue edit restarts repeat window");
    require(engine.unload(0)&&!engine.jog(0,epoch,true,true,1,false),"ejected jog rejected");
    sink.request(128);
    sink.expect(0,128,{});
}

void beatEffects() {
    using Mode=BeatDelay::Mode;
    constexpr std::size_t distance=1024, observed=2688;
    for(auto mode:{Mode::delay,Mode::echo,Mode::pingPong,Mode::spiral})for(unsigned assignment:{1u,16u,2u}){
        SourcePlayback engine(sampleRate,trackFrames*6*sizeof(float));
        auto first=track(1,0,0),second=track(2,0,0);
        first->left[0]=.25f;first->right[0]=-.125f;
        second->left[0]=.125f;second->right[0]=.0625f;
        const auto a=engine.load(0,std::move(first)),b=engine.load(1,std::move(second));
        SourcePlayback::Strip open;
        open.fader=1;
        SourcePlayback::Monitor local;
        local.master=0;local.cue[0]=true;
        SourcePlayback::Fx fx;
        fx.mode=mode;fx.on=true;fx.assignments=assignment;fx.beats=.0625;
        require(a&&b&&engine.channel(0,open)&&engine.channel(1,open)&&engine.monitor(local)&&engine.effect(fx),"FX fixture");
        Sink sink(engine);
        for(int i=0;i<128;++i)sink.request(128); // Settle wet gate and route weights.
        SourcePlayback::Transport play;
        play.playing=true;
        require(engine.transport(0,a,play)&&engine.transport(1,b,play),"start two stereo impulses");
        std::array<float,observed> left{},right{};
        for(std::size_t start=0;start<observed;start+=128){
            sink.request(128);
            require(sink.result==ProgrammeCallbackAdapter::Result::ok,"effect render");
            std::copy_n(sink.lanes[0].begin(),128,left.begin()+start);
            std::copy_n(sink.lanes[1].begin(),128,right.begin()+start);
            for(std::size_t i=0;i<128;++i){
                require(sink.lanes[2][i]==0&&sink.lanes[3][i]==0,"local master mute remains private");
                require(sink.lanes[4][i]==(start+i==0?.25f:0.f)&&sink.lanes[5][i]==(start+i==0?-.125f:0.f),"private cue stays dry");
            }
        }
        const auto close=[](float a,float b){return std::abs(a-b)<1e-6f;};
        const auto sentL=assignment==1?.25f:assignment==2?.125f:.375f;
        const auto sentR=assignment==1?-.125f:assignment==2?.0625f:-.0625f;
        require(left[0]==.375f&&right[0]==-.0625f,"dry programme unchanged");
        require(left[distance-1]==0&&right[distance-1]==0,"no early wet sample");
        if(mode==Mode::pingPong){
            const auto mono=(sentL+sentR)*.5f;
            require(close(left[distance],mono*.5f)&&right[distance]==0,"Ping Pong first repeat is left");
            require(left[1536]==0&&close(right[1536],mono*.55f*.5f),"Ping Pong second repeat is right");
            require(close(left[2560],mono*.55f*.55f*.5f)&&right[2560]==0,"Ping Pong feedback returns left");
        }else{
            require(close(left[distance],sentL*.5f)&&close(right[distance],sentR*.5f),"wet sample at beat offset");
            const auto feedback=mode==Mode::echo?.35f*.6f:mode==Mode::spiral?.97f*(.7f+.28f*.5f):0.f;
            require(close(left[distance*2],sentL*.5f*feedback)&&close(right[distance*2],sentR*.5f*feedback),
                    "second repeat uses the selected feedback model");
        }
    }

    BeatDelay effect(sampleRate);
    BeatDelay::Settings settings;
    settings.mode=Mode::echo;settings.on=true;settings.beats=.0625;
    require(effect.prepare(settings),"start echo history");
    for(int i=0;i<128;++i){float l=.25f,r=-.125f;effect.addReturn(l,r,0,0);}
    settings.mode=Mode::spiral;
    require(effect.prepare(settings),"switch to Spiral");
    for(int i=0;i<2048;++i){
        float l=0,r=0;effect.addReturn(l,r,0,0);
        require(l==0&&r==0,"effect switch discards old history");
    }
}

void sourceDeadlines() {
    const SourceFrameClock clock{1000000000,1024,48000};
    require(clock.at(1100000000,1050000000)==5824,"clock maps deadline to frames");
    require(clock.at(1100000001,1050000000)==5825,"clock rounds up, never early");
    require(!clock.at(1100000000,1300000000),"stale callback anchor rejected");
    SourcePlayback engine(sampleRate,trackFrames*6*sizeof(float));
    auto pcm=track(1,0,0);
    for(std::size_t i=0;i<trackFrames;++i){
        pcm->left[i]=static_cast<float>(i)/16384.f;
        pcm->right[i]=-pcm->left[i];
    }
    auto id=engine.load(0,std::move(pcm));
    SourcePlayback::Strip open;
    open.fader=1;
    require(engine.channel(0,open)&&engine.transport(0,id,{0,1,true},{300,false}),"schedule playback");
    Sink sink(engine);
    sink.request(384);
    sink.expect(0,384,{});
    sink.request(128);
    require(sink.lanes[0][0]==84.f/16384&&sink.lanes[1][127]==-211.f/16384,
            "late start compensates to source frame 84 at quantum 384");

    require(engine.setLoop(0,id,true,128/sampleRate,256/sampleRate,{640,false}),"schedule loop");
    sink.request(128);
    require(sink.lanes[0][127]==339.f/16384,"future loop leaves earlier material untouched");
    sink.request(128);
    require(sink.lanes[0][0]==212.f/16384&&sink.lanes[0][44]==128.f/16384,
            "loop begins on its scheduled quantum");

    require(engine.transport(0,id,{0,1,false},{1024,false}),"future pause");
    sink.request(128); // Admit deadline into the pending array.
    require(engine.transport(0,id,{2048/sampleRate,1,true}),"new placement supersedes future pause");
    for(int i=0;i<3;++i)sink.request(128);
    require(engine.generatedPositions()[0].playing,"canceled pause never fires");

    const auto old=id;
    require(engine.transport(0,id,{0,1,true},{1792,false}),"queue old-source placement");
    sink.request(128);
    id=engine.load(0,track(2,.25f,.125f));
    require(id&&id!=old,"replacement scope");
    for(int i=0;i<4;++i)sink.request(128);
    sink.expect(0,128,{});
    require(!engine.generatedPositions()[0].playing,"old deadline cannot start replacement");
}

void exercise() {
    constexpr std::size_t trackBytes = trackFrames * 2 * sizeof(float);
    SourcePlayback engine(sampleRate, trackBytes * 6);
    require(!engine.finishStop(), "finish before stop");
    SourcePlayback::Strip open, closed;
    open.fader = 1;
    SourcePlayback::Transport play;
    play.playing = true;
    SourcePlayback::Monitor monitor;
    monitor.cue[0] = true;
    const auto a = engine.load(0, track(1, .25f, -.125f));
    const auto b = engine.load(1, track(2, .125f, .0625f));
    const auto c = engine.load(2, track(3, .03125f, .03125f));
    const auto d = engine.load(3, track(4, .015625f, .015625f));
    require(a && b && c && d, "four source leases");
    require(engine.channel(0, open) && engine.channel(1, open) && engine.channel(2, open)
            && engine.channel(3, open) && engine.monitor(monitor), "initial mixer");
    require(engine.transport(0, a, play) && engine.transport(1, b, play)
            && engine.transport(2, c, play) && engine.transport(3, d, play), "initial play");
    {
        Sink sink(engine);
        sink.request(129);
        require(sink.result == ProgrammeCallbackAdapter::Result::ok, "initial callback");
        sink.expect(0, 129, {.421875f,-.015625f,.421875f,-.015625f,.25f,-.125f});
        const auto first = engine.snapshot();
        require(first.healthy() && first.deliveredFrame == 129 && first.renderedFrame == 256
                && first.bufferedFrames == 127, "initial carry accounting");

        // Queue an old-track pause before replacement. The new transport must
        // survive the obsolete command and the already generated 127 frames.
        require(engine.transport(0, a, {}), "queued old pause");
        const auto next = engine.load(0, track(5, -.25f, .125f, true));
        require(next && next != a && !engine.transport(0, a, play), "stale peer epoch rejected");
        require(engine.transport(0, next, play), "replacement starts");
        sink.request(255);
        require(sink.result == ProgrammeCallbackAdapter::Result::ok, "replacement callback");
        sink.expect(0, 127, {.421875f,-.015625f,.421875f,-.015625f,.25f,-.125f});
        sink.expect(127, 255, {-.078125f,.234375f,-.078125f,.234375f,-.25f,.125f});
        engine.collect();
        require(engine.residentBytes() == trackBytes * 4, "retire old source on control");

        play.position = (trackFrames + 1) / sampleRate;
        require(!engine.transport(0, next, play), "seek outside source rejected");
        play.position = 1024 / sampleRate;
        require(engine.transport(0, next, play), "live seek");
        monitor.master = 0;
        require(engine.monitor(monitor), "private master mute");
        sink.request(128);
        sink.expect(0, 128, {.046875f,.234375f,0,0,-.125f,.125f});

        require(engine.channel(0, closed), "close active fader");
        sink.request(256);
        sink.expect(128, 256, {.171875f,.109375f,0,0,-.125f,.125f});
        require(engine.unload(0) && !engine.transport(0, next, play), "unload and invalidate seek");
        sink.request(128);
        sink.expect(0, 128, {.171875f,.109375f,0,0,0,0});
        engine.collect();
        require(engine.residentBytes() == trackBytes * 3, "unloaded source released");

        for(std::size_t i = 0; i < 128; ++i) require(engine.channel(0, closed), "bounded handoff fill");
        require(!engine.channel(0, open), "full queue returns backpressure");
        sink.request(128);
        require(sink.result == ProgrammeCallbackAdapter::Result::ok && engine.channel(0, open), "retry after drain");

        // Seek near EOF on a different deck. At 2x the 128 remaining
        // source samples occupy exactly 64 output frames.
        auto fast = play;
        fast.position = (trackFrames - 128) / sampleRate;
        fast.rate = 2;
        require(engine.transport(1, b, fast), "transport speed");
        sink.request(128);
        sink.expect(0, 64, {.171875f,.109375f,0,0,0,0});
        sink.expect(64, 128, {.046875f,.046875f,0,0,0,0});

        engine.requestStop();
        sink.request(37);
        require(sink.result == ProgrammeCallbackAdapter::Result::faulted, "callback after stop");
        sink.expect(0, 37, {});
        require(!engine.channel(0, open), "no new control after stop");
    }
    require(engine.finishStop() && engine.residentBytes() == 0, "quiescent teardown releases assets");
}
}

int main() {
    try {
        exercise();
        outputRouting();
        crossfaderRouting();
        crossfaderEffectsSend();
        liveLoopControl();
        liveMasterTempo();
        liveJogControl();
        packedGrainSearch();
        beatEffects();
        colorEffects();
        crushAndNoise();
        spaceAndDubEcho();
        phaseBeatEffects();
        repeatBeatEffects();
        modulationBeatEffects();
        vinylBrake();
        plateReverb();
        shimmerBeatEffect();
        pitchBeatEffect();
        mobiusBeatEffect();
        sourceDeadlines();
        std::puts("PASS: continuous four-deck software playback, replacement, seek, cue separation, unload, backpressure and stop; stereo and four-channel routing at 44.1/48/96 kHz; live loop and Master Tempo; nudge, reverse scratch, and CDJ cue; Delay, Echo, Ping Pong, Spiral and dry cue; all six Sound Color modes and their programme/CUE routing; grid-locked Trans and Filters; Roll, Triplet Roll and Helix capture/release; Flanger and Phaser impulse responses; Vinyl Brake slowdown and routing; Reverb stereo reflection and release; Shimmer octave feedback and bounded tail; Pitch taps and switching; Mobius sweep and octave handoff; timed transport, loop, cancellation and replacement");
        return 0;
    } catch(const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
