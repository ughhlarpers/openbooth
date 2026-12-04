#pragma once
#include "ProgrammeRenderStage.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>

namespace syzygy::experimental {
// Bounded quantum packing only. Delivered means supplied to an output callback,
// NOT heard at the DAC. This creates no wall/session clock or latency estimate.
// One consumer. Stop/join that consumer before destroying/reconstructing it.
class ProgrammeCallbackAdapter {
public:
    static constexpr std::size_t quantum=ProgrammeRenderStage::quantum,maximumFrames=8192;
    using Buses=ProgrammeRenderStage::Buses;
    enum class Result {ok,invalidRequest,concurrentCall,renderFailed,faulted,frameOverflow,invalidSamples};
    enum class Fault : std::uint64_t {none,renderFailure,frameOverflow,stopped,invalidSamples};
    struct Snapshot {
        bool available=false,stopRequested=false;
        std::uint64_t renderedFrame=0,deliveredFrame=0,callbacks=0,quanta=0,silentFrames=0,rejectedCalls=0;
        std::size_t bufferedFrames=0;
        Fault fault=Fault::none;
        bool healthy()const noexcept{return available&&!stopRequested&&fault==Fault::none;}
    };
private:
    std::array<std::array<float,quantum>,6> carry;
    std::size_t readAt=0,remaining=0;
    std::uint64_t rendered,delivered,callbacks=0,quanta=0,silent=0;
    Fault fault=Fault::none;
    const std::size_t limit;
    std::atomic_flag processing=ATOMIC_FLAG_INIT;
    std::atomic<bool> stopping{false};
    std::atomic<std::uint64_t> rejected{0},version{0},publishedRendered{0},publishedDelivered{0},publishedCallbacks{0},publishedQuanta{0},publishedSilent{0},publishedRemaining{0},publishedFault{0};
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static auto streams(Buses b)noexcept{return std::array<std::span<float>,6>{b.programme.left,b.programme.right,b.mains.left,b.mains.right,b.phones.left,b.phones.right};}
    static bool overlaps(std::span<float> a,std::span<float> b)noexcept{
        const auto x=reinterpret_cast<std::uintptr_t>(a.data()),y=reinterpret_cast<std::uintptr_t>(b.data());
        return x<=y?y-x<a.size_bytes():x-y<b.size_bytes();
    }
    void publish()noexcept{
        // Atomic fields plus a bounded sequence check; readers never race plain
        // callback state or manufacture a partial frame correlation.
        ++version;
        publishedRendered=rendered;publishedDelivered=delivered;publishedCallbacks=callbacks;
        publishedQuanta=quanta;publishedSilent=silent;publishedRemaining=remaining;publishedFault=static_cast<std::uint64_t>(fault);
        ++version;
    }
public:
    explicit ProgrammeCallbackAdapter(std::uint64_t initialFrame=0,std::size_t maxFrames=maximumFrames)
        :rendered(initialFrame),delivered(initialFrame),limit(maxFrames){
        if(!limit||limit>maximumFrames)throw std::invalid_argument("Invalid callback frame limit");publish();
    }
    ProgrammeCallbackAdapter(const ProgrammeCallbackAdapter&)=delete;
    void requestStop()noexcept{stopping=true;}
    Snapshot snapshot()const noexcept{
        Snapshot s;
        for(int attempt=0;attempt<3;++attempt){
            const auto before=version.load();if(before&1)continue;
            s.renderedFrame=publishedRendered.load();s.deliveredFrame=publishedDelivered.load();s.callbacks=publishedCallbacks.load();s.quanta=publishedQuanta.load();s.silentFrames=publishedSilent.load();s.bufferedFrames=static_cast<std::size_t>(publishedRemaining.load());s.fault=static_cast<Fault>(publishedFault.load());
            if(version.load()==before){s.available=true;s.rejectedCalls=rejected.load();s.stopRequested=stopping.load();return s;}
        }
        return {};
    }
    // Invalid/concurrent calls neither write outputs nor consume buffered PCM.
    // Valid requests after a source/stop fault receive silence and advance only
    // the delivered cursor. Reconstruct the pipeline to resume; no old carry is
    // replayed. An already accepted in-flight callback may finish after Stop.
    template<class RenderQuantum>
    Result process(std::size_t count,Buses out,RenderQuantum&& generate)noexcept{
        static_assert(noexcept(generate(std::uint64_t{},out)),"Quantum producer must not throw");
        const auto output=streams(out);
        if(!count||count>limit){++rejected;return Result::invalidRequest;}
        for(auto s:output)if(s.size()<count){++rejected;return Result::invalidRequest;}
        for(std::size_t i=0;i<output.size();++i){
            const auto current=output[i].first(count);
            for(std::size_t j=i+1;j<output.size();++j)if(overlaps(current,output[j].first(count))){++rejected;return Result::invalidRequest;}
            for(auto& source:carry)if(overlaps(current,source)){++rejected;return Result::invalidRequest;}
        }
        if(processing.test_and_set(std::memory_order_acquire)){++rejected;return Result::concurrentCall;}
        struct Exit{std::atomic_flag& flag;~Exit(){flag.clear(std::memory_order_release);}}exit{processing};
        const auto quiet=[&]{for(auto s:output)std::fill_n(s.begin(),count,0.f);};
        const auto fail=[&](Fault why,Result result){
            if(fault==Fault::none)fault=why;remaining=0;readAt=0;quiet();
            if(count<=UINT64_MAX-delivered){delivered+=count;silent+=count;}
            ++callbacks;publish();return result;
        };
        if(count>UINT64_MAX-delivered)return fail(Fault::frameOverflow,Result::frameOverflow);
        if(fault!=Fault::none)return fail(fault,Result::faulted);
        if(stopping.load())return fail(Fault::stopped,Result::faulted);
        std::size_t copied=0;
        while(copied<count){
            if(!remaining){
                if(rendered>UINT64_MAX-quantum)return fail(Fault::frameOverflow,Result::frameOverflow);
                const Buses block{{carry[0],carry[1]},{carry[2],carry[3]},{carry[4],carry[5]}};
                for(auto& lane:carry)lane.fill(std::numeric_limits<float>::quiet_NaN());
                if(!generate(rendered,block))return fail(Fault::renderFailure,Result::renderFailed);
                for(const auto& lane:carry)for(const auto sample:lane)if(!std::isfinite(sample))return fail(Fault::invalidSamples,Result::invalidSamples);
                rendered+=quantum;++quanta;readAt=0;remaining=quantum;
            }
            const auto take=std::min(remaining,count-copied);
            for(std::size_t lane=0;lane<6;++lane)std::copy_n(carry[lane].begin()+static_cast<std::ptrdiff_t>(readAt),take,output[lane].begin()+static_cast<std::ptrdiff_t>(copied));
            readAt+=take;remaining-=take;copied+=take;
        }
        delivered+=count;++callbacks;publish();return Result::ok;
    }
};
}
