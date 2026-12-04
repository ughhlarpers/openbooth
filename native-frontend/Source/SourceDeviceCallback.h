#pragma once
#include "../Engine/SourceOutputRouter.h"
#include "../Engine/SourceFrameClock.h"
#include "ProgrammeRecorder.h"
#include "ProgrammeOutput.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <cmath>

namespace syzygy {
inline std::unique_ptr<juce::AudioIODeviceType> sourceAudioDeviceType() {
   #if JUCE_WINDOWS
    return std::unique_ptr<juce::AudioIODeviceType>(
        juce::AudioIODeviceType::createAudioIODeviceType_WASAPI(juce::WASAPIDeviceMode::shared));
   #elif JUCE_MAC
    return std::unique_ptr<juce::AudioIODeviceType>(juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio());
   #else
    return {};
   #endif
}

inline juce::var sourceDeviceConfiguration(const juce::String& backend,double rate,
                                           int bufferFrames,int outputLatencyFrames){
    return object({
        {"backend",backend},
        {"buffer_frames",bufferFrames>0?juce::var(bufferFrames):juce::var{}},
        {"latency_ms",std::isfinite(rate)&&rate>0&&outputLatencyFrames>0
            ?juce::var(outputLatencyFrames*1000./rate):juce::var{}}
    });
}

class SourceDeviceCallback final : public juce::AudioIODeviceCallback {
public:
    struct Report {
        std::array<experimental::SourcePlayback::Position,4> positions;
        std::uint64_t frames = 0, renderedFrame = 0;
        juce::int64 stamp = 0;
        experimental::SourceFrameClock clock;
        double programme = 0, mains = 0, phones = 0;
        std::array<float,4> channelPeaks{},channelInputs{};
        std::uint64_t diskMissedBlocks=0;
    };

    SourceDeviceCallback(experimental::SourcePlayback& playback, int outputs, double sampleRate,
                         ProgrammeRecorder& recorder, ProgrammeOutput& feed)
        : engine(playback), route(playback,outputs), channels(outputs), rate(sampleRate),
          record(recorder), programme(feed) {}

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override {
        checkDeviceFormat(device->getCurrentSampleRate(),
                          device->getActiveOutputChannels().countNumberOfSetBits(),
                          device->getCurrentBufferSizeSamples());
    }
    void checkDeviceFormat(double deviceRate,int outputChannels,int bufferFrames) noexcept {
        if(deviceRate!=rate||outputChannels!=channels) noteFault(Fault::formatChanged);
        else if(bufferFrames<=0||static_cast<std::size_t>(bufferFrames)>experimental::SourceOutputRouter::maxFrames)
            noteFault(Fault::unsupportedBuffer);
    }
    void audioDeviceStopped() override { noteFault(Fault::stopped); }
    void audioDeviceError(const juce::String&) override { noteFault(Fault::driverError); }

    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* output, int outputs,
                                         int frames, const juce::AudioIODeviceCallbackContext&) override {
        const auto now=std::chrono::steady_clock::now().time_since_epoch();
        renderAt(output,outputs,frames,std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
    }

    // Test output supplies the synthetic callback's intended cadence. The
    // device callback above retains its measured local monotonic timestamp.
    void renderAt(float* const* output,int outputs,int frames,juce::int64 began) {
        if(fault.load()!=Fault::none){
            experimental::SourceOutputRouter::clear(output,outputs,frames);
            return;
        }
        if(!route.process(output,outputs,frames)){
            noteFault(Fault::renderRejected);
            return;
        }
        // The existing pre-output taps use bounded SPSC buffers. Their
        // consumer threads poll. Do not signal a waitable event from here.
        record.push(route.programme(0),route.programme(1),frames,false);
        programme.push(route.programme(0),route.programme(1),frames,false);
        const auto timing=engine.snapshot();
        const auto stamp=began+static_cast<juce::int64>((frames+timing.bufferedFrames)*1e9/rate);
        const experimental::SourceFrameClock clock{began,timing.deliveredFrame-static_cast<std::uint64_t>(frames),rate};
        reports.push({engine.generatedPositions(),timing.deliveredFrame,timing.renderedFrame,stamp,clock,
                      peak(route.programme(0),route.programme(1),frames),
                      peak(output[0],output[1],frames),channels==4?peak(output[2],output[3],frames):0,
                      engine.postLevelPeaks(),engine.preLevelPeaks(),engine.diskMissedBlocks()});
    }

    bool pop(Report& report) noexcept { return reports.pop(report); }
    const char* faultMessage() const noexcept {
        switch(fault.load()){
            case Fault::none: return nullptr;
            case Fault::stopped: return "Audio output stopped.";
            case Fault::formatChanged: return "The output sample rate or channel count changed.";
            case Fault::unsupportedBuffer: return "The output buffer size is unsupported.";
            case Fault::driverError: return "The audio driver reported an error.";
            case Fault::renderRejected: return "Audio rendering stopped after an invalid output block.";
        }
        return nullptr;
    }

private:
    enum class Fault { none, stopped, formatChanged, unsupportedBuffer, driverError, renderRejected };
    static_assert(std::atomic<Fault>::is_always_lock_free);
    void noteFault(Fault reason) noexcept {
        // The driver can report a stop after an error. Keep the earlier cause.
        auto expected=Fault::none;
        fault.compare_exchange_strong(expected,reason);
    }
    experimental::SourcePlayback& engine;
    experimental::SourceOutputRouter route;
    const int channels;
    const double rate;
    ProgrammeRecorder& record;
    ProgrammeOutput& programme;
    experimental::RenderHandoff<Report,64> reports;
    std::atomic<Fault> fault{Fault::none};

    static double peak(const float* left,const float* right,int frames) noexcept {
        float value=0;
        for(int i=0;i<frames;++i)value=std::max({value,std::abs(left[i]),std::abs(right[i])});
        return value;
    }
};
}
