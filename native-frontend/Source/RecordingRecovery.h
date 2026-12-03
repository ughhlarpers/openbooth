#pragma once
#include "EngineFileHost.h"
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <vector>
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#elif JUCE_MAC
 #include <stdio.h>
#endif

namespace syzygy {
namespace recordingRecovery {
constexpr int headerBytes=104, frameBytes=8;

// The native recorder writes a fixed header with room for RF64 and no
// metadata chunks. Recover only this layout, so later chunks in unrelated
// WAVs cannot be mistaken for programme audio.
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

inline void publish(const juce::File& staged,const juce::File& destination) {
   #if JUCE_WINDOWS
    if(::MoveFileExW(staged.getFullPathName().toWideCharPointer(),
                     destination.getFullPathName().toWideCharPointer(),0)==0)
        throw std::runtime_error("Could not publish a new recovered WAV");
   #elif JUCE_MAC
    if(::renamex_np(staged.getFullPathName().toRawUTF8(),
                    destination.getFullPathName().toRawUTF8(),RENAME_EXCL)!=0)
        throw std::runtime_error("Could not publish a new recovered WAV");
   #else
    std::error_code error;
    std::filesystem::create_hard_link(staged.getFullPathName().toRawUTF8(),destination.getFullPathName().toRawUTF8(),error);
    if(error)throw std::runtime_error("Could not publish a new recovered WAV");
   #endif
}

inline juce::var recover(const juce::File& file, const std::atomic_bool& cancelled) {
    if(!file.existsAsFile()||!file.hasFileExtension("wav"))
        throw std::runtime_error("Select a Syzygy recording WAV");
   #if JUCE_WINDOWS
    // Refuse an actively opened writer, and keep new writers out while copying.
    struct ReadLease {
        HANDLE handle;
        ~ReadLease(){if(handle!=INVALID_HANDLE_VALUE)::CloseHandle(handle);}
    } lease{::CreateFileW(file.getFullPathName().toWideCharPointer(),GENERIC_READ,FILE_SHARE_READ,
                          nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)};
    if(lease.handle==INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot open the take. Stop any recording using this file first.");
   #endif
    juce::FileInputStream input(file);
    const auto originalSize=file.getSize();
    const auto modified=file.getLastModificationTime();
    std::array<unsigned char,headerBytes> original{};
    if(!input.openedOk()||input.read(original.data(),headerBytes)!=headerBytes)
        throw std::runtime_error("The recording header could not be read");
    const bool rf64=std::memcmp(original.data(),"RF64",4)==0;
    const int rate=static_cast<int>(juce::ByteOrder::littleEndianInt(original.data()+(rf64?60:84)));
    const auto riffBytes=rf64?juce::ByteOrder::littleEndianInt64(original.data()+20)
                            :static_cast<juce::uint64>(juce::ByteOrder::littleEndianInt(original.data()+4));
    const auto bytes=rf64?juce::ByteOrder::littleEndianInt64(original.data()+28)
                         :static_cast<juce::uint64>(juce::ByteOrder::littleEndianInt(original.data()+100));
    if(rate<8000||rate>384000)
        throw std::runtime_error("The file does not have a supported Syzygy recording header");
    auto expected=header(rate,0,rf64);
    if(expected.getSize()!=original.size())
        throw std::runtime_error("The file does not have a supported Syzygy recording header");
    auto* shape=static_cast<unsigned char*>(expected.getData());
    // A stopped header rewrite may update only one length. Validate every
    // other byte, including RF64 sentinels and the Float32 stereo format.
    if(rf64)std::memcpy(shape+20,original.data()+20,16);
    else{
        std::memcpy(shape+4,original.data()+4,4);
        std::memcpy(shape+100,original.data()+100,4);
    }
    if(std::memcmp(shape,original.data(),original.size())!=0)
        throw std::runtime_error("The file does not have a supported Syzygy recording header");
    constexpr auto riffOverhead=headerBytes-8;
    const auto maxDeclaredBytes=rf64?static_cast<juce::uint64>(std::numeric_limits<juce::int64>::max()-headerBytes)
                                    :static_cast<juce::uint64>(UINT32_MAX-riffOverhead);
    const bool checkpointKnown=bytes<=maxDeclaredBytes&&bytes%frameBytes==0&&riffBytes==bytes+riffOverhead;
    const auto payload=originalSize-headerBytes;
    const auto usable=payload-payload%frameBytes;
    if(usable<=0)throw std::runtime_error("No complete stereo frames were found");
    if(checkpointKnown&&payload==static_cast<juce::int64>(bytes))
        return object({{"status","UNCHANGED"},{"frames",usable/frameBytes},{"rate",rate}});
    const auto folder=file.getParentDirectory();
    const auto dest=folder.getNonexistentChildFile(file.getFileNameWithoutExtension()+"-recovered",".wav");
    const juce::TemporaryFile staged(dest);
    {
        juce::FileOutputStream output(staged.getFile());
        const auto corrected=header(rate,usable,usable>static_cast<juce::int64>(UINT32_MAX)-(headerBytes-8));
        if(!output.openedOk()||!output.write(corrected.getData(),corrected.getSize()))
            throw std::runtime_error("Cannot write a recovered recording");
        std::vector<unsigned char> block(256*1024);
        for(juce::int64 written=0;written<usable;){
            if(cancelled)throw std::runtime_error("Recording recovery cancelled");
            const auto count=static_cast<int>(std::min<juce::int64>(block.size(),usable-written));
            if(input.read(block.data(),count)!=count)throw std::runtime_error("The recording changed while being read");
            for(int i=0;i<count;i+=sizeof(float)){
                const auto sample=std::bit_cast<float>(juce::ByteOrder::littleEndianInt(block.data()+i));
                if(!std::isfinite(sample))throw std::runtime_error("The recording contains invalid audio samples");
            }
            if(!output.write(block.data(),static_cast<std::size_t>(count)))
                throw std::runtime_error("Cannot write the recovered audio");
            written+=count;
        }
        output.flush();
        if(output.getStatus().failed())throw std::runtime_error("Cannot flush the recovered recording");
    }
    if(cancelled||file.getSize()!=originalSize||file.getLastModificationTime()!=modified)
        throw std::runtime_error("The recording changed or recovery was cancelled");
    publish(staged.getFile(),dest);
    return object({{"status","RECOVERED"},{"file",dest.getFullPathName()},{"rate",rate},
                   {"frames",usable/frameBytes},
                   {"checkpointFrames",checkpointKnown?juce::var(static_cast<juce::int64>(bytes/frameBytes)):juce::var{}},
                   {"discardedBytes",payload-usable}});
}
}
}
