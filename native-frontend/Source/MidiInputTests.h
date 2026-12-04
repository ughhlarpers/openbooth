#pragma once
namespace syzygy {

struct MidiInputTests {
    template<class Booth,class Check,class Select,class Send>
    static void exercisePresets(Booth& booth,Check check,Select select,Send send){
        auto& panel=*booth.midiPanel;
        const auto preset=[&](int port,int selection,int channel){
            select(port);
            panel.clubProfile.setSelectedId(selection,juce::dontSendNotification);
            panel.midiChannel.setSelectedId(channel,juce::dontSendNotification);
            panel.addClubProfile.onClick();
        };
        const auto note=[&](const char* port,int ch,int number){
            send(port,{0,ch,number,127});
            send(port,{0,ch,number,0});
        };
        auto& a=booth.decks[0];
        auto& b=booth.decks[1];
        check("Preset requires a selected input",panel.router.bindings.empty());
        panel.addClubProfile.onClick();
        check("No unscoped preset created",panel.router.bindings.empty());

        MidiRouter legacy;
        MidiBinding oldBinding;
        oldBinding.target="d0@cdj-3000x:quantize";
        oldBinding.source={0,0,0,0};
        legacy.bind(oldBinding);
        const int installed=addCdj3000Mappings(legacy,"legacy-port",0,0,true);
        check("Preset keeps the active legacy mapping for its original input",installed==62&&legacy.bindings[0].inputId.isEmpty()&&legacy.bindings[0].source.number==0);

        MidiBinding own;
        own.target="d0@cdj-3000x:quantize";
        own.inputId="left";
        own.source={0,0,100,0};
        panel.router.bind(own);
        panel.saveProfile(panel.router.save());
        preset(1,1,1);
        check("Deck A maps while preserving manual quantize",panel.router.bindings.size()==64&&panel.router.bindings[0].source.number==100);
        preset(2,2,2);
        check("Second CDJ adds mappings to deck B on channel 2",panel.router.bindings.size()==128);
        check("Selected connected CDJ shows its assigned deck",panel.inputRoute.getText()=="Connected  |  CDJ deck B");
        send("left",{0,0,0x01,127});
        send("right",{0,1,0x17,127});
        send("right",{1,1,0x10,82});
        const bool heldBeforePreset=a.cueHeld&&a.playing&&b.jog.active()&&b.jog.scratch();
        const auto profile=panel.profileFile;
        const auto beforeFailedSave=juce::JSON::toString(panel.router.save());
        panel.profileFile=profile.getChildFile("cannot-write-beneath-profile.json");
        preset(3,5,1);
        check("Failed preset save keeps current mappings and held controls",
              heldBeforePreset&&a.cueHeld&&a.playing&&b.jog.active()&&b.jog.scratch()
              &&juce::JSON::toString(panel.router.save())==beforeFailedSave);
        panel.profileFile=profile;
        preset(3,5,1);
        check("Adding the mixer preset preserves both players' active gestures",
              heldBeforePreset&&a.cueHeld&&a.playing&&b.jog.active()&&b.jog.scratch());
        send("left",{0,0,0x01,0});
        send("right",{0,1,0x17,0});
        check("Existing controls still release after adding a preset",!a.cueHeld&&!a.playing&&!b.jog.active());
        constexpr auto expectedMappings=EngineFileHost::sourceOnly?199u:193u;
        check("A9 strip, cue, FX and master mappings",panel.router.bindings.size()==expectedMappings);
        const auto saved=juce::JSON::toString(panel.router.save());
        preset(3,5,1);
        check("Repeat preset installation is idempotent",juce::JSON::toString(panel.router.save())==saved);
        {MidiPanel reloaded;check("Hardware preset mappings reload",juce::JSON::toString(reloaded.router.save())==saved);}
        panel.router.layered=true;
        panel.router.layers={2,3};
        note("right",0,0);
        check("Other MIDI channel does not match",!b.playing);
        note("left",0,0);note("right",1,0);
        check("Fixed booth controls ignore deck bank switches",a.playing&&b.playing&&!booth.decks[2].playing&&!booth.decks[3].playing);
        const auto tempoBeforePickup=booth.rate[1].getValue();
        send("right",{1,1,0x1d,127});
        check("Added CDJ preset waits for tempo pickup",booth.rate[1].getValue()==tempoBeforePickup);
        send("left",{1,0,0x1d,64});
        send("right",{1,1,0x1d,64});
        send("right",{1,1,0x1d,127});
        check("CDJ pitch centre and positive direction",std::abs(booth.rate[0].getValue()-1.)<.0001&&std::abs(booth.rate[1].getValue()-1.1)<.0001);
        auto& pitch=booth.rate[1];
        note("right",1,0x0a);
        check("Range button preserves normalized fader position",pitch.rangeText().contains("16%")&&std::abs(pitch.getValue()-1.16)<.0001&&booth.rate[0].rangeText().contains("10%"));
        note("right",1,0x09);
        check("Tempo reset temporarily recalls track tempo and holds fader position",
              pitch.resetActive()&&booth.tempoReset[1].getToggleState()&&pitch.getValue()==1.&&
              pitch.valueToProportionOfLength(pitch.getValue())>.999);
        note("right",1,0x0a);
        check("Selecting Wide while reset preserves unity",pitch.rangeText()=="WIDE"&&pitch.resetActive()&&pitch.getValue()==1.);
        note("right",1,0x09);
        check("Releasing reset restores the fader in the new range",!pitch.resetActive()&&std::abs(pitch.getValue()-2.)<.0001);
        send("right",{1,1,0x1d,0});
        check("Wide keeps the minimum transport rate nonzero",std::abs(pitch.getValue()-.005)<.000012);
        note("right",1,0x0a);
        check("Wide cycles to 6 percent and preserves bottom travel",pitch.rangeText().contains("6%")&&std::abs(pitch.getValue()-.94)<.0001);
        note("right",1,0x09);
        send("right",{1,1,0x1d,64});
        check("Moving physical fader at centre clears reset",!pitch.resetActive()&&!booth.tempoReset[1].getToggleState()&&pitch.getValue()==1.);
        const auto wheel=[&](juce::ModifierKeys mods){
            const auto now=juce::Time::getCurrentTime();
            const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(),{},mods,
                                        0,0,0,0,0,&pitch,&pitch,now,{},now,0,false);
            juce::MouseWheelDetails details{};
            details.deltaY=1.f;
            pitch.mouseWheelMove(event,details);
        };
        wheel({});
        const auto coarse=pitch.getValue();
        check("Wheel changes the pitch slider by 0.1 BPM",std::abs((coarse-1.)*120-.1)<.0012);
        wheel(juce::ModifierKeys(juce::ModifierKeys::shiftModifier));
        check("Shift wheel changes the pitch slider by 0.01 BPM",std::abs((pitch.getValue()-coarse)*120-.01)<.0012);
        send("right",{0,1,0x17,127});send("right",{1,1,0x10,82});
        check("Touch and rotation reach only deck B",b.jog.active()&&b.jog.scratch()&&!a.jog.active());
        send("right",{0,1,0x17,0});
        check("Touch release ends the jog gesture",!b.jog.active());
        note("left",0,0);note("right",1,0);
        note("right",1,0x2c);
        check("Dedicated CDJ 4-beat loop",b.wave.loopActive&&b.loopBeats==4);
        const auto anchor=b.wave.loopStart;
        const auto sameLoop=[&](double beats,double seconds){
            return b.wave.loopActive&&std::abs(b.loopBeats-beats)<1e-8&&
                   std::abs(b.wave.loopStart-anchor)<1e-8&&std::abs(b.wave.loopEnd-anchor-seconds)<1e-8;
        };
        note("right",1,0x2c);
        check("CDJ 4 halves an active loop in place",sameLoop(2.,1.));
        note("right",1,0x2d);
        check("CDJ 8 doubles an active loop in place",sameLoop(4.,2.));
        note("right",1,0x31);
        check("Fixed loop selection uses three quarters",sameLoop(.75,.375)&&b.loopSize.getButtonText().contains("3/4"));
        note("right",1,0x30);
        check("Third-beat loop geometry uses the exact fraction",sameLoop(1./3,1./6));
        note("right",1,0x26);
        note("right",1,0x2c);
        check("Halve keeps a sixteenth chosen by the fixed control",sameLoop(1./16,1./32));
        auto originalGrid=b.grid.value;
        b.grid.setGrid({120,anchor,{anchor,anchor+.4,anchor+1.,anchor+1.55},true});
        note("right",1,0x4c);
        check("Variable grid interpolates an exact one-and-a-half beat loop",sameLoop(1.5,.7));
        note("right",1,0x25);
        check("Reloop exits but retains boundaries",!b.wave.loopActive&&std::abs(b.wave.loopEnd-anchor-.7)<1e-8);
        note("right",1,0x25);
        check("Reloop recalls previous selected geometry",sameLoop(1.5,.7));
        note("right",1,0x25);
        b.grid.setGrid(originalGrid);
        const auto oldPosition=b.positionNow;
        b.positionNow=[&b]{return b.wave.duration;};
        b.quantize.setToggleState(false,juce::dontSendNotification);
        note("right",1,0x2d);
        check("At end of track loop start keeps saved loop intact",!b.wave.loopActive&&b.hasLoop&&std::abs(b.wave.loopEnd-anchor-.7)<1e-8);
        b.positionNow=[] {return 3.19;};
        b.quantize.setToggleState(true,juce::dontSendNotification);
        note("right",1,0x28);
        check("Fixed quarter-beat loop starts on its subdivision",
              b.wave.loopActive&&std::abs(b.wave.loopStart-3.125)<1e-8&&
              std::abs(b.wave.loopEnd-3.25)<1e-8);
        b.positionNow=oldPosition;
        std::vector<double> jumps;
        const auto originalJump=b.onBeatJump;
        b.onBeatJump=[&](double beats){jumps.push_back(beats);};
        b.jumpSize.setSelectedId(6,juce::dontSendNotification);
        note("right",1,0x38);note("right",1,0x39);
        note("right",1,0x46);note("right",1,0x47);
        check("Physical fixed jumps use signed lengths across the full range",
              jumps==std::vector<double>{.5,-.5,64.,-64.});
        check("Fixed jumps preserve the selected hardware jump size",b.jumpSize.getSelectedId()==6);
        note("right",1,0x36);note("right",1,0x37);
        check("Dedicated CDJ jump buttons still use the selected size",
              jumps==std::vector<double>{.5,-.5,64.,-64.,8.,-8.});
        b.onBeatJump=originalJump;
        note("left",0,0x1b);
        check("Hot cue uses the assigned deck",a.wave.hotCues[0]&&!b.wave.hotCues[0]);

