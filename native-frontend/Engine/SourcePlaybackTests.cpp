#include "SourcePlayback.h"
#include <barrier>
#include <cstdio>
#include <stdexcept>
#include <thread>

using namespace syzygy::experimental;
namespace {
constexpr double sampleRate = 32768;
constexpr std::size_t trackFrames = 8192;
using Lanes = std::array<std::array<float, 480>, 6>;

void require(bool ok, const char* description) {
    if(!ok) throw std::runtime_error(description);
}

std::unique_ptr<PreparedDeckPcm> track(std::uint64_t id, float left, float right, bool steps = false) {
    auto pcm = std::make_unique<PreparedDeckPcm>();
    pcm->identity = id;
    pcm->sampleRate = sampleRate;
    pcm->left.resize(trackFrames, left);
    pcm->right.resize(trackFrames, right);
    if(steps)
        for(std::size_t i = 512; i < trackFrames; ++i) pcm->left[i] = left / 2;
    return pcm;
}

// A separately running software consumer. The barriers are outside the
// callback and make changes while its carry still holds previously mixed PCM.
class Sink {
    SourcePlayback& playback;
    std::barrier<> ready{2}, returned{2};
    std::size_t count = 0;
    bool done = false;
    std::thread worker;
public:
    Lanes lanes{};
    ProgrammeCallbackAdapter::Result result{};
    explicit Sink(SourcePlayback& engine) : playback(engine), worker([this] {
        for(;;) {
            ready.arrive_and_wait();
            if(done) return;
            result = playback.process(count, {{lanes[0],lanes[1]}, {lanes[2],lanes[3]}, {lanes[4],lanes[5]}});
            returned.arrive_and_wait();
        }
    }) {}
    ~Sink() {
        done = true;
        ready.arrive_and_wait();
        worker.join();
    }
    void request(std::size_t frames) {
        count = frames;
        ready.arrive_and_wait();
        returned.arrive_and_wait();
    }
    void expect(std::size_t start, std::size_t end, std::array<float, 6> expected) const {
        for(std::size_t lane = 0; lane < lanes.size(); ++lane)
            for(std::size_t i = start; i < end; ++i)
                if(!std::isfinite(lanes[lane][i]) || std::abs(lanes[lane][i] - expected[lane]) > 1e-6f) {
                    std::fprintf(stderr, "lane %zu frame %zu: %.8f instead of %.8f\n",
                                 lane, i, lanes[lane][i], expected[lane]);
                    throw std::runtime_error("software tap samples differ");
                }
    }
};

void exercise() {
    constexpr std::size_t trackBytes = trackFrames * 2 * sizeof(float);
    SourcePlayback engine(sampleRate, trackBytes * 6);
    require(!engine.finishStop(), "finish before stop");
    SourcePlayback::Strip open, closed;
    open.fader = 1;
    SourcePlayback::Transport play;
    play.playing = true;
    SourcePlayback::Monitor monitor;
    monitor.cue[0] = true;
    const auto a = engine.load(0, track(1, .25f, -.125f));
    const auto b = engine.load(1, track(2, .125f, .0625f));
    const auto c = engine.load(2, track(3, .03125f, .03125f));
    const auto d = engine.load(3, track(4, .015625f, .015625f));
    require(a && b && c && d, "four source leases");
    require(engine.channel(0, open) && engine.channel(1, open) && engine.channel(2, open)
            && engine.channel(3, open) && engine.monitor(monitor), "initial mixer");
    require(engine.transport(0, a, play) && engine.transport(1, b, play)
            && engine.transport(2, c, play) && engine.transport(3, d, play), "initial play");
    {
        Sink sink(engine);
        sink.request(129);
        require(sink.result == ProgrammeCallbackAdapter::Result::ok, "initial callback");
        sink.expect(0, 129, {.421875f,-.015625f,.421875f,-.015625f,.25f,-.125f});
        const auto first = engine.snapshot();
        require(first.healthy() && first.deliveredFrame == 129 && first.renderedFrame == 256
                && first.bufferedFrames == 127, "initial carry accounting");

        // Queue an old-track pause before replacement. The new transport must
        // survive the obsolete command and the already generated 127 frames.
        require(engine.transport(0, a, {}), "queued old pause");
        const auto next = engine.load(0, track(5, -.25f, .125f, true));
        require(next && next != a && !engine.transport(0, a, play), "stale peer epoch rejected");
        require(engine.transport(0, next, play), "replacement starts");
        sink.request(255);
        require(sink.result == ProgrammeCallbackAdapter::Result::ok, "replacement callback");
        sink.expect(0, 127, {.421875f,-.015625f,.421875f,-.015625f,.25f,-.125f});
        sink.expect(127, 255, {-.078125f,.234375f,-.078125f,.234375f,-.25f,.125f});
        engine.collect();
        require(engine.residentBytes() == trackBytes * 4, "retire old source on control");

        play.position = (trackFrames + 1) / sampleRate;
        require(!engine.transport(0, next, play), "seek outside source rejected");
        play.position = 1024 / sampleRate;
        require(engine.transport(0, next, play), "live seek");
        monitor.master = 0;
        require(engine.monitor(monitor), "private master mute");
        sink.request(128);
        sink.expect(0, 128, {.046875f,.234375f,0,0,-.125f,.125f});

        require(engine.channel(0, closed), "close active fader");
        sink.request(256);
        sink.expect(128, 256, {.171875f,.109375f,0,0,-.125f,.125f});
        require(engine.unload(0) && !engine.transport(0, next, play), "unload and invalidate seek");
        sink.request(128);
        sink.expect(0, 128, {.171875f,.109375f,0,0,0,0});
        engine.collect();
        require(engine.residentBytes() == trackBytes * 3, "unloaded source released");

        for(std::size_t i = 0; i < 128; ++i) require(engine.channel(0, closed), "bounded handoff fill");
        require(!engine.channel(0, open), "full queue returns backpressure");
        sink.request(128);
        require(sink.result == ProgrammeCallbackAdapter::Result::ok && engine.channel(0, open), "retry after drain");

        // Seek near EOF on a different deck. At 2x the 128 remaining
        // source samples occupy exactly 64 output frames.
        auto fast = play;
        fast.position = (trackFrames - 128) / sampleRate;
        fast.rate = 2;
        require(engine.transport(1, b, fast), "transport speed");
        sink.request(128);
        sink.expect(0, 64, {.171875f,.109375f,0,0,0,0});
        sink.expect(64, 128, {.046875f,.046875f,0,0,0,0});

        engine.requestStop();
        sink.request(37);
        require(sink.result == ProgrammeCallbackAdapter::Result::faulted, "callback after stop");
        sink.expect(0, 37, {});
        require(!engine.channel(0, open), "no new control after stop");
    }
    require(engine.finishStop() && engine.residentBytes() == 0, "quiescent teardown releases assets");
}
}

int main() {
    try {
        exercise();
        std::puts("PASS: continuous four-deck software playback, replacement, seek, cue separation, unload, backpressure and stop");
        return 0;
    } catch(const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
