#pragma once
#include <juce_core/juce_core.h>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace syzygy::recordingWave {
constexpr int headerBytes = 104;
constexpr int frameBytes = 8;
constexpr auto riffOverhead = headerBytes - 8;
constexpr auto maxRiffPayload = static_cast<juce::int64>(UINT32_MAX) - riffOverhead;

constexpr bool needsRf64(juce::int64 payload) noexcept { return payload > maxRiffPayload; }

// Fixed stereo Float32 layout used by the native recorder, with room for RF64.
inline juce::MemoryBlock header(double rate, juce::int64 bytes, bool rf64) {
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
    stream.writeInt(static_cast<int>(rate));stream.writeInt(static_cast<int>(rate*frameBytes));
    stream.writeShort(frameBytes);stream.writeShort(32);
    if(rf64){
        stream.writeShort(22);stream.writeShort(32);stream.writeInt(0);
        constexpr std::array<unsigned char,16> floatGuid{3,0,0,0,0,0,16,0,128,0,0,170,0,56,155,113};
        stream.write(floatGuid.data(),floatGuid.size());
    }
    tag("data");stream.writeInt(rf64?-1:static_cast<int>(bytes));
    return stream.getMemoryBlock();
}

inline bool verifyFinalizedFile(const juce::File& file, double rate, juce::int64 frames) {
    if(!std::isfinite(rate)||rate<8000||rate>384000||frames<0
        ||frames>(std::numeric_limits<juce::int64>::max()-headerBytes)/frameBytes)return false;
    const auto payload=frames*frameBytes;
    const bool rf64=needsRf64(payload);
    juce::FileInputStream input(file);
    std::array<unsigned char,headerBytes> actual{};
    if(!input.openedOk()||input.getTotalLength()!=headerBytes+payload
        ||input.read(actual.data(),headerBytes)!=headerBytes)return false;
    // The recorder supplies an integer rate when it promotes JUCE's RIFF
    // header in the small interval before JUCE itself switches to RF64.
    const auto headerRate=rf64&&payload<(1LL<<32)?std::floor(rate):rate;
    const auto expected=header(headerRate,payload,rf64);
    return std::memcmp(actual.data(),expected.getData(),actual.size())==0;
}
}