        const auto playsDeck=[&](const char* port,int deck){
            const auto target="d"+juce::String(deck)+"@cdj-3000x:play";
            return std::any_of(panel.router.bindings.begin(),panel.router.bindings.end(),[&](const auto& binding){
                return binding.target==target&&binding.inputId==port&&binding.fixedDeck;
            });
        };
        send("left",{0,0,0x14,127});
        // The held Filter modifier must not cross to a different input or channel.
        note("right",0,0x1b);
        check("Track Filter has no scope outside its connected port and channel",
              playsDeck("left",0)&&playsDeck("right",1)&&!b.wave.hotCues[0]);
        send("left",{0,0,0x14,0});

        send("right",{0,1,0x17,127});
        send("right",{1,1,0x10,82});
        check("Old deck jog is held before assigning the player away",b.jog.active());
        send("left",{0,0,0x01,127});
        const auto beforeAssignment=panel.router.save();
        const auto savedBeforeAssignment=profile.loadFileAsString();
        panel.profileFile=profile.getChildFile("blocked-assignment.json");
        send("right",{0,1,0x14,127});
        send("right",{0,1,0x1b,127});
        panel.profileFile=profile;
        const bool assignmentKeptBothPlayers=playsDeck("left",0)&&playsDeck("right",1);
        check("Failed CDJ reassignment preserves both live and saved routes",
              assignmentKeptBothPlayers
              &&juce::JSON::toString(panel.router.save())==juce::JSON::toString(beforeAssignment)
              &&profile.loadFileAsString()==savedBeforeAssignment
              &&panel.status.getText().contains("Could not create MIDI profile folder"));
        check("Failed CDJ reassignment preserves held CUE and scratch",
              a.cueHeld&&a.playing&&b.jog.active()&&b.jog.scratch()&&!a.jog.active());
        send("right",{0,1,0x14,0});
        send("right",{0,1,0x1b,127});
        check("A rejected assignment consumes the pad until physical release",
              !b.wave.hotCues[0]);
        send("right",{0,1,0x1b,0});
        send("left",{0,0,0x01,0});
        check("Original CUE still releases after failed CDJ reassignment",!a.cueHeld&&!a.playing);
        if(!assignmentKeptBothPlayers){
            panel.router.load(beforeAssignment);
            send("right",{0,1,0x17,127});
            send("right",{1,1,0x10,82});
        }
        send("right",{0,1,0x14,127});
        send("right",{0,1,0x1b,127});
        check("Occupied assignment swaps CDJ players",playsDeck("left",1)&&playsDeck("right",0));
        const auto previousInput=panel.device.getSelectedId();
        select(1);panel.device.onChange();
        check("Selected player shows its reassigned deck",panel.inputRoute.getText()=="Connected  |  CDJ deck B");
        select(2);panel.device.onChange();
        check("Other player shows the reciprocal assignment",panel.inputRoute.getText()=="Connected  |  CDJ deck A");
        select(previousInput);panel.device.onChange();
        check("Assignment releases the old jog without starting one on the new deck",
              !a.jog.active()&&!b.jog.active());
        const auto destinationRate=booth.rate[0].getValue();
        send("right",{1,1,0x1d,127});
        send("right",{1,1,0x1d,96});
        check("Reassigned pitch fader waits for the deck tempo",
              booth.rate[0].getValue()==destinationRate);
        send("right",{1,1,0x1d,64});
        send("right",{1,1,0x1d,32});
        check("Pitch fader controls the destination after matching its position",
              booth.rate[0].getValue()<destinationRate&&booth.rate[0].getValue()>.94);
        send("right",{0,1,0x14,0});
        send("right",{0,1,0x1b,127});
        send("right",{0,1,0x1b,0});
        send("right",{0,1,0x17,0});
        check("Assignment consumes its pad through repeated down and late release",
              !a.playing&&!b.wave.hotCues[0]&&!a.jog.active());
        note("right",1,0);
        check("New player triggers actual deck A PLAY",a.playing&&!b.playing);
        note("right",1,0);
        note("left",0,0);
        check("Swapped player triggers actual deck B PLAY",!a.playing&&b.playing);
        note("left",0,0);

        send("left",{0,0,0x14,127});
        note("left",0,0x1d);
        send("left",{0,0,0x14,0});
        check("Player can move to a free deck without disturbing the other player",
              playsDeck("left",2)&&playsDeck("right",0)&&!b.wave.hotCues[2]);
        const auto moved=juce::JSON::toString(panel.router.save());
        {MidiPanel reloaded;check("Reassigned players persist across profile reload",
                                 juce::JSON::toString(reloaded.router.save())==moved);}

        MidiRouter previousProfile;
        previousProfile.load(panel.router.save());
        std::erase_if(previousProfile.bindings,[](const auto& b){return b.target.startsWith("midi:cdj-deck-");});
        check("Existing presets can gain assignment shortcuts without rewriting their deck",
              addCdj3000Mappings(previousProfile,"right",0,1)==4
              &&addCdj3000Mappings(previousProfile,"right",0,1)==0);
        std::erase_if(previousProfile.bindings,[](const auto& b){
            return b.inputId=="right"&&b.target=="d0@cdj-3000x:hotcue0";
        });
        check("Reapplying a preset can restore a normal pad alongside the chord",
              addCdj3000Mappings(previousProfile,"right",0,1)==1
              &&addCdj3000Mappings(previousProfile,"right",0,1)==0);
        MidiRouter customFilter;
        MidiBinding custom;
        custom.inputId="cdj";
        custom.source={0,0,0x14,0};
        custom.target="d0@cdj-3000x:sync";
        customFilter.bind(custom);
        addCdj3000Mappings(customFilter,"cdj",0,0);
        check("Preset respects a manually mapped Track Filter button",
              customFilter.bindings.front().target==custom.target
              &&std::none_of(customFilter.bindings.begin(),customFilter.bindings.end(),[](const auto& b){
                  return b.target.startsWith("midi:cdj-deck-");
              }));

