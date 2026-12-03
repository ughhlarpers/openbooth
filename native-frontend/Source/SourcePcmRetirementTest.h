#pragma once
#include "LiveEngine.h"

#if defined(SYZYGY_SOURCE_ONLY)
namespace syzygy {
struct SourcePcmRetirementTest {
    static juce::var run() {
        using std::chrono::milliseconds;
        constexpr int frames = 1 << 20;
        constexpr auto deckBytes = static_cast<juce::int64>(2 * frames * sizeof(float));
        const juce::TemporaryFile fixture(".f32");
        {
            juce::FileOutputStream stream(fixture.getFile());
            std::array<float, 4096> samples;
            samples.fill(.125f);
            for (int n = 0; n < 2 * frames; n += static_cast<int>(samples.size()))
                if (!stream.write(samples.data(), sizeof(samples)))
                    throw std::runtime_error("Cannot write the source PCM fixture");
            stream.flush();
        }

        std::atomic<unsigned> completedLoads{0}, successfulLoads{0}, controls{0};
        std::atomic<bool> keepControls{true};
        LiveEngine engine;
        const auto waitFor = [](auto&& condition, auto timeout) {
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            while (!condition() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(milliseconds(5));
            return condition();
        };
        engine.startSourceSoftware();
        for (int deck = 0; deck < 4; ++deck)
            engine.load(deck, fixture.getFile(), frames, 48000, 2, {}, [&](bool ok) {
                if (ok) ++successfulLoads;
                ++completedLoads;
            });
        const auto loaded = waitFor([&] { return completedLoads == 4; }, milliseconds(5000)) && successfulLoads == 4;
        const auto before = engine.sourcePcmResidentBytes();
        engine.send(object({{"t","param"},{"node","strip0"},{"name","fader"},{"value",1.0}}));
        engine.command(object({{"t","transport"},{"deck",0},{"pos",0.0},{"rate",1.0},{"playing",true}}));
        const auto playing = waitFor([&] {
            auto state = engine.snapshot();
            return state.decks[0].playing && state.decks[1].trackId > 0 && state.programmePeak > .01;
        }, milliseconds(2000));
        const auto startFrames = engine.snapshot().programmeFrames;
        queueControl(engine, keepControls, controls);
        const auto controlsStarted = waitFor([&] { return controls >= 2; }, milliseconds(2000));
        engine.unload(1);
        const auto observed = waitFor([&] {
            return controls >= 24 && engine.snapshot().decks[1].trackId == 0;
        }, milliseconds(2000));
        const auto controlCount = controls.load();
        const auto during = engine.sourcePcmResidentBytes();
        const auto busyState = engine.snapshot();
        const auto controlsContinued = waitFor([&] { return controls > controlCount; }, milliseconds(500));
        keepControls = false;
        const auto settled = waitFor([&] { return engine.sourcePcmResidentBytes() == deckBytes * 3; }, milliseconds(2000));
        const auto afterIdle = engine.sourcePcmResidentBytes();
        for (const int deck : {0, 2, 3}) engine.unload(deck);
        const auto allReleased = waitFor([&] { return engine.sourcePcmResidentBytes() == 0; }, milliseconds(2000));
        const auto afterEjectAll = engine.sourcePcmResidentBytes();
        const auto audioContinued = busyState.decks[0].playing && busyState.programmeFrames > startFrames
                                 && busyState.programmePeak > .01;
        const bool pass = loaded && playing && controlsStarted && observed && controlsContinued
                       && before == deckBytes * 4 && during == deckBytes * 3
                       && settled && allReleased && audioContinued && busyState.error.isEmpty();
        return object({{"status",pass?"PASS":"FAIL"},{"loaded",loaded},{"playing",playing},{"ejectObserved",observed},
                       {"controlsAtMeasurement",static_cast<int>(controlCount)},{"controlsContinued",controlsContinued},
                       {"residentBefore",before},{"residentDuringControls",during},{"residentAfterIdle",afterIdle},
                       {"residentAfterEjectAll",afterEjectAll},{"audioContinued",audioContinued},
                       {"programmeFramesAdvanced",busyState.programmeFrames-startFrames},
                       {"error",busyState.error},{"audioDeviceOpened",false}});
    }

private:
    static void queueControl(LiveEngine& engine, const std::atomic<bool>& keepControls,
                             std::atomic<unsigned>& controls) {
        engine.enqueue([&engine,&keepControls,&controls] {
            if (!keepControls) return;
            engine.writeJson(object({{"t","param"},{"node","strip0"},{"name","trim"},
                                    {"value",controls % 2 == 0 ? .8 : 1.0}}));
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            // Keep the writer queue populated even if the test caller is descheduled.
            queueControl(engine, keepControls, controls);
            ++controls;
        });
    }
};
}
#endif
