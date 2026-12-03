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
    const auto extension = file.getFileExtension().toLowerCase();
    return extension == ".m4a" || extension == ".aac";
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

inline bool nextBox(const juce::uint8* data, size_t end, size_t offset, Box& box) {
    if (offset + 8 > end) return false;
    const auto size32 = be32(data + offset);
    size_t total = size32, header = 8;
    if (size32 == 1) {
        if (offset + 16 > end) return false;
        total = static_cast<size_t>(be64(data + offset + 8));
        header = 16;
    } else if (size32 == 0) {
        total = end - offset;
    }
    if (total < header || offset + total > end) return false;
    box.start = offset;
    box.size = total;
    std::memcpy(box.type, data + offset + 4, 4);
    box.type[4] = 0;
    return true;
}

inline juce::int64 primingSamples(const juce::File& file, double rate) {
    juce::FileInputStream input(file);
    if (!input.openedOk()) return 0;
    const auto fileSize = input.getTotalLength();
    juce::MemoryBlock moov;
    juce::int64 position = 0;
    while (position + 8 <= fileSize) {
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
        if (total < headerSize || position + static_cast<juce::int64>(total) > fileSize) return 0;
        if (std::memcmp(header + 4, "moov", 4) == 0) {
            if (total > 64u * 1024u * 1024u) return 0;
            moov.setSize(total - headerSize);
            input.setPosition(position + headerSize);
            if (input.read(moov.getData(), static_cast<int>(moov.getSize())) != static_cast<int>(moov.getSize()))
                return 0;
            break;
        }
        position += static_cast<juce::int64>(total);
    }
    if (moov.isEmpty()) return 0;

    const auto* data = static_cast<const juce::uint8*>(moov.getData());
    const auto end = moov.getSize();
    for (size_t top = 0; top < end;) {
        Box trak;
        if (!nextBox(data, end, top, trak)) break;
        if (std::memcmp(trak.type, "trak", 4) == 0) {
            bool audio = false, found = false;
            juce::uint32 timescale = 0;
            juce::int64 mediaTime = -1;
            size_t mdiaStart = 0, mdiaEnd = 0;
            const auto parseEdts = [&](const Box& edts) {
                for (size_t e = edts.start + 8; e < edts.start + edts.size;) {
                    Box elst;
                    if (!nextBox(data, edts.start + edts.size, e, elst)) break;
                    if (std::memcmp(elst.type, "elst", 4) == 0 && elst.start + 16 <= elst.start + elst.size) {
                        const auto* p = data + elst.start + 8;
                        const auto version = p[0];
                        const auto count = be32(p + 4);
                        size_t q = elst.start + 16;
                        for (juce::uint32 i = 0; i < count && q < elst.start + elst.size; ++i) {
                            juce::int64 value = -1;
                            if (version == 1) {
                                if (q + 20 > elst.start + elst.size) break;
                                value = be64s(data + q + 8);
                                q += 20;
                            } else {
                                if (q + 8 > elst.start + elst.size) break;
                                value = be32s(data + q + 4);
                                q += 8;
                            }
                            if (value >= 0) { mediaTime = value; found = true; break; }
                        }
                    }
                    e += elst.size;
                }
            };
            for (size_t o = trak.start + 8; o < trak.start + trak.size;) {
                Box child;
                if (!nextBox(data, trak.start + trak.size, o, child)) break;
                if (std::memcmp(child.type, "mdia", 4) == 0) {
                    mdiaStart = child.start + 8;
                    mdiaEnd = child.start + child.size;
                }
                if (std::memcmp(child.type, "edts", 4) == 0) parseEdts(child);
                o += child.size;
            }
            for (size_t o = mdiaStart; o < mdiaEnd;) {
                Box child;
                if (!nextBox(data, mdiaEnd, o, child)) break;
                if (std::memcmp(child.type, "hdlr", 4) == 0 && child.start + 20 <= child.start + child.size
                    && std::memcmp(data + child.start + 16, "soun", 4) == 0) audio = true;
                if (std::memcmp(child.type, "mdhd", 4) == 0) {
                    const auto* p = data + child.start + 8;
                    const auto limit = child.start + child.size;
                    if (child.start + 8 < limit) {
                        if (*p == 1 && child.start + 28 <= limit) timescale = be32(p + 20);
                        else if (*p == 0 && child.start + 20 <= limit) timescale = be32(p + 12);
                    }
                }
                if (std::memcmp(child.type, "edts", 4) == 0) {
                    // edts is a child of trak, handled above.
                }
                o += child.size;
            }
            if (audio && found && timescale > 0) {
                return static_cast<juce::int64>(mediaTime * rate / timescale);
            }
        }
        top += trak.size;
    }
    return 0;
}
} // namespace m4a_detail