        auto& channel=booth.channels[1];
        const double otherFader=booth.channels[3].fader.getValue();
        channel.fader.setValue(63./127,juce::dontSendNotification);
        const auto levelBeforePickup=channel.fader.getValue();
        send("mixer",{1,0,0x12,127});
        check("Added A9 preset waits for fader pickup",channel.fader.getValue()==levelBeforePickup);
        send("mixer",{1,0,0x12,63});
        send("mixer",{1,0,0x12,70});
        check("A9 channel two fader stays on channel two",std::abs(channel.fader.getValue()-70./127)<.001&&booth.channels[3].fader.getValue()==otherFader);
        send("mixer",{1,0,0x08,65});
        check("A9 EQ detent is centred",std::abs(channel.mid.getValue()-(channel.mid.getMinimum()+channel.mid.getMaximum())*.5)<.001);
#if defined(SYZYGY_SOURCE_ONLY)
        send("mixer",{1,0,0x0b,65});
        check("A9 crossfader detent is centred",booth.crossfader.position.getValue()==.5);
        send("mixer",{1,0,0x0b,127});
        send("mixer",{1,0,0x5f,127});
        send("mixer",{1,0,0x42,0});
        send("mixer",{1,0,0x44,127});
        check("A9 crossfader routes are independent and the curve follows the selector",
              booth.crossfader.position.getValue()==1&&booth.crossfader.curve.getSelectedId()==3&&
              booth.crossfader.routes[0].getSelectedId()==2&&booth.crossfader.routes[1].getSelectedId()==1&&
              booth.crossfader.routes[2].getSelectedId()==2&&booth.crossfader.routes[3].getSelectedId()==3);
        booth.beginMidiPick(false);
        check("Crossfader and assignment appear in the on-screen MIDI picker",
              std::any_of(booth.midiPicker.entries.begin(),booth.midiPicker.entries.end(),[](const auto& e){
                  return e.target=="mx@djm-a9:xf.pos";
              })&&std::any_of(booth.midiPicker.entries.begin(),booth.midiPicker.entries.end(),[](const auto& e){
                  return e.target=="mx@djm-a9:ch1.xfassign";
              }));
#endif
        send("mixer",{0,0,0x0b,127});send("mixer",{0,0,0x0b,127});
        check("Repeated CUE ON keeps the private channel selected",channel.cue.getToggleState()&&!booth.channels[3].cue.getToggleState());
        send("mixer",{0,0,0x0b,0});
        check("CUE OFF clears the private channel",!channel.cue.getToggleState());
        send("mixer",{0,0,0x57,127});
        send("mixer",{0,0,0x55,127});
        send("mixer",{0,0,0x57,0});
        check("Color FX off for an earlier selector preserves the current effect",booth.fx.color.selectedType==0);
        send("mixer",{0,0,0x55,0});
        check("Color FX current selector OFF clears the effect",booth.fx.color.selectedType==-1);
        send("mixer",{1,0,0x66,0});
        check("A9 frequency band follows OFF from startup",!booth.fx.frequency[0].getToggleState());
        send("mixer",{1,0,0x66,127});
        check("A9 frequency band follows ON",booth.fx.frequency[0].getToggleState());
        send("mixer",{1,0,0x39,127});
        check("Beat FX selector chooses Phaser",booth.fx.effect.getSelectedId()==9);
        note("mixer",0,2);note("mixer",0,3);
        check("Physical FX channel selector replaces previous assignment",!booth.fx.assign[1].getToggleState()&&booth.fx.assign[2].getToggleState()&&!booth.fx.assign[4].getToggleState());
        note("mixer",0,8);
        check("Physical FX selector can switch to master",!booth.fx.assign[2].getToggleState()&&booth.fx.assign[4].getToggleState());

        MidiRouter replacement;
        replacement.name="Imported test controller";
        auto newCue=own;
        newCue.source={0,1,101,0};
        newCue.target="d0@cdj-3000x:cue";
        newCue.inputId="right";
        replacement.bind(newCue);
        MidiBinding newMaster;
        newMaster.target="control:master.gain";
        newMaster.inputId="mixer";
        newMaster.source={1,0,59,0};
        newMaster.mode="absolute";
        replacement.bind(newMaster);
        const auto importFile=profile.getSiblingFile("test-import.json");
        writeJson(importFile,replacement.save());
        const auto previous=juce::JSON::toString(panel.router.save());
        const auto previousFile=profile.loadFileAsString();
        const auto previousName=panel.name.getText();
        send("right",{0,1,0x01,127});
        const bool cueHeldBeforeImport=a.cueHeld&&a.playing;
        auto* const importInput=panel.findPort("right");
        if(importInput)importInput->enqueue({0,1,0x01,0});
        const auto import=[&]{
            try{panel.importProfile(importFile);return juce::String{};}
            catch(const std::exception& e){return juce::String(e.what());}
        };
        panel.profileFile=profile.getChildFile("cannot-write-beneath-profile.json");
        const auto saveError=import();
        panel.profileFile=profile;
        check("Failed import reports the save error and preserves active mappings and held CUE",
              cueHeldBeforeImport&&saveError=="Could not create MIDI profile folder"&&a.cueHeld&&a.playing
              &&juce::JSON::toString(panel.router.save())==previous&&panel.name.getText()==previousName
              &&profile.loadFileAsString()==previousFile);
        panel.drain();
        check("A queued CUE release still applies after a failed import",importInput&&!a.cueHeld&&!a.playing);

        send("right",{0,1,0x01,127});
        const bool previousCueHeld=a.cueHeld&&a.playing;
        select(1);
        const bool learnArmed=panel.chooseTarget("d0@cdj-3000x:play");
        if(importInput)importInput->enqueue({0,1,101,127});
        const auto retryError=import();
        check("Successful import commits and releases the old CUE",
              previousCueHeld&&retryError.isEmpty()&&!a.cueHeld&&!a.playing
              &&panel.name.getText()==replacement.name
              &&juce::JSON::toString(panel.router.save())==juce::JSON::toString(replacement.save()));
        check("Successful import cancels the previous profile's Learn operation",learnArmed&&panel.learning==0);
        if(panel.learning)panel.cancel.onClick();
        panel.drain();
        check("A pre-import press cannot trigger a newly imported cue",importInput&&!a.cueHeld&&!a.playing);
        send("right",{0,1,101,0});
        booth.master.setValue((booth.master.getMaximum()+booth.master.getMinimum())*.5,juce::dontSendNotification);
        const auto masterBeforePickup=booth.master.getValue();
        send("mixer",{1,0,59,127});
        const bool firstMasterHeld=booth.master.getValue()==masterBeforePickup;
        send("mixer",{1,0,59,32});
        check("Imported master mapping holds the live value through the pickup crossing",
              firstMasterHeld&&booth.master.getValue()==masterBeforePickup);
        send("mixer",{1,0,59,24});
        const auto masterAfterPickup=booth.master.getMinimum()
            +(24./127)*(booth.master.getMaximum()-booth.master.getMinimum());
        check("Imported master mapping follows the next hardware value",std::abs(booth.master.getValue()-masterAfterPickup)<.001);
        {MidiPanel reloaded;check("Imported profile survives reopening the panel",
                                 juce::JSON::toString(reloaded.router.save())==juce::JSON::toString(replacement.save()));}
        send("right",{0,1,101,127});
        check("Imported binding works on the same connected MIDI input",a.cueHeld&&a.playing);
        send("right",{0,1,101,0});
    }

