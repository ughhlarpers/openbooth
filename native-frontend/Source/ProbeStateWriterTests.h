#pragma once
#include "ProbeStateWriter.h"

namespace syzygy {
// Regression for the acceptance-probe writer. A deliberately slow writer must
// not hold the posting thread, and the terminal snapshot must still reach disk.
inline juce::var probeStateWriterTests(const juce::File& output) {
    const auto target = output.withFileExtension("probe-state.json").getNonexistentSibling();
    constexpr int slowWriteMs = 250;
    double maxPostMs = 0, postLoopMs = 0;
    int posts = 0;
    ProbeStateWriter::Stats stats;
    {
        ProbeStateWriter writer(target, [slowWriteMs](const juce::var&) { juce::Thread::sleep(slowWriteMs); });
        const auto begin = juce::Time::getMillisecondCounterHiRes();
        for (int i = 1; i <= 20; ++i) {
            const auto postStart = juce::Time::getMillisecondCounterHiRes();
            writer.post(object({{"status", "RUNNING"}, {"commandId", i}}));
            maxPostMs = juce::jmax(maxPostMs, juce::Time::getMillisecondCounterHiRes() - postStart);
            ++posts;
            juce::Thread::sleep(5);
        }
        auto aliased = object({{"message", "original"}});
        writer.post(object({{"status", "CAPTURED"}, {"commandId", 21}, {"details", juce::Array<juce::var>{aliased}}}));
        aliased.getDynamicObject()->setProperty("message", "mutated after posting");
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
    const auto* details = record["details"].getArray();
    const bool isolated = details && details->size() == 1 && (*details)[0]["message"].toString() == "original";

    juce::Array<juce::var> errors;
    if (!readable) errors.add("final report missing or unreadable");
    if (finalStatus != "CAPTURED") errors.add("final report did not carry the terminal status");
    if (finalCommand != 21) errors.add("final report lost the latest numbered command");
    if (finalSequence != posts) errors.add("final report lost a posted snapshot");
    if (!offUi) errors.add("final report was written on the UI thread");
    if (!isolated) errors.add("the report retained a mutable nested object from the producer");
    if (maxPostMs > 100.) errors.add("posting blocked on the slow writer");
    if (stats.calls == 0 || stats.calls >= posts) errors.add("slow writer did not coalesce snapshots");
    if (stats.maxMs < slowWriteMs * .8) errors.add("write was not measurably slow");
    if (stats.failures != 0) errors.add("writer reported a failed replacement");
    if (postLoopMs > 500.) errors.add("UI loop was held up");
    if (record["probeWrite"]["scope"].toString() != "completed prior writes")
        errors.add("timing counters are not labelled as completed prior writes");

    return object({{"status", errors.isEmpty() ? "PASS" : "FAIL"},
                   {"maxPostMs", maxPostMs},
                   {"postLoopMs", postLoopMs},
                   {"posts", posts},
                   {"slowWriteMs", slowWriteMs},
                   {"writeTimingScope", "completed prior writes"},
                   {"writes", stats.calls},
                   {"writeMaxMs", stats.maxMs},
                   {"writeFailures", stats.failures},
                   {"finalStatus", finalStatus},
                   {"finalCommandId", finalCommand},
                   {"finalSequence", finalSequence},
                   {"writerOffUiThread", offUi},
                   {"snapshotIsolated", isolated},
                   {"target", target.getFullPathName()},
                   {"errors", errors}});
}

// Terminal-write failure path. The first replacement succeeds; the target is
// then replaced by a directory so the terminal replacement must fail. The probe
// mode maps that failure to a nonzero process exit, so the harness can assert it.
inline juce::var probeStateWriterFailureTest(const juce::File& requestedTarget, const juce::File& diagnostic) {
    const auto target = requestedTarget.getNonexistentSibling();
    target.getParentDirectory().createDirectory();
    bool earlyWritten = false, blocked = false, stopped = false;
    ProbeStateWriter::Stats stats;
    {
        ProbeStateWriter writer(target);
        writer.post(object({{"status", "RUNNING"}, {"commandId", 1}}));
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.;
        while (juce::Time::getMillisecondCounterHiRes() < deadline && writer.stats().calls == 0)
            juce::Thread::sleep(5);
        earlyWritten = writer.stats().calls > 0 && writer.stats().failures == 0;
        target.deleteFile();
        blocked = target.createDirectory().wasOk();
        writer.post(object({{"status", "CAPTURED"}, {"commandId", 2}}));
        stopped = writer.stop();
        stats = writer.stats();
    }
    const bool terminalFailed = earlyWritten && blocked && !stopped && stats.failures >= 1;
    const auto result = object({{"status", terminalFailed ? "PASS" : "FAIL"},
                                {"terminalWriteFailed", terminalFailed},
                                {"earlyWriteSucceeded", earlyWritten},
                                {"blockedTargetIsDirectory", blocked},
                                {"writerReturnedOk", stopped},
                                {"writes", stats.calls},
                                {"failures", stats.failures},
                                {"timingScope", "completed prior writes"},
                                {"target", target.getFullPathName()}});
    diagnostic.getParentDirectory().createDirectory();
    writeJson(diagnostic, result);
    return result;
}
} // namespace syzygy
