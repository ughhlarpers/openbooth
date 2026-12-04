#pragma once
#include "BoothAppearance.h"
#include "Inpulse500Profile.h"
#include "ClubMidiProfiles.h"
#include "MidiInputTrace.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_devices/juce_audio_devices.h>
namespace syzygy {
// The MIDI callback only copies fixed records. Mapping/UI/IPC run on the message
// thread via one coalesced wakeup, without a polling timer or an audio callback.
class MidiPanel final : public juce::Component, public juce::ListBoxModel, private juce::AsyncUpdater, private juce::Timer {
    friend struct MidiInputTests;
    // Every physical callback owns a separate single-producer FIFO.
    struct InputPort final : juce::MidiInputCallback {
        MidiPanel& panel;
        juce::String id,label;
        juce::AbstractFifo fifo{2048};
        std::array<QueuedMidiPacket,2048> queue{};
        std::atomic<unsigned> lost{0};
        std::unique_ptr<juce::MidiInput> input;

        explicit InputPort(MidiPanel& owner,juce::String identifier={})
            :panel(owner),id(std::move(identifier)){}
        ~InputPort()override{if(input)input->stop();}
        void handleIncomingMidiMessage(juce::MidiInput*,const juce::MidiMessage& message)override{
            const auto* raw=message.getRawData();
            if(auto packet=MidiPacket::parse(raw,message.getRawDataSize()))enqueue(*packet,raw);
        }
        void enqueue(const MidiPacket& packet,const unsigned char* raw=nullptr){
            const auto revision=panel.profileRevision.load(std::memory_order_relaxed);
            {
                const auto write=fifo.write(1);
                if(write.blockSize1){
                    auto& event=queue[static_cast<size_t>(write.startIndex1)];
                    event.packet=packet;
                    event.profileRevision=revision;
                    event.capture=raw?panel.captureTicket.load(std::memory_order_relaxed):0;
                    if(event.capture!=0){
                        std::copy_n(raw,3,event.bytes.begin());
                        event.receivedMs=juce::Time::getMillisecondCounterHiRes();
                    }
                }
                else ++lost;
            }
            panel.triggerAsyncUpdate();
        }
    };
    MidiInputTrace trace;
    std::atomic<unsigned> profileRevision{0};
    std::atomic<unsigned> captureTicket{0};
    unsigned inputCapture=0;
    bool monitorVisible=false;
    juce::TextButton monitor{"MIDI MONITOR"},capture{"START CAPTURE"},copyTrace{"COPY CAPTURE"};
    juce::Label inputRoute;
    juce::ToggleButton rememberInputs{"Reconnect on launch"};
    juce::TextEditor traceText;
    InputPort simulated{*this};
    std::vector<std::unique_ptr<InputPort>> ports;
    juce::Array<juce::MidiDeviceInfo> devices;
    juce::Array<juce::MidiDeviceInfo> reconnectInputs;
    juce::String legacyPort,modifierPort;
    int learning=0;
    juce::String learnInput;
    int learnTarget=0;
    std::optional<MidiPacket> modifier;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File profileFile;
    const std::vector<MidiTarget> targets=midiTargets();
    InputPort* findPort(const juce::String& id)const{
        for(const auto& port:ports)if(port->id==id)return port.get();
        return nullptr;
    }
    juce::String selectedPort()const{
        const auto index=device.getSelectedItemIndex();
        return juce::isPositiveAndBelow(index,devices.size())?devices[index].identifier:juce::String{};
    }
    void cancelLearnIfSelectionChanged(){
        if(!learning)return;
        if(selectedPort()==learnInput&&(learning!=1||target.getSelectedId()==learnTarget))return;
        learning=0;
        status.setText("Learn cancelled after the input or target changed. Arm Learn again to map.",juce::dontSendNotification);
    }
    void refreshSelectedInput(){
        const auto id=selectedPort();
        const bool connected=findPort(id)!=nullptr;
        const bool reconnecting=wantsReconnect(id);
        connect.setButtonText(connected?"DISCONNECT":reconnecting?"CANCEL RECONNECT":"CONNECT");
        connect.setEnabled(id.isNotEmpty());
        juce::String text;
        if(id.isNotEmpty()){
            text=connected?"Connected":reconnecting?"Waiting to reconnect":"Disconnected";
            juce::StringArray decks;
            for(const auto deck:router.cdjDecksForInput(id))
                decks.add(juce::String::charToString(static_cast<juce::juce_wchar>('A'+deck)));
            if(!decks.isEmpty()){
                text+=connected?"  |  CDJ ":"  |  Saved CDJ ";
                text+=(decks.size()==1?"deck ":"decks ")+decks.joinIntoString(", ");
            }
        }
        inputRoute.setText(text,juce::dontSendNotification);
    }
    bool wantsReconnect(const juce::String& id)const{
        return std::any_of(reconnectInputs.begin(),reconnectInputs.end(),[&](const auto& input){return input.identifier==id;});
    }
    static bool stableInputId(const juce::MidiDeviceInfo& input){
        const auto& id=input.identifier;
        if(id.isEmpty()||id==input.name)return false;
       #if JUCE_WINDOWS
        // JUCE can fall back to a device name or number duplicate IDs.
        // Only reopen device-interface paths and unnumbered container GUIDs.
        if(id.length()==38&&id.startsWithChar('{')&&id.endsWithChar('}'))
            return id.substring(1,37).containsOnly("0123456789abcdefABCDEF-");
        const auto suffix=id.fromLastOccurrenceOf("-",false,false);
        return id.startsWith("\\\\?\\")&&!(suffix.isNotEmpty()&&suffix.containsOnly("0123456789"));
       #elif JUCE_MAC
        const auto number=id.startsWithChar('-')?id.substring(1):id;
        return number.isNotEmpty()&&number.containsOnly("0123456789");
       #else
        return false;
       #endif
    }
    bool openInput(const juce::MidiDeviceInfo& info){
        auto port=std::make_unique<InputPort>(*this,info.identifier);
        port->label=info.name;
        port->input=juce::MidiInput::openDevice(info.identifier,port.get());
        if(!port->input)return false;
        if(legacyPort.isEmpty())legacyPort=info.identifier;
        ports.push_back(std::move(port));
        ports.back()->input->start();
        return true;
    }
    template<class Open>
    bool openInputWithPickup(const juce::MidiDeviceInfo& info,Open open){
        if(!open(info))return false;
        // MIDI callbacks only enqueue. Protect the current values before the
        // message thread drains the new port's first packet.
        router.armInputPickup(info.identifier,info.identifier==legacyPort);
        return true;
    }
    void updateInputWatch(){
        if(ports.empty()&&reconnectInputs.isEmpty())stopTimer();
        else if(!isTimerRunning())startTimer(2000);
    }
    void removePort(const juce::String& id){
        const auto found=std::find_if(ports.begin(),ports.end(),[&](const auto& port){return port->id==id;});
        if(found==ports.end())return;
        router.releaseInput(id,id==legacyPort);
        if(modifierPort==id){modifier.reset();modifierPort.clear();learnModifier.setButtonText("LEARN SHIFT");}
        if(learning&&learnInput==id)learning=0;
        ports.erase(found);
        if(ports.empty()&&captureTicket.load(std::memory_order_relaxed)!=0)finishCapture();
        refreshSelectedInput();
    }
    void forgetInput(const juce::String& id){
        for(int i=reconnectInputs.size();--i>=0;)
            if(reconnectInputs.getReference(i).identifier==id)reconnectInputs.remove(i);
        removePort(id);
        updateInputWatch();
    }
    template<class Open>
    void connectSelectedInput(Open open){
        const auto id=selectedPort();
        if(id.isEmpty()){status.setText("Select a MIDI input first",juce::dontSendNotification);return;}
        if(findPort(id)||wantsReconnect(id)){
            forgetInput(id);
            scanDevices();
            status.setText("Disconnected selected input",juce::dontSendNotification);
            persistRememberedInputs();
            return;
        }
        const auto info=devices[device.getSelectedItemIndex()];
        if(!openInputWithPickup(info,open)){status.setText("MIDI input could not open. Check whether another app is using it.",juce::dontSendNotification);return;}
        if(stableInputId(info))reconnectInputs.add(info);
        updateInputWatch();
        refreshSelectedInput();
        status.setText(juce::String(ports.size())+" inputs connected. Select an input to map or disconnect it.",juce::dontSendNotification);
        persistRememberedInputs();
    }
    void readRememberedInputs(){
        const auto file=startupInputFile();
        if(!file.existsAsFile())return;
        try{
            if(file.getSize()>65536)throw std::runtime_error("MIDI input settings exceed 64 KiB");
            const auto saved=readJson(file);
            if(saved["enabled"]!=juce::var(true))return;
            const auto* inputs=saved["inputs"].getArray();
            if(!inputs||!saved["legacy"].isString())throw std::runtime_error("Invalid MIDI input settings");
            legacyPort=saved["legacy"].toString();
            for(const auto& row:*inputs){
                if(!row["name"].isString()||!row["id"].isString())continue;
                juce::MidiDeviceInfo info{row["name"].toString(),row["id"].toString()};
                if(stableInputId(info)&&!wantsReconnect(info.identifier))reconnectInputs.add(info);
            }
            rememberInputs.setToggleState(true,juce::dontSendNotification);
        }catch(const std::exception& e){
            status.setText(e.what(),juce::dontSendNotification);
        }
    }
    void saveRememberedInputs(){
        const auto enabled=rememberInputs.getToggleState();
        const auto file=startupInputFile();
        juce::Array<juce::var> inputs;
        if(enabled)for(const auto& input:reconnectInputs)
            inputs.add(object({{"id",input.identifier},{"name",input.name}}));
        if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Could not create MIDI settings folder");
        juce::TemporaryFile temp(file);
        writeJson(temp.getFile(),object({{"enabled",enabled},{"legacy",enabled?legacyPort:juce::String{}},{"inputs",inputs}}));
        if(temp.getFile().getSize()>65536)throw std::runtime_error("MIDI input settings exceed 64 KiB");
        if(!temp.overwriteTargetFileWithTemporary())throw std::runtime_error("Could not save MIDI input settings");
    }
    void persistRememberedInputs(){
        if(!rememberInputs.getToggleState())return;
        try{saveRememberedInputs();}catch(const std::exception& e){status.setText(e.what(),juce::dontSendNotification);}
    }
    void finishCapture(){
        captureTicket.store(0,std::memory_order_relaxed);
        capture.setButtonText("START CAPTURE");
        traceText.setText(juce::JSON::toString(trace.report(),false),false);
        copyTrace.setEnabled(true);
        status.setText("MIDI capture ready. Copy it to share the report.",juce::dontSendNotification);
    }
    void toggleCapture(){
        if(captureTicket.load(std::memory_order_relaxed)!=0){
            drain();
            if(captureTicket.load(std::memory_order_relaxed)!=0)finishCapture();
            return;
        }
        if(ports.empty()){
            status.setText("Connect a MIDI input to capture messages",juce::dontSendNotification);
            return;
        }
        if(++inputCapture==0)++inputCapture;
        trace.clear(juce::Time::getMillisecondCounterHiRes());
        captureTicket.store(inputCapture,std::memory_order_relaxed);
        capture.setButtonText("STOP CAPTURE");
        copyTrace.setEnabled(false);
        traceText.setText("Move a controller, then stop to view or copy the capture.",false);
        status.setText("Capturing notes, control changes and pitch bend. Mapped controls remain active.",juce::dontSendNotification);
    }
    void showMonitor(bool show){
        if(!show)stopMonitoring();
        monitorVisible=show;
        monitor.setButtonText(show?"MIDI MAPPINGS":"MIDI MONITOR");
        table.setVisible(!show);
        traceText.setVisible(show);
        capture.setVisible(show);
        copyTrace.setVisible(show);
        resized();
    }
    void handleAsyncUpdate()override{drain();}
    template<class Open>
    void reconcileInputs(const juce::Array<juce::MidiDeviceInfo>& available,Open open){
        const auto deviceInfo=[&](const juce::String& id){return std::find_if(available.begin(),available.end(),[&](const auto& d){return d.identifier==id;});};
        juce::StringArray missing;
        for(const auto& port:ports)
            if(deviceInfo(port->id)==available.end())missing.add(port->id);
        for(const auto& id:missing)removePort(id);
        int restored=0,waiting=0;
        auto choices=available;
        for(const auto& requested:reconnectInputs){
            const auto current=deviceInfo(requested.identifier);
            if(current==available.end())choices.add(requested.withName(requested.name+" (waiting for reconnect)"));
            if(findPort(requested.identifier))continue;
            if(current!=available.end()&&openInputWithPickup(*current,open))++restored;
            else ++waiting;
        }
        const bool choicesChanged=devices!=choices;
        setDeviceChoices(choices);
        updateInputWatch();
        if(restored>0)status.setText(juce::String(restored)+" MIDI input(s) reconnected",juce::dontSendNotification);
        else if(waiting>0&&choicesChanged)status.setText("Waiting for "+juce::String(waiting)+" MIDI input(s) to reconnect",juce::dontSendNotification);
        else if(!missing.isEmpty())status.setText("MIDI input disconnected. Select it to connect again.",juce::dontSendNotification);
    }
    void timerCallback()override{
        reconcileInputs(juce::MidiInput::getAvailableDevices(),[this](const auto& info){return openInput(info);});
    }
    void refreshTable(){refreshSelectedInput();table.updateContent();table.repaint();layerLabel.setText("LEFT "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+router.layers[0]))+" / RIGHT "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+router.layers[1])),juce::dontSendNotification);}
    void saveProfile(const juce::var& profile){
        if(profileFile.getParentDirectory().createDirectory().failed())throw std::runtime_error("Could not create MIDI profile folder");
        juce::TemporaryFile temp(profileFile);
        writeJson(temp.getFile(),profile);
        if(!temp.overwriteTargetFileWithTemporary())throw std::runtime_error("Could not save controller profile");
    }
    void addStarterProfile(bool club){
        const auto selected=selectedPort();
        const auto input=findPort(selected)?selected:juce::String{};
        if(club&&input.isEmpty()){
            status.setText("Connect and select a MIDI input first",juce::dontSendNotification);
            return;
        }
        const int preset=clubProfile.getSelectedId();
        const int channel=midiChannel.getSelectedId()-1;
        const auto label=club?(preset==5?"DJM-A9":"CDJ-3000"):"Inpulse 500";
        try{
            MidiRouter candidate;
            const auto active=router.save();
            if(profileFile.existsAsFile()){
                candidate.load(readJson(profileFile));
                if(juce::JSON::toString(candidate.save())!=juce::JSON::toString(active))
                    throw std::runtime_error("The saved MIDI profile differs from this session. Import the profile you want to extend.");
            }else candidate.load(active);
            const bool fresh=candidate.bindings.empty()&&candidate.name=="My controller"&&!profileFile.existsAsFile();
            const bool reserveLegacy=input==legacyPort;
            const int added=club?(preset==5?addDjmA9Mappings(candidate,input,channel,reserveLegacy):
                addCdj3000Mappings(candidate,input,preset-1,channel,reserveLegacy)):
                addInpulse500Mappings(candidate,input,reserveLegacy);
            if(!added){status.setText("No unused controls to add for "+juce::String(label),juce::dontSendNotification);return;}
            if(fresh&&!club){candidate.name="DJControl Inpulse 500";candidate.layered=true;}
            saveProfile(candidate.save());
            // Presets only append bindings. The existing indices still own
            // their held controls, jog baselines and pending releases.
            const auto firstNewBinding=router.bindings.size();
            router.bindings.swap(candidate.bindings);
            router.armPickupFrom(firstNewBinding);
            router.name=std::move(candidate.name);
            router.layered=candidate.layered;
            learning=0;
            name.setText(router.name,false);
            layered.setToggleState(router.layered,juce::dontSendNotification);
            refreshTable();
            const auto hint=club?(preset==5?juce::String{}:juce::String{" Hold TRACK FILTER and press Hot Cue A–D to reassign."}):(router.layered?" Shift + Vinyl switches decks.":" Enable deck banks for Shift + Vinyl.");
            status.setText("Added "+juce::String(added)+" "+label+" mappings."+hint,juce::dontSendNotification);
        }catch(const std::exception& e){status.setText(e.what(),juce::dontSendNotification);}
    }
    juce::var controllerPreset(const juce::String& port) const {
        if(port.isEmpty()||!findPort(port))throw std::runtime_error("Connect and select the controller to share");
        MidiRouter preset;
        preset.name=router.name;
        preset.layered=router.layered;
        for(auto binding:router.bindings){
            if(binding.inputId!=port&&!(binding.inputId.isEmpty()&&port==legacyPort))continue;
            binding.inputId.clear();
            const auto count=preset.bindings.size();
            preset.bind(std::move(binding));
            if(preset.bindings.size()==count)
                throw std::runtime_error("Resolve duplicate controls on this input before exporting");
        }
        if(preset.bindings.empty())throw std::runtime_error("The selected controller has no mappings to share");
        auto result=preset.save();
        result.getDynamicObject()->setProperty("format","openbooth-controller-v1");
        return result;
    }
    void importControllerPreset(const juce::var& data,const juce::String& port){
        if(port.isEmpty()||!findPort(port))throw std::runtime_error("Connect and select the MIDI input for this preset");
        MidiRouter preset;
        preset.load(data);
        if(preset.bindings.empty())throw std::runtime_error("This controller preset has no mappings");
        auto candidate=router.profileDraft();
        const auto start=candidate.bindings.size();
        if(start==0){
            candidate.name=preset.name;
            candidate.layered=preset.layered;
        }else if(candidate.layered!=preset.layered
            &&std::any_of(preset.bindings.begin(),preset.bindings.end(),[](const auto& b){return !b.fixedDeck;})){
            throw std::runtime_error("Match the preset's deck bank setting before importing");
        }
        for(auto binding:preset.bindings){
            if(binding.inputId.isNotEmpty())throw std::runtime_error("A portable preset must not contain a saved input ID");
            if(port==legacyPort){
                // An unassigned mapping still consumes messages from the first connected input.
                for(const auto& existing:candidate.bindings){
                    if(existing.inputId.isNotEmpty()||existing.source.type!=binding.source.type
                        ||existing.source.channel!=binding.source.channel||existing.modifier!=binding.modifier)continue;
                    for(int number:{binding.source.number,binding.lsb})
                        if(number>=0&&(number==existing.source.number||number==existing.lsb))
                            throw std::runtime_error("A preset control conflicts with an unassigned mapping");
                }
            }
            binding.inputId=port;
            const auto count=candidate.bindings.size();
            candidate.bind(std::move(binding));
            if(candidate.bindings.size()==count)
                throw std::runtime_error("A preset control is already mapped on this input");
        }
        saveProfile(candidate.save());
        router.bindings.swap(candidate.bindings);
        router.name=std::move(candidate.name);
        router.layered=candidate.layered;
        router.armPickupFrom(start);
        learning=0;
        profileRevision.fetch_add(1,std::memory_order_relaxed);
        name.setText(router.name,false);
        layered.setToggleState(router.layered,juce::dontSendNotification);
        refreshTable();
        status.setText("Controller preset added to the selected input",juce::dontSendNotification);
    }
    void importProfile(const juce::File& file){
        if(file.getSize()>1000000)throw std::runtime_error("MIDI profile exceeds 1 MB");
        const auto profile=readJson(file);
        if(profile["format"].toString()=="openbooth-controller-v1"){
            importControllerPreset(profile,selectedPort());
            return;
        }
        if(!profile["format"].isVoid())throw std::runtime_error("Unsupported MIDI profile format");
        MidiRouter candidate;
        candidate.load(profile);
        // A failed save must leave the active mappings and held controls alone.
        saveProfile(candidate.save());
        router.load(profile);
        router.armPickupFrom(0);
        learning=0;
        modifier.reset();
        modifierPort.clear();
        learnModifier.setButtonText("LEARN SHIFT");
        // A queued message belongs to the profile under which it arrived.
        profileRevision.fetch_add(1,std::memory_order_relaxed);
        layered.setToggleState(router.layered,juce::dontSendNotification);
        name.setText(router.name,false);
        refreshTable();
        status.setText("Profile imported; select and connect its MIDI input",juce::dontSendNotification);
    }
    void showExportMenu(){
        juce::PopupMenu menu;
        menu.setLookAndFeel(&getLookAndFeel());
        menu.addItem(1,"Export complete booth mappings");
        menu.addItem(2,"Share selected controller",findPort(selectedPort())!=nullptr);
        menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(exportButton),
            [safe=juce::Component::SafePointer<MidiPanel>(this)](int action){
                if(!safe||action==0)return;
                try{safe->choose(true,action==2);}
                catch(const std::exception& e){safe->status.setText(e.what(),juce::dontSendNotification);}
            });
    }
    void choose(bool save,bool share=false){
        const auto output=save?(share?controllerPreset(selectedPort()):router.save()):juce::var{};
        chooser=std::make_unique<juce::FileChooser>(save?"Export MIDI profile":"Import MIDI profile",juce::File{},"*.json");
        const auto flags=save?(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::warnAboutOverwriting)
                             :(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles);
        chooser->launchAsync(flags,[safe=juce::Component::SafePointer<MidiPanel>(this),save,output](const juce::FileChooser& chooser){
            if(!safe||chooser.getResult()==juce::File{})return;
            try{
                if(save){
                    writeJson(chooser.getResult(),output);
                    safe->status.setText("Profile exported",juce::dontSendNotification);
                }else safe->importProfile(chooser.getResult());
            }catch(const std::exception& e){safe->status.setText(e.what(),juce::dontSendNotification);}
        });
    }