    template<class Booth>
    static juce::var run(Booth& booth,bool club){
        auto& panel=*booth.midiPanel;
        juce::Array<juce::var> checks;
        bool passed=true;
        const auto check=[&](const char* label,bool ok){
            passed&=ok;
            checks.add(object({{"case",label},{"status",ok?"PASS":"FAIL"}}));
        };
        juce::Array<juce::MidiDeviceInfo> noInputs;
        panel.setDeviceChoices(noInputs);
        check("Empty MIDI input list explains no devices",
              panel.device.getNumItems()==0
              &&panel.device.getTextWhenNothingSelected()=="No MIDI inputs detected"
              &&panel.device.getTextWhenNoChoicesAvailable()=="No MIDI inputs detected"
              &&!panel.connect.isEnabled());
        juce::Array<juce::MidiDeviceInfo> available;
        available.add({"CDJ-3000","left"});
        available.add({"DJM-A9","mixer"});
        panel.setDeviceChoices(available);
        check("Available MIDI inputs wait for an explicit selection",
              panel.device.getNumItems()==2
              &&panel.device.getSelectedId()==0
              &&panel.device.getTextWhenNothingSelected()=="Select MIDI input"
              &&!panel.connect.isEnabled());
        panel.device.setSelectedId(2,juce::dontSendNotification);
        panel.device.onChange();
        check("Selected MIDI input enables CONNECT",
              panel.device.getSelectedId()==2&&panel.connect.isEnabled());
        auto rescanned=available;
        rescanned.add({"CDJ-3000","right"});
        panel.setDeviceChoices(rescanned);
        check("Rescan retains the selected MIDI input",
              panel.device.getSelectedId()==2&&panel.selectedPort()=="mixer");
        panel.device.clear(juce::dontSendNotification);
        panel.devices.clear();
        panel.reconnectInputs.clear();
        panel.reconnectInputs.add({"Remembered controller","remembered-port"});
        juce::Array<juce::MidiDeviceInfo> pending;
        pending.add({"Remembered controller (waiting for reconnect)","remembered-port"});
        panel.setDeviceChoices(pending);
        check("Pending reconnect selects a remembered input",
              panel.device.getSelectedId()==1
              &&panel.connect.getButtonText()=="CANCEL RECONNECT"
              &&panel.connect.isEnabled());
        panel.device.clear(juce::dontSendNotification);
        panel.devices.clear();
        panel.reconnectInputs.clear();
        panel.device.onChange();
        const auto simulatedPort=[&](const juce::String& id,const juce::String& name){
            panel.devices.add({name,id});
            const int index=panel.devices.size();
            panel.device.addItem(name+" "+juce::String(index),index);
            panel.ports.push_back(std::make_unique<MidiPanel::InputPort>(panel,id));
            panel.ports.back()->label=panel.device.getItemText(index-1);
        };
        simulatedPort("left","CDJ-3000");
        simulatedPort("right","CDJ-3000");
        simulatedPort("mixer","DJM-A9");
        panel.legacyPort="left";
        const auto select=[&](int port){panel.device.setSelectedId(port,juce::dontSendNotification);};
        const auto send=[&](const char* port,MidiPacket packet){
            panel.findPort(port)->enqueue(packet);
            panel.drain();
        };
        if(club){
            exercisePresets(booth,check,select,send);
            return object({{"status",passed?"PASS":"FAIL"},{"checks",checks},{"audioDeviceOpened",false},{"midiDeviceOpened",false}});
        }
        {
            std::vector<MidiRouter::Event> events;
            MidiPanel race;
            race.profileFile=MidiPanel::profileDirectory().getChildFile("learn-selection-race.json");
            race.router.bindings.clear();
            juce::Array<juce::MidiDeviceInfo> raceDevices;
            raceDevices.add({"Player A","race-left"});
            raceDevices.add({"Player B","race-right"});
            race.setDeviceChoices(raceDevices);
            for(const auto& id:{"race-left","race-right"})
                race.ports.push_back(std::make_unique<MidiPanel::InputPort>(race,id));
            MidiBinding assigned;
            assigned.inputId="race-right";
            assigned.target="d1@cdj-3000x:play";
            assigned.source={0,0,47,0};
            race.router.bind(assigned);
            const auto savedRace=race.router.save();
            race.saveProfile(savedRace);
            const auto savedBytes=race.profileFile.loadFileAsString();
            race.router.emit=[&](const auto& event){events.push_back(event);};
            const auto deliver=[&](const char* port,int note){
                race.findPort(port)->enqueue({0,0,note,127});
                race.drain();
            };
            race.device.setSelectedId(1,juce::dontSendNotification);
            race.chooseTarget("d0@cdj-3000x:cue");
            race.device.setSelectedId(2,juce::dontSendNotification);
            deliver("race-right",47);
            check("Input change before the selection callback cancels Learn and routes the packet normally",
                  race.learning==0&&race.router.bindings.size()==1&&race.profileFile.loadFileAsString()==savedBytes
                  &&events.size()==1&&events[0].target=="d1@cdj-3000x:play"
                  &&race.status.getText().contains("Learn cancelled"));
            race.router.load(savedRace);
            race.saveProfile(savedRace);
            race.device.setSelectedId(1,juce::dontSendNotification);
            race.chooseTarget("d0@cdj-3000x:cue");
            const auto oldTarget=race.target.getSelectedId();
            race.target.setSelectedId(oldTarget==1?2:1,juce::dontSendNotification);
            deliver("race-left",48);
            check("Target change before the selection callback cannot save a different mapping",
                  race.learning==0&&race.router.bindings.size()==1&&race.profileFile.loadFileAsString()==savedBytes
                  &&race.status.getText().contains("Learn cancelled"));
            race.device.setSelectedId(1,juce::dontSendNotification);
            race.learnModifier.onClick();
            race.device.setSelectedId(2,juce::dontSendNotification);
            deliver("race-right",49);
            check("Changing input cancels modifier Learn without entering a modifier",
                  race.learning==0&&!race.modifier&&race.status.getText().contains("Learn cancelled"));
        }
        const auto learn=[&](int selection,const char* port,const char* target,int type,int number){
            select(selection);
            if(!panel.chooseTarget(target))return false;
            send(port,{type,0,number,127});
            const auto& maps=panel.router.bindings;
            return std::any_of(maps.begin(),maps.end(),[&](const auto& map){return map.target==target&&map.inputId==port;});
        };
        const auto legacyBinding=[&]{
            MidiBinding binding;
            binding.target="d0@cdj-3000x:quantize";
            binding.source={0,0,7,0};
            panel.router.bind(binding);
        };
        legacyBinding();
        select(1);
        panel.chooseTarget("d0@cdj-3000x:play");
        send("right",{0,0,7,127});
        check("Learning waits for the selected input",panel.router.bindings.size()==1);
        check("Left CDJ learns PLAY",learn(1,"left","d0@cdj-3000x:play",0,7));
        check("Identical right CDJ bytes learn independent PLAY",learn(2,"right","d1@cdj-3000x:play",0,7));
        booth.channels[0].fader.setValue(1,juce::sendNotificationSync);
        check("Mixer learns CC on a third port",learn(3,"mixer","mx@djm-a9:ch0.fader",1,7));
        check("Left CUE learns",learn(1,"left","d0@cdj-3000x:cue",0,6));
        check("Right CUE learns",learn(2,"right","d1@cdj-3000x:cue",0,6));
        check("Right touch learns",learn(2,"right","d1@cdj-3000x:jog/touch",0,8));
        check("Right jog learns",learn(2,"right","d1@cdj-3000x:jogtop",1,10));
        const auto saved=juce::JSON::toString(panel.router.save());
        {MidiPanel reloaded;check("Port assignments round-trip with legacy rows",juce::JSON::toString(reloaded.router.save())==saved);}

        auto& a=booth.decks[0];
        auto& b=booth.decks[1];
        const bool originalQ=a.quantize.getToggleState();
        const auto click=[&](const char* port){
            send(port,{0,0,7,127});
            send(port,{0,0,7,0});
        };
        click("right");
        check("Right PLAY leaves left deck paused",b.playing&&!a.playing);
        click("left");
        check("Scoped PLAY overrides the legacy mapping on the same input",a.playing&&b.playing&&a.quantize.getToggleState()==originalQ);
        send("mixer",{1,0,7,48});
        check("A fader already aligned at learn time responds while both decks play",
              std::abs(booth.channels[0].fader.getValue()-48./127)<.001&&a.playing&&b.playing);
        click("left");click("right");
        send("right",{0,0,8,127});
        send("right",{1,0,10,2});
        check("Right CDJ jog does not move the left jog state",b.jog.active()&&b.jog.scratch()&&!a.jog.active());
        send("right",{0,0,8,0});
        send("left",{0,0,6,127});
        send("right",{0,0,6,127});
        check("Both CDJs hold CUE independently",a.cueHeld&&b.cueHeld);
        panel.removePort("right");
        check("Unplug clears only the detached deck's held CUE",a.cueHeld&&!b.cueHeld&&!b.playing&&a.playing);
        send("left",{0,0,6,0});
        check("Remaining input still receives release",!a.cueHeld&&!a.playing);
        simulatedPort("replacement-right-port","CDJ-3000");

        send("left",{0,0,6,127});
        select(3);
        panel.chooseTarget("mx@djm-a9:ch0.fader");
        check("Arming MIDI Learn preserves a different input's held CUE",a.cueHeld&&a.playing);
        const auto levelBeforeLearn=booth.channels[0].fader.getValue();
        send("mixer",{1,0,7,5});
        check("Learning a mixer mapping preserves the other input and does not move the fader",
              a.cueHeld&&a.playing&&booth.channels[0].fader.getValue()==levelBeforeLearn);
        send("mixer",{1,0,7,42});
        check("Relearning waits for pickup on a live fader",
              a.cueHeld&&a.playing&&booth.channels[0].fader.getValue()==levelBeforeLearn);
        send("mixer",{1,0,7,65});
        check("Crossing the live fader level takes over without applying the crossing sample",
              a.cueHeld&&a.playing&&booth.channels[0].fader.getValue()==levelBeforeLearn);
        send("left",{0,0,6,0});
        check("Original input releases its CUE after learning",!a.cueHeld&&!a.playing);

        const auto savedProfile=panel.profileFile;
        const auto originalMappings=juce::JSON::toString(panel.router.save());
        const auto savedBytes=savedProfile.loadFileAsString();
        const auto eqBefore=booth.channels[0].hi.getValue();
        send("left",{0,0,6,127});
        panel.chooseTarget("mx@djm-a9:ch0.eqHi");
        panel.profileFile=savedProfile.getChildFile("cannot-write-beneath-profile.json");
        send("mixer",{1,0,7,127});
        panel.profileFile=savedProfile;
        check("MIDI Learn shows the save failure and keeps the old mapping",
              panel.learning==0&&panel.status.getText().contains("Could not create MIDI profile folder")
              &&juce::JSON::toString(panel.router.save())==originalMappings
              &&savedProfile.loadFileAsString()==savedBytes);
        send("mixer",{1,0,7,42});
        check("A failed learn leaves the old control live and the other player's CUE held",
              a.cueHeld&&a.playing&&std::abs(booth.channels[0].fader.getValue()-42./127)<.001
              &&booth.channels[0].hi.getValue()==eqBefore);
        panel.chooseTarget("mx@djm-a9:ch0.eqHi");
        send("mixer",{1,0,7,127});
        check("Successful retry reports the mapping without moving the knob",
              panel.status.getText().startsWith("Mapped:")&&booth.status.getText().contains("Match the hardware")
              &&booth.channels[0].hi.getValue()==eqBefore);
        send("mixer",{1,0,7,32});
        check("Crossing after a successful retry leaves EQ and the held CUE unchanged",
              a.cueHeld&&a.playing&&booth.channels[0].hi.getValue()==eqBefore);
        send("mixer",{1,0,7,127});
        check("The retried binding now drives EQ while CUE remains held",
              a.cueHeld&&a.playing&&booth.channels[0].hi.getValue()==1);
        {MidiPanel reloaded;check("The retried binding persists across opening a new panel",
                                 juce::JSON::toString(reloaded.router.save())==juce::JSON::toString(panel.router.save()));}
        check("Restore channel fader mapping for the remaining tests",learn(3,"mixer","mx@djm-a9:ch0.fader",1,7));
        send("mixer",{1,0,7,32});
        send("left",{0,0,6,0});
        select(1);
        send("left",{0,0,6,127});
        panel.pick.onClick();
        check("Picking an on-screen control leaves live MIDI active",a.cueHeld&&a.playing);
        send("left",{0,0,6,0});
        check("MIDI release still reaches the booth while the picker is open",!a.cueHeld&&!a.playing);
        booth.midiPicker.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));

        auto& left=*panel.findPort("left");
        auto& mixer=*panel.findPort("mixer");
        auto& right=*panel.findPort("replacement-right-port");
        const auto receive=[](MidiPanel::InputPort& port,int status,int one,int two){
            const unsigned char bytes[]{
                static_cast<unsigned char>(status),static_cast<unsigned char>(one),static_cast<unsigned char>(two)
            };
            port.handleIncomingMidiMessage(nullptr,juce::MidiMessage(bytes,3));
        };
        panel.monitor.onClick();
        check("Monitor shows capture controls in place of mappings",panel.traceText.isVisible()&&!panel.table.isVisible());
        receive(left,0x90,100,127);
        panel.capture.onClick();
        receive(right,0x90,7,127);
        receive(left,0x90,6,127);
        receive(left,0x80,6,51);
        receive(mixer,0xb0,7,63);
        receive(mixer,0xe0,0x35,0x46);
        panel.drain();
        check("Capture passes mixer changes through",std::abs(booth.channels[0].fader.getValue()-63./127)<.001);
        check("Note off still releases CUE during trace",!a.cueHeld&&!a.playing);
        panel.capture.onClick();
        const auto report=juce::JSON::parse(panel.traceText.getText());
        const auto* packets=report["packets"].getArray();
        const auto* ports=report["ports"].getArray();
        const bool captured=packets&&ports&&packets->size()==5&&ports->size()==3;
        check("Capture includes only packets observed after Start",captured);
        if(captured){
            const auto event=[&](int i){return packets->getReference(i);};
            const auto bytes=event(2)["bytes"];
            check("Untouched Note Off status and release velocity",int(bytes[0])==0x80&&int(bytes[1])==6&&int(bytes[2])==51);
            check("Same-named players have distinct aliases and capture arrival order",int(event(0)["port"])!=int(event(1)["port"])&&double(event(0)["ms"])<=double(event(1)["ms"]));
            const auto pitch=event(4)["bytes"];
            check("Raw pitch-bend byte order",int(pitch[0])==0xe0&&int(pitch[1])==0x35&&int(pitch[2])==0x46);
        }else check("Capture rows available for inspection",false);
        check("Port IDs stay local",!panel.traceText.getText().contains("replacement-right-port"));
        receive(mixer,0xb0,7,55);panel.drain();
        check("Stopped capture stays frozen",juce::JSON::toString(report,false)==juce::JSON::toString(panel.trace.report(),false));
        panel.capture.onClick();
        for(int i=0;i<513;++i)receive(mixer,0xb0,100,i%128);
        panel.drain();
        const auto capped=juce::JSON::parse(panel.traceText.getText());
        const auto* entries=capped["packets"].getArray();
        check("Capture automatically stops at 512 packets",panel.captureTicket.load()==0&&entries&&entries->size()==512&&bool(capped["captureLimitReached"]));
        panel.capture.onClick();
        const auto queued=mixer.fifo.getFreeSpace()+3;
        for(int i=0;i<queued;++i)receive(mixer,0xb0,100,i%128);
        panel.monitor.onClick();
        check("Leaving monitor stops capture and indicates queue loss",panel.captureTicket.load()==0&&panel.table.isVisible()&&int(panel.trace.report()["inputQueueDrops"])==3);
        panel.monitor.onClick();
        panel.capture.onClick();
        receive(mixer,0xb0,100,50);
        booth.midiWindow->closeButtonPressed();
        const auto closedReport=panel.trace.report();
        const auto* closed=closedReport["packets"].getArray();
        check("Closing MIDI stops and flushes capture",
              !booth.midiWindow->isVisible()&&panel.captureTicket.load()==0&&closed&&closed->size()==1);
       #if JUCE_WINDOWS || JUCE_MAC
        panel.disconnect();
        panel.router.bindings.clear();
       #if JUCE_WINDOWS
        const juce::MidiDeviceInfo controller{"Controller",R"(\\?\usb#controller\global)"};
        const juce::MidiDeviceInfo sameName{"Controller",R"(\\?\usb#other\global)"};
        check("Numbered driver IDs require explicit reconnection",
              !panel.stableInputId(controller.withIdentifier(controller.identifier+"-2")));
       #else
        const juce::MidiDeviceInfo controller{"Controller","7913"};
        const juce::MidiDeviceInfo sameName{"Controller","7914"};
       #endif
        check("Only stable operating-system IDs qualify for reconnection",
              panel.stableInputId(controller)&&!panel.stableInputId({"Controller","Controller"}));
        {
            MidiPanel manual;
            manual.router.bindings.clear();
            const juce::MidiDeviceInfo device{"Unstable controller","Unstable controller"};
            MidiBinding savedLevel;
            savedLevel.target="control:master.gain";
            savedLevel.source={1,0,20,0};
            savedLevel.inputId=device.identifier;
            savedLevel.mode="absolute";
            manual.router.bind(savedLevel);
            MidiBinding savedTempo;
            savedTempo.target="d0@cdj-3000x:tempo";
            savedTempo.source={2,0,0,0};
            savedTempo.mode="absolute";
            manual.router.bind(savedTempo);
            std::vector<MidiRouter::Event> events;
            manual.router.pickupPosition=[](const auto&){return .5;};
            manual.router.emit=[&](const auto& event){events.push_back(event);};
            manual.setDeviceChoices({device});
            manual.device.setSelectedId(1,juce::dontSendNotification);
            manual.connectSelectedInput([&](const auto& info){
                manual.legacyPort=info.identifier;
                auto port=std::make_unique<MidiPanel::InputPort>(manual,info.identifier);
                port->enqueue({1,0,20,127});
                port->enqueue({2,0,0,16383});
                manual.ports.push_back(std::move(port));
                return true;
            });
            manual.drain();
            check("Manual CONNECT queues pickup for saved master and legacy tempo before the first packet",
                  !manual.wantsReconnect(device.identifier)&&events.size()==2
                  &&events[0].kind=="pickup"&&events[1].kind=="pickup");
            if(auto* input=manual.findPort(device.identifier)){
                input->enqueue({1,0,20,40});
                input->enqueue({2,0,0,4000});
                input->enqueue({1,0,20,32});
                input->enqueue({2,0,0,3000});
                manual.drain();
            }
            check("Manual pickup leaves live values alone at the crossing, then follows both axes",
                  events.size()==6&&events[2].kind=="pickup-complete"&&events[3].kind=="pickup-complete"
                  &&events[4].kind=="abs"&&std::abs(events[4].value-32./127)<.001
                  &&events[5].kind=="abs"&&std::abs(events[5].value-3000./16383)<.001);
            manual.router.emit={};
        }
        MidiBinding cue;
        cue.target="d0@cdj-3000x:cue";
        cue.source={0,0,6,0};
        cue.inputId=controller.identifier;
        cue.fixedDeck=true;
        panel.router.bind(cue);
        MidiBinding level;
        level.target="mx@djm-a9:ch0.fader";
        level.source={1,0,20,0};
        level.inputId=controller.identifier;
        level.mode="absolute";
        panel.router.bind(level);
        auto master=level;
        master.target="control:master.gain";
        master.source.number=21;
        panel.router.bind(master);
