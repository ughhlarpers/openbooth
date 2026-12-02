#pragma once
#include "ProgrammeCallbackAdapter.h"

namespace syzygy::experimental {
// Continuous source engine. One control producer owns PCM preparation and
// retirement. One consumer owns samples and its frame clock. Commands are
// applied to the next generated quantum, after any already-buffered audio.
class SourcePlayback {
public:
    using Strip = ThreeBandChannelStrip::Parameters;
    using Monitor = ProgrammeRenderStage::PrivateMonitor;
    using Buses = ProgrammeRenderStage::Buses;
    struct Transport {
        double position = 0, rate = 1, keyRatio = 1;
        bool playing = false, masterTempo = false;
        LoopSampleWindow loop;
    };

    SourcePlayback(double rate, std::size_t pcmBudget)
        : host(pcmBudget, rate), stage(host), outputRate(rate) {}

    std::uint64_t load(std::size_t deck, std::unique_ptr<const PreparedDeckPcm> pcm) {
        if(deck >= DeckRenderHost::deckCount || !pcm || stopping.load()) return 0;
        const auto identity = pcm->identity;
        const auto frames = pcm->left.size();
        const auto rate = pcm->sampleRate;
        const auto asset = host.prepare(std::move(pcm));
        if(!asset) return 0;
        const auto epoch = host.beginLoad(deck, identity);
        const bool activated = epoch && host.activate(deck, epoch, *asset);
        // The render lease is now the last reader. Reap on the producer only.
        host.retire(*asset);
        if(activated) sourceDuration[deck] = static_cast<double>(frames) / rate;
        return activated ? epoch : 0;
    }
    bool unload(std::size_t deck) {
        if(stopping.load()) return false;
        const auto epoch = host.beginUnload(deck);
        if(!epoch) return false;
        sourceDuration[deck] = 0;
        return host.unload(deck, epoch);
    }
    void collect() { host.collect(); }
    std::size_t residentBytes() const noexcept { return host.residentBytes(); }

    bool transport(std::size_t deck, std::uint64_t epoch, Transport value) noexcept {
        if(!epoch || host.wantedEpoch(deck) != epoch ||
           !std::isfinite(value.position) || value.position < 0 || value.position > sourceDuration[deck] ||
           !std::isfinite(value.rate) || value.rate == 0 || std::abs(value.rate) > 2 ||
           !std::isfinite(value.keyRatio) || value.keyRatio < .25 || value.keyRatio > 4 ||
           (!value.masterTempo && value.keyRatio != 1)) return false;
        if(value.loop.enabled &&
           (!std::isfinite(value.loop.start) || !std::isfinite(value.loop.end) ||
            value.loop.start < 0 || value.loop.end <= value.loop.start || value.loop.end > sourceDuration[deck])) return false;
        value.loop.nominalRate = value.rate;
        Control command;
        command.kind = Kind::transport;
        command.deck = deck;
        command.epoch = epoch;
        command.motion = value;
        return submit(command);
    }
    bool channel(std::size_t deck, Strip value) noexcept {
        if(deck >= DeckRenderHost::deckCount) return false;
        for(auto v : {value.trim, value.low, value.mid, value.high, value.fader, value.curve})
            if(!normalized(v)) return false;
        Control command;
        command.kind = Kind::channel;
        command.deck = deck;
        command.strip = value;
        return submit(command);
    }
    bool monitor(Monitor value) noexcept {
        if(!normalized(value.master) || !normalized(value.phones) || !normalized(value.mix)) return false;
        Control command;
        command.kind = Kind::monitor;
        command.local = value;
        return submit(command);
    }