public:
    static juce::File profileDirectory(){
        const auto home=juce::SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");
        return (home.isEmpty()?juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory):juce::File(home)).getChildFile("SyzygyNativePreview");
    }
    static juce::File startupInputFile(){return profileDirectory().getChildFile("midi-inputs-v1.json");}
    void startRememberedInputs(){if(!reconnectInputs.isEmpty())timerCallback();}
    MidiRouter router;
    std::function<void()> pickControl;
    juce::TextButton pick{"PICK ON SCREEN"},inpulse{"ADD INPULSE 500"};
    juce::ComboBox device,target,mode,clubProfile,midiChannel;
    juce::TextButton addClubProfile{"ADD PRESET"};
    juce::TextButton scan{"REFRESH"},connect{"CONNECT"},learn{"LEARN"},learnModifier{"LEARN SHIFT"},clearModifier{"NO SHIFT"},remove{"REMOVE"},importButton{"IMPORT"},exportButton{"EXPORT"},cancel{"CANCEL LEARN"};
    juce::ToggleButton invert{"Reverse input"};
    juce::Slider sensitivity;
    juce::Label sensitivityLabel;
    juce::ToggleButton layered{"Left A/C, right B/D banks"};
    juce::TextEditor name;
    juce::Label status,layerLabel;
    juce::ListBox table;
    MidiPanel(){for(auto* c:std::initializer_list<juce::Component*>{&invert,&sensitivity,&sensitivityLabel,&pick,&inpulse,&clubProfile,&midiChannel,&addClubProfile,&device,&target,&mode,&scan,&connect,&learn,&learnModifier,&clearModifier,&remove,&importButton,&exportButton,&cancel,&layered,&name,&status,&layerLabel,&table,&monitor,&capture,&copyTrace,&traceText,&rememberInputs})addAndMakeVisible(c);
        addAndMakeVisible(inputRoute);
        inputRoute.setTitle("Selected MIDI input status");
        device.setTextWhenNothingSelected("No MIDI inputs detected");
        device.setTextWhenNoChoicesAvailable("No MIDI inputs detected");
        profileFile=profileDirectory().getChildFile("midi-v1.json");
        readRememberedInputs();
        if(profileFile.existsAsFile())try{router.load(readJson(profileFile));}catch(const std::exception& e){status.setText("Saved MIDI profile not loaded: "+juce::String(e.what()),juce::dontSendNotification);}
        name.setInputRestrictions(80);
        name.setText(router.name,false);
        name.setTextToShowWhenEmpty("Controller profile name",juce::Colours::grey);
        name.onReturnKey=[this]{
            const auto proposed=name.getText().trim();
            if(proposed.isNotEmpty()&&proposed.length()<=80&&proposed!=router.name){
                try{
                    auto draft=router.profileDraft();
                    draft.name=proposed;
                    saveProfile(draft.save());
                    router.name=std::move(draft.name);
                    status.setText("Controller profile renamed",juce::dontSendNotification);
                }catch(const std::exception& e){status.setText(e.what(),juce::dontSendNotification);}
            }
            name.setText(router.name,false);
        };
        name.onFocusLost=name.onReturnKey;sensitivity.setRange(.05,8,.05);sensitivity.setValue(1,juce::dontSendNotification);sensitivity.setTextBoxStyle(juce::Slider::TextBoxRight,false,50,24);sensitivityLabel.setText("ENCODER SCALE",juce::dontSendNotification);
        int id=1;for(const auto& t:targets)target.addItem(t.label,id++);target.setSelectedId(1,juce::dontSendNotification);
        mode.addItemList({"button","trigger","absolute","cc14","relative-2c","relative-offset","relative-signed","jog-speed","jog-2c","jog-offset","jog-signed","jog-position14","center-7bit","state"},1);mode.setSelectedId(1,juce::dontSendNotification);
        target.onChange=[this]{cancelLearnIfSelectionChanged();const auto i=target.getSelectedItemIndex();if(i>=0)mode.setSelectedId(targets[static_cast<size_t>(i)].button?1:targets[static_cast<size_t>(i)].jog?9:targets[static_cast<size_t>(i)].encoder?5:3,juce::dontSendNotification);};
        router.persistDeckAssignment=[this](const juce::var& profile){
            try{
                saveProfile(profile);
                return true;
            }catch(const std::exception& e){
                status.setText(e.what(),juce::dontSendNotification);
                return false;
            }
        };
        router.onCdjDeckAssigned=[this](int deck){
            status.setText("Player assigned to deck "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+deck)),juce::dontSendNotification);
            refreshTable();
        };
        table.setModel(this);
        layered.setToggleState(router.layered,juce::dontSendNotification);
        layered.onClick=[this]{
            const bool proposed=layered.getToggleState();
            if(proposed==router.layered)return;
            try{
                auto draft=router.profileDraft();
                draft.layered=proposed;
                saveProfile(draft.save());
            }catch(const std::exception& e){
                layered.setToggleState(router.layered,juce::dontSendNotification);
                status.setText(e.what(),juce::dontSendNotification);
                return;
            }
            router.releaseAll();
            router.layered=proposed;
            router.layers={0,1};
            refreshTable();
            status.setText(proposed?"Deck banks enabled":"Deck banks disabled",juce::dontSendNotification);
        };
        inpulse.setTooltip("Add starter mappings for the Hercules DJControl Inpulse 500. Existing assignments are kept.");
        inpulse.onClick=[this]{addStarterProfile(false);};
        clubProfile.addItemList({"CDJ-3000 / Deck A","CDJ-3000 / Deck B","CDJ-3000 / Deck C","CDJ-3000 / Deck D","DJM-A9"},1);
        clubProfile.setSelectedId(1,juce::dontSendNotification);
        for(int channel=1;channel<=16;++channel)midiChannel.addItem("MIDI channel "+juce::String(channel),channel);
        midiChannel.setSelectedId(1,juce::dontSendNotification);
        addClubProfile.setTooltip("Add the selected preset to the connected input without replacing existing mappings.");
        addClubProfile.onClick=[this]{addStarterProfile(true);};
        scan.onClick=[this]{scanDevices();};
        rememberInputs.setTooltip("Reopen explicitly connected MIDI inputs with stable operating-system IDs when OpenBooth starts.");
        rememberInputs.onClick=[this]{
            try{saveRememberedInputs();}
            catch(const std::exception& e){
                rememberInputs.setToggleState(!rememberInputs.getToggleState(),juce::dontSendNotification);
                status.setText(e.what(),juce::dontSendNotification);
            }
        };
        device.onChange=[this]{cancelLearnIfSelectionChanged();refreshSelectedInput();};
        connect.onClick=[this]{connectSelectedInput([this](const auto& info){return openInput(info);});};
        const auto arm=[this](int kind){
            const auto input=selectedPort();
            router.releaseInput(input,input==legacyPort);
            learnInput=input;
            learnTarget=target.getSelectedId();
            learning=kind;
            const auto selected=target.getSelectedItemIndex();
            const bool button=selected>=0&&targets[static_cast<size_t>(selected)].button;
            status.setText(kind==2?"Press the modifier/SHIFT button":
                button?"Press the physical button for the selected target":"Move the physical control for the selected target",
                juce::dontSendNotification);
        };
        learn.onClick=[arm]{arm(1);};learnModifier.onClick=[arm]{arm(2);};clearModifier.onClick=[this]{modifier.reset();modifierPort.clear();learnModifier.setButtonText("LEARN SHIFT");};cancel.onClick=[this]{learning=0;status.setText("Learn cancelled",juce::dontSendNotification);};
        pick.onClick=[this]{learning=0;if(pickControl)pickControl();};
        remove.onClick=[this]{
            const int row=table.getSelectedRow();
            if(row<0||row>=getNumRows())return;
            const auto index=static_cast<size_t>(row);
            try{
                auto draft=router.profileDraft();
                draft.removeBinding(index);
                saveProfile(draft.save());
            }catch(const std::exception& e){
                status.setText(e.what(),juce::dontSendNotification);
                return;
            }
            router.removeBinding(index);
            refreshTable();
            status.setText("MIDI mapping removed",juce::dontSendNotification);
        };
        importButton.onClick=[this]{choose(false);};exportButton.onClick=[this]{showExportMenu();};
        device.setTooltip("Select each device and Connect. Old unassigned mappings use the first connected device.");learn.setTooltip("Select a target and input mode, then Learn. Learn SHIFT first for a chord. 14-bit CC learns MSB 0-31 with LSB +32.");
        monitor.onClick=[this]{showMonitor(!monitorVisible);};
        capture.onClick=[this]{toggleCapture();};
        copyTrace.onClick=[this]{
            const auto captured=traceText.getText();
            juce::SystemClipboard::copyTextToClipboard(captured);
            if(juce::SystemClipboard::getTextFromClipboard()==captured)
                status.setText("MIDI capture copied.",juce::dontSendNotification);
            else status.setText("Clipboard busy. Select the capture text and copy it.",juce::dontSendNotification);
        };
        traceText.setMultiLine(true);
        traceText.setReadOnly(true);
        traceText.setScrollbarsShown(true);
        traceText.setText("Start a capture and move the connected MIDI controls.",false);
        copyTrace.setEnabled(false);
        showMonitor(false);
        refreshTable();setSize(900,570);
    }
    void stopMonitoring(){
        if(captureTicket.load(std::memory_order_relaxed)!=0)toggleCapture();
    }
    ~MidiPanel()override{disconnect();cancelPendingUpdate();table.setModel(nullptr);}
    bool chooseTarget(const juce::String& id){for(size_t i=0;i<targets.size();++i)if(targets[i].id==id){target.setSelectedId(static_cast<int>(i+1),juce::dontSendNotification);target.onChange();learn.onClick();return true;}return false;}
    void scanDevices(){
        status.setText("Select an input to connect or map. Connect each device separately.",juce::dontSendNotification);
        timerCallback();
    }
    void setDeviceChoices(const juce::Array<juce::MidiDeviceInfo>& choices){
        if(devices==choices){refreshSelectedInput();return;}
        const auto selected=selectedPort();
        devices=choices;
        device.clear(juce::dontSendNotification);
        int selection=0,id=1;
        for(const auto& d:devices){
            device.addItem(d.name+" ["+juce::String(id)+"]",id);
            if(d.identifier==selected||(selection==0&&wantsReconnect(d.identifier)))selection=id;
            ++id;
        }
        device.setTextWhenNothingSelected(device.getNumItems()==0?"No MIDI inputs detected":"Select MIDI input");
        if(selection>0)device.setSelectedId(selection,juce::dontSendNotification);
        cancelLearnIfSelectionChanged();
        refreshSelectedInput();
    }
    void disconnect(){
        stopTimer();
        if(captureTicket.load(std::memory_order_relaxed)!=0)finishCapture();
        ports.clear();
        reconnectInputs.clear();
        legacyPort.clear();
        cancelPendingUpdate();
        router.releaseAll();
        simulated.fifo.reset();
        simulated.lost=0;
        learning=0;
        modifier.reset();
        modifierPort.clear();
        learnModifier.setButtonText("LEARN SHIFT");
        refreshSelectedInput();
        refreshTable();
    }
    void enqueue(const MidiPacket& p){simulated.enqueue(p);}
    void drain(){
        drainPort(simulated);
        for(const auto& port:ports)drainPort(*port);
    }
    void drainPort(InputPort& port){
        const bool legacyInput=port.id.isEmpty()||port.id==legacyPort;
        const auto dropped=port.lost.exchange(0);
        const auto read=port.fifo.read(2048);
        const auto ticket=captureTicket.load(std::memory_order_relaxed);
        const auto revision=profileRevision.load(std::memory_order_relaxed);
        if(ticket!=0&&dropped)trace.queueLost(dropped);
        const auto consume=[&](const QueuedMidiPacket& event){
            if(ticket!=0&&event.capture==ticket)trace.append(port.id,port.label,event);
            if(!dropped&&event.profileRevision==revision)consumePacket(event.packet,port.id,legacyInput);
        };
        if(dropped){
            router.releaseInput(port.id,legacyInput);
            if(port.id.isEmpty()||port.id==selectedPort())learning=0;
            status.setText("MIDI input overloaded. Held controls on that input were released.",juce::dontSendNotification);
        }
        for(int i=0;i<read.blockSize1;++i)consume(port.queue[static_cast<size_t>(read.startIndex1+i)]);
        for(int i=0;i<read.blockSize2;++i)consume(port.queue[static_cast<size_t>(read.startIndex2+i)]);
        if(ticket!=0&&trace.full())finishCapture();
        if(port.fifo.getNumReady()>read.blockSize1+read.blockSize2)triggerAsyncUpdate();
    }
    void consumePacket(const MidiPacket& p,const juce::String& inputId,bool legacyInput){
        // ComboBox selection changes are visible before their async callbacks.
        cancelLearnIfSelectionChanged();
        if(learning&&(inputId.isEmpty()||inputId==learnInput)){
            if(p.type==0&&p.value==0)return;
            if(learning==2){
                if(p.type==2||p.value==0)return;
                modifier=p;
                modifier->value=1;
                modifierPort=inputId;
                learnModifier.setButtonText("SHIFT: "+p.key());
                learning=0;
                status.setText("Modifier learned. Select the target and learn its control.",juce::dontSendNotification);
                return;
            }
            try{
                const auto i=target.getSelectedItemIndex();
                if(i<0)return;
                const auto& selected=targets[static_cast<size_t>(i)];
                MidiBinding binding;
                binding.target=selected.id;
                binding.source=p;
                binding.inputId=inputId;
                binding.mode=mode.getText();
                if(modifierPort==inputId)binding.modifier=modifier;
                binding.invert=invert.getToggleState();
                // A CC release has the same controller number as its press.
                // Ignore inactive button values while learning, including active-low bindings.
                if(p.type==1&&selected.button&&((p.value>=binding.threshold)==binding.invert))return;
                binding.sensitivity=sensitivity.getValue();
                if(binding.mode=="cc14"||(binding.mode=="jog-position14"&&p.type==1)){
                    if(p.number>31)throw std::runtime_error("Learn the MSB controller (0-31) for 14-bit CC");
                    binding.lsb=p.number+32;
                }
                auto candidate=router.profileDraft();
                candidate.bind(binding);
                // A failed write returns the input to normal routing with its old mapping.
                learning=0;
                saveProfile(candidate.save());
                router.bindLearned(std::move(binding));
                refreshTable();
                status.setText("Mapped: "+selected.label,juce::dontSendNotification);
            }catch(const std::exception& e){status.setText(e.what(),juce::dontSendNotification);}
            return;
        }
        const auto prior=router.layers;
        router.accept(p,inputId,legacyInput);
        if(prior!=router.layers)refreshTable();
    }
    int getNumRows()override{return static_cast<int>(router.bindings.size());}
    void paintListBoxItem(int row,juce::Graphics& g,int width,int height,bool selected)override{g.fillAll(themeColour(*this,selected?ThemeRole::selection:row%2?ThemeRole::raised:ThemeRole::panel));if(row<0||row>=getNumRows())return;const auto& b=router.bindings[static_cast<size_t>(row)];const auto* t=router.target(b.target);g.setColour(themeColour(*this,ThemeRole::text));g.drawText((t?t->label:b.target)+"   |   "+b.source.key()+"   "+b.mode+(b.inputId.isEmpty()?"   |   Default input":"   |   "+b.inputId)+(b.modifier?" + SHIFT":""),8,0,width-16,height,juce::Justification::centredLeft);}
    void paint(juce::Graphics& g)override{g.fillAll(themeColour(*this,ThemeRole::panel));}
    void resized()override{
        auto r=getLocalBounds().reduced(12);
        const bool compact=r.getWidth()<855;
        auto line=r.removeFromTop(32);
        if(compact){
            inpulse.setBounds(line.removeFromRight(145).reduced(2));
            pick.setBounds(line.removeFromRight(130).reduced(2));
            connect.setBounds(line.removeFromRight(90).reduced(2));
            scan.setBounds(line.removeFromRight(72).reduced(2));
            device.setBounds(line.reduced(2));
        }else{
            device.setBounds(line.removeFromLeft(315).reduced(2));
            scan.setBounds(line.removeFromLeft(85).reduced(2));
            connect.setBounds(line.removeFromLeft(110).reduced(2));
            pick.setBounds(line.removeFromLeft(160).reduced(2));
            inpulse.setBounds(line.removeFromLeft(170).reduced(2));
        }
        inputRoute.setBounds(r.removeFromTop(25).reduced(2,0));
        line=r.removeFromTop(32);
        clubProfile.setBounds(line.removeFromLeft(compact?220:260).reduced(2));
        midiChannel.setBounds(line.removeFromLeft(compact?105:150).reduced(2));
        addClubProfile.setBounds(line.removeFromLeft(compact?110:145).reduced(2));
        if(r.getWidth()<720)line=r.removeFromTop(32);
        monitor.setBounds(line.removeFromRight(compact?142:160).reduced(2));
        rememberInputs.setBounds(line.reduced(2,0));

        line=r.removeFromTop(32);
        if(compact){
            layerLabel.setBounds(line.removeFromRight(122));
            layered.setBounds(line.removeFromRight(175));
            exportButton.setBounds(line.removeFromRight(72).reduced(2));
            importButton.setBounds(line.removeFromRight(72).reduced(2));
            name.setBounds(line.reduced(2));
        }else{
            name.setBounds(line.removeFromLeft(260).reduced(2));
            importButton.setBounds(line.removeFromLeft(80).reduced(2));
            exportButton.setBounds(line.removeFromLeft(80).reduced(2));
            layered.setBounds(line.removeFromLeft(250));
            layerLabel.setBounds(line);
        }
        line=r.removeFromTop(34);
        if(compact){
            cancel.setBounds(line.removeFromRight(115).reduced(2));
            learn.setBounds(line.removeFromRight(75).reduced(2));
            mode.setBounds(line.removeFromRight(135).reduced(2));
            target.setBounds(line.reduced(2));
        }else{
            target.setBounds(line.removeFromLeft(400).reduced(2));
            mode.setBounds(line.removeFromLeft(165).reduced(2));
            learn.setBounds(line.removeFromLeft(80).reduced(2));
            cancel.setBounds(line.removeFromLeft(130).reduced(2));
        }
        line=r.removeFromTop(32);
        learnModifier.setBounds(line.removeFromLeft(compact?118:180).reduced(2));
        clearModifier.setBounds(line.removeFromLeft(compact?77:100).reduced(2));
        invert.setBounds(line.removeFromLeft(compact?115:130));
        sensitivityLabel.setBounds(line.removeFromLeft(compact?106:130));
        remove.setBounds(line.removeFromRight(compact?82:90).reduced(2));
        sensitivity.setBounds(line.removeFromLeft(compact?line.getWidth():185).reduced(2));
        status.setBounds(r.removeFromBottom(44));
        if(monitorVisible){
            auto commands=r.removeFromTop(32);
            capture.setBounds(commands.removeFromLeft(150).reduced(2));
            copyTrace.setBounds(commands.removeFromLeft(150).reduced(2));
            traceText.setBounds(r.reduced(0,6));
        }else table.setBounds(r.reduced(0,6));
    }
};
}