#if defined(SYZYGY_SOURCE_ONLY)
        auto crossfader=level;
        crossfader.target="mx@djm-a9:xf.pos";
        crossfader.source.number=22;
        panel.router.bind(crossfader);
#endif
        panel.router.layered=true;
        panel.router.layers={0,1};
        panel.router.switchBank("left");
        auto& bankedLevel=booth.channels[2].fader;
        bankedLevel.setValue(.5,juce::dontSendNotification);
        int openAttempts=0;
        bool availableToOpen=true;
        const auto open=[&](const juce::MidiDeviceInfo& info){
            ++openAttempts;
            if(!availableToOpen)return false;
            panel.ports.push_back(std::make_unique<MidiPanel::InputPort>(panel,info.identifier));
            return true;
        };
        panel.reconnectInputs.add(controller);
        panel.reconcileInputs({controller},open);
        panel.reconcileInputs({controller},open);
        auto* port=panel.findPort(controller.identifier);
        check("Polling a connected input never opens another handle",port&&openAttempts==1);
        MidiBinding savedCdj;
        savedCdj.target="d3@cdj-3000x:play";
        savedCdj.source={0,0,99,0};
        savedCdj.inputId=controller.identifier;
        savedCdj.fixedDeck=true;
        panel.router.bind(savedCdj);
        panel.refreshTable();
        check("Connected input shows all fixed decks for its selected port",
              panel.inputRoute.getText()=="Connected  |  CDJ decks A, D");
        if(port){port->enqueue({1,0,20,110});panel.drain();}
        check("Banked level waits for pickup before unplug",bankedLevel.getValue()==.5);
        if(port){port->enqueue({0,0,6,127});panel.drain();}
        const bool wasHeld=a.cueHeld;
        panel.reconcileInputs({},open);
        check("Unplug releases held CUE and leaves a cancelable reconnect",
              wasHeld&&!a.cueHeld&&!a.playing&&panel.isTimerRunning()&&panel.ports.empty()
              &&panel.wantsReconnect(controller.identifier)&&panel.connect.getButtonText()=="CANCEL RECONNECT");
        check("Missing input shows its deck as saved while waiting to reconnect",
              panel.inputRoute.getText()=="Waiting to reconnect  |  Saved CDJ decks A, D");
        panel.reconcileInputs({sameName},open);
        panel.device.setSelectedId(1,juce::dontSendNotification);
        panel.device.onChange();
        check("Identically named input shows its own disconnected state",panel.inputRoute.getText()=="Disconnected");
        panel.device.setSelectedId(2,juce::dontSendNotification);
        panel.device.onChange();
        check("Another device with the same name cannot receive the mappings",
              panel.ports.empty()&&openAttempts==1);
        panel.status.setText("Mapping another input",juce::dontSendNotification);
        panel.reconcileInputs({sameName},open);
        check("Unchanged reconnect status leaves another input's feedback visible",
              panel.status.getText()=="Mapping another input");
        availableToOpen=false;
        panel.reconcileInputs({controller},open);
        check("Temporarily busy input remains pending",panel.ports.empty()&&openAttempts==2);
        availableToOpen=true;
        panel.reconcileInputs({controller},open);
        port=panel.findPort(controller.identifier);
        check("Returning input reopens exactly once with clean held state",
              port&&openAttempts==3&&!a.cueHeld&&!a.playing);
        check("Returning input shows the active saved CDJ route",
              panel.inputRoute.getText()=="Connected  |  CDJ decks A, D");
        if(port){port->enqueue({1,0,20,15});panel.drain();}
        check("Reconnected input keeps pending pickup without using its old position",bankedLevel.getValue()==.5);
        if(port){port->enqueue({1,0,20,90});panel.drain();}
        check("Crossing the level after reconnect takes ownership without a jump",bankedLevel.getValue()==.5);
        if(port){port->enqueue({1,0,20,100});panel.drain();}
        check("Reconnected input controls the level after pickup",std::abs(bankedLevel.getValue()-100./127)<.001);
        if(port){port->enqueue({0,0,6,127});panel.drain();}
        check("The saved mapping works on the reconnected port",a.cueHeld&&a.playing);
        panel.reconcileInputs({},open);
        bankedLevel.setValue(.6,juce::dontSendNotification);
        const auto masterAtHalf=booth.master.getMinimum()
            + .5*(booth.master.getMaximum()-booth.master.getMinimum());
        booth.master.setValue(masterAtHalf,juce::dontSendNotification);
        const auto liveMaster=booth.master.getValue();
