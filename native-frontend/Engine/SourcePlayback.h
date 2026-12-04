#pragma once
#include "ProgrammeCallbackAdapter.h"
#include "ResolvedDeckMotion.h"
#include <optional>

namespace syzygy::experimental {
// Continuous source engine. One control producer owns PCM admission and
// retirement. One consumer owns samples and its frame clock. Commands are
// applied to the next generated quantum, after any already-buffered audio.
class SourcePlayback {
public:
    using Strip = ThreeBandChannelStrip::Parameters;
    using Monitor = ProgrammeRenderStage::PrivateMonitor;
    using Buses = ProgrammeRenderStage::Buses;
    using Fx = BeatDelay::Settings;
    struct Transport {
        double position = 0, rate = 1;
        bool playing = false;
    };

    struct Deadline {
        std::uint64_t frame;
        bool immediate;
        double preStartSeconds;
        constexpr Deadline(std::uint64_t target=0,bool launch=true,double preStart=0) noexcept
            : frame(target),immediate(launch),preStartSeconds(preStart) {}
    };

    SourcePlayback(double rate, std::size_t pcmBudget)
        : host(pcmBudget, rate), stage(host,true), outputRate(rate) {}

    std::uint64_t load(std::size_t deck, std::unique_ptr<const PreparedDeckPcm> pcm) {
        if(deck >= DeckRenderHost::deckCount || !pcm || stopping.load()) return 0;
        const auto identity = pcm->identity;
        const auto duration = static_cast<double>(pcm->frames()) / pcm->sampleRate;
        const auto asset = host.prepare(std::move(pcm));
        return activateLoad(deck, identity, duration, asset);
    }
    std::uint64_t loadValidated(std::size_t deck, ValidatedDeckPcm prepared) {
        const auto* pcm=prepared.get();
        if(deck >= DeckRenderHost::deckCount || !pcm || stopping.load()) return 0;
        const auto identity=pcm->identity;
        const auto duration=static_cast<double>(pcm->frames()) / pcm->sampleRate;
        const auto asset=host.prepareValidated(std::move(prepared));
        return activateLoad(deck, identity, duration, asset);
    }
private:
    std::uint64_t activateLoad(std::size_t deck, std::uint64_t identity, double duration,
                               std::optional<DeckRenderHost::Asset> asset) {
        if(!asset) return 0;
        const auto epoch = host.beginLoad(deck, identity);
        const bool activated = epoch && host.activate(deck, epoch, *asset);
        // The render lease is now the last reader. Reap on the producer only.
        host.retire(*asset);
        if(activated) sourceDuration[deck] = duration;
        return activated ? epoch : 0;
    }
public:
    bool unload(std::size_t deck) {
        if(stopping.load()) return false;
        const auto epoch = host.beginUnload(deck);
        if(!epoch) return false;
        sourceDuration[deck] = 0;
        return host.unload(deck, epoch);
    }
    void collect() { host.collect(); }
    std::uint64_t diskMissedBlocks() const noexcept { return host.diskMissedBlocks(); }
    std::size_t residentBytes() const noexcept { return host.residentBytes(); }

