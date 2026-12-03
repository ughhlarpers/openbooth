#pragma once
#include "EngineFileHost.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace syzygy {
// Acceptance/test state-file writer. The message thread captures a complete
// value snapshot and posts it; this one writer serializes and replaces the
// file, so a slow disk cannot block the UI. The queue is bounded and keeps
// the newest snapshots; older pending state is dropped, never reordered.
// Post the terminal snapshot before stop(); stop drains it to disk and joins.
class ProbeStateWriter {
public:
    struct Stats {
        juce::int64 calls = 0, failures = 0;
        double lastMs = 0, maxMs = 0, maxStartMs = 0, maxEndMs = 0;
        juce::int64 maxStartUnixMs = 0, maxEndUnixMs = 0;
    };
    static constexpr std::size_t pendingLimit = 2;

    explicit ProbeStateWriter(juce::File file, std::function<void(const juce::var&)> testHook = {})
        : target(std::move(file)), beforeWrite(std::move(testHook)), uiThread(std::this_thread::get_id()) {
        worker = std::thread([this] { run(); });
    }
    ~ProbeStateWriter() { stop(); }
    ProbeStateWriter(const ProbeStateWriter&) = delete;
    ProbeStateWriter& operator=(const ProbeStateWriter&) = delete;

    // JUCE var copies can alias live session objects. Take ownership of a
    // deep copy on the producer before a worker can read it.
    void post(const juce::var& value) {
        auto snapshot = value.clone();
        std::scoped_lock lock(mutex);
        if (stopping) return;
        if (auto* o = snapshot.getDynamicObject()) o->setProperty("probeSequence", ++sequence);
        if (pending.size() >= pendingLimit) pending.pop_front();
        pending.push_back(std::move(snapshot));
        wake.notify_one();
    }

    // Call after posting the terminal snapshot: drains it to disk and joins.
    // Returns false when no write completed or any write failed, including the
    // terminal replacement; callers use that to fail the probe run.
    bool stop() {
        {
            std::scoped_lock lock(mutex);
            stopping = true;
        }
        wake.notify_all();
        if (worker.joinable()) worker.join();
        std::scoped_lock lock(statsMutex);
        return counters.calls > 0 && counters.failures == 0;
    }

    Stats stats() const {
        std::scoped_lock lock(statsMutex);
        return counters;
    }

private:
    juce::var statsValue() const {
        std::scoped_lock lock(statsMutex);
        return object({{"scope", "completed prior writes"},
                       {"calls", counters.calls}, {"failures", counters.failures},
                       {"lastMs", counters.lastMs}, {"maxMs", counters.maxMs},
                       {"maxStartMs", counters.maxStartMs}, {"maxEndMs", counters.maxEndMs},
                       {"maxStartUnixMs", counters.maxStartUnixMs}, {"maxEndUnixMs", counters.maxEndUnixMs}});
    }

    void run() {
        for (;;) {
            juce::var snapshot;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stopping || !pending.empty(); });
                if (pending.empty()) {
                    if (stopping) return;
                    continue;
                }
                snapshot = std::move(pending.front());
                pending.pop_front();
            }
            if (auto* o = snapshot.getDynamicObject()) {
                o->setProperty("probeWrite", statsValue());
                o->setProperty("probeWriterOffUiThread", std::this_thread::get_id() != uiThread);
            }
            const auto began = juce::Time::getMillisecondCounterHiRes();
            const auto beganUnix = juce::Time::getCurrentTime().toMilliseconds();
            bool failed = false;
            try {
                if (beforeWrite) beforeWrite(snapshot);
                writeJson(target, snapshot);
            } catch (...) {
                failed = true;
            }
            const auto ended = juce::Time::getMillisecondCounterHiRes();
            const auto endedUnix = juce::Time::getCurrentTime().toMilliseconds();
            {
                std::scoped_lock lock(statsMutex);
                ++counters.calls;
                if (failed) ++counters.failures;
                counters.lastMs = ended - began;
                if (counters.lastMs > counters.maxMs) {
                    counters.maxMs = counters.lastMs;
                    counters.maxStartMs = began;
                    counters.maxEndMs = ended;
                    counters.maxStartUnixMs = beganUnix;
                    counters.maxEndUnixMs = endedUnix;
                }
            }
        }
    }

    juce::File target;
    std::function<void(const juce::var&)> beforeWrite;
    std::thread::id uiThread;
    std::thread worker;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::deque<juce::var> pending;
    bool stopping = false;
    juce::int64 sequence = 0;
    mutable std::mutex statsMutex;
    Stats counters;
};
} // namespace syzygy
