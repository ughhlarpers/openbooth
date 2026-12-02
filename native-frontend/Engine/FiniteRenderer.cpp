#include "FiniteRenderer.h"
#include "ProgrammeRenderStage.h"
#include "../Source/EngineFileHost.h"
#include <filesystem>
#include <map>

namespace {
using namespace syzygy;
using namespace syzygy::experimental;
using namespace juce;

constexpr std::size_t maxPcmBytes=512ull*1024*1024;
constexpr std::size_t maxBlock=8192;
enum class Action { allocate, gain, strip, tempo, transport, loop, key };
struct Event {
    Action action{};
    std::size_t frame=0, deck=0;
    std::uint64_t asset=0;
    double a=0,b=0;
    bool enabled=false,studio=false;
    ThreeBandChannelStrip::Parameters strip;
};
struct Source {
    File file;
    std::size_t frames=0;
    double rate=0;
    int channels=0;
};
struct Deck {
    std::uint64_t epoch=0;
    double positionOffset=0,speed=1,keyRatio=1,gain=1;
    double sourceRate=0,lastSourceFrame=0;
    bool playing=false,masterTempo=false,studio=false,steady=false;
    LoopSampleWindow loop;
};

double number(const var& value,double minimum,double maximum) {
    if(!(value.isInt()||value.isInt64()||value.isDouble()))throw std::runtime_error("Expected a number");
    const double n=value;
    if(!std::isfinite(n)||n<minimum||n>maximum)throw std::runtime_error("Number outside finite render limits");
    return n;
}
std::size_t integer(const var& value,std::size_t lo,std::size_t hi) {
    const double n=number(value,static_cast<double>(lo),static_cast<double>(hi));
    if(n!=std::floor(n))throw std::runtime_error("Expected a whole number");
    return static_cast<std::size_t>(n);
}
bool flag(const var& value) {
    if(!value.isBool())throw std::runtime_error("Expected a Boolean");
    return static_cast<bool>(value);
}

struct RenderJob {
    double rate=0;
    std::size_t frames=0,block=0,bytes=0;
    bool programme=false;
    std::map<std::uint64_t,Source> sources;
    std::vector<Event> events;

