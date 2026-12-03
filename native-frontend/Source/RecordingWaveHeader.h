#pragma once
#include <juce_core/juce_core.h>
#include <array>

namespace syzygy::recordingWave {
constexpr int headerBytes = 104;
constexpr int frameBytes = 8;
constexpr auto riffOverhead = headerBytes - 8;
constexpr auto maxRiffPayload = static_cast<juce::int64>(UINT32_MAX) - riffOverhead;

constexpr bool needsRf64(juce::int64 payload) noexcept { return payload > maxRiffPayload; }

// Fixed stereo Float32 layout used by the native recorder, with room for RF64.
inline juce::MemoryBlock header(int rate, juce::int64 bytes, bool rf64) {
    juce::MemoryOutputStream stream(headerBytes);
    const auto tag=[&](const char* four){stream.write(four,4);};
    tag(rf64?"RF64":"RIFF");
    stream.writeInt(rf64?-1:static_cast<int>(bytes+headerBytes-8));
    tag("WAVE");tag(rf64?"ds64":"JUNK");
    stream.writeInt(rf64?28:52);
    if(rf64){
        stream.writeInt64(bytes+headerBytes-8);
        stream.writeInt64(bytes);
        stream.writeRepeatedByte(0,12);
    }else stream.writeRepeatedByte(0,52);
    tag("fmt ");stream.writeInt(rf64?40:16);
    stream.writeShort(rf64?static_cast<short>(0xfffe):3);
    stream.writeShort(2);
    stream.writeInt(rate);stream.writeInt(rate*frameBytes);
    stream.writeShort(frameBytes);stream.writeShort(32);
    if(rf64){
        stream.writeShort(22);stream.writeShort(32);stream.writeInt(0);
        constexpr std::array<unsigned char,16> floatGuid{3,0,0,0,0,0,16,0,128,0,0,170,0,56,155,113};
        stream.write(floatGuid.data(),floatGuid.size());
    }
    tag("data");stream.writeInt(rf64?-1:static_cast<int>(bytes));
    return stream.getMemoryBlock();
}
}
