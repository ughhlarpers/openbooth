#pragma once
#include <juce_core/juce_core.h>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace syzygy {
inline bool isM4aFile(const juce::File& file) {
    return file.getFileExtension().toLowerCase() == ".m4a";
}

struct M4aDecoded {
    juce::File pcm;
    juce::int64 frames = 0;
    double rate = 0;
    int channels = 0;
    double seconds = 0;
};

namespace m4a_detail {
inline juce::uint32 be32(const juce::uint8* p) {
    return (static_cast<juce::uint32>(p[0]) << 24) | (static_cast<juce::uint32>(p[1]) << 16)
         | (static_cast<juce::uint32>(p[2]) << 8) | static_cast<juce::uint32>(p[3]);
}
inline juce::int32 be32s(const juce::uint8* p) {
    return static_cast<juce::int32>(be32(p));
}
inline juce::uint64 be64(const juce::uint8* p) {
    juce::uint64 value = 0;
    for (int i = 0; i < 8; ++i) value = (value << 8) | p[i];
    return value;
}
inline juce::int64 be64s(const juce::uint8* p) {
    return static_cast<juce::int64>(be64(p));
}

struct Box {
    size_t start = 0, size = 0;
    char type[5]{};
};

inline bool fits(size_t offset, size_t length, size_t end) {
    return offset <= end && length <= end - offset;
}

struct ScratchPcm {
    juce::File file;
    bool keep = false;
    ~ScratchPcm() {
        if (!keep && file.existsAsFile()) file.deleteFile();
    }
};

inline bool nextBox(const juce::uint8* data, size_t end, size_t offset, Box& box) {
    if (!fits(offset, 8, end)) return false;
    const auto size32 = be32(data + offset);
    size_t total = size32, header = 8;
    if (size32 == 1) {
        if (!fits(offset, 16, end)) return false;
        total = static_cast<size_t>(be64(data + offset + 8));
        header = 16;
    } else if (size32 == 0) {
        total = end - offset;
    }
    if (total < header || !fits(offset, total, end)) return false;
    box.start = offset;
    box.size = total;
    std::memcpy(box.type, data + offset + 4, 4);
    box.type[4] = 0;
    return true;
}

struct RawEdit {
    bool empty = false;
    juce::int64 segmentDuration = 0;
    juce::int64 mediaTime = 0;
};

struct RawEdits {
    juce::uint32 movieTimescale = 0;
    juce::uint32 mediaTimescale = 0;
    juce::uint64 declaredAudioBytes = 0;
    juce::uint64 mdatBytes = 0;
    std::vector<std::pair<juce::uint64, juce::uint64>> mediaRanges;
    bool audioChunkOutsideMedia = false;
    std::vector<RawEdit> edits;
};

inline bool findBox(const juce::uint8* data, size_t start, size_t end, const char* type, Box& found, int depth = 0) {
    for (size_t offset = start; offset < end;) {
        Box box;
        if (!nextBox(data, end, offset, box)) return false;
        if (std::memcmp(box.type, type, 4) == 0) {
            found = box;
            return true;
        }
        if (depth < 6 && findBox(data, box.start + 8, box.start + box.size, type, found, depth + 1))
            return true;
        offset += box.size;
    }
    return false;
}

inline bool findDirectBox(const juce::uint8* data, size_t start, size_t end, const char* type, Box& found) {
    for (size_t offset = start; offset < end;) {
        Box box;
        if (!nextBox(data, end, offset, box)) return false;
        if (std::memcmp(box.type, type, 4) == 0) {
            found = box;
            return true;
        }
        offset += box.size;
    }
    return false;
}

inline RawEdits readEdits(const juce::File& file) {
    RawEdits result;
    juce::FileInputStream input(file);
    if (!input.openedOk()) return result;
    const auto fileSize = input.getTotalLength();
    juce::MemoryBlock moov;
    juce::int64 position = 0;
    while (position <= fileSize - 8) {
        input.setPosition(position);
        juce::uint8 header[16]{};
        if (input.read(header, 8) != 8) break;
        const auto size = be32(header);
        size_t total = size, headerSize = 8;
        if (size == 1) {
            if (input.read(header + 8, 8) != 8) break;
            total = static_cast<size_t>(be64(header + 8));
            headerSize = 16;
        } else if (size == 0) {
            total = static_cast<size_t>(fileSize - position);
        }
        if (total < headerSize || static_cast<juce::int64>(total) > fileSize - position) return result;
        if (std::memcmp(header + 4, "mdat", 4) == 0) {
            const auto payload = static_cast<juce::uint64>(total - headerSize);
            const auto start = static_cast<juce::uint64>(position + headerSize);
            result.mdatBytes += payload;
            result.mediaRanges.emplace_back(start, start + payload);
        }
        if (std::memcmp(header + 4, "moov", 4) == 0) {
            if (total > 64u * 1024u * 1024u) return result;
            moov.setSize(total - headerSize);
            input.setPosition(position + headerSize);
            if (input.read(moov.getData(), static_cast<int>(moov.getSize())) != static_cast<int>(moov.getSize()))
                return result;
        }
        position += static_cast<juce::int64>(total);
    }
    if (moov.isEmpty()) return result;

    const auto* data = static_cast<const juce::uint8*>(moov.getData());
    const auto end = moov.getSize();
    for (size_t top = 0; top < end;) {
        Box trak;
        if (!nextBox(data, end, top, trak)) break;
        if (std::memcmp(trak.type, "mvhd", 4) == 0 && trak.start + 8 < trak.start + trak.size) {
            const auto* p = data + trak.start + 8;
            const auto limit = trak.start + trak.size;
            if (*p == 1 && trak.start + 28 <= limit) result.movieTimescale = be32(p + 20);
            else if (*p == 0 && trak.start + 20 <= limit) result.movieTimescale = be32(p + 12);
        }
        if (std::memcmp(trak.type, "trak", 4) == 0) {
            bool audio = false;
            juce::uint32 mediaTimescale = 0;
            size_t mdiaStart = 0, mdiaEnd = 0;
            std::vector<RawEdit> edits;
            for (size_t o = trak.start + 8; o < trak.start + trak.size;) {
                Box child;
                if (!nextBox(data, trak.start + trak.size, o, child)) break;
                if (std::memcmp(child.type, "mdia", 4) == 0) {
                    mdiaStart = child.start + 8;
                    mdiaEnd = child.start + child.size;
                }
                if (std::memcmp(child.type, "edts", 4) == 0) {
                    for (size_t e = child.start + 8; e < child.start + child.size;) {
                        Box elst;
                        if (!nextBox(data, child.start + child.size, e, elst)) break;
                        if (std::memcmp(elst.type, "elst", 4) == 0 && elst.size >= 16) {
                            const auto* p = data + elst.start + 8;
                            const auto version = p[0];
                            const auto count = be32(p + 4);
                            const auto elstEnd = elst.start + elst.size;
                            size_t q = elst.start + 16;
                            for (juce::uint32 i = 0; i < count && q < elstEnd; ++i) {
                                RawEdit edit;
                                if (version == 1) {
                                    if (!fits(q, 20, elstEnd)) break;
                                    edit.segmentDuration = be64s(data + q);
                                    edit.mediaTime = be64s(data + q + 8);
                                    q += 20;
                                } else {
                                    if (!fits(q, 12, elstEnd)) break;
                                    edit.segmentDuration = be32(data + q);
                                    edit.mediaTime = be32s(data + q + 4);
                                    q += 12;
                                }
                                edit.empty = edit.mediaTime < 0;
                                edits.push_back(edit);
                            }
                        }
                        e += elst.size;
                    }
                }
                o += child.size;
            }
            for (size_t o = mdiaStart; o < mdiaEnd;) {
                Box child;
                if (!nextBox(data, mdiaEnd, o, child)) break;
                if (std::memcmp(child.type, "hdlr", 4) == 0 && child.size >= 20
                    && std::memcmp(data + child.start + 16, "soun", 4) == 0) audio = true;
                if (std::memcmp(child.type, "mdhd", 4) == 0) {
                    const auto* p = data + child.start + 8;
                    if (child.size > 8) {
                        if (*p == 1 && child.size >= 28) mediaTimescale = be32(p + 20);
                        else if (*p == 0 && child.size >= 20) mediaTimescale = be32(p + 12);
                    }
                }
                o += child.size;
            }
            if (audio) {
                result.mediaTimescale = mediaTimescale;
                result.edits = std::move(edits);
                Box stbl;
                if (findBox(data, mdiaStart, mdiaEnd, "stbl", stbl, 0)) {
                    Box stsz;
                    juce::uint32 sampleSize = 0, sampleCount = 0;
                    std::vector<juce::uint32> sampleSizes;
                    const bool haveStsz = findDirectBox(data, stbl.start + 8, stbl.start + stbl.size, "stsz", stsz)
                        && stsz.size >= 20;
                    if (haveStsz) {
                        const auto* p = data + stsz.start + 8;
                        sampleSize = be32(p + 4);
                        sampleCount = be32(p + 8);
                        juce::uint64 bytes = 0;
                        if (sampleSize != 0) {
                            bytes = static_cast<juce::uint64>(sampleSize) * sampleCount;
                        } else {
                            sampleSizes.reserve(static_cast<size_t>(juce::jmin<juce::uint64>(
                                sampleCount, (stsz.size - 20) / 4)));
                            const auto tableEnd = stsz.start + stsz.size;
                            for (juce::uint32 i = 0; i < sampleCount; ++i) {
                                const auto entry = stsz.start + 20 + static_cast<size_t>(i) * 4;
                                if (!fits(entry, 4, tableEnd)) {
                                    sampleSizes.clear();
                                    break;
                                }
                                const auto size = be32(data + entry);
                                sampleSizes.push_back(size);
                                bytes += size;
                            }
                        }
                        result.declaredAudioBytes = bytes;
                    }
                    Box stsc, stco, co64;
                    const bool haveStsc = findDirectBox(data, stbl.start + 8, stbl.start + stbl.size, "stsc", stsc)
                        && stsc.size >= 16;
                    const bool haveStco = findDirectBox(data, stbl.start + 8, stbl.start + stbl.size, "stco", stco)
                        && stco.size >= 16;
                    const bool haveCo64 = !haveStco
                        && findDirectBox(data, stbl.start + 8, stbl.start + stbl.size, "co64", co64)
                        && co64.size >= 16;
                    if (haveStsz && haveStsc && (haveStco || haveCo64) && !result.mediaRanges.empty()
                        && (sampleSize != 0 || sampleSizes.size() == sampleCount)) {
                        std::vector<std::pair<juce::uint32, juce::uint32>> runs;
                        const auto runCount = be32(data + stsc.start + 12);
                        bool tableOk = true;
                        for (juce::uint32 i = 0; i < runCount; ++i) {
                            const auto entry = stsc.start + 16 + static_cast<size_t>(i) * 12;
                            if (!fits(entry, 12, stsc.start + stsc.size)) {
                                tableOk = false;
                                break;
                            }
                            runs.emplace_back(be32(data + entry), be32(data + entry + 4));
                        }
                        const auto& offsets = haveStco ? stco : co64;
                        const auto chunkCount = be32(data + offsets.start + 12);
                        const auto entrySize = haveStco ? 4u : 8u;
                        juce::uint64 sample = 0;
                        if (tableOk && !runs.empty() && runs.front().first == 1) {
                            size_t run = 0;
                            for (juce::uint32 chunk = 1; chunk <= chunkCount && sample < sampleCount; ++chunk) {
                                while (run + 1 < runs.size() && runs[run + 1].first <= chunk) ++run;
                                const auto samples = runs[run].second;
                                if (samples == 0) {
                                    result.audioChunkOutsideMedia = true;
                                    break;
                                }
                                const auto take = static_cast<juce::uint32>(
                                    juce::jmin<juce::uint64>(samples, sampleCount - sample));
                                juce::uint64 bytes = 0;
                                if (sampleSize != 0) {
                                    bytes = static_cast<juce::uint64>(sampleSize) * take;
                                } else {
                                    for (juce::uint32 i = 0; i < take; ++i)
                                        bytes += sampleSizes[static_cast<size_t>(sample + i)];
                                }
                                const auto entry = offsets.start + 16
                                    + static_cast<size_t>(chunk - 1) * entrySize;
                                if (!fits(entry, entrySize, offsets.start + offsets.size)) {
                                    result.audioChunkOutsideMedia = true;
                                    break;
                                }
                                const auto offset = haveStco
                                    ? static_cast<juce::uint64>(be32(data + entry))
                                    : be64(data + entry);
                                bool inside = false;
                                for (const auto& range : result.mediaRanges) {
                                    if (offset >= range.first && offset <= range.second
                                        && bytes <= range.second - offset) {
                                        inside = true;
                                        break;
                                    }
                                }
                                if (!inside) {
                                    result.audioChunkOutsideMedia = true;
                                    break;
                                }
                                sample += take;
                            }
                            // Every declared sample must be covered by a chunk
                            // that resolves inside an mdat payload.
                            if (sample < sampleCount) result.audioChunkOutsideMedia = true;
                        }
                    }
                }
                return result;
            }
        }
        top += trak.size;
    }
    return result;
}

using MFStartupFn = HRESULT (STDAPICALLTYPE*)(ULONG, DWORD);
using MFCreateMediaTypeFn = HRESULT (STDAPICALLTYPE*)(IMFMediaType**);
using MFCreateSourceReaderFromURLFn = HRESULT (STDAPICALLTYPE*)(LPCWSTR, IMFAttributes*, IMFSourceReader**);

struct Api {
    HMODULE platform = nullptr;
    HMODULE reader = nullptr;
    MFStartupFn startup = nullptr;
    MFCreateMediaTypeFn createMediaType = nullptr;
    MFCreateSourceReaderFromURLFn createSourceReader = nullptr;
};

inline Api& mediaFoundation() {
    static Api api;
    static std::once_flag once;
    std::call_once(once, [] {
        if (juce::SystemStats::getEnvironmentVariable("SYZYGY_DISABLE_MEDIA_FOUNDATION", "") == "1")
            throw std::runtime_error("Media Foundation is unavailable on this Windows installation");
        api.platform = LoadLibraryW(L"mfplat.dll");
        if (api.platform == nullptr)
            throw std::runtime_error("Media Foundation is unavailable on this Windows installation");
        api.reader = LoadLibraryW(L"mfreadwrite.dll");
        if (api.reader == nullptr)
            throw std::runtime_error("Media Foundation is unavailable on this Windows installation");
        api.startup = reinterpret_cast<MFStartupFn>(GetProcAddress(api.platform, "MFStartup"));
        api.createMediaType = reinterpret_cast<MFCreateMediaTypeFn>(GetProcAddress(api.platform, "MFCreateMediaType"));
        api.createSourceReader = reinterpret_cast<MFCreateSourceReaderFromURLFn>(GetProcAddress(api.reader, "MFCreateSourceReaderFromURL"));
        if (api.startup == nullptr || api.createMediaType == nullptr || api.createSourceReader == nullptr)
            throw std::runtime_error("Media Foundation is unavailable on this Windows installation");
    });
    return api;
}
} // namespace m4a_detail

