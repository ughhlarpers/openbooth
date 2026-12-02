#pragma once
#include "JogController.h"
#include "EngineFileHost.h"
#include "GridEditor.h"
namespace syzygy {
inline juce::var gestureTests(){juce::Array<juce::var> rows;
    const auto require=[](bool yes,const char* why){if(!yes)throw std::runtime_error(why);};
    const auto check=[&](const char* name,const std::function<void()>& run){try{run();rows.add(object({{"case",name},{"status","PASS"}}));}catch(const std::exception& e){rows.add(object({{"case",name},{"status","FAIL"},{"error",e.what()}}));}};
    struct Event {bool active,scratch;double hand;bool deadStop;};
    check("Nudge cadence / bounded strength",[&]{JogController c;std::vector<Event> events;c.command=[&](bool a,bool s,double h,bool d){events.push_back({a,s,h,d});};c.nudge(1,0);require(events.size()==1&&events.back().active&&!events.back().scratch&&std::abs(events.back().hand-.3)<1e-9,"Initial nudge");c.tick(29);require(events.size()==1,"Excess nudge traffic");c.tick(30);require(events.size()==2,"Missing keepalive");c.tick(5000);require(std::abs(c.hand-.8)<1e-9,"Nudge strength not bounded");c.end(5001);require(!c.active()&&!events.back().active,"Release missing");});
    check("Short tap and fine nudge",[&]{JogController c;c.nudge(-1,100,true);require(std::abs(c.hand+.075)<1e-9,"Fine nudge strength");c.end(110);c.tick(239);require(c.active(),"Tap released too soon");c.tick(240);require(!c.active(),"Tap did not release");c.nudge(1,500);c.end(501,true);require(!c.active(),"Forced release was delayed");});
    check("Scrub accumulates sub-frame movement",[&]{JogController c;c.beginScrub(0);c.scrubTo(.08,8);require(c.hand==0,"Sub-frame move dispatched");c.scrubTo(.16,16);const auto expected=-10*(1-std::exp(-.016/.025));require(std::abs(c.hand-expected)<1e-9,"Scrub velocity/filter differs");c.tick(67);require(c.hand==0&&c.active(),"Stationary hand did not stop");c.end(68);require(!c.active(),"Scrub did not release");});
    check("Gesture modes reset scratch state",[&]{JogController c;std::vector<Event> events;c.command=[&](bool a,bool s,double h,bool d){events.push_back({a,s,h,d});};c.beginScrub(0);c.end(10);require(events.back().deadStop,"Scratch release does not resume normal line");c.nudge(1,20);require(!c.scratch()&&c.active()&&!events.back().scratch,"Nudge inherited scratch mode");});
    check("External jog expiry / touch hold",[&]{JogController c;c.input(.5,false,0);c.tick(149);require(c.active(),"External jog expired too soon");c.tick(150);require(!c.active(),"External jog remains stuck");c.input(-2,true,200,true);c.tick(2000);require(c.active()&&c.scratch(),"Held touch expired");c.end(2001,true);require(!c.active(),"Held touch did not release");});
    check("Releasing old nudge does not cancel newer input",[&]{JogController c;c.nudge(1,0);c.nudge(-1,30);c.releaseNudge(1,40);require(c.active()&&c.hand<0,"Old nudge release cancelled new direction");c.input(1,true,50,true);c.releaseNudge(-1,60);require(c.active()&&c.external(),"Nudge release cancelled external hand");});
    check("Variable-grid beat/time round trip",[&]{Grid g{120,0,{0,.5,1.1,1.9,2.7,3.6},true};require(std::abs(g.timeAt(g.beatAt(.8)+1)-1.5)<1e-9,"Variable jump uses nominal BPM");for(double t=-.5;t<5;t+=.05)require(std::abs(g.timeAt(g.beatAt(t))-t)<1e-9,"Variable-grid round trip");});
    check("Nonfinite hand values rejected",[&]{JogController c;c.input(std::numeric_limits<double>::quiet_NaN(),true,0);require(!c.active(),"NaN activated scratch");c.input(1000,true,1);require(c.hand==64,"External hand not clamped");c.input(-1000,true,2);require(c.hand==-64,"Negative hand not clamped");});
    bool pass=true;for(const auto& row:rows)pass&=row["status"].toString()=="PASS";return object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"rows",rows}});
}
}
