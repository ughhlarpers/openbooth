#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <numeric>
#include <string>
#include <vector>
// Device-free source-selection profile.
//
// Opens generated plain SQLite collections through Booth::openUsb (the normal
// background catalogue reader), then measures source selection to usable rows,
// first key to visible results, rapid typing, preserve refresh, source switch
// and panel close/reopen with four simulated decks. The worker prepares the
// search index; no audio/MIDI device or personal library is used.
class LibrarySourceProfile final : private Timer {
    Booth& booth;
    File largeSource,smallSource,output;
    std::function<void(bool)> finished;
    syzygy::ProcessSampler processes;
    EventLoopProbe loopProbe;
    juce::Array<juce::var> results;
    std::shared_ptr<std::atomic_bool> alive=std::make_shared<std::atomic_bool>(true);
    double began=Time::getMillisecondCounterHiRes(),readyAt=0,phaseAt=0,sourceBegan=0,refreshBegan=0,smallBegan=0,warmupBegan=0;
    int phase=0;
    bool started=false,profilePass=true;
    double firstBlock=0,firstDisplay=0;
    size_t firstVisible=0;
    juce::String selectedContent;

    static double now(){return juce::Time::getMillisecondCounterHiRes();}
    static juce::var statsOf(const std::vector<double>& values){
        if(values.empty())return syzygy::object({{"samples",0}});
        const auto total=std::accumulate(values.begin(),values.end(),0.);
        return syzygy::object({{"samples",static_cast<int>(values.size())},
            {"mean",total/static_cast<double>(values.size())},
            {"maximum",*std::max_element(values.begin(),values.end())}});
    }
    static juce::String contentIdAt(const syzygy::UsbBrowser& library,int row){
        auto* tracks=library.catalog["tracks"].getArray();
        if(!tracks||row<0||row>=static_cast<int>(library.visible.size()))return {};
        return (*tracks)[library.visible[static_cast<size_t>(row)]]["contentId"].toString();
    }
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
            {"wholePrivateCommit",statsOf(wholePrivate)},{"scope","ProcessSampler samples; whole process includes the simulated engine child"}});
    }
    var sourceRow(const juce::String& operation,double milliseconds){
        auto& library=booth.library;
        return syzygy::object({{"operation",operation},{"sourceToRowsMs",milliseconds},
            {"rows",library.getNumRows()},{"searchEntries",static_cast<juce::int64>(library.searchIndexEntries())},
            {"trackEntries",static_cast<juce::int64>(library.trackIndexEntries())},
            {"indexBytes",static_cast<juce::int64>(library.indexBytes())},
            {"resources",resourceSummary()}});
    }
    bool playlistOrder(int playlistIndex){
        auto& library=booth.library;
        auto* lists=library.catalog["playlists"].getArray();
        auto* entries=library.catalog["entries"].getArray();
        auto* tracks=library.catalog["tracks"].getArray();
        if(!lists||!entries||!tracks||playlistIndex<0||playlistIndex>=lists->size())return false;
        const auto id=static_cast<int>((*lists)[playlistIndex]["id"]);
        std::vector<std::pair<int,int>> expected;
        for(const auto& e:*entries)if(static_cast<int>(e["playlistId"])==id)expected.emplace_back(static_cast<int>(e["entryIndex"]),static_cast<int>(e["trackId"]));
        std::sort(expected.begin(),expected.end());
        if(library.visible.size()!=expected.size())return false;
        for(size_t i=0;i<expected.size();++i){
            const auto row=library.visible[i];
            if(row<0||row>=tracks->size())return false;
            if(static_cast<int>((*tracks)[row]["id"])!=expected[i].second)return false;
        }
        return true;
    }
    void fail(const juce::String& message){
        stopTimer();processes.setActive(false);booth.stopAudio();
        syzygy::writeJson(output,syzygy::object({{"status","FAIL"},{"message",message},
            {"audioDeviceOpened",false},{"simulation",true},{"results",results}}));
        finished(false);
    }
    void startFirstSearch(){
        auto& library=booth.library;
        library.playlists.setSelectedId(1,juce::dontSendNotification);
        library.search.setText({},false);
        library.filter();
        loopProbe.gaps.clear();
        const auto began=now();
        library.search.setText("Track 000123",false);
        library.filter();
        firstBlock=now()-began;
        firstVisible=library.visible.size();
        const auto displayBegan=now();
        booth.createComponentSnapshot(booth.getLocalBounds(),true,1.f);
        firstDisplay=now()-displayBegan;
        phase=2;phaseAt=now();
    }
    void finishFirstSearch(){
        auto& library=booth.library;
        const auto gaps=loopProbe.report();
        results.add(syzygy::object({{"operation","first-search"},
            {"wallMs",firstBlock},{"mainThreadBlockMs",firstBlock},
            {"firstKeyToRowsMs",firstBlock},{"firstKeyToDisplayMs",firstBlock+firstDisplay},
            {"displayMs",firstDisplay},{"visibleRows",static_cast<int>(firstVisible)},
            {"expectedVisible",1},{"countOk",firstVisible==1},
            {"callbackGaps",gaps},{"resources",resourceSummary()}}));
        profilePass&=firstVisible==1;

        // Rapid typing against the worker-prepared index.
        const juce::String query="Artist 042";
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
        const bool rapid=library.visible.size()>0;
        results.add(syzygy::object({{"operation","rapid-typing"},{"keys",query.length()},
            {"totalMs",total},{"medianMs",median},{"finalVisible",static_cast<int>(library.visible.size())},
            {"pass",rapid}}));
        profilePass&=rapid;

        // Playlist order and frozen drag identity on the loaded catalogue.
        library.search.setText({},false);
        library.playlists.setSelectedId(3,juce::dontSendNotification);library.filter();
        const bool order=playlistOrder(1);
        library.table.selectRow(0);
        juce::SparseSet<int> selected;selected.addRange({0,1});
        const auto payload=library.getDragSourceDescription(selected);
        const bool payloadValid=syzygy::isUsbTrackDrag(payload);
        const auto payloadContent=payload["contentId"].toString();
        library.search.setText("Artist 042",false);library.filter();
        const bool stable=payloadValid&&payloadContent.isNotEmpty()
            &&payload["contentId"].toString()==payloadContent;
        results.add(syzygy::object({{"operation","catalogue-checks"},{"playlistOrder",order},
            {"dragPayloadValid",payloadValid},{"dragIdentityStable",stable},{"pass",order&&payloadValid&&stable}}));
        profilePass&=order&&payloadValid&&stable;

        // Preserve refresh through the normal source-selection path.
        library.search.setText({},false);
        library.playlists.setSelectedId(3,juce::dontSendNotification);
        library.filter();
        library.table.selectRow(10);
        selectedContent=contentIdAt(library,10);
        refreshBegan=now();
        booth.openUsb(largeSource,true);
        phase=3;
    }
    void timerCallback()override{
        const auto current=now();
        auto& library=booth.library;
        const auto state=booth.engine.snapshot();
        if(!state.error.isEmpty()){fail(state.error);return;}
        if(!started){
            if(current-began>40000){fail("Simulated decks did not become ready");return;}
            if(!booth.audioReady||!std::all_of(booth.decks.begin(),booth.decks.end(),[](const Deck& d){return d.engineReady;}))return;
            for(auto& deck:booth.decks)if(!deck.playing)deck.play.onClick();
            processes.setActive(true);
            booth.libraryOpen=true;library.setVisible(true);booth.resized();
            library.roots={largeSource,smallSource};
            library.drives.clear(juce::dontSendNotification);
            library.drives.addItem("LARGE",1);
            library.drives.addItem("SMALL",2);
            library.drives.setSelectedId(1,juce::dontSendNotification);
            started=true;warmupBegan=now();phase=5;return;
        }
        if(phase==5){
            if(current-warmupBegan<1200)return;
            sourceBegan=now();booth.openUsb(largeSource);phase=1;return;
        }
        if(phase==1){
            if(current-sourceBegan>30000){fail("Large collection did not publish");return;}
            if(booth.libraryReadPending()||library.getNumRows()==0)return;
            const auto elapsed=now()-sourceBegan;
            results.add(sourceRow("source-selection-large",elapsed));
            startFirstSearch();return;
        }
        if(phase==2){
            if(current-phaseAt<40)return;
            finishFirstSearch();return;
        }
        if(phase==3){
            if(current-refreshBegan>30000){fail("Preserve refresh did not publish");return;}
            if(booth.libraryReadPending())return;
            const auto elapsed=now()-refreshBegan;
            const bool selection=contentIdAt(library,library.table.getSelectedRow())==selectedContent;
            auto row=sourceRow("source-refresh-preserve",elapsed);
            row.getDynamicObject()->setProperty("selectionPreserved",selection);
            results.add(row);profilePass&=selection;
            library.search.setText({},false);library.playlists.setSelectedId(1,juce::dontSendNotification);library.filter();
            smallBegan=now();
            library.drives.setSelectedId(2,juce::sendNotificationSync);
            phase=4;return;
        }
        if(phase==4){
            if(current-smallBegan>30000){fail("Small collection did not publish");return;}
            if(booth.libraryReadPending())return;
            const auto elapsed=now()-smallBegan;
            auto row=sourceRow("source-switch-small",elapsed);
            const auto smallRows=library.getNumRows();
            library.search.setText("Track 000001",false);library.filter();
            const bool oldGone=smallRows==100&&library.visible.size()==1;
            row.getDynamicObject()->setProperty("smallRows",smallRows);
            row.getDynamicObject()->setProperty("searchRows",static_cast<int>(library.visible.size()));
            row.getDynamicObject()->setProperty("oldResultsGone",oldGone);
            results.add(row);profilePass&=oldGone;
            library.search.setText({},false);library.filter();
            booth.libraryOpen=false;library.setVisible(false);booth.resized();
            library.setVisible(true);booth.libraryOpen=true;booth.resized();
            const bool reopened=library.getNumRows()==100;
            results.add(syzygy::object({{"operation","panel-close-reopen"},{"rows",library.getNumRows()},
                {"pass",reopened}}));
            profilePass&=reopened;

            // Queue both reads in one message callback, then edit the query
            // while the earlier catalogue is queued behind the same worker.
            library.drives.setSelectedId(1,juce::sendNotificationSync);
            library.drives.setSelectedId(2,juce::sendNotificationSync);
            library.search.setText("Track 049999",false);library.filter();
            library.search.setText("Track 000001",false);library.filter();
            booth.libraryButton.onClick();
            phaseAt=now();phase=6;return;
        }
        if(phase==6){
            if(current-phaseAt>30000){fail("Latest catalogue generation did not publish");return;}
            if(booth.libraryReadPending()){
                if(library.getNumRows()!=0){fail("Obsolete catalogue published while loading the latest generation");return;}
                return;
            }
            booth.libraryButton.onClick();
            const bool indexed=library.searchIndexEntries()==100&&library.trackIndexEntries()==100;
            const bool latest=library.getNumRows()==1&&contentIdAt(library,0).isNotEmpty()&&
                library.drives.getSelectedId()==2&&library.isVisible();
            juce::SparseSet<int> selected;selected.addRange({0,1});
            const auto payload=library.getDragSourceDescription(selected);
            const bool sourceMatches=syzygy::isUsbTrackDrag(payload)&&
                payload["root"].toString()==smallSource.getFullPathName();
            results.add(syzygy::object({{"operation","stale-generation"},{"rows",library.getNumRows()},
                {"indexMatches",indexed},{"sourceMatches",sourceMatches},{"pass",latest&&indexed&&sourceMatches}}));
            profilePass&=latest&&indexed&&sourceMatches;

            // Hold the second selection notification until the first read
            // finishes. Generation alone still identifies the earlier read.
            library.drives.setSelectedId(1,juce::sendNotificationSync);
            library.drives.setSelectedId(2,juce::dontSendNotification);
            phaseAt=now();phase=7;return;
        }
        if(phase==7){
            if(current-phaseAt>30000){fail("Previous source read did not finish");return;}
            if(booth.libraryReadPending())return;
            const auto rows=library.getNumRows();
            const bool discarded=rows==0&&library.searchIndexEntries()==0&&!booth.libraryWatch.isTimerRunning();
            results.add(syzygy::object({{"operation","source-changed-before-notification"},
                {"obsoleteRows",rows},{"pass",discarded}}));
            profilePass&=discarded;
            library.drives.onChange();
            phaseAt=now();phase=8;return;
        }
        if(phase==8){
            if(current-phaseAt>30000){fail("Selected source did not recover after notification");return;}
            if(booth.libraryReadPending())return;
            juce::SparseSet<int> selected;selected.addRange({0,1});
            const auto payload=library.getDragSourceDescription(selected);
            const bool recovered=library.getNumRows()==1&&library.searchIndexEntries()==100&&
                syzygy::isUsbTrackDrag(payload)&&payload["root"].toString()==smallSource.getFullPathName();
            results.add(syzygy::object({{"operation","source-matches-after-notification"},{"pass",recovered}}));
            profilePass&=recovered;
            syzygy::writeJson(output,syzygy::object({{"status",profilePass?"PASS":"FAIL"},
                {"simulation",true},{"audioDeviceOpened",false},{"engineDevice",state.device},
                {"backingScale",booth.getPeer()?booth.getPeer()->getPlatformScaleFactor():0.},
                {"renderer",[this]{if(auto* peer=booth.getPeer()){auto names=peer->getAvailableRenderingEngines();if(!names.isEmpty())return names[peer->getCurrentRenderingEngine()];}return juce::String{};}()},
                {"results",results},
                {"scope","Actual UsbBrowser and Booth background catalogue worker, generated plain SQLite collection, four simulated decks. No personal library, audio/MIDI device, listening, WAN or macOS."}}));
            stopTimer();processes.setActive(false);booth.stopAudio();finished(profilePass);return;
        }
    }