    explicit RenderJob(const var& json) {
        rate=number(json["rate"],8000,192000);
        frames=integer(json["frames"],1,100000000);
        block=integer(json["block"],1,maxBlock);
        integer(json["channels"],2,2);
        if(!json["mix"].isVoid()){
            if(json["mix"].toString()!="programme"||block!=ProgrammeRenderStage::quantum)
                throw std::runtime_error("Programme rendering requires 128-frame blocks");
            programme=true;
        }
        const auto* records=json["records"].getArray();
        const auto* commands=json["events"].getArray();
        if(!records||records->isEmpty()||records->size()>static_cast<int>(DeckRenderHost::assetCapacity)
           ||!commands||commands->size()>32768)throw std::runtime_error("Invalid finite source or event list");
        for(const auto& row:*records){
            const auto id=integer(row["id"],1,2147483647);
            if(!row["pcm"].isString()||!File::isAbsolutePath(row["pcm"].toString()))
                throw std::runtime_error("Expected an absolute planar PCM path");
            Source source{File(row["pcm"].toString()),integer(row["frames"],4,maxPcmBytes/4),
                number(row["rate"],8000,192000),static_cast<int>(integer(row["channels"],1,2))};
            const auto size=source.frames*static_cast<std::size_t>(source.channels)*sizeof(float);
            if(size>maxPcmBytes-bytes || source.file.getSize()!=static_cast<int64>(size))
                throw std::runtime_error("PCM size does not match record");
            bytes+=size;
            if(!sources.emplace(id,std::move(source)).second)throw std::runtime_error("Duplicate PCM record");
        }
        std::array<std::uint64_t,DeckRenderHost::deckCount> assigned{};
        std::array<Deck,DeckRenderHost::deckCount> validation;
        for(const auto& row:*commands){
            const auto cmd=row["cmd"];
            Event event;
            event.frame=integer(row["frame"],0,frames-1);
            event.deck=integer(cmd["deck"],0,DeckRenderHost::deckCount-1);
            if(programme&&event.frame%block!=0)
                throw std::runtime_error("Programme controls must fall on a block boundary");
            if(!events.empty()&&event.frame<events.back().frame)throw std::runtime_error("Events must be sorted by frame");
            const auto kind=cmd["t"].toString();
            auto& state=validation[event.deck];
            if(kind=="alloc"){
                event.action=Action::allocate;
                event.asset=integer(cmd["id"],1,2147483647);
                const auto item=sources.find(event.asset);
                if(item==sources.end()||integer(cmd["frames"],4,maxPcmBytes/4)!=item->second.frames
                   ||number(cmd["rate"],8000,192000)!=item->second.rate)throw std::runtime_error("Allocation does not match its PCM record");
                assigned[event.deck]=event.asset;
                state={};
            }else{
                if(!assigned[event.deck])throw std::runtime_error("A deck must be allocated before control events");
                auto& source=sources.at(assigned[event.deck]);
                const double duration=static_cast<double>(source.frames)/source.rate;
                if(kind=="strip"&&programme){
                    event.action=Action::strip;
                    event.strip={number(cmd["trim"],0,1),number(cmd["low"],0,1),number(cmd["mid"],0,1),
                                 number(cmd["high"],0,1),number(cmd["fader"],0,1),number(cmd["curve"],0,1)};
                }else if(kind=="gain"&&!programme){
                    event.action=Action::gain;
                    event.a=number(cmd["value"],0,1);
                }else if(kind=="mt"){
                    event.action=Action::tempo;
                    state.masterTempo=event.enabled=flag(cmd["on"]);
                    state.studio=event.studio=flag(cmd["studio"]);
                }else if(kind=="transport"){
                    event.action=Action::transport;
                    event.a=number(cmd["pos"],0,duration);
                    state.speed=event.b=number(cmd["rate"],-2,2);
                    if(event.b==0)throw std::runtime_error("Zero rate is outside the resolved transport contract");
                    state.playing=event.enabled=flag(cmd["playing"]);
                    const double at=number(cmd["at_ns"],0,1e15);
                    const double expected=static_cast<double>(event.frame)*1e9/rate;
                    if(std::abs(at-expected)>1.)throw std::runtime_error("Use a resolved frame and matching native time");
                }else if(kind=="loop"){
                    event.action=Action::loop;
                    event.enabled=flag(cmd["active"]);
                    if(event.enabled){
                        event.a=number(cmd["startSec"],0,duration);
                        event.b=number(cmd["endSec"],0,duration);
                        if(event.b<=event.a)throw std::runtime_error("Loop end must follow its start");
                    }
                }else if(kind=="key"){
                    event.action=Action::key;
                    state.keyRatio=event.a=std::exp2(number(cmd["semis"],-24,24)/12.);
                }else throw std::runtime_error("Unsupported finite render command");
                if(state.playing&&!state.masterTempo&&state.keyRatio!=1)
                    throw std::runtime_error("Key shift requires classic Master Tempo");
                if(state.playing&&state.masterTempo&&state.studio
                   &&(std::abs(state.speed-1)>.0025||state.keyRatio!=1))
                    throw std::runtime_error("Studio stretch is not available in the source renderer");
            }
            events.push_back(event);
        }
    }
};

std::filesystem::path nativePath(const File& file) {
   #if JUCE_WINDOWS
    return std::filesystem::path(file.getFullPathName().toWideCharPointer());
   #else
    return std::filesystem::path(file.getFullPathName().toStdString());
   #endif
}

void render(const RenderJob& job,const File& destination) {
    if(destination.exists())throw std::runtime_error("Output exists; choose a new path");
    auto host=std::make_unique<DeckRenderHost>(job.bytes,job.rate);
    std::map<std::uint64_t,DeckRenderHost::Asset> assets;
    for(const auto& [id,source]:job.sources){
        auto pcm=std::make_unique<PreparedDeckPcm>();
        pcm->sampleRate=source.rate;pcm->identity=id;pcm->left.resize(source.frames);
        if(source.channels==2)pcm->right.resize(source.frames);
        FileInputStream input(source.file);
        for(auto* channel:{&pcm->left,&pcm->right}){
            const int bytes=static_cast<int>(channel->size()*sizeof(float));
            if(bytes&&input.read(channel->data(),bytes)!=bytes)throw std::runtime_error("PCM read was incomplete");
        }
        const auto asset=host->prepare(std::move(pcm));
        if(!asset)throw std::runtime_error("PCM lease rejected");
        assets.emplace(id,*asset);
    }

    // Publish only a complete render and never replace an existing destination.
    TemporaryFile temporary(destination);
    auto output=std::make_unique<FileOutputStream>(temporary.getFile());
    if(!output->openedOk())throw std::runtime_error("Cannot create finite PCM output");
    std::array<Deck,DeckRenderHost::deckCount> decks;
    std::optional<ProgrammeRenderStage> stage;
    if(job.programme)stage.emplace(*host);
    ProgrammeRenderStage::SharedMix mix;
    std::array<std::array<float,ProgrammeRenderStage::quantum>,6> buses;
    const ProgrammeRenderStage::Buses busOutput{{buses[0],buses[1]},{buses[2],buses[3]},{buses[4],buses[5]}};
    std::array<std::vector<DeckSampleRenderer::Input>,DeckRenderHost::deckCount> plans;
    std::array<std::vector<float>,DeckRenderHost::deckCount*2> planes;
    std::vector<float> interleaved(job.block*2);
    std::array<DeckRenderHost::Output,DeckRenderHost::deckCount> outputs;
    for(std::size_t d=0;d<decks.size();++d){
        plans[d].resize(job.block);
        planes[d*2].resize(job.block);planes[d*2+1].resize(job.block);
        outputs[d]={planes[d*2],planes[d*2+1]};
    }
    std::size_t cursor=0,next=0;
    while(cursor<job.frames){
        while(next<job.events.size()&&job.events[next].frame==cursor){
            const auto& event=job.events[next++];
            auto& deck=decks[event.deck];
            switch(event.action){
                case Action::allocate:
                    deck={};
                    deck.sourceRate=job.sources.at(event.asset).rate;
                    deck.lastSourceFrame=static_cast<double>(job.sources.at(event.asset).frames-1);
                    deck.epoch=host->beginLoad(event.deck,event.asset);
                    if(!deck.epoch||!host->activate(event.deck,deck.epoch,assets.at(event.asset)))
                        throw std::runtime_error("Could not bind source to deck");
                    break;
                case Action::gain: deck.gain=event.a;break;
                case Action::strip: mix.channels[event.deck]=event.strip;break;
                case Action::tempo: deck.masterTempo=event.enabled;deck.studio=event.studio;break;
                case Action::transport:
                    deck.positionOffset=event.a;deck.speed=event.b;deck.playing=event.enabled;
                    break;
                case Action::loop: deck.loop={event.enabled,event.a,event.b,deck.speed};break;
                case Action::key: deck.keyRatio=event.a;break;
            }
        }
        const auto blockStart=cursor-cursor%job.block;
        const auto end=std::min({job.frames,blockStart+job.block,next<job.events.size()?job.events[next].frame:job.frames});
        const auto count=end-cursor;
        for(std::size_t d=0;d<decks.size();++d){
            auto& deck=decks[d];
            if(!deck.epoch||!deck.playing){deck.steady=false;continue;}
            const double difference=std::abs(deck.speed-1);
            const bool stretch=deck.masterTempo&&!deck.studio&&(deck.keyRatio!=1||difference>(deck.steady?.0025:.005));
            // The finite engine tests the raw forward transport at a block
            // boundary. A grain can hit the end earlier than this position.
            if(stretch&&!deck.loop.enabled&&deck.speed>0){
                const double raw=deck.positionOffset+static_cast<double>(cursor)/job.rate*deck.speed;
                if(raw*deck.sourceRate>=deck.lastSourceFrame+1){
                    deck.playing=false;
                    deck.steady=false;
                    continue;
                }
            }
            deck.steady=stretch;deck.loop.nominalRate=deck.speed;
            for(std::size_t i=0;i<count;++i){
                // Native finite render positions are offsets on the file clock.
                // Keep its block-relative time arithmetic at sample boundaries.
                const auto at=static_cast<double>(blockStart)/job.rate
                    +static_cast<double>(cursor+i-blockStart)*(1./job.rate);
                auto& plan=plans[d][i];plan={};
                plan.position=deck.positionOffset+at*deck.speed;
                // At the last point cubic interpolation switches to an integer
                // read. Avoid picking the preceding sample from round-off alone.
                if(!stretch&&!deck.loop.enabled){
                    const auto sample=plan.position*deck.sourceRate;
                    if(sample<deck.lastSourceFrame
                       &&sample>=std::nextafter(deck.lastSourceFrame,0.))
                        plan.position=std::nextafter(deck.lastSourceFrame/deck.sourceRate,INFINITY);
                }
                plan.beforeStep=plan.position;
                plan.velocity=plan.effectiveRate=deck.speed;plan.keyRatio=deck.keyRatio;
                plan.steady=stretch;plan.loop=deck.loop;
            }
        }
        const auto applyPlans=[&](const auto&,auto& supplied)noexcept{
            for(std::size_t d=0;d<decks.size();++d)
                supplied[d]={decks[d].epoch,plans[d],decks[d].playing};
        };
        if(stage){
            if(!stage->render(*host,mix,{},busOutput,applyPlans,count))
                throw std::runtime_error("Programme stage rejected render");
            for(std::size_t i=0;i<count;++i){
                interleaved[i*2]=buses[0][i];
                interleaved[i*2+1]=buses[1][i];
            }
        }else{
            if(!host->render(count,outputs,applyPlans))throw std::runtime_error("Source host rejected render");
            for(std::size_t i=0;i<count;++i)for(std::size_t side=0;side<2;++side){
                float sample=0;
                for(std::size_t d=0;d<decks.size();++d)
                    sample+=static_cast<float>(planes[d*2+side][i]*decks[d].gain);
                if(!std::isfinite(sample))throw std::runtime_error("Non-finite programme sample");
                interleaved[i*2+side]=sample;
            }
        }
        if(!output->write(interleaved.data(),count*2*sizeof(float)))throw std::runtime_error("Cannot write programme");
        cursor=end;
    }
    output->flush();
    if(output->getStatus().failed())throw std::runtime_error("Cannot flush programme");
    output.reset();
    // The lexical output path has already been resolved by File. The temporary
    // file shares its directory, so the link is same-volume and non-replacing.
    std::filesystem::create_hard_link(nativePath(temporary.getFile()),nativePath(destination));
}
}

namespace syzygy {
void renderFiniteFile(const juce::File& config,const juce::File& output) {
    if(config.getSize()<=0||config.getSize()>4*1024*1024)
        throw std::runtime_error("Invalid finite config file size");
    render(RenderJob(readJson(config)),output);
}
}
