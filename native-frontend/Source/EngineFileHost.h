#pragma once
#include <juce_core/juce_core.h>
#include <juce_cryptography/juce_cryptography.h>
#include <cmath>
#if defined(SYZYGY_SOURCE_ONLY)
#include "../Engine/FiniteRenderer.h"
#endif

// Deliberately finite file modes only. An incomplete engine invocation opens a
// device, so live-mode arguments can never pass through this migration adapter.
namespace syzygy {
inline juce::String fileHash(const juce::File& file) {
    juce::FileInputStream stream(file);
    if (!stream.openedOk()) throw std::runtime_error("Cannot read file for SHA256");
    // JUCE's SHA256 reads one 64-byte block at a time. Read ahead so those
    // blocks don't each require a filesystem call.
    const auto length = stream.getTotalLength();
    juce::BufferedInputStream buffered(stream, 256 * 1024);
    const auto hash = juce::SHA256(buffered, length);
    if (stream.getStatus().failed() || buffered.getPosition() != length
        || stream.getTotalLength() != length)
        throw std::runtime_error("Cannot read complete file for SHA256");
    return hash.toHexString();
}
inline juce::var readJson(const juce::File& file) {
    juce::var value;
    auto result = juce::JSON::parse(file.loadFileAsString(), value);
    if (result.failed()) throw std::runtime_error(result.getErrorMessage().toStdString());
    return value;
}
inline void writeJson(const juce::File& file, const juce::var& value) {
    if (!file.replaceWithText(juce::JSON::toString(value)))
        throw std::runtime_error("Cannot write JSON");
}
inline juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
    auto* result = new juce::DynamicObject();
    for (const auto& [name, value] : fields) result->setProperty(name, value);
    return juce::var(result);
}
class EngineFileHost {
public:
   #if defined(SYZYGY_SOURCE_ONLY)
    static constexpr bool sourceOnly=true;
   #else
    static constexpr bool sourceOnly=false;
   #endif
    explicit EngineFileHost(juce::File executable) : engine(std::move(executable)) {
       #if !defined(SYZYGY_SOURCE_ONLY)
       #if JUCE_WINDOWS
        constexpr auto expected = "b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f";
       #else
        constexpr auto expected = "3fc80be11996a8baa4d441474c65a3a6a943d62b66dc24601a13346b6fa83a8c";
       #endif
        if (fileHash(engine) != expected) throw std::runtime_error("Engine hash does not match preserved baseline");
       #endif
    }
    juce::var render(const juce::String& mode, const juce::File& config, const juce::File& output) {
        if (mode != "offline" && mode != "processor") throw std::runtime_error("File modes only");
        const auto json = readJson(config);
        const double frames = json["frames"], channels = json["channels"];
        if (!std::isfinite(frames) || frames < 1 || frames > 100000000 || frames != std::floor(frames)
            || !std::isfinite(channels) || channels < 1 || channels > 16 || channels != std::floor(channels))
            throw std::runtime_error("Invalid finite render dimensions");
        if (output.exists()) throw std::runtime_error("Output exists; choose a new path");
       #if defined(SYZYGY_SOURCE_ONLY)
        if(mode!="offline")throw std::runtime_error("Source-only build supports finite deck rendering");
        renderFiniteFile(config,output);
       #else
        juce::ChildProcess process;
        if (!process.start(juce::StringArray{engine.getFullPathName(), "--" + mode,
                config.getFullPathName(), output.getFullPathName()}, 0))
            throw std::runtime_error("Cannot start native file renderer");
        // Output capture is disabled for finite file jobs. There is no stdout
        // pipe to fill, nor a blocking read that could defeat this deadline.
        if (!process.waitForProcessToFinish(30000)) {
            process.kill(); throw std::runtime_error("Native file render timed out");
        }
        if (process.getExitCode() != 0) throw std::runtime_error("Native file render failed");
       #endif
        if (output.getSize() != static_cast<juce::int64>(frames * channels * 4))
            throw std::runtime_error("Incorrect rendered PCM size");
        juce::FileInputStream samples(output);
        while (!samples.isExhausted()) if (!std::isfinite(samples.readFloat()))
            throw std::runtime_error("Non-finite rendered PCM");
        return object({{"sha256", fileHash(output)}, {"bytes", output.getSize()}, {"audioDeviceOpened", false}});
    }
private:
    juce::File engine;
};
}