    bool transport(std::size_t deck, std::uint64_t epoch, Transport value, Deadline deadline={}) noexcept {
        if(!current(deck,epoch) ||
           !std::isfinite(value.position) || value.position < 0 || value.position > sourceDuration[deck] ||
           !std::isfinite(value.rate) || value.rate == 0 || std::abs(value.rate) > 2) return false;
        Control command;
        command.kind = Kind::transport;
        command.deck = deck;
        command.epoch = epoch;
        command.motion = value;
        command.duration = sourceDuration[deck];
        command.deadline = deadline;
        return submitPlacement(command);
    }
    bool setLoop(std::size_t deck, std::uint64_t epoch, bool enabled, double start, double end, Deadline deadline={}) noexcept {
        if(!current(deck,epoch)) return false;
        if(enabled && (!std::isfinite(start) || !std::isfinite(end) || start < 0 || end <= start ||
                       end > sourceDuration[deck])) return false;
        Control command;
        command.kind = Kind::loop;
        command.deck = deck;
        command.epoch = epoch;
        if(enabled)command.loop = {true,start,end,1};
        command.deadline = deadline;
        return submitPlacement(command);
    }
    bool setMasterTempo(std::size_t deck, std::uint64_t epoch, bool enabled) noexcept {
        if(!current(deck,epoch)) return false;
        Control command;
        command.kind = Kind::masterTempo;
        command.deck = deck;
        command.epoch = epoch;
        command.masterTempo = enabled;
        return submit(command);
    }
    bool jog(std::size_t deck, std::uint64_t epoch, bool active, bool scratch, double hand, bool deadStop) noexcept {
        if(!current(deck,epoch)||!std::isfinite(hand))return false;
        Control command;
        command.kind = Kind::jog;
        command.deck = deck;
        command.epoch = epoch;
        command.duration = sourceDuration[deck];
        command.hand = std::clamp(hand,-7.5,7.5);
        command.active = active;
        command.scratch = scratch;
        command.deadStop = deadStop;
        return submit(command);
    }
    bool setCdjMode(std::size_t deck, std::uint64_t epoch, bool cdj) noexcept {
        if(!current(deck,epoch))return false;
        Control command;
        command.kind = Kind::jogMode;
        command.deck = deck;
        command.epoch = epoch;
        command.cdj = cdj;
        return submit(command);
    }
    bool setClockTrim(std::size_t deck, std::uint64_t epoch, double trim) noexcept {
        if(!current(deck,epoch)||!std::isfinite(trim)||trim<.9997||trim>1.0003)return false;
        Control command;
        command.kind=Kind::clockTrim;
        command.deck=deck;
        command.epoch=epoch;
        command.trim=trim;
        return submit(command);
    }
    bool channel(std::size_t deck, Strip value) noexcept {
        if(deck >= DeckRenderHost::deckCount || !value.valid()) return false;
        Control command;
        command.kind = Kind::channel;
        command.deck = deck;
        command.strip = value;
        return submit(command);
    }
    bool crossfader(CrossfaderGains gains) noexcept {
        for (double gain : gains) if (!normalized(gain)) return false;
        Control command;
        command.kind = Kind::crossfader;
        command.gains = gains;
        return submit(command);
    }
    bool effect(Fx value) noexcept {
        if(!normalized(value.depth)||!normalized(value.time)||value.assignments>31||value.bands>7||
           !std::isfinite(value.phase)||std::abs(value.phase)>1e12||!std::isfinite(value.beatSeconds)||value.beatSeconds<.15||value.beatSeconds>3||
           !std::isfinite(value.beats)||value.beats<.0625||value.beats>16)return false;
        Control command;
        command.kind=Kind::effect;
        command.fx=value;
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
        std::array<float,4> peaks{},inputs{};
        bool generated=false;
        const auto result=callback.process(frames, output, [this,&peaks,&inputs,&generated](std::uint64_t frame, Buses block) noexcept {
            applyControls(frame);
            if(!stage.render(host, mix, local, block,
                [this, frame](const auto& decks, auto& plans) noexcept { resolve(frame, decks, plans); },ProgrammeRenderStage::quantum,frame))return false;
            generated=true;
            const auto& levels=stage.postLevelPeaks();
            const auto& pre=stage.preLevelPeaks();
            for(std::size_t i=0;i<peaks.size();++i){
                peaks[i]=std::max(peaks[i],levels[i]);
                inputs[i]=std::max(inputs[i],pre[i]);
            }
            return true;
        });
        if(result!=ProgrammeCallbackAdapter::Result::ok){channelPeaks.fill(0.f);channelInputs.fill(0.f);}
        else if(generated){channelPeaks=peaks;channelInputs=inputs;}
        return result;
    }
    struct Placement {
        std::uint64_t requested=0,applied=0;
        double target=0,landed=0,preStartSeconds=0;
        bool immediate=false;
    };
    struct JogLanding {
        std::uint64_t frame;
        double position;
    };
    struct Position {
        double seconds = 0, raw = 0, trim = 1;
        std::uint64_t identity = 0;
        bool playing = false, classic = false, jogging = false;
        Placement placement;
        std::optional<JogLanding> jogLanding;
    };
    // Read by the consumer after process() returns. The value corresponds to
    // the end of the generated quantum, which can be ahead of delivery.
    const auto& generatedPositions() const noexcept { return positions; }
    const auto& postLevelPeaks() const noexcept { return channelPeaks; }
    const auto& preLevelPeaks() const noexcept { return channelInputs; }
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
    enum class Kind { transport, loop, masterTempo, clockTrim, jog, jogMode, channel, crossfader, monitor, effect };
    struct Control {
        Kind kind{};
        std::size_t deck = 0;
        std::uint64_t epoch = 0;
        Transport motion;
        Deadline deadline;
        LoopSampleWindow loop;
        double duration = 0, hand = 0, trim = 1;
        bool masterTempo = false, active = false, scratch = false, deadStop = false, cdj = false;
        Strip strip;
        CrossfaderGains gains{};
        Monitor local;
        Fx fx;
    };
    struct Motion {
        Transport transport;
        LoopSampleWindow loop;
        std::uint64_t epoch = 0, frame = 0;
        ResolvedDeckMotion gesture;
        Placement placement;
        std::optional<JogLanding> jogLanding;
        double trim = 1;
        bool masterTempo = false, stretching = false, gestureBound = false, cdj = false, restartCue = false;
    };
    static constexpr std::size_t quantum = ProgrammeRenderStage::quantum;
    static constexpr std::size_t capacity = 128;
    DeckRenderHost host;
    ProgrammeRenderStage stage;
    std::array<float,4> channelPeaks{},channelInputs{};
    ProgrammeCallbackAdapter callback;
    RenderHandoff<Control, capacity> controls;
    std::array<Control,capacity> pending;
    std::size_t pendingSize=0;
    std::atomic<std::size_t> scheduled=0;
    std::array<double, DeckRenderHost::deckCount> sourceDuration{}; // control only
    std::array<Motion, DeckRenderHost::deckCount> motion;
    std::array<std::array<DeckSampleRenderer::Input, quantum>, DeckRenderHost::deckCount> inputs;
    std::array<Position, DeckRenderHost::deckCount> positions;
    ProgrammeRenderStage::SharedMix mix;
    Monitor local;
    const double outputRate;
    std::atomic<bool> stopping{false};

