#pragma once
#include "LiveEngine.h"

#if defined(SYZYGY_SOURCE_ONLY)
namespace syzygy {
struct SourcePreparationTest {
    static juce::var run() {
        constexpr int smallFrames = 1 << 18;
        constexpr int largeFrames = 1 << 24;
        constexpr std::size_t mib=1024*1024;
        static_assert(LiveEngine::sourcePcmBudgetForMemory(0)==512*mib);
        static_assert(LiveEngine::sourcePcmBudgetForMemory(4096)==512*mib);
        static_assert(LiveEngine::sourcePcmBudgetForMemory(8192)==1024*mib);
        static_assert(LiveEngine::sourcePcmBudgetForMemory(16384)==2048*mib);
        static_assert(LiveEngine::sourcePcmBudgetForMemory(65536)==2048*mib);
        const bool adaptiveTrackLimit=[]{
            for(const auto ram:{4096,8192,16384}){
                const auto budget=LiveEngine::sourcePcmBudgetForMemory(ram);
                const auto stereoLimit=static_cast<juce::int64>(budget/(2*sizeof(float)));
                if(LiveEngine::sourceFormatError(stereoLimit,192000,2,budget)
                    ||!LiveEngine::sourceFormatError(stereoLimit+1,192000,2,budget))return false;
            }
            return true;
        }();
        const bool sourceDimensions=adaptiveTrackLimit&&!LiveEngine::sourceFormatError(4,8000,1)
            &&LiveEngine::sourceFormatError(3,48000,1)
            &&LiveEngine::sourceFormatError(4,7999,1)
            &&LiveEngine::sourceFormatError(4,192001,2)
            &&LiveEngine::sourceFormatError(4,48000,3)
            &&LiveEngine::sourceFormatError(4,std::numeric_limits<double>::quiet_NaN(),2);
        const juce::TemporaryFile shortPcm(".f32"), large(".f32"), invalid(".f32");
        writeFixture(shortPcm.getFile(), smallFrames, false);
        writeFixture(large.getFile(), largeFrames, false);
        writeFixture(invalid.getFile(), 32, true);

        std::atomic<int> initial{0}, prepared{0}, invalidResult{0}, obsolete{0}, winner{0}, stopped{0}, restarted{0};
        std::atomic<juce::int64> controlNs{0}, preparedNs{0};
        LiveEngine engine;
        engine.startSourceSoftware();
        load(engine, 0, shortPcm.getFile(), smallFrames, initial);
        const auto initialOk = waitFor([&] { return initial == 1 && engine.snapshot().decks[0].trackId > 0; });
        engine.send(controls(1.0));
        engine.command(object({{"t","transport"},{"deck",0},{"pos",0.0},{"rate",1.0},{"playing",true}}));
        const auto played = waitFor([&] { return engine.snapshot().programmePeak > .01; });
        const auto before = engine.snapshot();
        const auto sentNs = LiveEngine::monoNs();
        engine.load(1, large.getFile(), largeFrames, 48000, 2, {}, [&](bool ok) {
            preparedNs = LiveEngine::monoNs();
            prepared = ok ? 1 : -1;
        });
        engine.enqueue([&] {
            engine.writeJson(controls(.75));
            controlNs = LiveEngine::monoNs();
        });
        juce::int64 outputNs=0;
        waitFor([&] {
            const auto state=engine.snapshot();
            if(!outputNs&&state.programmeFrames>before.programmeFrames&&state.programmePeak>.01
                &&state.programmePeak<before.programmePeak*.9)outputNs=LiveEngine::monoNs();
            return outputNs>0||prepared!=0;
        });
        const auto bothCompleted = waitFor([&] { return controlNs > 0 && prepared != 0; });
        const auto continued = engine.snapshot();
        const auto present = waitFor([&] { return engine.snapshot().decks[1].trackId > 0; });
        const auto id = engine.expectedTrackId(1);
        load(engine, 1, invalid.getFile(), 32, invalidResult);
        const auto preserved = waitFor([&] { return invalidResult != 0; }) && invalidResult == -1
                            && id > 0 && engine.expectedTrackId(1) == id && engine.snapshot().decks[1].trackId == id;

        // Supersede during submission and require only the latest generation on deck 2.
        load(engine, 2, large.getFile(), largeFrames, obsolete);
        const auto replacingInFlight = waitFor([&] { return engine.sourcePcmPreparingDeck()==2 || obsolete!=0; })
                                     && obsolete==0 && engine.sourcePcmPreparingDeck()==2;
        engine.unload(2);
        load(engine, 2, shortPcm.getFile(), smallFrames, winner);
        const auto replacement = waitFor([&] {
            const auto state = engine.snapshot();
            return obsolete != 0 && winner == 1 && state.decks[2].trackId == engine.expectedTrackId(2)
                && state.decks[2].trackId > 0;
        }) && obsolete == -1;

        // Exercise close with a queued/in-progress load, then restart a clean source graph.
        load(engine, 3, large.getFile(), largeFrames, stopped);
        const auto stoppingInFlight = waitFor([&] { return engine.sourcePcmPreparingDeck()==3 || stopped!=0; })
                                    && stopped==0 && engine.sourcePcmPreparingDeck()==3;
        engine.stop();
        const auto stopClean = stopped == -1 && engine.sourcePcmResidentBytes() == 0;
        engine.startSourceSoftware();
        load(engine, 3, shortPcm.getFile(), smallFrames, restarted);
        const auto restartClean = waitFor([&] { return restarted == 1 && engine.snapshot().decks[3].trackId > 0; });
        engine.stop();
        const auto retirement = replacementAfterRetirement(shortPcm.getFile(),smallFrames);
        const auto controlBeforeInstall = bothCompleted && controlNs < preparedNs;
        const auto outputBeforeInstall = outputNs>0 && outputNs<preparedNs;
        const auto pass = sourceDimensions && initialOk && played && bothCompleted && prepared == 1 && controlBeforeInstall && outputBeforeInstall
            && continued.decks[0].playing && continued.programmePeak > .01 && continued.error.isEmpty()
            && present && preserved && replacingInFlight && replacement && stoppingInFlight && stopClean && restartClean
            && static_cast<bool>(retirement["pass"]);
        return object({{"status",pass?"PASS":"FAIL"},{"sourceDimensions",sourceDimensions},{"controlBeforeInstall",controlBeforeInstall},
            {"controlMs",controlNs>0?(controlNs-sentNs)*1e-6:-1.0},
            {"softwareOutputMs",outputNs>0?(outputNs-sentNs)*1e-6:-1.0},{"outputBeforeInstall",outputBeforeInstall},
            {"loadMs",preparedNs>0?(preparedNs-sentNs)*1e-6:-1.0},{"fixtureMiB",128},
            {"played",played},{"otherDeckContinued",continued.decks[0].playing&&continued.programmePeak>.01},
            {"loadSucceeded",prepared==1&&present},{"invalidPreservedDeck",preserved},
            {"replacementWhileReading",replacingInFlight},{"supersededLoadRejected",replacement},
            {"stopWhileReading",stoppingInFlight},{"stopWithPendingLoad",stopClean},
            {"restartLoadSucceeded",restartClean},{"replacementAfterRetirement",retirement},
            {"error",continued.error},{"audioDeviceOpened",false}});
    }

private:
    static juce::var replacementAfterRetirement(const juce::File& pcm,int frames) {
        const auto bytes=static_cast<std::size_t>(frames)*2*sizeof(float);
        std::atomic<int> loaded{0}, replaced{0}, full{0}, timedOut{0}, recovered{0};
        std::atomic<bool> controlHandled{false};
        LiveEngine engine;
        engine.startSourceGraph("Manual render test",4,48000,LiveEngine::SourceDriver::manualTest,bytes);
        load(engine,0,pcm,frames,loaded);
        const bool initial=waitFor([&]{return loaded!=0;})&&loaded==1;
        const auto previous=engine.expectedTrackId(0);
        std::array<std::array<float,480>,4> lanes{};
        float* output[]{lanes[0].data(),lanes[1].data(),lanes[2].data(),lanes[3].data()};
        engine.sourceCallback->renderAt(output,4,480,LiveEngine::monoNs());
        engine.unload(0);
        load(engine,0,pcm,frames,replaced);
        const bool prepared=waitFor([&]{
            std::scoped_lock lock(engine.queueMutex);
            return engine.sourcePrepared.has_value()||replaced!=0;
        });
        // Ordered after the first attempt to install, while the old render
        // lease remains live. Controls must still be served by the writer.
        engine.enqueue([&]{controlHandled=true;});
        const bool controlsContinued=waitFor([&]{return controlHandled.load();});
        const int beforeRelease=replaced.load();
        const auto residentBeforeRelease=engine.sourcePcmResidentBytes();
        engine.sourceCallback->renderAt(output,4,480,LiveEngine::monoNs());
        const bool replacement=waitFor([&]{return replaced!=0;})&&replaced==1;
        const auto after=engine.expectedTrackId(0);
        engine.sourceCallback->renderAt(output,4,480,LiveEngine::monoNs());
        load(engine,1,pcm,frames,full);
        const bool rejectedFull=waitFor([&]{return full!=0;})&&full==-1&&engine.expectedTrackId(0)==after;
        engine.unload(0);
        load(engine,0,pcm,frames,timedOut);
        // A stopped or stalled callback must not retain the prepared slot indefinitely.
        const bool rejectedAfterTimeout=waitFor([&]{return timedOut!=0;})&&timedOut==-1;
        engine.sourceCallback->renderAt(output,4,480,LiveEngine::monoNs());
        load(engine,0,pcm,frames,recovered);
        const bool recoveredAfterTimeout=waitFor([&]{return recovered!=0;})&&recovered==1;
        const bool pass=initial&&prepared&&controlsContinued&&beforeRelease==0
            &&residentBeforeRelease==static_cast<juce::int64>(bytes)&&replacement&&after>previous
            &&rejectedFull&&rejectedAfterTimeout&&recoveredAfterTimeout;
        return object({{"pass",pass},{"initial",initial},{"controlsContinued",controlsContinued},
            {"completionBeforeRelease",beforeRelease},{"residentBeforeRelease",residentBeforeRelease},
            {"replacement",replacement},{"newTrackId",after},{"rejectedFull",rejectedFull},
            {"rejectedAfterTimeout",rejectedAfterTimeout},{"recoveredAfterTimeout",recoveredAfterTimeout}});
    }

    static void load(LiveEngine& engine, int deck, const juce::File& pcm, int frames, std::atomic<int>& result) {
        engine.load(deck, pcm, frames, 48000, 2, {}, [&result](bool ok) { result = ok ? 1 : -1; });
    }
    static juce::var controls(double value) {
        return object({{"t","param"},{"node","strip0"},{"name","fader"},{"value",value}});
    }
    static bool waitFor(auto&& condition) {
        using Clock = std::chrono::steady_clock;
        const auto deadline = Clock::now() + std::chrono::seconds(8);
        while (!condition() && Clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        return condition();
    }
    static void writeFixture(const juce::File& file, int frames, bool invalid) {
        juce::FileOutputStream stream(file);
        std::array<float, 8192> samples;
        samples.fill(.125f);
        if (invalid) samples[0] = std::numeric_limits<float>::infinity();
        for (int offset = 0; offset < frames * 2; offset += static_cast<int>(samples.size())) {
            const auto count = std::min(frames * 2 - offset, static_cast<int>(samples.size()));
            if (!stream.write(samples.data(), static_cast<std::size_t>(count) * sizeof(float)))
                throw std::runtime_error("Cannot write the preparation fixture");
        }
        stream.flush();
    }
};
}
#endif
