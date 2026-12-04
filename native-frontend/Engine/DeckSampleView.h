#pragma once
#include <cstdint>
#include <span>

namespace syzygy::experimental {
// The render consumer borrows cache pages only for the current quantum.
class DeckDiskSamples {
public:
    virtual ~DeckDiskSamples()=default;
    virtual std::size_t frames() const noexcept=0;
    virtual int channels() const noexcept=0;
    virtual std::size_t residentBytes() const noexcept=0;
    virtual void beginBlock(std::size_t position,std::size_t loopStart,std::size_t loopEnd) noexcept=0;
    virtual float read(int channel,std::size_t frame) noexcept=0;
    virtual bool endBlock() noexcept=0;
};

class DeckSampleView {
    std::span<const float> pcm;
    DeckDiskSamples* disk=nullptr;
    int channel=0;
public:
    DeckSampleView()=default;
    template<class Range> requires requires(const Range& data){std::span<const float>{data};}
    DeckSampleView(const Range& data) noexcept:pcm(data){}
    DeckSampleView(DeckDiskSamples& source,int lane) noexcept:disk(&source),channel(lane){}
    std::size_t size() const noexcept{return disk?disk->frames():pcm.size();}
    bool empty() const noexcept{return size()==0;}
    float operator[](std::size_t frame) const noexcept{return disk?disk->read(channel,frame):pcm[frame];}
};
}