inline M4aDecoded decodeM4a(const juce::File& source, const juce::File& tempRoot,
                            const std::shared_ptr<std::atomic_bool>& cancelled,
                            juce::int64* reads, double* milliseconds) {
    M4aDecoded decoded;
    static std::once_flag mfOnce;
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);
    const auto started = juce::Time::getMillisecondCounterHiRes();
    try {
        std::call_once(mfOnce, [] {
            if (FAILED(MFStartup(MF_VERSION))) throw std::runtime_error("Media Foundation is unavailable");
        });
        using Microsoft::WRL::ComPtr;
        ComPtr<IMFSourceReader> reader;
        if (FAILED(MFCreateSourceReaderFromURL(source.getFullPathName().toWideCharPointer(), nullptr, &reader)))
            throw std::runtime_error("Media Foundation cannot open this AAC/M4A file");
        ComPtr<IMFMediaType> type;
        if (FAILED(MFCreateMediaType(&type))) throw std::runtime_error("Media Foundation type creation failed");
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        HRESULT hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, type.Get());
        bool floating = SUCCEEDED(hr);
        if (!floating) {
            type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, type.Get())))
                throw std::runtime_error("Media Foundation cannot produce PCM for this AAC/M4A file");
        }
        ComPtr<IMFMediaType> current;
        if (FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &current)))
            throw std::runtime_error("Media Foundation did not expose an audio type");
        UINT32 rate = 0, channels = 0, bits = 0, block = 0;
        current->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        current->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        current->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        current->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &block);
        if (rate == 0 || channels == 0 || channels > 2 || block == 0)
            throw std::runtime_error("Unsupported AAC/M4A channel layout");
        if (!floating && bits != 16 && bits != 32)
            throw std::runtime_error("Unsupported Media Foundation PCM depth");
        PROPVARIANT duration;
        PropVariantInit(&duration);
        hr = reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration);
        double seconds = 0.0;
        if (SUCCEEDED(hr)) {
            if (duration.vt == VT_UI8) seconds = static_cast<double>(duration.uhVal.QuadPart) / 1.0e7;
            else if (duration.vt == VT_I8) seconds = static_cast<double>(duration.hVal.QuadPart) / 1.0e7;
        }
        PropVariantClear(&duration);
        const auto frames = static_cast<juce::int64>(std::llround(seconds * rate));
        if (frames <= 0 || frames > 100000000) throw std::runtime_error("Unsupported AAC/M4A duration");
        const auto priming = m4a_detail::primingSamples(source, rate);
        const auto skip = juce::jlimit<juce::int64>(0, priming, frames);
        decoded.pcm = tempRoot.getNonexistentChildFile("decoded", ".f32");
        juce::FileOutputStream output(decoded.pcm);
        if (!output.openedOk()) throw std::runtime_error("Cannot create private PCM file");
        juce::int64 decodedPosition = 0, written = 0;
        while (written < frames) {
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
            const auto start = decodedPosition < skip ? static_cast<juce::int64>(skip - decodedPosition) : 0;
            const auto take = start < count && written < frames ? juce::jmin(count - start, frames - written) : 0;
            if (take > 0) {
                std::vector<float> left(static_cast<size_t>(take)), right(static_cast<size_t>(take));
                for (juce::int64 i = 0; i < take; ++i) {
                    const auto index = static_cast<size_t>(start + i);
                    if (floating) {
                        const auto* samples = reinterpret_cast<const float*>(bytes);
                        left[static_cast<size_t>(i)] = samples[index * channels];
                        right[static_cast<size_t>(i)] = channels > 1 ? samples[index * channels + 1] : left[static_cast<size_t>(i)];
                    } else if (bits == 16) {
                        const auto* samples = reinterpret_cast<const juce::int16*>(bytes);
                        left[static_cast<size_t>(i)] = samples[index * channels] / 32768.0f;
                        right[static_cast<size_t>(i)] = channels > 1 ? samples[index * channels + 1] / 32768.0f : left[static_cast<size_t>(i)];
                    } else {
                        const auto* samples = reinterpret_cast<const juce::int32*>(bytes);
                        left[static_cast<size_t>(i)] = samples[index * channels] / 2147483648.0f;
                        right[static_cast<size_t>(i)] = channels > 1 ? samples[index * channels + 1] / 2147483648.0f : left[static_cast<size_t>(i)];
                    }
                }
                for (int channel = 0; channel < channels; ++channel) {
                    const auto destination = (static_cast<juce::int64>(channel) * frames + written) * static_cast<juce::int64>(sizeof(float));
                    const auto& source = channel == 0 ? left : right;
                    if (!output.setPosition(destination)
                        || !output.write(source.data(), static_cast<size_t>(take) * sizeof(float)))
                        throw std::runtime_error("PCM disk write failed");
                }
                written += take;
            }
            decodedPosition += count;
            buffer->Unlock();
        }
        if (written < frames) throw std::runtime_error("Audio stream ended before its duration");
        output.flush();
        decoded.frames = frames;
        decoded.rate = rate;
        decoded.channels = static_cast<int>(channels);
        decoded.seconds = static_cast<double>(frames) / rate;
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