    static bool normalized(double value) noexcept { return std::isfinite(value) && value >= 0 && value <= 1; }
    bool current(std::size_t deck, std::uint64_t epoch) const noexcept {
        return epoch && host.wantedEpoch(deck) == epoch;
    }
    bool submit(const Control& command) noexcept { return !stopping.load() && controls.push(command); }
    bool submitPlacement(const Control& command) noexcept {
        if(!command.deadline.frame)return submit(command);
        // A reservation covers both the ingress ring and the render-side
        // pending array, so accepted deadlines never evict on overflow.
        if(scheduled.load(std::memory_order_acquire)>=capacity)return false;
        scheduled.fetch_add(1,std::memory_order_acq_rel);
        if(submit(command))return true;
        scheduled.fetch_sub(1,std::memory_order_release);
        return false;
    }
    void erasePending(std::size_t i) noexcept {
        for(std::size_t j=i+1;j<pendingSize;++j)pending[j-1]=pending[j];
        --pendingSize;
        scheduled.fetch_sub(1,std::memory_order_release);
    }
    void acceptPlacement(const Control& command,std::uint64_t frame) noexcept {
        const auto deadline=command.deadline.frame;
        if(!current(command.deck,command.epoch)){
            if(deadline)scheduled.fetch_sub(1,std::memory_order_release);
            return;
        }
        // Current transport/loop facts precede their future projections.
        // Sending a new fact replaces later pending values of that kind.
        const auto replaceFrom=deadline?deadline:frame;
        for(std::size_t i=0;i<pendingSize;){
            const auto& entry=pending[i];
            if(entry.deck==command.deck&&entry.kind==command.kind&&entry.deadline.frame>=replaceFrom)
                erasePending(i);
            else ++i;
        }
        // Respect a due earlier event before applying a newer immediate fact.
        while(pendingSize&&pending[0].deadline.frame<=frame){
            applyDeckControl(pending[0],frame);
            erasePending(0);
        }
        if(!deadline||deadline<=frame){
            applyDeckControl(command,frame);
            if(deadline)scheduled.fetch_sub(1,std::memory_order_release);
            return;
        }
        std::size_t at=pendingSize;
        while(at&&pending[at-1].deadline.frame>deadline){pending[at]=pending[at-1];--at;}
        pending[at]=command;
        ++pendingSize;
    }
    void applyControls(std::uint64_t frame) noexcept {
        for(std::size_t i=0;i<pendingSize;){
            if(!current(pending[i].deck,pending[i].epoch))erasePending(i);
            else ++i;
        }
        Control command;
        for(std::size_t i = 0; i < capacity && controls.pop(command); ++i) {
            switch(command.kind) {
                case Kind::transport:
                case Kind::loop:
                    acceptPlacement(command,frame);
                    break;
                case Kind::masterTempo:
                case Kind::clockTrim:
                case Kind::jog:
                case Kind::jogMode:
                    applyDeckControl(command,frame);
                    break;
                case Kind::channel: mix.channels[command.deck] = command.strip; break;
                case Kind::crossfader: mix.crossfader = command.gains; break;
                case Kind::monitor: local = command.local; break;
                case Kind::effect: mix.fx = command.fx; break;
            }
        }
        while(pendingSize&&pending[0].deadline.frame<=frame){
            applyDeckControl(pending[0],frame);
            erasePending(0);
        }
    }

