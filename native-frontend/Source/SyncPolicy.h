#pragma once
#include <array>
#include <optional>
#include <vector>
#include <string>
#include <cstdint>
namespace syzygy {
struct Grid;
struct SyncLoopBounds { double start=0,end=0; };
enum class LaunchQuantization { off, eighth, quarter, half, beat, bar, fourBars };
// Musical projections supplied by the booth, never recording-buffer time.
// position is the current unfolded timeline (or held display position).
// horizonPosition is posAt(now + horizon), including a pending loop-exit line.
struct SyncDeck {
    bool loaded=false,playing=false,sync=false,vinyl=true;
    double bpm=0,origin=0,rate=1,position=0,horizonPosition=0;
    double anchorSession=0,anchorPosition=0;
    bool held=false,heldLocal=false,heldTransport=false;
    double heldRate=1;
    std::string loadKey;
};
struct SyncPlacement {
    int deck=0;
    double at=0,position=0,rate=1;
    bool playing=false,launch=false,seamless=false,ramp=false;
    int slide=0;
};
struct SyncRateChange {int deck=0;double rate=1;bool carry=false,updatePitch=true;};
struct SyncPendingAction {
    bool transport=true;
    std::string peer,loadKey;
    std::int64_t sequence=0;
    SyncPlacement placement;
};
struct SyncFollowChange {double at=0,from=1,to=1;};
struct SyncCarryGuard {std::string peer,loadKey;std::int64_t sequence=0;};
struct SyncCarryResult {
    enum class Kind {none,transport,realign,deferred};
    Kind kind=Kind::none;
    std::vector<SyncPlacement> plan;
    double dueAt=0;
    SyncCarryGuard guard;
};
class SyncPolicy {
    int playingTarget(int deck,bool protectPlayingMaster)const;
public:
    std::array<SyncDeck,4> decks;
    int master=0;
    double now=0,horizon=0,launchAt=0;
    // Session milliseconds; capture buffers and device latency are not inputs.
    static double quantizedAt(double candidate,double origin,double beatMs,LaunchQuantization);
    std::optional<double> scheduleAt(LaunchQuantization,const Grid* grid=nullptr,
                                     std::optional<SyncLoopBounds> loop={})const;
    static double retime(double eventAt,double changeAt,double from,double to,double currentTime);
    static std::optional<double> rateFor(const SyncDeck& leader,const SyncDeck& follower);
    int target(int deck,bool allowStoppedMaster=false)const;
    std::vector<SyncPlacement> align(int deck,bool startPlaying=false)const;
    std::vector<SyncPlacement> enableStopped(int deck)const;
    std::vector<SyncRateChange> followers(int changedDeck)const;
    SyncCarryResult carry(int deck,double wanted,const SyncPendingAction&,const SyncFollowChange&,const std::string& self)const;
    std::vector<SyncPlacement> finishCarry(int deck,const SyncCarryResult&,const std::string& currentPeer,std::int64_t currentSequence)const;
    std::optional<int> automaticMaster(int changedDeck,bool willPlay)const;
};
}
