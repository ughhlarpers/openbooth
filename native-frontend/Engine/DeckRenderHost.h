#pragma once
#include "DeckSampleRenderer.h"
#include <atomic>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace syzygy::experimental {
// Exactly one control producer and one render consumer. No allocation, locks
// or destruction of PCM ownership occurs on the render side.
#if defined(_MSC_VER)
#pragma warning(push)
// Intentional cache-line padding keeps opposite-thread cursors apart.
#pragma warning(disable:4324)
#endif
template<class T,std::size_t Capacity> class RenderHandoff {
    static_assert(std::atomic<std::size_t>::is_always_lock_free);
    static_assert(std::is_trivially_copyable_v<T>&&std::is_trivially_copy_assignable_v<T>);
    std::array<T,Capacity+1> values{};
    alignas(64) std::atomic<std::size_t> head{0};
    alignas(64) std::atomic<std::size_t> tail{0};
public:
    bool push(const T& value) noexcept {
        const auto at=tail.load(std::memory_order_relaxed),next=(at+1)%(Capacity+1);
        if(next==head.load(std::memory_order_acquire))return false;
        values[at]=value;tail.store(next,std::memory_order_release);return true;
    }
    bool pop(T& value) noexcept {
        const auto at=head.load(std::memory_order_relaxed);
        if(at==tail.load(std::memory_order_acquire))return false;
        value=values[at];head.store((at+1)%(Capacity+1),std::memory_order_release);return true;
    }
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

struct PreparedDeckPcm {
    std::vector<float> left,right;
    std::unique_ptr<DeckDiskSamples> disk;
    double sampleRate=48000;
    std::uint64_t identity=0;
    std::size_t frames()const noexcept{return disk?disk->frames():left.size();}
    std::size_t residentBytes()const noexcept{
        return disk?disk->residentBytes():(left.capacity()+right.capacity())*sizeof(float);
    }
    virtual ~PreparedDeckPcm()=default;
};

// Transfer ownership only after validation. The source preparation worker may
// create this token without accessing the control producer or render consumer.
class ValidatedDeckPcm {
public:
    static ValidatedDeckPcm validate(std::unique_ptr<const PreparedDeckPcm> pcm) {
        if(!pcm||!pcm->identity||!std::isfinite(pcm->sampleRate)
            ||pcm->sampleRate<8000||pcm->sampleRate>192000||pcm->frames()<4
            ||(!pcm->right.empty()&&pcm->right.size()!=pcm->left.size()))return {};
        if(pcm->disk&&(!pcm->left.empty()||!pcm->right.empty()
            ||pcm->disk->channels()<1||pcm->disk->channels()>2))return {};
        for(const auto& channel:{std::span<const float>(pcm->left),std::span<const float>(pcm->right)})
            for(const auto sample:channel)if(!std::isfinite(sample))return {};
        return ValidatedDeckPcm(std::move(pcm));
    }
    ValidatedDeckPcm() = default;
    const PreparedDeckPcm* get() const noexcept { return pcm.get(); }
private:
    friend class DeckRenderHost;
    explicit ValidatedDeckPcm(std::unique_ptr<const PreparedDeckPcm> value) : pcm(std::move(value)) {}
    std::unique_ptr<const PreparedDeckPcm> pcm;
};

class DeckRenderHost {
public:
    static constexpr std::size_t deckCount=4,assetCapacity=32,commandCapacity=128;
    struct Asset {std::uint32_t slot=0;std::uint64_t generation=0;bool operator==(const Asset&)const=default;};
    struct DeckInfo {std::uint64_t epoch=0,identity=0;std::size_t frames=0;double rate=0;};
    struct Plan {std::uint64_t epoch=0;std::span<const DeckSampleRenderer::Input> frames;bool renderSamples=false;double pausedPosition=-1;};
    struct Output {std::span<float> left,right;};
    struct Stats {std::uint64_t applied=0,stale=0,scopeMutes=0,queueFull=0;int fault=0;};

    explicit DeckRenderHost(std::size_t byteBudget,double rate,bool corrections=true)
        :bendWindow(BendGrainRenderer::prepareWindow(rate)),budget(byteBudget),outputRate(rate),correct(corrections){
        if(!byteBudget||!std::isfinite(rate)||rate<8000||rate>192000)throw std::invalid_argument("Invalid editable host limits");
    }
    // Caller must remove/join its callback before destroying this object.
    // requestStop/finishStop keep sample reclamation off that callback.
    ~DeckRenderHost(){requestStop();if(inFlight.load()!=0)std::terminate();finishStop();}
    DeckRenderHost(const DeckRenderHost&)=delete;

    // Control-thread API. Ownership is consumed, validated and destroyed here.
    std::optional<Asset> prepare(std::unique_ptr<const PreparedDeckPcm> pcm){
        collect();if(!accept.load()||!pcm||!fits(*pcm))return {};
        return prepareValidated(ValidatedDeckPcm::validate(std::move(pcm)));
    }
    // Control-thread admission still checks actual allocation size and leases.
    std::optional<Asset> prepareValidated(ValidatedDeckPcm validated){
        collect();
        auto pcm=std::move(validated.pcm);
        if(!accept.load()||!pcm||!fits(*pcm)||nextGeneration==UINT64_MAX)return {};
        const auto bytes=pcm->residentBytes();
        for(std::size_t i=0;i<assets.size();++i)if(!assets[i].pcm){
            auto& slot=assets[i];slot.pcm=std::move(pcm);slot.generation=++nextGeneration;slot.bytes=bytes;slot.leases=0;slot.retiring=false;resident+=bytes;
            return Asset{static_cast<std::uint32_t>(i),slot.generation};
        }
        return {};
    }
    std::uint64_t beginLoad(std::size_t deck,std::uint64_t identity){collect();return identity?intent(deck,identity):0;}
    std::uint64_t beginUnload(std::size_t deck){collect();return intent(deck,0);}
    bool activate(std::size_t deck,std::uint64_t epoch,Asset asset){
        collect();auto* slot=find(asset);
        if(!accept.load()||deck>=deckCount||!epoch||wanted[deck].load()!=epoch||!slot||slot->retiring||intended[deck]!=slot->pcm->identity)return false;
        Command command{Kind::load,static_cast<std::uint8_t>(deck),epoch,asset,slot->pcm.get()};
        // Publish one lease before exposing its raw pointer to the consumer.
        ++slot->leases;
        if(!commands.push(command)){--slot->leases;++queueFull;return false;}
        return true;
    }
    bool unload(std::size_t deck,std::uint64_t epoch){
        collect();if(!accept.load()||deck>=deckCount||!epoch||wanted[deck].load()!=epoch||intended[deck]!=0)return false;
        if(!commands.push(Command{Kind::unload,static_cast<std::uint8_t>(deck),epoch,{},{}})){++queueFull;return false;}return true;
    }
    bool retire(Asset asset){collect();auto* slot=find(asset);if(!slot)return false;slot->retiring=true;reclaim(*slot);return true;}
    void collect(){Asset asset;while(retired.pop(asset)){if(auto* slot=find(asset)){if(slot->leases)--slot->leases;else fault.store(3);reclaim(*slot);}}}
    std::size_t residentBytes()const noexcept{return resident;} // control thread only
    std::uint64_t diskMissedBlocks()const noexcept{return diskMisses.load(std::memory_order_relaxed);}
    double sampleRate()const noexcept{return outputRate;}
    std::uint64_t wantedEpoch(std::size_t deck)const noexcept{return deck<deckCount?wanted[deck].load(std::memory_order_acquire):0;}
    std::size_t residentAssets()const noexcept{std::size_t n=0;for(const auto& slot:assets)if(slot.pcm)++n;return n;}
    Stats stats()const noexcept{return{applied.load(),stale.load(),scopeMutes.load(),queueFull.load(),fault.load()};}

    // No musical scheduler is implemented here. The existing engine controller
    // supplies already-resolved sample plans after asset handoff, on the same
    // render thread. No further commands are consumed within this block.
    template<class BuildPlan>
    bool render(std::size_t count,const std::array<Output,deckCount>& outputs,BuildPlan&& build) noexcept {
        struct Exit {std::atomic<unsigned>& n;~Exit(){n.fetch_sub(1,std::memory_order_release);}};
        const auto concurrent=inFlight.fetch_add(1,std::memory_order_acq_rel);Exit exit{inFlight};
        const auto quiet=[&]{for(const auto& out:outputs){std::fill_n(out.left.begin(),std::min(count,out.left.size()),0.f);std::fill_n(out.right.begin(),std::min(count,out.right.size()),0.f);}};
        if(concurrent){fault.store(2);quiet();return false;}
        if(!accept.load(std::memory_order_acquire)||fault.load()){quiet();return false;}
        if(count==0||count>8192){quiet();return false;}
        for(const auto& out:outputs)if(out.left.size()<count||out.right.size()<count){quiet();return false;}
        Command command;for(std::size_t n=0;n<commandCapacity&&commands.pop(command);++n){
            if(command.epoch!=wanted[command.deck].load(std::memory_order_acquire)){
                if(command.kind==Kind::load)ack(command.asset);++stale;continue;
            }
            auto& deck=decks[command.deck];
            if(command.kind==Kind::load&&deck.pcm==command.pcm&&deck.asset==command.asset&&deck.epoch==command.epoch){
                // A repeated readiness notification must not restart grains,
                // read heads or a held-hand fade. Retire only its extra lease.
                ack(command.asset);++applied;continue;
            }
            const auto old=deck.asset;const bool had=deck.pcm!=nullptr;
            deck={};
            if(command.kind==Kind::load){
                deck.asset=command.asset;deck.pcm=command.pcm;deck.epoch=command.epoch;
                if(!deck.renderer.reset(sourceQuery(*deck.pcm),bendWindow,correct)){ack(deck.asset);deck={};fault.store(4);}
            }
            // No access to an old pointer or span follows publication of its
            // retirement acknowledgement. Other decks retain their own leases.
            if(had)ack(old);++applied;
        }
        if(fault.load()){quiet();return false;}
        std::array<DeckInfo,deckCount> info{};std::array<Plan,deckCount> plans{};
        for(std::size_t d=0;d<deckCount;++d)if(const auto* pcm=decks[d].pcm)info[d]={decks[d].epoch,pcm->identity,pcm->frames(),pcm->sampleRate};
        static_assert(noexcept(build(info,plans)),"Render plan builder must not throw");
        build(info,plans);
        for(std::size_t d=0;d<deckCount;++d){const auto& plan=plans[d];auto& deck=decks[d];const auto& out=outputs[d];
            if(!deck.pcm||plan.epoch!=deck.epoch){std::fill_n(out.left.begin(),count,0.f);std::fill_n(out.right.begin(),count,0.f);if(deck.pcm)++scopeMutes;continue;}
            if(!plan.renderSamples){
                if(auto* disk=deck.pcm->disk.get();disk&&std::isfinite(plan.pausedPosition)&&plan.pausedPosition>=0.){
                    const auto last=disk->frames()-1;
                    const auto frame=static_cast<std::size_t>(std::min(plan.pausedPosition*deck.pcm->sampleRate,static_cast<double>(last)));
                    disk->beginBlock(frame,disk->frames(),disk->frames());
                    disk->endBlock();
                }
                // The controller, not this host, chooses when paused/ramped
                // playback becomes silent. Retain PCM, clear sample history.
                if(deck.sampling){deck.renderer.reset(sourceQuery(*deck.pcm),bendWindow,correct);deck.sampling=false;}
                std::fill_n(out.left.begin(),count,0.f);std::fill_n(out.right.begin(),count,0.f);continue;
            }
            if(plan.frames.size()<count){std::fill_n(out.left.begin(),count,0.f);std::fill_n(out.right.begin(),count,0.f);++scopeMutes;continue;}
            auto* disk=deck.pcm->disk.get();
            if(disk){
                const auto frameAt=[&](double seconds){
                    const auto frame=seconds*deck.pcm->sampleRate;
                    return static_cast<std::size_t>(std::isfinite(frame)?
                        std::clamp(frame,0.,static_cast<double>(disk->frames()-1)):0.);
                };
                const auto& first=plan.frames.front();
                const auto noFrame=disk->frames();
                disk->beginBlock(frameAt(first.loop.wrap(first.position)),
                    first.loop.enabled?frameAt(first.loop.start):noFrame,
                    first.loop.enabled?frameAt(first.loop.end):noFrame);
            }
            deck.sampling=true;
            for(std::size_t frame=0;frame<count;++frame){const auto sample=deck.renderer.process(plan.frames[frame]);out.left[frame]=sample.left;out.right[frame]=sample.right;}
            if(disk&&!disk->endBlock()){
                std::fill_n(out.left.begin(),count,0.f);std::fill_n(out.right.begin(),count,0.f);
                deck.renderer.reset(sourceQuery(*deck.pcm),bendWindow,correct);
                diskMisses.fetch_add(1,std::memory_order_relaxed);
            }
        }
        return true;
    }
    void requestStop()noexcept{accept.store(false,std::memory_order_release);}
    bool finishStop(){
        if(accept.load()||inFlight.load(std::memory_order_acquire))return false;
        // New callbacks see accept=false and never touch asset/queue state.
        for(auto& deck:decks)deck={};Command command;while(commands.pop(command)){}Asset asset;while(retired.pop(asset)){}
        for(auto& slot:assets)slot={};resident=0;return true;
    }
private:
    enum class Kind:std::uint8_t {load,unload};
    struct Command {Kind kind{};std::uint8_t deck=0;std::uint64_t epoch=0;Asset asset;const PreparedDeckPcm* pcm=nullptr;};
    struct Slot {std::unique_ptr<const PreparedDeckPcm> pcm;std::uint64_t generation=0;std::size_t bytes=0,leases=0;bool retiring=false;};
    struct Deck {Asset asset;const PreparedDeckPcm* pcm=nullptr;std::uint64_t epoch=0;DeckSampleRenderer renderer;bool sampling=false;};
    std::array<Slot,assetCapacity> assets;
    std::array<Deck,deckCount> decks;
    std::array<std::atomic<std::uint64_t>,deckCount> wanted{};
    std::array<std::uint64_t,deckCount> intended{}; // producer only
    RenderHandoff<Command,commandCapacity> commands;
    RenderHandoff<Asset,commandCapacity+deckCount+1> retired;
    // Decks render serially, so the host reserves one shared workspace before playback.
    StereoGrainSearch::Workspace grainWorkspace;
    const std::vector<double> bendWindow;
    StereoGrainSearch::Query sourceQuery(const PreparedDeckPcm& pcm) noexcept {
        StereoGrainSearch::Query query{pcm.left,pcm.right,pcm.sampleRate,outputRate};
        if(pcm.disk){
            query.left=DeckSampleView(*pcm.disk,0);
            if(pcm.disk->channels()==2)query.right=DeckSampleView(*pcm.disk,1);
        }
        query.workspace=&grainWorkspace;
        return query;
    }
    const std::size_t budget;const double outputRate;const bool correct;
    std::size_t resident=0;std::uint64_t nextGeneration=0;
    bool fits(const PreparedDeckPcm& pcm) const noexcept {
        return pcm.residentBytes()<=budget-resident;
    }
    std::atomic<bool> accept{true};std::atomic<unsigned> inFlight{0};
    std::atomic<std::uint64_t> applied{0},stale{0},scopeMutes{0},queueFull{0};std::atomic<int> fault{0};
    std::atomic<std::uint64_t> diskMisses{0};
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::uint64_t intent(std::size_t deck,std::uint64_t identity){
        if(deck>=deckCount||!accept.load())return 0;
        const auto old=wanted[deck].load(std::memory_order_relaxed);if(old==UINT64_MAX)return 0;
        intended[deck]=identity;wanted[deck].store(old+1,std::memory_order_release);return old+1;
    }
    Slot* find(Asset asset)noexcept{return asset.slot<assets.size()&&assets[asset.slot].pcm&&assets[asset.slot].generation==asset.generation?&assets[asset.slot]:nullptr;}
    void reclaim(Slot& slot){if(slot.retiring&&!slot.leases){resident-=slot.bytes;slot={};}}
    void ack(Asset asset)noexcept{
        // Overflow never licenses reclamation. Keep the owning lease until
        // controlled shutdown, silence subsequent blocks, and expose the fault.
        if(!retired.push(asset))fault.store(1);
    }
};
}