#if defined(SYZYGY_SOURCE_ONLY)
        booth.crossfader.position.setValue(.5,juce::dontSendNotification);
#endif
        panel.reconcileInputs({controller},open);
        const auto sendReturning=[&](int number,int value){
            if(auto* input=panel.findPort(controller.identifier)){
                input->enqueue({1,0,number,value});
                panel.drain();
            }
        };
        sendReturning(20,127);
        check("Reconnecting an acquired channel fader keeps the live level",
              std::abs(bankedLevel.getValue()-.6)<.001);
        sendReturning(20,64);
        check("Reacquiring an established channel fader does not jump at the crossing",
              std::abs(bankedLevel.getValue()-.6)<.001);
        sendReturning(20,57);
        check("Acquired channel fader follows the next hardware value",
              std::abs(bankedLevel.getValue()-57./127)<.001);
        sendReturning(21,127);
        check("First returning master level leaves the live setting alone",
              booth.master.getValue()==liveMaster);
        sendReturning(21,20);
        check("Master level holds through the pickup crossing",booth.master.getValue()==liveMaster);
        sendReturning(21,10);
        const auto expectedMaster=booth.master.getMinimum()
            + (10./127)*(booth.master.getMaximum()-booth.master.getMinimum());
        check("Master level follows hardware after pickup",
              std::abs(booth.master.getValue()-expectedMaster)<.001);