    ProgrammeCallbackAdapter::Result process(std::size_t frames, Buses output) noexcept {
        return callback.process(frames, output, [this](std::uint64_t frame, Buses block) noexcept {
            applyControls(frame);
            return stage.render(host, mix, local, block,
                [this, frame](const auto& decks, auto& plans) noexcept { resolve(frame, decks, plans); });
        });
    }
    struct Position {
        double seconds = 0;
        std::uint64_t identity = 0;
        bool playing = false;
    };
    // Read by the consumer after process() returns. The value corresponds to
    // the end of the generated quantum, which can be ahead of delivery.
    const auto& generatedPositions() const noexcept { return positions; }
    ProgrammeCallbackAdapter::Snapshot snapshot() const noexcept { return callback.snapshot(); }
    void requestStop() noexcept {
        stopping.store(true);
        callback.requestStop();
    }
    // Call on control after unregistering/joining the sole consumer.
    bool finishStop() {
        if(!stopping.load()) return false;
        host.requestStop();
        return host.finishStop();
    }

private:
    enum class Kind { transport, channel, monitor };
    struct Control {
        Kind kind{};
        std::size_t deck = 0;
        std::uint64_t epoch = 0;
        Transport motion;
        Strip strip;
        Monitor local;
    };
    struct Motion {
        Transport transport;
        std::uint64_t epoch = 0, frame = 0;
        bool stretching = false;
    };
    static constexpr std::size_t quantum = ProgrammeRenderStage::quantum;
    static constexpr std::size_t capacity = 128;
    DeckRenderHost host;
    ProgrammeRenderStage stage;
    ProgrammeCallbackAdapter callback;
    RenderHandoff<Control, capacity> controls;
    std::array<double, DeckRenderHost::deckCount> sourceDuration{}; // control only
    std::array<Motion, DeckRenderHost::deckCount> motion;
    std::array<std::array<DeckSampleRenderer::Input, quantum>, DeckRenderHost::deckCount> inputs;
    std::array<Position, DeckRenderHost::deckCount> positions;
    ProgrammeRenderStage::SharedMix mix;
    Monitor local;
    const double outputRate;
    std::atomic<bool> stopping{false};

    static bool normalized(double value) noexcept { return std::isfinite(value) && value >= 0 && value <= 1; }
    bool submit(const Control& command) noexcept { return !stopping.load() && controls.push(command); }
    void applyControls(std::uint64_t frame) noexcept {
        Control command;
        for(std::size_t i = 0; i < capacity && controls.pop(command); ++i) {
            switch(command.kind) {
                case Kind::transport: {
                    if(command.epoch != host.wantedEpoch(command.deck)) break;
                    auto& destination = motion[command.deck];
                    const bool stretching = destination.epoch == command.epoch && destination.stretching;
                    destination = {command.motion, command.epoch, frame, stretching};
                    break;
                }
                case Kind::channel: mix.channels[command.deck] = command.strip; break;
                case Kind::monitor: local = command.local; break;
            }
        }
    }

    void resolve(std::uint64_t frame, const std::array<DeckRenderHost::DeckInfo, DeckRenderHost::deckCount>& decks,
                 std::array<DeckRenderHost::Plan, DeckRenderHost::deckCount>& plans) noexcept {
        for(std::size_t deck = 0; deck < decks.size(); ++deck) {
            const auto& info = decks[deck];
            auto& state = motion[deck];
            auto& latest = positions[deck];
            latest = {};
            if(!info.epoch || info.epoch != host.wantedEpoch(deck)) continue;
            plans[deck].epoch = info.epoch;
            const auto& command = state.transport;
            latest.identity = info.identity;
            if(state.epoch != info.epoch) continue;
            latest.seconds = command.position;
            if(!command.playing) continue;
            const double duration = static_cast<double>(info.frames) / info.rate;
            if(command.position > duration || (command.loop.enabled && command.loop.end > duration)) continue;

            const auto at = static_cast<double>(frame - state.frame) / outputRate;
            const auto start = command.position + at * command.rate;
            if(!command.loop.enabled && (start >= duration || start < 0)) {
                state.transport.playing = false;
                state.transport.position = latest.seconds = std::clamp(start, 0., duration);
                continue;
            }
            const auto difference = std::abs(command.rate - 1);
            state.stretching = command.masterTempo &&
                (command.keyRatio != 1 || difference > (state.stretching ? .0025 : .005));
            for(std::size_t i = 0; i < quantum; ++i) {
                auto& input = inputs[deck][i];
                input = {};
                input.beforeStep = input.position = command.position +
                    (at + static_cast<double>(i) / outputRate) * command.rate;
                input.velocity = input.effectiveRate = command.rate;
                input.keyRatio = command.keyRatio;
                input.steady = state.stretching;
                input.loop = command.loop;
            }
            const auto next = command.position +
                (at + static_cast<double>(quantum) / outputRate) * command.rate;
            latest.seconds = std::clamp(command.loop.wrap(next), 0., duration);
            latest.playing = true;
            plans[deck] = {info.epoch, inputs[deck], true};
        }
    }
};
}