inline M4aDecoded decodeM4a(const juce::File& source, const juce::File& tempRoot,
                            const std::shared_ptr<std::atomic_bool>& cancelled,
                            juce::int64* reads, double* milliseconds, std::size_t pcmBudget=0) {
    M4aDecoded decoded;
    const auto started = juce::Time::getMillisecondCounterHiRes();
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);
    try {
        auto& mf = m4a_detail::mediaFoundation();
        static std::once_flag mfStartup;
        std::call_once(mfStartup, [&] {
            if (FAILED(mf.startup(MF_VERSION, 0)))
                throw std::runtime_error("Media Foundation is unavailable on this Windows installation");
        });
        using Microsoft::WRL::ComPtr;
        ComPtr<IMFSourceReader> reader;
        if (FAILED(mf.createSourceReader(source.getFullPathName().toWideCharPointer(), nullptr, &reader)))
            throw std::runtime_error("Media Foundation cannot open this M4A file");
        ComPtr<IMFMediaType> native;
        if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &native)))
            throw std::runtime_error("Media Foundation cannot read the M4A audio type");
        UINT32 nativeRate = 0, nativeChannels = 0;
        native->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &nativeRate);
        native->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &nativeChannels);
        if (nativeRate == 0 || nativeChannels == 0 || nativeChannels > 2)
            throw std::runtime_error("Unsupported M4A channel layout");
        ComPtr<IMFMediaType> type;
        if (FAILED(mf.createMediaType(&type))) throw std::runtime_error("Media Foundation type creation failed");
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, nativeRate);
        type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, nativeChannels);
        type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
        type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, nativeChannels * 4u);
        type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, nativeRate * nativeChannels * 4u);
        HRESULT hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, type.Get());
        bool floating = SUCCEEDED(hr);
        if (!floating) {
            type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, nativeChannels * 2u);
            type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, nativeRate * nativeChannels * 2u);
            if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, type.Get())))
                throw std::runtime_error("Media Foundation cannot produce PCM for this M4A file");
        }
        ComPtr<IMFMediaType> current;
        if (FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &current)))
            throw std::runtime_error("Media Foundation did not expose an audio type");
        UINT32 rate = 0, channels = 0, bits = 0, block = 0;
        current->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        current->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        current->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        current->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &block);
        GUID subtype{};
        if (FAILED(current->GetGUID(MF_MT_SUBTYPE, &subtype))
            || !IsEqualGUID(subtype, floating ? MFAudioFormat_Float : MFAudioFormat_PCM)
            || rate != nativeRate || channels != nativeChannels
            || bits != (floating ? 32u : 16u)
            || block != channels * (floating ? 4u : 2u))
            throw std::runtime_error("Media Foundation negotiated an unsupported M4A output type");
        if (rate == 0 || channels == 0 || channels > 2 || block == 0)
            throw std::runtime_error("Unsupported M4A output layout");
        if (!floating && bits != 16) throw std::runtime_error("Unsupported Media Foundation PCM depth");
        PROPVARIANT duration;
        PropVariantInit(&duration);
        hr = reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration);
        double seconds = 0.0;
        if (SUCCEEDED(hr)) {
            if (duration.vt == VT_UI8) seconds = static_cast<double>(duration.uhVal.QuadPart) / 1.0e7;
            else if (duration.vt == VT_I8) seconds = static_cast<double>(duration.hVal.QuadPart) / 1.0e7;
        }
        PropVariantClear(&duration);
        const auto maxFrames=pcmBudget?static_cast<juce::int64>(pcmBudget/(channels*sizeof(float))):100000000;
        const auto containerSamples=seconds*rate;
        if(!std::isfinite(containerSamples)||containerSamples<.5||containerSamples>=static_cast<double>(maxFrames)+.5)
            throw std::runtime_error("Unsupported M4A duration");
        const auto containerFrames=static_cast<juce::int64>(std::llround(containerSamples));

        const auto rawEdits = m4a_detail::readEdits(source);
        if (rawEdits.declaredAudioBytes > 0 && rawEdits.mdatBytes > 0
            && rawEdits.declaredAudioBytes > rawEdits.mdatBytes)
            throw std::runtime_error("M4A media data is truncated");
        if (rawEdits.audioChunkOutsideMedia)
            throw std::runtime_error("M4A audio chunk points outside media data");
        struct Segment { bool empty; juce::int64 mediaStart; juce::int64 frames; };
        std::vector<Segment> plan;
        if (!rawEdits.edits.empty()) {
            if (rawEdits.movieTimescale == 0 || rawEdits.mediaTimescale == 0)
                throw std::runtime_error("Unsupported M4A edit list");
            int normalSegments = 0;
            for (const auto& edit : rawEdits.edits) {
                const auto samples=edit.segmentDuration*static_cast<double>(rate)/rawEdits.movieTimescale;
                if(samples>=static_cast<double>(maxFrames)+.5)
                    throw std::runtime_error("Unsupported M4A duration");
                const auto frames=static_cast<juce::int64>(std::llround(samples));
                if (frames <= 0) continue;
                if (edit.empty) {
                    plan.push_back({true, 0, frames});
                } else {
                    if (++normalSegments > 1) throw std::runtime_error("Unsupported M4A edit list");
                    const auto mediaStart = static_cast<juce::int64>(std::llround(
                        edit.mediaTime * static_cast<double>(rate) / rawEdits.mediaTimescale));
                    plan.push_back({false, juce::jmax<juce::int64>(0, mediaStart), frames});
                }
            }
            if (normalSegments != 1) throw std::runtime_error("Unsupported M4A edit list");
        }
        if (plan.empty()) plan.push_back({false, 0, containerFrames});
        juce::int64 totalFrames = 0;
        for (const auto& segment : plan) {
            if (segment.frames > maxFrames - totalFrames)
                throw std::runtime_error("Unsupported M4A duration");
            totalFrames += segment.frames;
        }
        if (totalFrames <= 0 || totalFrames > maxFrames)
            throw std::runtime_error("Unsupported M4A duration");

        m4a_detail::ScratchPcm scratch{tempRoot.getNonexistentChildFile("decoded", ".f32")};
        juce::FileOutputStream output(scratch.file);
        if (!output.openedOk()) throw std::runtime_error("Cannot create private PCM file");
        juce::int64 written = 0;
        const auto writeZeros = [&](juce::int64 count) {
            std::vector<float> zeros(static_cast<size_t>(juce::jmin<juce::int64>(count, 8192)), 0.0f);
            while (count > 0) {
                const auto take = juce::jmin<juce::int64>(count, static_cast<juce::int64>(zeros.size()));
                for (UINT32 channel = 0; channel < channels; ++channel) {
                    const auto destination = (static_cast<juce::int64>(channel) * totalFrames + written) * static_cast<juce::int64>(sizeof(float));
                    if (!output.setPosition(destination)
                        || !output.write(zeros.data(), static_cast<size_t>(take) * sizeof(float)))
                        throw std::runtime_error("PCM disk write failed");
                }
                written += take;
                count -= take;
            }
        };
        for (const auto& segment : plan) {
            if (segment.empty) {
                writeZeros(segment.frames);
                continue;
            }
            juce::int64 decodedPosition = 0, remaining = segment.frames;
            while (remaining > 0) {
                if (cancelled && cancelled->load()) throw std::runtime_error("Load cancelled");
                DWORD flags = 0, streamIndex = 0;
                LONGLONG timestamp = 0;
                ComPtr<IMFSample> sample;
                hr = reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &streamIndex, &flags, &timestamp, &sample);
                if (FAILED(hr)) throw std::runtime_error("Media Foundation audio decode failed");
                if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
                if (!sample) continue;
                if (reads) ++*reads;
                ComPtr<IMFMediaBuffer> buffer;
                if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
                    throw std::runtime_error("Media Foundation sample conversion failed");
                BYTE* bytes = nullptr;
                DWORD length = 0;
                if (FAILED(buffer->Lock(&bytes, nullptr, &length))) throw std::runtime_error("Media Foundation sample lock failed");
                const auto count = static_cast<juce::int64>(length / block);
                const auto start = decodedPosition < segment.mediaStart
                    ? static_cast<juce::int64>(segment.mediaStart - decodedPosition) : 0;
                const auto take = start < count ? juce::jmin(count - start, remaining) : 0;
                if (take > 0) {
                    std::vector<float> left(static_cast<size_t>(take)), right(static_cast<size_t>(take));
                    for (juce::int64 i = 0; i < take; ++i) {
                        const auto index = static_cast<size_t>(start + i);
                        if (floating) {
                            const auto* samples = reinterpret_cast<const float*>(bytes);
                            left[static_cast<size_t>(i)] = samples[index * channels];
                            right[static_cast<size_t>(i)] = channels > 1 ? samples[index * channels + 1] : left[static_cast<size_t>(i)];
                        } else {
                            const auto* samples = reinterpret_cast<const juce::int16*>(bytes);
                            left[static_cast<size_t>(i)] = samples[index * channels] / 32768.0f;
                            right[static_cast<size_t>(i)] = channels > 1 ? samples[index * channels + 1] / 32768.0f : left[static_cast<size_t>(i)];
                        }
                    }
                    for (UINT32 channel = 0; channel < channels; ++channel) {
                        const auto destination = (static_cast<juce::int64>(channel) * totalFrames + written) * static_cast<juce::int64>(sizeof(float));
                        const auto& sourceSamples = channel == 0 ? left : right;
                        if (!output.setPosition(destination)
                            || !output.write(sourceSamples.data(), static_cast<size_t>(take) * sizeof(float)))
                            throw std::runtime_error("PCM disk write failed");
                    }
                    written += take;
                    remaining -= take;
                }
                decodedPosition += count;
                buffer->Unlock();
            }
            if (remaining > 0) throw std::runtime_error("M4A audio is truncated");
        }
        if (written != totalFrames) throw std::runtime_error("M4A decode length mismatch");
        output.flush();
        if (scratch.file.getSize() != totalFrames * channels * static_cast<juce::int64>(sizeof(float)))
            throw std::runtime_error("M4A decoded length mismatch");
        scratch.keep = true;
        decoded.pcm = scratch.file;
        decoded.frames = totalFrames;
        decoded.rate = rate;
        decoded.channels = static_cast<int>(channels);
        decoded.seconds = static_cast<double>(totalFrames) / rate;
    } catch (...) {
        if (uninitializeCom) CoUninitialize();
        throw;
    }
    if (uninitializeCom) CoUninitialize();
    if (milliseconds) *milliseconds = juce::Time::getMillisecondCounterHiRes() - started;
    return decoded;
}
} // namespace syzygy
#endif