#if defined(SYZYGY_SOURCE_ONLY)
        sendReturning(22,127);
        check("First returning crossfader value leaves the live setting alone",
              booth.crossfader.position.getValue()==.5);
        sendReturning(22,20);
        check("Crossfader holds through the pickup crossing",booth.crossfader.position.getValue()==.5);
        sendReturning(22,10);
        check("Crossfader follows hardware after pickup",
              std::abs(booth.crossfader.position.getValue()-10./127)<.001);
#endif
        panel.reconcileInputs({},open);
        panel.forgetInput(controller.identifier);
        panel.reconcileInputs({controller},open);
        check("Cancel stops polling and prevents the returning input from reopening",
              !panel.isTimerRunning()&&panel.ports.empty()&&openAttempts==4&&!a.cueHeld);

        panel.legacyPort=controller.identifier;
        panel.reconnectInputs={controller,sameName,controller,{"Unstable","Unstable"}};
        panel.rememberInputs.setToggleState(true,juce::dontSendNotification);
        panel.saveRememberedInputs();
        {
            MidiPanel restarted;
            juce::StringArray reopened;
            const auto reopen=[&](const juce::MidiDeviceInfo& info){
                reopened.add(info.identifier);
                restarted.ports.push_back(std::make_unique<MidiPanel::InputPort>(restarted,info.identifier));
                return true;
            };
            check("A fresh panel restores only distinct stable inputs and the legacy route",
                  restarted.rememberInputs.getToggleState()&&restarted.reconnectInputs.size()==2
                  &&restarted.legacyPort==controller.identifier&&restarted.ports.empty());
            restarted.reconcileInputs({sameName},reopen);
            check("Opening the second player first leaves legacy mappings with the missing first player",
                  reopened.size()==1&&reopened[0]==sameName.identifier&&restarted.legacyPort==controller.identifier);
            restarted.reconcileInputs({sameName,controller},reopen);
            check("Both players reopen once even when the driver lists them in reverse",
                  reopened.size()==2&&reopened[1]==controller.identifier);
            restarted.forgetInput(controller.identifier);
            restarted.persistRememberedInputs();
        }
        {
            MidiPanel restarted;
            check("Disconnect removes just that device from the next launch",
                  restarted.reconnectInputs.size()==1&&restarted.wantsReconnect(sameName.identifier)
                  &&!restarted.wantsReconnect(controller.identifier));
            restarted.rememberInputs.setToggleState(false,juce::dontSendNotification);
            restarted.saveRememberedInputs();
        }
        {
            MidiPanel restarted;
            check("Disabling startup reconnect clears the saved devices and keeps polling off",
                  !restarted.rememberInputs.getToggleState()&&restarted.reconnectInputs.isEmpty()
                  &&restarted.legacyPort.isEmpty()&&!restarted.isTimerRunning());
        }
       #endif
        {
            std::vector<MidiRouter::Event> events;
            MidiPanel edits;
            edits.router.load(object({{"schemaVersion",1},{"profile",object({
                {"name","Profile edit fixture"},{"deckRouting","fixed"},{"bindings",juce::Array<juce::var>{}}
            })}}));
            edits.name.setText(edits.router.name,false);
            edits.layered.setToggleState(false,juce::dontSendNotification);
            const auto editFile=MidiPanel::profileDirectory().getChildFile("profile-edit-test.json");
            edits.profileFile=editFile;
            const auto addCue=[&](const char* input,const char* target){
                MidiBinding cue;
                cue.inputId=input;
                cue.target=target;
                cue.source={0,0,6,0};
                edits.router.bind(cue);
            };
            addCue("edit-left","d0@cdj-3000x:cue");
            addCue("edit-right","d1@cdj-3000x:cue");
            auto baseline=edits.router.save();
            edits.saveProfile(baseline);
            const auto bytesBeforeEdits=editFile.loadFileAsString();
            const auto failPath=editFile.getChildFile("blocked.json");
            edits.router.emit=[&](const auto& event){events.push_back(event);};
            const auto holdBoth=[&]{
                edits.router.accept({0,0,6,127},"edit-left",false);
                edits.router.accept({0,0,6,127},"edit-right",false);
                events.clear();
            };
            holdBoth();
            edits.refreshTable();
            edits.table.selectRow(0);
            edits.profileFile=failPath;
            edits.remove.onClick();
            const bool removeKeptLive=edits.router.bindings.size()==2&&events.empty();
            check("A failed mapping removal preserves both held actions and the saved profile",
                  removeKeptLive&&editFile.loadFileAsString()==bytesBeforeEdits
                  &&edits.status.getText().contains("Could not create MIDI profile folder"));
            if(!removeKeptLive){
                edits.router.load(baseline);
                holdBoth();
                edits.refreshTable();
                edits.table.selectRow(0);
            }
            edits.profileFile=editFile;
            edits.remove.onClick();
            MidiRouter reloaded;
            reloaded.load(readJson(editFile));
            check("A saved removal releases only its own CUE",
                  edits.router.bindings.size()==1&&reloaded.bindings.size()==1
                  &&reloaded.bindings[0].inputId=="edit-right"&&events.size()==1
                  &&events[0].target=="d0@cdj-3000x:cue"&&events[0].kind=="up");

            const auto bytesAfterRemoval=editFile.loadFileAsString();
            edits.profileFile=failPath;
            edits.name.setText("Unwritable rename",false);
            edits.name.onReturnKey();
            check("A failed rename restores the saved profile name",
                  edits.router.name=="Profile edit fixture"&&edits.name.getText()==edits.router.name
                  &&editFile.loadFileAsString()==bytesAfterRemoval
                  &&edits.status.getText().contains("Could not create MIDI profile folder"));
            events.clear();
            edits.layered.setToggleState(true,juce::dontSendNotification);
            edits.layered.onClick();
            check("A failed bank setting preserves the active route and held CUE",
                  !edits.router.layered&&!edits.layered.getToggleState()&&events.empty()
                  &&editFile.loadFileAsString()==bytesAfterRemoval
                  &&edits.status.getText().contains("Could not create MIDI profile folder"));
            events.clear();
            edits.router.accept({0,0,6,0},"edit-right",false);
            check("The remaining CUE receives its physical release after a failed edit",
                  events.size()==1&&events[0].target=="d1@cdj-3000x:cue"&&events[0].kind=="up");
            edits.profileFile=editFile;
            edits.name.setText("Saved rename",false);
            edits.name.onReturnKey();
            edits.layered.setToggleState(true,juce::dontSendNotification);
            edits.layered.onClick();
            reloaded.load(readJson(editFile));
            check("Retrying profile name and bank setting persists both changes",
                  reloaded.name=="Saved rename"&&reloaded.layered&&reloaded.bindings.size()==1
                  &&edits.router.name==reloaded.name&&edits.router.layered);
        }
        {
            const auto makeLearnPanel=[&](const char* profileName){
                auto made=std::make_unique<MidiPanel>();
                made->profileFile=MidiPanel::profileDirectory().getChildFile(profileName);
                made->profileFile.deleteFile();
                made->router.bindings.clear();
                made->router.name="Learn pickup test";
                made->router.layers={0,1};
                juce::Array<juce::MidiDeviceInfo> learnDevices;
                learnDevices.add({"Learn Controller","learn"});
                made->setDeviceChoices(learnDevices);
                made->ports.push_back(std::make_unique<MidiPanel::InputPort>(*made,"learn"));
                made->device.setSelectedId(1,juce::dontSendNotification);
                made->device.onChange();
                return made;
            };
            {
                std::vector<MidiRouter::Event> events;
                double live=.5;
                auto learnPanel=makeLearnPanel("learn-pickup-inverted.json");
                learnPanel->router.pickupPosition=[&](const juce::String&){return live;};
                learnPanel->router.emit=[&](const auto& event){events.push_back(event);if(event.kind=="abs")live=event.value;};
                learnPanel->invert.setToggleState(true,juce::dontSendNotification);
                const auto sendLearn=[&](const MidiPacket& packet){learnPanel->findPort("learn")->enqueue(packet);learnPanel->drain();};
                check("Inverted CC Learn arms",learnPanel->chooseTarget("mx@djm-a9:ch0.fader"));
                sendLearn({1,0,7,0});
                check("Inverted CC Learn arms pickup without applying its value",
                      learnPanel->router.bindings.size()==1
                      &&learnPanel->router.bindings[0].invert
                      &&events.size()==1&&events.back().kind=="pickup"
                      &&events.back().target=="mx@djm-a9:ch0.fader"&&live==.5);
                sendLearn({1,0,7,0});
                check("Inverted CC holds on same-side movement",live==.5&&events.size()==1);
                sendLearn({1,0,7,127});
                check("Inverted CC holds through the crossing",
                      live==.5&&events.size()==2&&events.back().kind=="pickup-complete"
                      &&events.back().target=="mx@djm-a9:ch0.fader");
                sendLearn({1,0,7,32});
                check("Inverted CC applies the next distinct movement",
                      events.size()==3&&events.back().kind=="abs"
                      &&events.back().target=="mx@djm-a9:ch0.fader"
                      &&std::abs(events.back().value-(1.-32./127.))<1e-9
                      &&std::abs(live-(1.-32./127.))<1e-9);
                learnPanel->profileFile.deleteFile();
            }
            {
                std::vector<MidiRouter::Event> events;
                double live=.5;
                auto learnPanel=makeLearnPanel("learn-pickup-pitch.json");
                learnPanel->router.pickupPosition=[&](const juce::String&){return live;};
                learnPanel->router.emit=[&](const auto& event){events.push_back(event);if(event.kind=="abs")live=event.value;};
                const auto sendLearn=[&](const MidiPacket& packet){learnPanel->findPort("learn")->enqueue(packet);learnPanel->drain();};
                check("Pitch-bend Learn arms",learnPanel->chooseTarget("d0@cdj-3000x:tempo"));
                sendLearn({2,0,0,16383});
                check("Pitch-bend Learn arms pickup without applying its value",
                      learnPanel->router.bindings.size()==1
                      &&learnPanel->router.bindings[0].source.type==2
                      &&events.size()==1&&events.back().kind=="pickup"
                      &&events.back().target=="d0@cdj-3000x:tempo"&&live==.5);
                sendLearn({2,0,0,0});
                check("Pitch bend holds through the crossing",
                      live==.5&&events.size()==2&&events.back().kind=="pickup-complete"
                      &&events.back().target=="d0@cdj-3000x:tempo");
                sendLearn({2,0,0,4000});
                check("Pitch bend applies the next distinct movement",
                      events.size()==3&&events.back().kind=="abs"
                      &&events.back().target=="d0@cdj-3000x:tempo"
                      &&std::abs(events.back().value-4000./16383.)<1e-9
                      &&std::abs(live-4000./16383.)<1e-9);
                learnPanel->profileFile.deleteFile();
            }
            {
                std::vector<MidiRouter::Event> events;
                double live0=.5,live2=.5;
                auto learnPanel=makeLearnPanel("learn-pickup-bank.json");
                learnPanel->router.layered=true;
                learnPanel->router.pickupPosition=[&](const juce::String& target){
                    if(target=="mx@djm-a9:ch0.fader")return live0;
                    if(target=="mx@djm-a9:ch2.fader")return live2;
                    return .5;
                };
                learnPanel->router.emit=[&](const auto& event){
                    events.push_back(event);
                    if(event.kind=="abs"){
                        if(event.target=="mx@djm-a9:ch0.fader")live0=event.value;
                        else if(event.target=="mx@djm-a9:ch2.fader")live2=event.value;
                    }
                };
                const auto sendLearn=[&](const MidiPacket& packet){learnPanel->findPort("learn")->enqueue(packet);learnPanel->drain();};
                check("Banked CC Learn arms",learnPanel->chooseTarget("mx@djm-a9:ch0.fader"));
                sendLearn({1,0,7,0});
                check("Banked CC Learn arms pickup on the current deck",
                      learnPanel->router.bindings.size()==1
                      &&events.size()==1&&events.back().kind=="pickup"
                      &&events.back().target=="mx@djm-a9:ch0.fader"&&live0==.5&&live2==.5);
                sendLearn({1,0,7,0});
                learnPanel->router.switchBank("left");
                check("Bank switch clears the pending sample without moving either deck",
                      learnPanel->router.layers==std::array<int,2>{2,1}
                      &&events.size()==1&&events[0].kind=="pickup"
                      &&events[0].target=="mx@djm-a9:ch0.fader"&&live0==.5&&live2==.5);
                sendLearn({1,0,7,127});
                check("Banked CC waits on the new deck",
                      live0==.5&&live2==.5&&events.size()==2
                      &&events[1].kind=="pickup"&&events[1].target=="mx@djm-a9:ch2.fader");
                sendLearn({1,0,7,127});
                check("Banked CC holds on same-side movement",
                      live0==.5&&live2==.5&&events.size()==2
                      &&events[1].kind=="pickup"&&events[1].target=="mx@djm-a9:ch2.fader");
                sendLearn({1,0,7,0});
                check("Banked CC holds through the crossing",
                      live0==.5&&live2==.5&&events.size()==3
                      &&events[2].kind=="pickup-complete"&&events[2].target=="mx@djm-a9:ch2.fader");
                sendLearn({1,0,7,32});
                check("Banked CC applies the next distinct movement to the new deck only",
                      live0==.5&&std::abs(live2-32./127.)<1e-9&&events.size()==4
                      &&events[0].kind=="pickup"&&events[0].target=="mx@djm-a9:ch0.fader"
                      &&events[1].kind=="pickup"&&events[1].target=="mx@djm-a9:ch2.fader"
                      &&events[2].kind=="pickup-complete"&&events[2].target=="mx@djm-a9:ch2.fader"
                      &&events[3].kind=="abs"&&events[3].target=="mx@djm-a9:ch2.fader"
                      &&std::abs(events[3].value-32./127.)<1e-9
                      &&std::none_of(events.begin(),events.end(),[](const auto& event){
                          return event.kind=="abs"&&event.target=="mx@djm-a9:ch0.fader";
                      }));
                learnPanel->profileFile.deleteFile();
            }
        }

        return object({{"status",passed?"PASS":"FAIL"},{"checks",checks},{"capture",report},{"audioDeviceOpened",false},{"midiDeviceOpened",false}});
    }
};

}
