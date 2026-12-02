#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <numeric>
#include <string>
#include <vector>
// Device-free library window profile.
//
// Builds a large synthetic in-memory catalogue, shows the real UsbBrowser
// panel and keeps four decks moving through the existing live-stub.cjs
// simulation. It measures initial display, search, playlist changes and
// drag-to-deck without opening an audio/MIDI device or reading a real
// collection/USB export.
class LibraryWindowProfile final : private Timer {
    Booth& booth;
    File output;
    std::function<void(bool)> finished;
    syzygy::ProcessSampler processes;
    EventLoopProbe loopProbe;
    juce::var catalog;
    std::vector<std::string> searchKeys;
    std::vector<std::vector<int>> playlistTracks;
    juce::Array<juce::var> results;
    double began=Time::getMillisecondCounterHiRes(),readyAt=0;
    bool started=false;
    bool profilePass=true;
    std::shared_ptr<std::atomic_bool> alive=std::make_shared<std::atomic_bool>(true);
    int tickCount=0;

    static double now(){return juce::Time::getMillisecondCounterHiRes();}
    static juce::var statsOf(const std::vector<double>& values){
        if(values.empty())return syzygy::object({{"samples",0}});
        const auto total=std::accumulate(values.begin(),values.end(),0.);
        return syzygy::object({{"samples",static_cast<int>(values.size())},
            {"mean",total/static_cast<double>(values.size())},
            {"maximum",*std::max_element(values.begin(),values.end())}});
    }
    static juce::String trackContentId(const juce::var& track){return track["contentId"].toString();}
    static juce::String trackTitle(const juce::var& track){return track["title"].toString();}
    var resourceSummary(){
        std::vector<double> guiCpu,guiPrivate,wholePrivate;
        const auto report=processes.report();
        if(report.isObject()){
            if(!report["privateCommittedBytes"].isVoid())wholePrivate.push_back(static_cast<double>(report["privateCommittedBytes"]));
            if(auto* rows=report["processes"].getArray())for(const auto& row:*rows){
                if(row["image"].toString()!="Syzygy Native Preview.exe")continue;
                if(!row["cpuPercentHostCapacity"].isVoid())guiCpu.push_back(static_cast<double>(row["cpuPercentHostCapacity"]));
                if(!row["privateCommittedBytes"].isVoid())guiPrivate.push_back(static_cast<double>(row["privateCommittedBytes"]));
            }
        }
        return syzygy::object({{"guiCpuPercent",statsOf(guiCpu)},{"guiPrivateCommit",statsOf(guiPrivate)},
            {"wholePrivateCommit",statsOf(wholePrivate)},
            {"scope","ProcessSampler samples; whole process includes the simulated engine child"}});
    }
    void buildCatalog(){
        constexpr int trackCount=50000,playlistCount=128,entriesPerPlaylist=256;
        juce::Array<juce::var> tracks;
        searchKeys.reserve(static_cast<size_t>(trackCount));
        for(int i=0;i<trackCount;++i){
            const auto title=juce::String("Track ")+juce::String(i+1).paddedLeft('0',6);
            const auto artist=juce::String("Artist ")+juce::String(i%500);
            tracks.add(syzygy::object({{"id",i+1},{"title",title},{"artist",artist},
                {"bpm",120+(i%40)},{"key","8A"},{"contentId","content-"+juce::String(i+1)}}));
            searchKeys.push_back((title+" "+artist).toLowerCase().toStdString());
        }
        juce::Array<juce::var> playlists,entries;
        for(int p=0;p<playlistCount;++p){
            const auto id=p+1;
            playlists.add(syzygy::object({{"id",id},{"name","Playlist "+juce::String(id).paddedLeft('0',3)},
                {"parentId",0},{"isFolder",false},{"contentId","playlist-"+juce::String(id)}}));
            std::vector<std::pair<int,int>> ordered;
            for(int e=0;e<entriesPerPlaylist;++e){
                const int trackIndex=(p*257+e*97)%trackCount;
                entries.add(syzygy::object({{"playlistId",id},{"entryIndex",e},{"trackId",trackIndex+1}}));
                ordered.emplace_back(e,trackIndex+1);
            }
            std::sort(ordered.begin(),ordered.end());
            std::vector<int> expected;
            for(const auto& [order,track]:ordered){juce::ignoreUnused(order);expected.push_back(track);}
            playlistTracks.push_back(std::move(expected));
        }
        catalog=syzygy::object({{"sourceKind","usb"},{"tracks",tracks},{"playlists",playlists},{"entries",entries}});
    }
    int expectedSearchCount(const juce::String& query)const{
        const auto needle=query.toLowerCase().toStdString();
        int count=0;
        for(const auto& key:searchKeys)if(key.find(needle)!=std::string::npos)++count;
        return count;
    }
    bool playlistOrder(int playlistIndex)const{
        auto& library=booth.library;
        if(playlistIndex<0||playlistIndex>=static_cast<int>(playlistTracks.size()))return false;
        const auto& expected=playlistTracks[static_cast<size_t>(playlistIndex)];
        if(library.visible.size()!=expected.size())return false;
        auto* tracks=library.catalog["tracks"].getArray();
        if(!tracks)return false;
        for(size_t i=0;i<expected.size();++i){
            const auto index=library.visible[i];
            if(index<0||index>=tracks->size())return false;
            if(static_cast<int>((*tracks)[index]["id"])!=expected[i])return false;
        }
        return true;
    }
    var measure(const juce::String& name,const std::function<void()>& operation,int expectedVisible=-1){
        loopProbe.gaps.clear();
        const auto before=now();
        operation();
        const auto elapsed=now()-before;
        const auto gaps=loopProbe.report();
        const auto visible=booth.library.visible.size();
        const bool countOk=expectedVisible<0||static_cast<int>(visible)==expectedVisible;
        return syzygy::object({{"operation",name},{"wallMs",elapsed},{"mainThreadBlockMs",elapsed},
            {"visibleRows",static_cast<int>(visible)},{"expectedVisible",expectedVisible},
            {"countOk",countOk},{"callbackGaps",gaps},{"resources",resourceSummary()}});
    }
    void fail(const juce::String& message){
        stopTimer();processes.setActive(false);booth.stopAudio();
        syzygy::writeJson(output,syzygy::object({{"status","FAIL"},{"message",message},
            {"audioDeviceOpened",false},{"simulation",true},{"results",results}}));
        finished(false);
    }
    void runFirstSearchProbe(){
        auto& library=booth.library;
        booth.libraryOpen=true;library.setVisible(true);booth.resized();
        library.roots={booth.tempRoot};
        library.drives.clear(juce::dontSendNotification);
        library.drives.addItem("TEST USB",1);
        library.drives.setSelectedId(1,juce::dontSendNotification);
        library.search.setText({},false);
        library.playlists.setSelectedId(1,juce::dontSendNotification);

        auto initial=measure("initial-catalog",[&]{library.setCatalog(catalog);},50000);
        profilePass&=static_cast<bool>(initial["countOk"]);
        const auto displayBegan=now();
        const auto snapshot=booth.createComponentSnapshot(booth.getLocalBounds(),true,1.f);
        initial.getDynamicObject()->setProperty("displayMs",now()-displayBegan);
        initial.getDynamicObject()->setProperty("displayWidth",snapshot.getWidth());
        initial.getDynamicObject()->setProperty("displayHeight",snapshot.getHeight());
        results.add(initial);

        // First non-empty search after a fresh catalogue. Let the 10 ms probe
        // run after the synchronous filter so the callback gap is observable.
        loopProbe.gaps.clear();
        const auto blockBegan=now();
        library.search.setText("Track 000123",false);
        library.filter();
        const auto blockMs=now()-blockBegan;
        const auto visible=library.visible.size();
        const auto displayStarted=now();
        booth.createComponentSnapshot(booth.getLocalBounds(),true,1.f);
        const auto displayMs=now()-displayStarted;
        const auto flag=alive;
        juce::Timer::callAfterDelay(40,[this,flag,blockMs,displayMs,visible]{
            if(!flag->load())return;
            const auto gaps=loopProbe.report();
            auto row=syzygy::object({{"operation","first-search-cold"},
                {"wallMs",blockMs},{"mainThreadBlockMs",blockMs},
                {"firstKeyToRowsMs",blockMs},{"firstKeyToDisplayMs",blockMs+displayMs},
                {"displayMs",displayMs},{"visibleRows",static_cast<int>(visible)},
                {"expectedVisible",1},{"countOk",visible==1},
                {"callbackGaps",gaps},{"resources",resourceSummary()}});
            profilePass&=visible==1;
            results.add(row);
            waitForIndex();
        });
    }
    void waitForIndex(int remaining=100){
        if(booth.library.searchIndexValid||remaining<=0){runWarmFirstSearch();return;}
        const auto flag=alive;
        juce::Timer::callAfterDelay(10,[this,flag,remaining]{
            if(flag->load())waitForIndex(remaining-1);
        });
    }
    void runWarmFirstSearch(){
        auto& library=booth.library;
        const auto expected=expectedSearchCount("Artist 42");
        loopProbe.gaps.clear();
        const auto blockBegan=now();
        library.search.setText("Artist 42",false);
        library.filter();
        const auto blockMs=now()-blockBegan;
        const auto visible=library.visible.size();
        const auto displayStarted=now();
        booth.createComponentSnapshot(booth.getLocalBounds(),true,1.f);
        const auto displayMs=now()-displayStarted;
        const auto flag=alive;
        juce::Timer::callAfterDelay(40,[this,flag,blockMs,displayMs,visible,expected]{
            if(!flag->load())return;
            const auto gaps=loopProbe.report();
            auto row=syzygy::object({{"operation","first-search-warm"},
                {"wallMs",blockMs},{"mainThreadBlockMs",blockMs},
                {"firstKeyToRowsMs",blockMs},{"firstKeyToDisplayMs",blockMs+displayMs},
                {"displayMs",displayMs},{"visibleRows",static_cast<int>(visible)},
                {"expectedVisible",expected},{"countOk",static_cast<int>(visible)==expected},
                {"callbackGaps",gaps},{"resources",resourceSummary()}});
            profilePass&=static_cast<int>(visible)==expected;
            results.add(row);
            runRapidTyping();
        });
    }
    void runRapidTyping(){
        auto& library=booth.library;
        const juce::String query="Artist 42";
        const auto expected=expectedSearchCount(query);
        std::vector<double> perKey;
        library.search.setText({},false);
        for(int n=1;n<=query.length();++n){
            const auto began=now();
            library.search.setText(query.substring(0,n),false);
            library.filter();
            perKey.push_back(now()-began);
        }
        const auto total=std::accumulate(perKey.begin(),perKey.end(),0.);
        std::sort(perKey.begin(),perKey.end());
        const auto median=perKey.empty()?0.:perKey[(perKey.size()-1)/2];
        const bool pass=library.visible.size()==expected;
        results.add(syzygy::object({{"operation","rapid-typing"},{"keys",query.length()},
            {"totalMs",total},{"medianMs",median},{"finalVisible",static_cast<int>(library.visible.size())},
            {"expected",expected},{"pass",pass}}));
        profilePass&=pass;
        runProfile();
    }
    void runProfile(){
        auto& library=booth.library;
        const juce::StringArray queries{"Track 000123","Artist 42","track 0001","no-such-track"};
        for(const auto& query:queries){
            const auto expected=expectedSearchCount(query);
            auto row=measure("search:"+query,[&]{
                library.playlists.setSelectedId(1,juce::dontSendNotification);
                library.search.setText(query,false);
                library.filter();
            },expected);
            profilePass&=static_cast<bool>(row["countOk"]);
            results.add(row);
        }
        library.search.setText({},false);library.playlists.setSelectedId(1,juce::dontSendNotification);library.filter();

        for(const int playlist:{0,32,99}){
            auto row=measure("playlist:"+juce::String(playlist+1),[&]{
                library.playlists.setSelectedId(playlist+2,juce::dontSendNotification);
                library.filter();
            },static_cast<int>(playlistTracks[static_cast<size_t>(playlist)].size()));
            const bool order=playlistOrder(playlist);
            row.getDynamicObject()->setProperty("playlistOrder",order);
            profilePass&=order&&static_cast<bool>(row["countOk"]);
            results.add(row);
        }

        library.playlists.setSelectedId(2,juce::dontSendNotification);library.filter();
        library.table.selectRow(10);
        auto* tracks=library.catalog["tracks"].getArray();
        const auto selectedContent=tracks&&!library.visible.empty()
            ?trackContentId((*tracks)[library.visible[static_cast<size_t>(juce::jlimit(0,static_cast<int>(library.visible.size())-1,10))]])
            :juce::String{};
        auto refresh=measure("refresh-preserve-selection",[&]{library.setCatalog(catalog,true);});
        const int selectedRow=library.table.getSelectedRow();
        const bool selectionPreserved=selectedRow>=0&&tracks&&selectedRow<static_cast<int>(library.visible.size())
            &&trackContentId((*tracks)[library.visible[static_cast<size_t>(selectedRow)]])==selectedContent;
        refresh.getDynamicObject()->setProperty("selectionPreserved",selectionPreserved);
        profilePass&=selectionPreserved;
        results.add(refresh);

        library.playlists.setSelectedId(1,juce::dontSendNotification);
        library.search.setText("Track 000777",false);library.filter();
        library.table.selectRow(0);
        juce::SparseSet<int> selected;selected.addRange({0,1});
        const auto payloadBegan=now();
        const auto payload=library.getDragSourceDescription(selected);
        const auto payloadMs=now()-payloadBegan;
        const bool payloadValid=syzygy::isUsbTrackDrag(payload)
            &&static_cast<int>(payload["trackId"])==777
            &&payload["contentId"].toString()=="content-777";
        library.search.setText("Artist 42",false);library.filter();
        const bool stableIdentity=payload["contentId"].toString()=="content-777"
            &&static_cast<int>(payload["trackId"])==777;
        int drops=0;bool dropIdentity=true;
        for(size_t i=0;i<4;++i){
            auto& deck=booth.decks[i];const auto real=deck.onUsbDrop;
            deck.playing=false;
            deck.onUsbDrop=[&,i](juce::File root,int id,juce::String content){
                ++drops;
                dropIdentity&=root==booth.tempRoot&&id==777&&content=="content-777"&& &deck==&booth.decks[i];
            };
            deck.itemDropped({payload,&library.table,{20,20}});
            deck.onUsbDrop=real;
        }
        auto drag=syzygy::object({{"operation","drag-to-four-decks"},{"payloadMs",payloadMs},
            {"payloadValid",payloadValid},{"stableIdentity",stableIdentity},{"drops",drops},
            {"dropIdentity",dropIdentity},{"resources",resourceSummary()}});
        profilePass&=payloadValid&&stableIdentity&&drops==4&&dropIdentity;
        results.add(drag);

        // Warm both indices on the 50k catalogue, then switch to a small
        // catalogue with no active filter. The old search strings and id map
        // must be released even though no filter rebuilds them.
        const auto warmIndexBytes=library.indexBytes();
        const auto warmSearchEntries=library.searchIndexEntries();
        const auto warmTrackEntries=library.trackIndexEntries();
        juce::Array<juce::var> smallTracks,smallPlaylists,smallEntries;
        for(int i=0;i<100;++i)smallTracks.add(syzygy::object({{"id",i+1},
            {"title","Small "+juce::String(i+1).paddedLeft('0',4)},{"artist","Small Artist "+juce::String(i%7)},
            {"bpm",120+(i%20)},{"key","8A"},{"contentId","small-"+juce::String(i+1)}}));
        for(int p=0;p<2;++p){
            smallPlaylists.add(syzygy::object({{"id",p+1},{"name","Small List "+juce::String(p+1)},
                {"parentId",0},{"isFolder",false},{"contentId","small-list-"+juce::String(p+1)}}));
            for(int e=0;e<8;++e)smallEntries.add(syzygy::object({{"playlistId",p+1},
                {"entryIndex",e},{"trackId",(p*8+e)%100+1}}));
        }
        auto smallCatalog=syzygy::object({{"sourceKind","usb"},{"tracks",smallTracks},
            {"playlists",smallPlaylists},{"entries",smallEntries}});
        library.search.setText({},false);
        library.playlists.setSelectedId(1,juce::dontSendNotification);
        auto switched=measure("switch-to-small-catalog",[&]{library.setCatalog(smallCatalog);},100);
        const auto smallIndexBytes=library.indexBytes();
        const auto smallSearchEntries=library.searchIndexEntries();
        const auto smallTrackEntries=library.trackIndexEntries();
        const bool indexReleased=smallIndexBytes<1024&&smallSearchEntries==0&&smallTrackEntries==0;
        switched.getDynamicObject()->setProperty("warmIndexBytes",static_cast<juce::int64>(warmIndexBytes));
        switched.getDynamicObject()->setProperty("smallIndexBytes",static_cast<juce::int64>(smallIndexBytes));
        switched.getDynamicObject()->setProperty("indexReleased",indexReleased);
        profilePass&=indexReleased;
        results.add(switched);
        results.add(syzygy::object({{"operation","index-memory"},
            {"warmBytes",static_cast<juce::int64>(warmIndexBytes)},
            {"smallBytes",static_cast<juce::int64>(smallIndexBytes)},
            {"warmSearchEntries",static_cast<juce::int64>(warmSearchEntries)},
            {"smallSearchEntries",static_cast<juce::int64>(smallSearchEntries)},
            {"warmTrackEntries",static_cast<juce::int64>(warmTrackEntries)},
            {"smallTrackEntries",static_cast<juce::int64>(smallTrackEntries)},
            {"released",indexReleased}}));
        catalog=juce::var{};

        library.search.setText("Small 0001",false);library.filter();
        const bool smallSearch=library.visible.size()==1;
        library.search.setText({},false);library.playlists.setSelectedId(2,juce::dontSendNotification);library.filter();
        bool smallOrder=library.visible.size()==8;
        if(smallOrder){auto* tracks=library.catalog["tracks"].getArray();
            for(int i=0;i<8&&tracks;++i)smallOrder&=static_cast<int>((*tracks)[library.visible[static_cast<size_t>(i)]]["id"])==i+1;}

        juce::Array<juce::var> dupTracks,dupPlaylists,dupEntries;
        dupTracks.add(syzygy::object({{"id",1},{"title","Dup First"},{"artist","A"},{"bpm",120},{"key","8A"},{"contentId","dup-first"}}));
        dupTracks.add(syzygy::object({{"id",1},{"title","Dup Second"},{"artist","B"},{"bpm",121},{"key","8A"},{"contentId","dup-second"}}));
        dupPlaylists.add(syzygy::object({{"id",1},{"name","Dup List"},{"parentId",0},{"isFolder",false},{"contentId","dup-list"}}));
        dupEntries.add(syzygy::object({{"playlistId",1},{"entryIndex",0},{"trackId",1}}));
        auto duplicateCatalog=syzygy::object({{"sourceKind","usb"},{"tracks",dupTracks},
            {"playlists",dupPlaylists},{"entries",dupEntries}});
        library.search.setText({},false);library.playlists.setSelectedId(1,juce::dontSendNotification);
        library.setCatalog(duplicateCatalog);library.playlists.setSelectedId(2,juce::dontSendNotification);library.filter();
        auto* dupArray=library.catalog["tracks"].getArray();
        const auto duplicateTitle=dupArray&&!library.visible.empty()
            ?(*dupArray)[library.visible[0]]["title"].toString():juce::String{};
        const bool duplicateLast=duplicateTitle=="Dup Second";
        library.table.selectRow(0);juce::SparseSet<int> duplicateSelected;duplicateSelected.addRange({0,1});
        const auto duplicatePayload=library.getDragSourceDescription(duplicateSelected);
        library.search.setText("Dup First",false);library.filter();
        const bool duplicateDragStable=duplicatePayload["title"].toString()=="Dup Second"
            &&duplicatePayload["contentId"].toString()=="dup-second";
        const bool smallChecks=smallSearch&&smallOrder&&duplicateLast&&duplicateDragStable;
        profilePass&=smallChecks;
        results.add(syzygy::object({{"operation","small-catalog-and-duplicate-id"},
            {"smallSearch",smallSearch},{"smallPlaylistOrder",smallOrder},
            {"duplicateIdUsesLast",duplicateLast},{"frozenDragIdentity",duplicateDragStable},
            {"pass",smallChecks}}));

        // Active-filter refresh, source switch and panel close must not let old
        // rows survive into the current view.
        library.playlists.setSelectedId(1,juce::dontSendNotification);
        library.search.setText("Dup First",false);library.filter();
        const auto activeBefore=library.visible.size();
        library.setCatalog(duplicateCatalog,true);
        const bool refreshActive=library.visible.size()==activeBefore&&activeBefore==1;
        juce::Array<juce::var> emptyTracks,emptyPlaylists,emptyEntries;
        auto emptyCatalog=syzygy::object({{"sourceKind","usb"},{"tracks",emptyTracks},
            {"playlists",emptyPlaylists},{"entries",emptyEntries}});
        library.setCatalog(emptyCatalog);
        const bool emptySwitch=library.visible.empty()&&library.getNumRows()==0;
        library.setCatalog(duplicateCatalog);library.search.setText("Dup First",false);library.filter();
        const bool restored=library.visible.size()==1;
        booth.libraryOpen=false;library.setVisible(false);booth.resized();
        library.setVisible(true);booth.libraryOpen=true;booth.resized();
        const bool panelReopen=library.getNumRows()==1&&library.visible.size()==1;
        const bool edge=refreshActive&&emptySwitch&&restored&&panelReopen;
        profilePass&=edge;
        results.add(syzygy::object({{"operation","refresh-source-switch-panel-close"},
            {"refreshActive",refreshActive},{"emptySwitch",emptySwitch},
            {"restored",restored},{"panelReopen",panelReopen},{"pass",edge}}));

        const auto state=booth.engine.snapshot();
        syzygy::writeJson(output,syzygy::object({{"status",profilePass?"PASS":"FAIL"},
            {"simulation",true},{"audioDeviceOpened",false},{"engineDevice",state.device},
            {"catalogTracks",50000},{"playlists",128},{"entries",32768},
            {"results",results},
            {"scope","Actual UsbBrowser component and four simulated decks. Synthetic in-memory catalogue, isolated profile, no real collection/USB file, no audio/MIDI device, no physical listening."}}));
        booth.stopAudio();
        finished(profilePass);
    }
    void timerCallback()override{
        const auto current=now();
        const auto state=booth.engine.snapshot();
        if(!state.error.isEmpty()){fail(state.error);return;}
        if(!started){
            if(current-began>40000){fail("Simulated decks did not become ready");return;}
            if(!booth.audioReady||!std::all_of(booth.decks.begin(),booth.decks.end(),[](const Deck& deck){return deck.engineReady;}))return;
            for(auto& deck:booth.decks)if(!deck.playing)deck.play.onClick();
            processes.setActive(true);
            started=true;readyAt=current;
            return;
        }
        if(current-readyAt<1200)return;
        stopTimer();
        runFirstSearchProbe();
    }
public:
    LibraryWindowProfile(Booth& boothToProfile,File destination,std::function<void(bool)> done)
        :booth(boothToProfile),output(std::move(destination)),finished(std::move(done)){
        output.getParentDirectory().createDirectory();
        buildCatalog();
        auto track=std::make_shared<Track>();
        track->sampleRate=24000;track->channels=2;track->duration=30;
        track->frames=static_cast<int64>(track->duration*track->sampleRate);
        track->grid={120,0,{},false};track->bpm=120;
        track->title="Library window workload";track->identity=String::repeatedString("l",64);
        track->pcm=booth.tempRoot.getChildFile("library-window.f32");
        {FileOutputStream pcm(track->pcm);std::array<float,8192> block{};
         for(int channel=0;channel<2;++channel)for(int64 offset=0;offset<track->frames;offset+=static_cast<int64>(block.size())){
             const auto count=static_cast<int>(jmin<int64>(static_cast<int64>(block.size()),track->frames-offset));
             for(int i=0;i<count;++i)block[static_cast<size_t>(i)]=static_cast<float>(.04*std::sin((offset+i)*2*MathConstants<double>::pi*(channel?330:220)/track->sampleRate));
             if(!pcm.write(block.data(),static_cast<size_t>(count)*sizeof(float)))throw std::runtime_error("Cannot write library window fixture");
         }}
        track->bands.resize(static_cast<size_t>(track->duration*150*3));
        for(size_t i=0;i<track->bands.size()/3;++i){
            const auto pulse=std::exp(-static_cast<double>(i%75)/12);
            track->bands[i*3]=static_cast<unsigned char>(18+90*pulse);
            track->bands[i*3+1]=static_cast<unsigned char>(10+55*pulse);
            track->bands[i*3+2]=static_cast<unsigned char>(5+35*pulse);
        }
        for(size_t i=0;i<4;++i)booth.decks[i].show(track);
        booth.getTopLevelComponent()->toFront(true);
        booth.getTopLevelComponent()->setAlwaysOnTop(true);
        booth.startSimulation(output.withFileExtension("ipc.json"),4,true);
        processes.setActive(false);
        startTimer(20);
    }
    ~LibraryWindowProfile()override{alive->store(false);stopTimer();processes.setActive(false);}
};
