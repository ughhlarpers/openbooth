#pragma once
#include "RoomBridge.h"
#include "ControlJournal.h"
#include "CueJournal.h"
#include "JogJournal.h"
#include "GridJournal.h"
#include "FollowJournal.h"
#include "SyncPolicy.h"
#include "ScheduleWindow.h"
#include "CursorPresence.h"
#include "DiagnosticsStats.h"
#include <set>
namespace syzygy {
// Shared facts and transfer readiness are separate: possession of verified
// encoded bytes does not imply that a deck has decoded/uploaded them yet.
class SharedSession final : private juce::Timer {
    RoomBridge bridge;
    juce::String self,authority,room,phase="offline",transportPath="relay";
    juce::var memberNames;
    juce::var transportEvidence;
    std::map<juce::String,juce::String> boots;
    std::set<juce::String> peers,compatible,jogModePeers,crossfaderPeers,handoffPeers;
    std::array<juce::var,4> handoffStates;
    std::map<juce::String,std::pair<double,double>> handoffPongs;
    bool enabled=false,connected=false,seeded=false;
    juce::int64 sequence=0;
    double lastSlew=0,nextPing=0,nextRepair=0,joinedAt=0;
    int fastPings=0;
    int helperProcessId=0;
    uint64_t receivedControls=0,lateControls=0,farFutureDrops=0;
    uint64_t binaryFallbackMessages=0;
    double lateControlMaxMs=0;
    RecentNumbers roundTrips,freshControlLateness;
    struct FollowTimer final : juce::Timer {SharedSession& owner;explicit FollowTimer(SharedSession& s):owner(s){}void timerCallback()override{owner.processFollow();}};
    FollowTimer followTimer{*this};
    bool processingFollow=false;
    uint64_t followAppliedCount=0,followDeferredCount=0;
    juce::int64 cursorSequence=0;
    void applyFollowFact(const juce::var&);
    void processFollow();
    void projectMasterFrom(const juce::var&);
    juce::var syncPending(int deck)const;
    void observeAuthorSequence(const juce::var& fact);
    void notify();
    void error(const juce::String& text);
    void sendTo(const juce::String& peer,const juce::var& data);
    void hello(const juce::String& peer,bool acknowledgement=false);
    void repair(const juce::String& peer,bool snapshot);
    void applyFact(const juce::var& fact,bool local,bool repairSameStamp=false);
    void applyDeckFact(const juce::var& fact,bool local);
    bool applyTransportPlan(const juce::var&);
    void applyGridFact(const juce::var&);
    void applyJogFact(const juce::var& fact);
    void applyCueFact(const juce::var& fact);
    void wire(const juce::String& from,const juce::var& data);
    void message(const juce::var& event);
    void timerCallback()override;
public:
    SessionClock clock;
    ControlJournal journal;
    DeckTimeline timelines;
    CueJournal cues;
    JogJournal jogs;
    GridJournal grids;
    FollowJournal follows;
    CursorPresence cursors;
    bool publishCursor(double x,double y,const juce::String& target,double u,double v,bool pressed);
    std::function<std::optional<std::pair<double,double>>(int)> syncMetadata;
    std::function<std::optional<double>(int)> syncPositionOverride;
    double lastClockStepPerf=-std::numeric_limits<double>::infinity();
    std::function<void(const juce::var&,bool)> controlApplied;
    std::function<void(int,const juce::var&,const juce::var&,bool)> deckApplied;
    std::function<void(const juce::var&)> trackEvent;
    std::function<void(int)> cuesApplied,jogApplied,gridApplied;
    std::function<void()> seed,changed;
    std::function<void(juce::String)> failed;
    static double localNow();
    double now()const;
    bool active()const;
    bool hasLegacyJogPeer()const{return connected&&jogModePeers.size()<compatible.size();}
    bool crossfaderReady()const{return connected&&crossfaderPeers.size()==peers.size();}
    bool handoffReady()const{return connected&&!peers.empty()&&handoffPeers.size()==peers.size();}
    bool handoffNetworkFresh()const;
    bool ownsHandoffDeck(int deck)const;
    bool publishHandoff(int deck,const juce::var& track,const juce::var& entry,bool ready,bool armed,double bpm,juce::int64 downbeat);
    juce::var handoffState(int deck)const;
    bool isAuthority()const{return connected&&authority==self;}
    bool hasPeer(const juce::String& peer)const{return peers.contains(peer);}
    juce::String peerId()const;
    juce::int64 nextAuthorSequence()const{return sequence+1;}
    juce::StringArray compatiblePeerIds()const{juce::StringArray result;for(const auto& peer:compatible)result.add(peer);return result;}
    ~SharedSession()override;
    void start(const juce::File& node,const juce::File& script,const juce::var& config);
    std::function<void()> clockStepped;
    void stop();
    void disconnect();
    void reconnect();
    void requestTransportEvidence();
    juce::var readTransportEvidence()const{return transportEvidence;}
    void handoff(const juce::String& peer);
    void control(const juce::String& path,double value,std::optional<double> at={});
    bool loadTrack(int deck,const juce::String& identity,double duration,const juce::String& analysisHash={},std::optional<double> at={},std::optional<double> initialCuePoint={},juce::var initialLoop={});
    std::optional<SyncPolicy> syncState();
    bool setSync(int deck,bool on);
    bool setSyncMaster(int deck);
    bool startSync(int deck);
    bool followTempo(int source,const SyncFollowChange&);
    bool requestFollow(int deck,int source,double rate,const SyncFollowChange&);
    bool syncPlan(int deck,const std::vector<SyncPlacement>&);
    bool syncPlan(int deck,const juce::var&);
    bool retransmitSyncPlan(const juce::var&);
    bool loop(int deck,const juce::var& state,const juce::var& placement={},std::optional<double> at={},const juce::var& retireTargets={});
    std::optional<bool> cancelQueued(int deck,double pos,double rate,bool seamless,bool ramp);
    bool jog(int deck,juce::int64 gesture,double startAt,bool active,bool scratch,double hand,bool deadStop,double pos,double posAt,double rate,bool playing);
    bool editGrid(int deck,const juce::var& patch,std::optional<double> at={});
    bool retransmitGrid(const juce::var&);
    bool retransmitJog(const juce::var&);
    bool retransmitCue(const juce::var&);
    bool editCue(int deck,int slot,const juce::var& cue,std::optional<double> at={});
    bool registerTrack(const juce::File& source,const juce::File& analysis,const juce::String& identity,const juce::String& analysisHash,const juce::String& requestId);
    bool requestTrack(const juce::String& peer,const juce::String& identity,const juce::String& analysisHash);
    bool retryTrack(const juce::String& peer,const juce::String& identity,const juce::String& analysisHash);
    bool releaseTrack(const juce::String& identity,const juce::String& analysisHash);
    bool transport(int deck,double pos,double rate,bool playing,bool launch,
                   bool seamless=false,bool ramp=false,std::optional<double> at={});
    double controlLocalAt(double at);
    juce::var connectionStatus()const;
    juce::var performanceStatus()const;
    juce::var diagnostics()const;
};
}