public:
    LibrarySourceProfile(Booth& boothToProfile,File largeSource,File smallSource,File destination,std::function<void(bool)> done)
        :booth(boothToProfile),largeSource(std::move(largeSource)),smallSource(std::move(smallSource)),
         output(std::move(destination)),finished(std::move(done)){
        output.getParentDirectory().createDirectory();
        auto track=std::make_shared<Track>();
        track->sampleRate=24000;track->channels=2;track->duration=30;
        track->frames=static_cast<int64>(track->duration*track->sampleRate);
        track->grid={120,0,{},false};track->bpm=120;
        track->title="Library source workload";track->identity=String::repeatedString("s",64);
        track->pcm=booth.tempRoot.getChildFile("library-source.f32");
        {FileOutputStream pcm(track->pcm);std::array<float,8192> block{};
         for(int channel=0;channel<2;++channel)for(int64 offset=0;offset<track->frames;offset+=static_cast<int64>(block.size())){
             const auto count=static_cast<int>(jmin<int64>(static_cast<int64>(block.size()),track->frames-offset));
             for(int i=0;i<count;++i)block[static_cast<size_t>(i)]=static_cast<float>(.04*std::sin((offset+i)*2*MathConstants<double>::pi*(channel?330:220)/track->sampleRate));
             if(!pcm.write(block.data(),static_cast<size_t>(count)*sizeof(float)))throw std::runtime_error("Cannot write library source fixture");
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
        startTimer(10);
    }
    ~LibrarySourceProfile()override{alive->store(false);stopTimer();processes.setActive(false);}
};