    void applyDeckControl(const Control& command, std::uint64_t frame) noexcept {
        if(!current(command.deck,command.epoch)) return;
        auto& state = motion[command.deck];
        if(state.epoch != command.epoch) {
            state = {};
            state.epoch = command.epoch;
            state.frame = frame;
        }
        if(command.kind == Kind::transport) {
            state.transport = command.motion;
            state.loop.nominalRate = command.motion.rate;
            if(command.deadline.frame&&state.transport.playing){
                const auto late=command.deadline.preStartSeconds+
                    static_cast<double>(frame-command.deadline.frame)/outputRate;
                if(!command.deadline.immediate||late>=.15){
                    const auto position=state.transport.position+late*state.transport.rate*state.trim;
                    state.transport.position=state.loop.enabled?position:std::clamp(position,0.,command.duration);
                }
            }
            state.placement={command.deadline.frame,frame,command.motion.position,state.transport.position,
                             command.deadline.preStartSeconds,command.deadline.immediate};
            state.frame = frame;
            state.gestureBound = false;
            state.jogLanding.reset();
            state.restartCue = true;
        }else if(command.kind == Kind::jogMode) {
            if(state.cdj!=command.cdj)state.restartCue=true;
            state.cdj=command.cdj;
            if(state.gestureBound)state.gesture.setPauseSound(pauseSound(state));
        }else if(command.kind == Kind::jog) {
            if(command.active)state.jogLanding.reset();
            if(command.active&&!state.gestureBound)bindGesture(state,frame,command.duration);
            if(state.gestureBound)
                state.gesture.jog(static_cast<double>(frame)/outputRate,command.active,command.scratch,command.hand,command.deadStop);
        }else if(command.kind == Kind::clockTrim) {
            if(state.transport.playing){
                const auto elapsed=static_cast<double>(frame-state.frame)/outputRate;
                state.transport.position+=elapsed*state.transport.rate*state.trim;
            }
            state.frame=frame;
            state.trim=command.trim;
        }else if(command.kind == Kind::masterTempo) {
            state.masterTempo = command.masterTempo;
        }else if(state.loop.enabled != command.loop.enabled || state.loop.start != command.loop.start ||
                 state.loop.end != command.loop.end) {
            // Rebase from the actual loop position, so exiting a loop does
            // not jump forward by the elapsed duration of its repetitions.
            auto& transportState = state.transport;
            if(transportState.playing) {
                const auto elapsed = static_cast<double>(frame - state.frame) / outputRate;
                transportState.position = state.loop.wrap(transportState.position + elapsed * transportState.rate * state.trim);
            }
            state.frame = frame;
            state.loop = command.loop;
            state.loop.nominalRate = transportState.rate;
            if(state.gestureBound)state.gesture.updateGestureLoop(state.loop);
            state.restartCue = true;
        }
    }

