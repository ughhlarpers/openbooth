#pragma once
#include "ProbeStateWriter.h"

namespace syzygy {
// Regression for the acceptance-probe writer. A deliberately slow writer must
// not hold the posting thread, and the terminal snapshot must still reach disk.
inline juce::var probeStateWriterTests(const juce::File& output) {
    const auto target = output.withFileExtension("probe-state.json");
    target.deleteFile();
    constexpr int slowWriteMs = 250;
    double maxPostMs = 0, postLoopMs = 0;
    int posts = 0;
    ProbeStateWriter::Stats stats;
    {
        ProbeStateWriter writer(target, [slowWriteMs] { juce::Thread::sleep(slowWriteMs); });
        const auto begin = juce::Time::getMillisecondCounterHiRes();
        for (int i = 1; i <= 20; ++i) {
            const auto postStart = juce::Time::getMillisecondCounterHiRes();
            writer.post(object({{"status", "RUNNING"}, {"commandId", i}}));
            maxPostMs = juce::jmax(maxPostMs, juce::Time::getMillisecondCounterHiRes() - postStart);
            ++posts;
            juce::Thread::sleep(5);
        }
        writer.post(object({{"status", "CAPTURED"}, {"commandId", 21}}));
        ++posts;
        postLoopMs = juce::Time::getMillisecondCounterHiRes() - begin;
        writer.stop();
        stats = writer.stats();
    }

    juce::var record;
    bool readable = false;
    try {
        record = readJson(target);
        readable = record.isObject();
    } catch (...) {
    }
    const auto finalStatus = record["status"].toString();
    const auto finalCommand = static_cast<int>(static_cast<double>(record["commandId"]));
    const auto finalSequence = static_cast<juce::int64>(static_cast<double>(record["probeSequence"]));
    const bool offUi = static_cast<bool>(record["probeWriterOffUiThread"]);

    juce::Array<juce::var> errors;
    if (!readable) errors.add("final report missing or unreadable");
    if (finalStatus != "CAPTURED") errors.add("final report did not carry the terminal status");
    if (finalCommand != 21) errors.add("final report lost the latest numbered command");
    if (finalSequence != posts) errors.add("final report lost a posted snapshot");
    if (!offUi) errors.add("final report was written on the UI thread");
    if (maxPostMs > 100.) errors.add("posting blocked on the slow writer");
    if (stats.calls == 0 || stats.calls >= posts) errors.add("slow writer did not coalesce snapshots");
    if (stats.maxMs < slowWriteMs * .8) errors.add("write was not measurably slow");
    if (stats.failures != 0) errors.add("writer reported a failed replacement");
    if (postLoopMs > 500.) errors.add("UI loop was held up");

    return object({{"status", errors.isEmpty() ? "PASS" : "FAIL"},
                   {"maxPostMs", maxPostMs},
                   {"postLoopMs", postLoopMs},
                   {"posts", posts},
                   {"slowWriteMs", slowWriteMs},
                   {"writes", stats.calls},
                   {"writeMaxMs", stats.maxMs},
                   {"writeFailures", stats.failures},
                   {"finalStatus", finalStatus},
                   {"finalCommandId", finalCommand},
                   {"finalSequence", finalSequence},
                   {"writerOffUiThread", offUi},
                   {"target", target.getFullPathName()},
                   {"errors", errors}});
}
} // namespace syzygy
