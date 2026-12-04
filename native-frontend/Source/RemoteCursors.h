#pragma once
#include "SharedSession.h"
#include "MappingOverlay.h"
namespace syzygy {
// Compact native arrows. No image decoding, custom assets, full-window overlay
// allocation or musical event traffic. Stationary peers retain their position.
class RemoteCursors final : private juce::MouseListener,private juce::Timer {
    juce::Component& root;
    std::function<SharedSession*()> session;
    std::function<const std::vector<MappingOverlay::Entry>&()> targets;
    struct Draw {juce::Point<float> at,wanted;juce::String name;juce::Colour colour;bool pressed=false;};
    std::map<juce::String,Draw> drawing;
    juce::Point<float> local;bool seen=false,pressed=false,dirty=false;double sentAt=0;uint64_t revision=0;
    static juce::Rectangle<int> damage(juce::Point<float> p){return {static_cast<int>(p.x)-5,static_cast<int>(p.y)-5,170,37};}
    void observe(const juce::MouseEvent& e){local=e.getEventRelativeTo(&root).position;pressed=e.mods.isAnyMouseButtonDown();seen=true;dirty=true;}
    void mouseMove(const juce::MouseEvent& e)override{observe(e);}void mouseDrag(const juce::MouseEvent& e)override{observe(e);}void mouseDown(const juce::MouseEvent& e)override{observe(e);}void mouseUp(const juce::MouseEvent& e)override{observe(e);pressed=false;}
    void timerCallback()override{
        auto* s=session();if(!s||!s->active()){clear();stopTimer();return;}const double now=SharedSession::localNow();
        if(seen&&(dirty||now-sentAt>1000)&&root.getWidth()>0&&root.getHeight()>0){
            juce::String target;double u=0,v=0;int area=std::numeric_limits<int>::max();
            for(const auto& e:targets())if(e.control&&e.control->isShowing()){const auto bounds=root.getLocalArea(e.control,e.control->getLocalBounds());if(bounds.contains(local.toInt())&&bounds.getWidth()*bounds.getHeight()<area){area=bounds.getWidth()*bounds.getHeight();target=e.target;u=(local.x-bounds.getX())/bounds.getWidth();v=(local.y-bounds.getY())/bounds.getHeight();}}
            s->publishCursor(juce::jlimit<double>(0.,1.,local.x/root.getWidth()),juce::jlimit<double>(0.,1.,local.y/root.getHeight()),target,u,v,pressed);sentAt=now;dirty=false;
        }
        if(revision!=s->cursors.revision){
            revision=s->cursors.revision;
            for(auto it=drawing.begin();it!=drawing.end();){
                const auto frame=s->cursors.frames.find(it->first);
                if(frame!=s->cursors.frames.end()&&frame->second.visible){++it;continue;}
                root.repaint(damage(it->second.at));
                it=drawing.erase(it);
            }
        }
        size_t index=0;constexpr uint32_t colours[]{0xff57e8ff,0xffffcb58,0xffff7cd8};
        for(const auto& [peer,f]:s->cursors.frames){const auto colour=juce::Colour(colours[index++%3]);if(!f.visible)continue;juce::Point<float> wanted{static_cast<float>(f.x*root.getWidth()),static_cast<float>(f.y*root.getHeight())};
            if(f.target.isNotEmpty())for(const auto& e:targets())if(e.target==f.target&&e.control&&e.control->isShowing()){const auto b=root.getLocalArea(e.control,e.control->getLocalBounds());wanted={static_cast<float>(b.getX()+f.u*b.getWidth()),static_cast<float>(b.getY()+f.v*b.getHeight())};break;}
            auto [it,fresh]=drawing.try_emplace(peer);auto& d=it->second;if(fresh)d.at=wanted;const auto old=d.at;const auto next=old+(wanted-old)*.65f;const bool moved=next.getDistanceFrom(old)>.1f;const auto name=f.name.isEmpty()?juce::String("DJ"):f.name;
            if(fresh||moved||d.pressed!=f.pressed||d.name!=name||d.colour!=colour){d.at=moved?next:wanted;d.wanted=wanted;d.pressed=f.pressed;d.name=name;d.colour=colour;root.repaint(damage(old).getUnion(damage(d.at)));}
        }
    }
    void clear(){for(const auto& [peer,d]:drawing)root.repaint(damage(d.at));drawing.clear();revision=0;seen=dirty=pressed=false;}
public:
    RemoteCursors(juce::Component& c,std::function<SharedSession*()> s,std::function<const std::vector<MappingOverlay::Entry>&()> t):root(c),session(std::move(s)),targets(std::move(t)){root.addMouseListener(this,true);}
    ~RemoteCursors()override{stopTimer();root.removeMouseListener(this);}
    void activate(){clear();startTimer(50);}
    void paint(juce::Graphics& g){for(const auto& [peer,d]:drawing){juce::Path p;p.startNewSubPath(0,0);p.lineTo(0,18);p.lineTo(4.5f,13);p.lineTo(8,21);p.lineTo(11,19.5f);p.lineTo(7.5f,12);p.lineTo(15,12);p.closeSubPath();p.applyTransform(juce::AffineTransform::translation(d.at.x,d.at.y));g.setColour(juce::Colour(0xff080a0d));g.strokePath(p,juce::PathStrokeType(2.5f));g.setColour(d.colour);g.fillPath(p);if(d.pressed)g.fillEllipse(d.at.x+17,d.at.y+3,5,5);auto label=juce::Rectangle<float>(d.at.x+15,d.at.y+14,juce::jlimit(22.f,145.f,d.name.length()*7.f+8),17);g.setColour(juce::Colour(0xdd101318));g.fillRoundedRectangle(label,3);g.setColour(d.colour);g.setFont(11.f);g.drawText(d.name,label.reduced(4,0).toNearestInt(),juce::Justification::centredLeft);}}
};
}