    static ResolvedDeckMotion::PauseSound pauseSound(const Motion& state) noexcept {
        return state.cdj?ResolvedDeckMotion::PauseSound::repeatFrame:ResolvedDeckMotion::PauseSound::silence;
    }
    void bindGesture(Motion& state,std::uint64_t frame,double duration) noexcept {
        const auto& t=state.transport;
        const auto elapsed=static_cast<double>(frame-state.frame)/outputRate;
        const auto at=static_cast<double>(frame)/outputRate;
        if(t.rate<.5)return;
        const auto effective=t.rate*state.trim;
        const auto pos=t.position+(t.playing?elapsed*effective:0);
        ResolvedDeckMotion::State motionState;
        motionState.position=motionState.anchorPosition=pos;
        motionState.anchorTime=at;
        motionState.omega=t.playing?effective:0;
        motionState.playing=t.playing;
        state.gestureBound=state.gesture.reset(outputRate,duration,std::clamp(effective,.5,2.),motionState,state.loop,pauseSound(state));
    }
    bool resolveGesture(Motion& state,Position& latest,std::array<DeckSampleRenderer::Input,quantum>& samples,
                        std::uint64_t frame,double duration,DeckRenderHost::Plan& plan) noexcept {
        if(state.cdj&&!state.transport.playing&&!state.gestureBound)bindGesture(state,frame,duration);
        if(!state.gestureBound)return false;
        ResolvedDeckMotion::Anchor landed;
        if(!state.gesture.beginQuantum(static_cast<double>(frame)/outputRate,quantum,landed)){
            state.gestureBound=false;
            return false;
        }
        if(landed.available){
            state.transport.position=state.loop.wrap(landed.position);
            state.frame=frame;
            latest.seconds=state.transport.position;
            // Keep the exact landing until a new gesture or placement. The
            // callback may render several quanta before publishing positions.
            state.jogLanding=JogLanding{frame, state.transport.position};
        }
        const auto current=state.gesture.snapshot();
        latest.jogging=current.active||current.settling;
        if(!latest.jogging&&(!state.cdj||current.playing)){
            state.gestureBound=false;
            return false;
        }
        for(auto& sample:samples){
            if(!state.gesture.nextFrame(sample))return true;
            sample.bend=sample.bend&&state.masterTempo;
        }
        if(state.restartCue&&samples[0].repeatPausedFrame){
            samples[0].discontinuous=true;
            state.restartCue=false;
        }
        latest.raw=samples.back().position;
        latest.seconds=std::clamp(state.loop.wrap(latest.raw),0.,duration);
        latest.playing=current.playing;
        plan={state.epoch,samples,state.gesture.renderSamples()};
        return true;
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
            latest.placement=state.placement;
            latest.raw = command.position;
            latest.seconds = std::clamp(state.loop.wrap(latest.raw),0.,static_cast<double>(info.frames)/info.rate);
            latest.trim = state.trim;
            const double duration = static_cast<double>(info.frames) / info.rate;
            const bool renderedGesture=resolveGesture(state,latest,inputs[deck],frame,duration,plans[deck]);
            latest.jogLanding=state.jogLanding;
            if(renderedGesture)continue;
            if(!command.playing){plans[deck].pausedPosition=latest.seconds;continue;}
            if(state.loop.enabled && state.loop.end > duration) continue;

            const auto at = static_cast<double>(frame - state.frame) / outputRate;
            const auto effective=command.rate*state.trim;
            const auto start = command.position + at * effective;
            if(!state.loop.enabled && (start >= duration || start < 0)) {
                state.transport.playing = false;
                state.transport.position = latest.raw = latest.seconds = std::clamp(start, 0., duration);
                continue;
            }
            const auto difference = std::abs(command.rate - 1);
            state.stretching = state.masterTempo && difference > (state.stretching ? .0025 : .005);
            for(std::size_t i = 0; i < quantum; ++i) {
                auto& input = inputs[deck][i];
                input = {};
                input.beforeStep = input.position = command.position +
                    (at + static_cast<double>(i) / outputRate) * effective;
                input.velocity = input.effectiveRate = effective;
                input.steady = state.stretching;
                input.loop = state.loop;
            }
            const auto next = command.position +
                (at + static_cast<double>(quantum) / outputRate) * effective;
            latest.raw = next;
            latest.seconds = std::clamp(state.loop.wrap(next), 0., duration);
            latest.classic = state.stretching;
            latest.playing = true;
            plans[deck] = {info.epoch, inputs[deck], true};
        }
    }
};
}
