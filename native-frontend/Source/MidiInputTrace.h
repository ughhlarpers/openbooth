#pragma once
#include "MidiRouter.h"

namespace syzygy {
struct QueuedMidiPacket {
    MidiPacket packet;
    std::array<unsigned char,3> bytes{};
    double receivedMs=0;
    unsigned capture=0;
    unsigned profileRevision=0;
};

class MidiInputTrace {
    struct Source { juce::String id,label; };
    struct Entry {
        size_t source;
        std::array<unsigned char,3> bytes;
        double receivedMs;
    };
    static constexpr size_t capacity=512;
    std::vector<Source> sources;
    std::vector<Entry> entries;
    double startedMs=0;
    juce::int64 fifoLoss=0;
public:
    void clear(double timeMs){
        sources.clear();
        entries.clear();
        entries.reserve(capacity);
        startedMs=timeMs;
        fifoLoss=0;
    }
    bool full()const{return entries.size()==capacity;}
    void queueLost(unsigned count){fifoLoss+=count;}
    void append(const juce::String& id,const juce::String& label,const QueuedMidiPacket& packet){
        if(full())return;
        const auto found=std::find_if(sources.begin(),sources.end(),[&](const Source& source){return source.id==id;});
        const auto index=static_cast<size_t>(found-sources.begin());
        if(found==sources.end())sources.push_back({id,label.substring(0,80)});
        entries.push_back({index,packet.bytes,packet.receivedMs});
    }
    juce::var report()const{
        juce::Array<juce::var> devices,packets;
        for(size_t i=0;i<sources.size();++i)
            devices.add(object({{"port",static_cast<int>(i+1)},{"label",sources[i].label}}));
        auto ordered=entries;
        std::stable_sort(ordered.begin(),ordered.end(),[](const Entry& a,const Entry& b){return a.receivedMs<b.receivedMs;});
        for(const auto& entry:ordered){
            juce::Array<juce::var> bytes;
            for(const auto byte:entry.bytes)bytes.add(static_cast<int>(byte));
            packets.add(object({{"port",static_cast<int>(entry.source+1)},
                {"ms",juce::jmax(0.,entry.receivedMs-startedMs)},{"bytes",bytes}}));
        }
        return object({{"schemaVersion",1},{"scope","MIDI note on, note off, control change and pitch bend"},
            {"capacity",static_cast<int>(capacity)},{"captureLimitReached",full()},{"inputQueueDrops",fifoLoss},
            {"ports",devices},{"packets",packets}});
    }
};
}
