#pragma once
#include "SharedSession.h"
namespace syzygy {
// Explicit acceptance instrumentation. Ordinary startup never creates this
// object, polls command files or connects a room helper.
class DeckStateProbe final : private juce::Timer {
    SharedSession session;
    juce::File output,commands;
    juce::Array<juce::var> errors;
    juce::Array<juce::var> transferEvents;
    std::function<void()> finished;
    double endAt=0;
    int lastCommand=0;
    std::array<int,4> deckCallbacks{};
    std::array<std::pair<double,double>,4> syncGrids{{{120,0},{126,0},{120,0},{120,0}}};
    void write(const char* state){
        juce::Array<juce::var> decks;
        for(int i=0;i<4;++i)decks.add(object({{"deck",i},{"callbacks",deckCallbacks[static_cast<size_t>(i)]},{"transportPlan",session.timelines.transportPlan(i,session.now())},{"transportAtNow",session.timelines.transportAt(i,session.now())},{"load",session.timelines.load(i)},{"transport",session.timelines.transport(i)},{"jog",session.jogs.winner(session.timelines.load(i),session.timelines.transportAt(i,session.now()))}}));
        juce::Array<juce::var> cursors;for(const auto& [peer,c]:session.cursors.frames)cursors.add(object({{"peer",peer},{"name",c.name},{"seq",c.sequence},{"visible",c.visible},{"target",c.target},{"x",c.x},{"y",c.y},{"u",c.u},{"v",c.v},{"pressed",c.pressed}}));
        writeJson(output,object({{"status",state},{"session",session.diagnostics()},{"decks",decks},{"cursors",cursors},{"errors",errors},{"transferEvents",transferEvents},{"audioDeviceOpened",false},{"midiDeviceOpened",false},{"sharedPlaybackTested",false}}));
    }
    void timerCallback()override{
        if(commands.existsAsFile()&&commands.getSize()<1024*1024)try{
            const auto input=readJson(commands);
            if(auto* rows=input.getArray())for(const auto& row:*rows){
                const int id=row["id"];if(id<=lastCommand)continue;lastCommand=id;
                const auto c=row["command"];const auto t=c["t"].toString();bool ok=true;
                if(t=="load")ok=session.loadTrack(c["deck"],c["identity"].toString(),c["duration"],c["analysisHash"].toString());
                else if(t=="track-register")ok=session.registerTrack(juce::File(c["source"].toString()),juce::File(c["analysis"].toString()),c["identity"].toString(),c["analysisHash"].toString(),juce::Uuid().toString());
                else if(t=="track-request")ok=session.requestTrack(c["peer"].toString(),c["identity"].toString(),c["analysisHash"].toString());
                else if(t=="track-release")ok=session.releaseTrack(c["identity"].toString(),c["analysisHash"].toString());
                else if(t=="transport")ok=session.transport(c["deck"],c["pos"],c["rate"],c["playing"],c["launch"],c["seamless"],c["ramp"],c["at"].isVoid()?std::nullopt:std::optional<double>{static_cast<double>(c["at"])});
                else if(t=="sync-enable")ok=session.setSync(c["deck"],c["on"]);
                else if(t=="sync-master")ok=session.setSyncMaster(c["deck"]);
                else if(t=="follow-tempo")ok=session.followTempo(c["deck"],{c["at"],c["from"],c["to"]});
                else if(t=="cursor")ok=session.publishCursor(c["x"],c["y"],c["target"].toString(),c["u"],c["v"],c["pressed"]);
                else if(t=="sync-plan")ok=session.syncPlan(c["deck"],c["plan"]);
                else if(t=="sync-plan-invalid")ok=!session.syncPlan(c["deck"],c["plan"]);
                else if(t=="sync-plan-replay")ok=session.retransmitSyncPlan(c["facts"]);
                else if(t=="jog"){const bool fresh=c["gesture"].isVoid();const auto at=session.now();ok=session.jog(c["deck"],fresh?session.nextAuthorSequence():static_cast<juce::int64>(c["gesture"]),fresh?at:static_cast<double>(c["startAt"]),c["active"],c["scratch"],c["hand"],c["deadStop"],c["pos"],c["posAt"].isVoid()?at:static_cast<double>(c["posAt"]),c["rate"].isVoid()?1.:static_cast<double>(c["rate"]),c["playing"].isVoid()?true:static_cast<bool>(c["playing"]));}
                else if(t=="control")session.control(c["path"].toString(),c["value"],c["at"].isVoid()?std::nullopt:std::optional<double>{static_cast<double>(c["at"])});
                else if(t=="cue-edit")ok=session.editCue(c["deck"],c["slot"],c["cue"]);
                else if(t=="grid-edit")ok=session.editGrid(c["deck"],c["grid"]);
                else if(t=="loop-edit")ok=session.loop(c["deck"],c["state"],c["placement"],c["at"].isVoid()?std::nullopt:std::optional<double>{static_cast<double>(c["at"])});
                else if(t=="finish")endAt=0;
                else if(t=="jog-replay")ok=session.retransmitJog(c["fact"]);
                else if(t=="reconnect")session.reconnect();else if(t=="handoff")session.handoff(c["peer"].toString());else if(t=="disconnect")session.disconnect();else ok=false;
                if(!ok)errors.add("Rejected command "+juce::String(id));
            }
        }catch(const std::exception& e){errors.add(juce::String(e.what()));}
        if(SharedSession::localNow()>=endAt){stopTimer();write("CAPTURED");session.stop();if(finished)finished();return;}
        write("RUNNING");
    }
public:
    DeckStateProbe(const juce::File& configFile,const juce::File& out,const juce::File& node,const juce::File& script,std::function<void()> done):output(out),commands(out.withFileExtension("commands.json")),finished(std::move(done)){
        output.getParentDirectory().createDirectory();const auto config=readJson(configFile);
        endAt=SharedSession::localNow()+juce::jlimit(1000,60000,config["durationMs"].isVoid()?20000:static_cast<int>(config["durationMs"]));
        session.syncMetadata=[this](int deck)->std::optional<std::pair<double,double>>{return syncGrids[static_cast<size_t>(deck)];};
        session.deckApplied=[this](int deck,const juce::var&,const juce::var&,bool){++deckCallbacks[static_cast<size_t>(deck)];};
        session.trackEvent=[this](const juce::var& event){if(transferEvents.size()<128)transferEvents.add(event);if(event["t"].toString()=="track-error")errors.add(event["message"]);};
        session.failed=[this](juce::String message){errors.add(message);};session.start(node,script,config);write("RUNNING");startTimer(40);
    }
    ~DeckStateProbe()override{stopTimer();session.stop();}
};
}
