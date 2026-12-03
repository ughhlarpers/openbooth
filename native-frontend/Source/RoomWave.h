#pragma once
#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <stdexcept>

namespace syzygy {
// Wrap the decoder's planar Float32 bytes in the WAV variant already accepted
// by v21. This runs on a preparation worker and never opens an audio device.
inline juce::File writeRoomWave(const juce::File& pcm, const juce::File& folder,
                               juce::int64 frames, double rate, int channels,
                               const std::atomic_bool& cancelled) {
    constexpr juce::int64 headerBytes=56, maxTransferBytes=512*1024*1024;
    if (frames<=0||frames>100000000||channels<1||channels>2||
        !(rate>=8000&&rate<=384000)||static_cast<int>(rate)!=rate)
        throw std::runtime_error("Unsupported room WAV dimensions");
    const auto dataBytes=frames*channels*4;
    if (dataBytes+headerBytes>maxTransferBytes)
        throw std::runtime_error("Decoded M4A exceeds the 512 MiB room transfer limit");
    if (pcm.getSize()!=dataBytes)
        throw std::runtime_error("Decoded M4A sample file is incomplete");
    const auto check=[&] {
        if (cancelled.load()) throw std::runtime_error("Room track preparation cancelled");
    };
    check();
    const auto destination=folder.getNonexistentChildFile("room-audio", ".wav");
    const juce::TemporaryFile staged(destination,folder.getNonexistentChildFile("room-wave", ".tmp"));
    {
        juce::FileInputStream left(pcm),right(pcm);
        juce::FileOutputStream out(staged.getFile());
        const auto frameBytes=4*channels;
        const auto sampleRate=static_cast<int>(rate);
        if (!left.openedOk()||!right.openedOk()||!out.openedOk()||
            (channels==2&&!right.setPosition(frames*4))||
            !out.write("RIFF",4)||!out.writeInt(static_cast<int>(dataBytes+headerBytes-8))||
            !out.write("WAVEfmt ",8)||!out.writeInt(16)||!out.writeShort(3)||
            !out.writeShort(static_cast<short>(channels))||!out.writeInt(sampleRate)||
            !out.writeInt(sampleRate*frameBytes)||!out.writeShort(static_cast<short>(frameBytes))||
            !out.writeShort(32)||!out.write("fact",4)||!out.writeInt(4)||
            !out.writeInt(static_cast<int>(frames))||!out.write("data",4)||
            !out.writeInt(static_cast<int>(dataBytes)))
            throw std::runtime_error("Cannot write room WAV header");
        constexpr int blockFrames=8192;
        std::array<std::uint32_t,blockFrames> l{},r{};
        std::array<std::uint32_t,blockFrames*2> stereo{};
        for (juce::int64 offset=0;offset<frames;offset+=blockFrames) {
            check();
            const auto count=static_cast<int>(juce::jmin<juce::int64>(blockFrames,frames-offset));
            if (left.read(l.data(),count*4)!=count*4)
                throw std::runtime_error("Cannot read decoded M4A samples");
            const auto* samples=l.data();
            if (channels==2) {
                if (right.read(r.data(),count*4)!=count*4)
                    throw std::runtime_error("Cannot read decoded M4A samples");
                for (int frame=0;frame<count;++frame) {
                    stereo[2*frame]=l[frame];
                    stereo[2*frame+1]=r[frame];
                }
                samples=stereo.data();
            }
            if (!out.write(samples,static_cast<size_t>(count*frameBytes)))
                throw std::runtime_error("Cannot write room WAV samples");
        }
        out.flush();
        if (out.getStatus().failed()) throw std::runtime_error("Cannot flush room WAV");
    }
    check();
    if (staged.getFile().getSize()!=dataBytes+headerBytes||!staged.overwriteTargetFileWithTemporary())
        throw std::runtime_error("Cannot finalize room WAV");
    return destination;
}
}
