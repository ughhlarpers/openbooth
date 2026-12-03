#pragma once
#include "EngineFileHost.h"
#include "ControlJournal.h"
#include <array>
#include <optional>

namespace syzygy {
// Absent means use the library cue. An engaged, null var is a local deletion.
using SoloCues = std::array<std::optional<juce::var>, 8>;

inline juce::File soloCueFolder(const juce::String& identity)
{
    if (identity.length() != 64 || !identity.containsOnly("0123456789abcdef"))
        return {};
    const auto home = juce::SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME", "");
    const auto profile = home.isEmpty() ? juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                        : juce::File(home);
    return profile.getChildFile("SyzygyNativePreview/solo-cues-v1").getChildFile(identity);
}

inline bool validSoloCue(const juce::var& cue, double duration)
{
    if (cue.isVoid()) return true;
    const auto inTrack = [duration](const juce::var& value) {
        const double seconds = value;
        return eventNumber(value) && std::isfinite(seconds) && seconds >= 0 && seconds <= duration;
    };
    if (!cue.isObject() || !inTrack(cue["timeSec"]) || !cue["comment"].isString()
        || cue["comment"].toString().length() > 512 || !cue["color"].isObject())
        return false;
    for (const auto* channel : {"r", "g", "b"})
    {
        const auto value = cue["color"][channel];
        if (!eventNumber(value) || static_cast<double>(value) < 0 || static_cast<double>(value) > 255
            || static_cast<double>(value) != std::floor(static_cast<double>(value)))
            return false;
    }
    const auto end = cue["loopTimeSec"];
    return end.isVoid() || (inTrack(end) && static_cast<double>(end) > static_cast<double>(cue["timeSec"]));
}

inline juce::File soloCueFile(const juce::File& folder, size_t slot)
{
    return folder.getChildFile(juce::String(static_cast<int>(slot + 1)) + ".json");
}

inline SoloCues readSoloCues(const juce::File& folder, double duration)
{
    SoloCues result;
    if (folder == juce::File{} || !folder.isDirectory()) return result;
    for (size_t slot = 0; slot < result.size(); ++slot)
    {
        const auto file = soloCueFile(folder, slot);
        if (!file.existsAsFile() || file.getSize() > 8192) continue;
        try {
            const auto record = readJson(file);
            if (record.isObject() && record.hasProperty("cue") && validSoloCue(record["cue"], duration))
                result[slot] = record["cue"];
        } catch (const std::exception&) {}
    }
    return result;
}

inline void writeSoloCue(const juce::File& folder, size_t slot, const juce::var& cue)
{
    if (folder.createDirectory().failed()) throw std::runtime_error("Cannot create the hot cue folder");
    juce::TemporaryFile staged(soloCueFile(folder, slot));
    writeJson(staged.getFile(), object({{"cue", cue}}));
    if (!staged.overwriteTargetFileWithTemporary())
        throw std::runtime_error("Cannot replace the saved hot cue");
}
}
