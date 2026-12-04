#pragma once
#include "../Engine/DeckSampleView.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <thread>
#include <vector>

namespace syzygy {
// Planar Float32 is decoded to an application-owned scratch file before this
// cache opens it. No callback reads a file or waits for the producer.
class DeckPcmCache final : public experimental::DeckDiskSamples {
    static constexpr std::size_t pageFrames=65536,pageCount=8,none=std::numeric_limits<std::size_t>::max();
    enum class State { empty,writing,ready,pinned };
    struct Page {
        std::atomic<State> state{State::empty};
        std::atomic<std::size_t> number{none};
        std::vector<float> pcm;
    };
    static_assert(std::atomic<State>::is_always_lock_free);
    static_assert(std::atomic<std::size_t>::is_always_lock_free);

    std::shared_ptr<void> fileOwner;
    juce::FileInputStream file;
    const std::size_t frameCount;
    const int channelCount;
    std::array<Page,pageCount> pages;
    std::atomic<std::size_t> cursor{0},loopA{none},loopB{none},urgent{none};
    std::atomic<bool> stopping{false};
    std::thread worker;
    // These are owned by the single render consumer.
    std::array<Page*,pageCount> pinned{};
    Page* last=nullptr;
    std::size_t leased=0,lastNumber=none;
    bool missed=false;

    std::size_t pageAt(std::size_t frame)const noexcept{return frame<frameCount?frame/pageFrames:none;}
    bool fill(Page& page,std::size_t number){
        const auto offset=number*pageFrames;
        const auto count=std::min(pageFrames,frameCount-offset);
        const auto bytes=static_cast<int>(count*sizeof(float));
        for(int channel=0;channel<channelCount;++channel){
            const auto start=(channel*frameCount+offset)*sizeof(float);
            auto* buffer=page.pcm.data()+channel*pageFrames;
            if(!file.setPosition(static_cast<juce::int64>(start))||file.read(buffer,bytes)!=bytes)return false;
            for(std::size_t i=0;i<count;++i)if(!std::isfinite(buffer[i]))return false;
        }
        page.number.store(number,std::memory_order_relaxed);
        page.state.store(State::ready,std::memory_order_release);
        return true;
    }
    void run(){
        const auto end=(frameCount-1)/pageFrames;
        while(!stopping.load(std::memory_order_relaxed)){
            const auto active=cursor.load(std::memory_order_relaxed);
            const auto a=loopA.load(std::memory_order_relaxed);
            const auto b=loopB.load(std::memory_order_relaxed);
            const auto needed=urgent.load(std::memory_order_relaxed);
            const std::array wants{needed,active,active+1,active?active-1:none,a,b,a==none?none:a+1,b&&b!=none?b-1:none};
            bool fetched=false;
            bool ioFailure=false;
            for(auto wanted:wants){
                if(wanted>end||stopping.load(std::memory_order_relaxed))continue;
                const auto exists=[&](const Page& page){
                    const auto state=page.state.load(std::memory_order_acquire);
                    return (state==State::ready||state==State::pinned)
                        &&page.number.load(std::memory_order_relaxed)==wanted;
                };
                if(std::any_of(pages.begin(),pages.end(),exists))continue;
                for(auto& page:pages){
                    auto state=page.state.load(std::memory_order_acquire);
                    const auto number=page.number.load(std::memory_order_relaxed);
                    if(state!=State::empty&&(state!=State::ready||std::find(wants.begin(),wants.end(),number)!=wants.end()))
                        continue;
                    if(!page.state.compare_exchange_strong(state,State::writing,std::memory_order_acq_rel))continue;
                    if(!(fetched=fill(page,wanted))){
                        page.state.store(State::empty,std::memory_order_release);
                        ioFailure=true;
                    }
                    break;
                }
                // Re-read the priorities after a disk operation so a seek can supersede read-ahead.
                if(fetched||ioFailure)break;
            }
            if(!fetched)std::this_thread::sleep_for(std::chrono::milliseconds(ioFailure?20:2));
        }
    }
    Page* pin(std::size_t number)noexcept{
        for(std::size_t i=0;i<leased;++i)
            if(pinned[i]->number.load(std::memory_order_relaxed)==number)return pinned[i];
        for(auto& page:pages){
            if(page.number.load(std::memory_order_relaxed)!=number)continue;
            auto expected=State::ready;
            if(!page.state.compare_exchange_strong(expected,State::pinned,std::memory_order_acq_rel))continue;
            if(page.number.load(std::memory_order_relaxed)==number){
                pinned[leased++]=&page;
                return &page;
            }
            page.state.store(State::ready,std::memory_order_release);
        }
        return nullptr;
    }
public:
    static constexpr std::size_t streamThreshold=512ull*1024*1024;
    static bool streams(std::size_t frames,int channels)noexcept{
        return channels>0&&frames>streamThreshold/(sizeof(float)*channels);
    }
    static std::size_t cacheBytes(int channels)noexcept{return pageCount*pageFrames*channels*sizeof(float);}
    DeckPcmCache(const juce::File& pcm,std::size_t frames,int channels,std::shared_ptr<void> owner)
        :fileOwner(std::move(owner)),file(pcm),frameCount(frames),channelCount(channels){
        if(!file.openedOk())throw std::runtime_error("Cannot open disk-backed deck audio");
        for(auto& page:pages)page.pcm.resize(pageFrames*channelCount);
        if(!fill(pages[0],0)||(frameCount>pageFrames&&!fill(pages[1],1)))
            throw std::runtime_error("Cannot prime disk-backed deck audio");
        worker=std::thread([this]{run();});
    }
    ~DeckPcmCache() override {
        stopping.store(true,std::memory_order_relaxed);
        if(worker.joinable())worker.join();
    }
    std::size_t frames()const noexcept override{return frameCount;}
    int channels()const noexcept override{return channelCount;}
    std::size_t residentBytes()const noexcept override{
        std::size_t bytes=0;
        for(const auto& page:pages)bytes+=page.pcm.capacity()*sizeof(float);
        return bytes;
    }
    void beginBlock(std::size_t position,std::size_t first,std::size_t end)noexcept override{
        cursor.store(pageAt(position),std::memory_order_relaxed);
        loopA.store(pageAt(first),std::memory_order_relaxed);
        loopB.store(pageAt(end),std::memory_order_relaxed);
        missed=false;
    }
    float read(int channel,std::size_t frame)noexcept override{
        const auto number=frame/pageFrames;
        if(lastNumber!=number){
            last=pin(number);
            lastNumber=number;
        }
        if(last)return last->pcm[channel*pageFrames+frame%pageFrames];
        if(!missed)urgent.store(number,std::memory_order_relaxed);
        missed=true;
        return 0;
    }
    bool endBlock()noexcept override{
        for(std::size_t i=0;i<leased;++i)pinned[i]->state.store(State::ready,std::memory_order_release);
        leased=0;
        last=nullptr;
        lastNumber=none;
        if(!missed)urgent.store(none,std::memory_order_relaxed);
        return !missed;
    }
};
}
