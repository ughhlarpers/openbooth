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
    struct Draw {juce::Point<float> at;juce::String name;juce::Colour colour;bool pressed=false;};
    struct Placement {
        juce::AffineTransform arrow;
        juce::Rectangle<float> label;
        juce::Rectangle<int> damage()const{
            return label.getUnion(juce::Rectangle<float>(-2,-2,27,26).transformedBy(arrow)).getSmallestIntegerContainer();
        }
    };
    std::map<juce::String,Draw> drawing;
    juce::Point<float> local;bool seen=false,pressed=false,dirty=false;double sentAt=0;uint64_t revision=0;
    Placement place(const Draw& d)const{
        const float width=static_cast<float>(root.getWidth()),height=static_cast<float>(root.getHeight());
        const float x=juce::jlimit(2.f,juce::jmax(2.f,width-3.f),d.at.x);
        const float y=juce::jlimit(2.f,juce::jmax(2.f,height-3.f),d.at.y);
        const float labelWidth=juce::jmin(juce::jmax(1.f,width-2.f),juce::jlimit(22.f,145.f,d.name.length()*7.f+8.f));
        const bool left=x+15.f+labelWidth>width-1.f,above=y+31.f>height-1.f;
        const float labelX=juce::jlimit(1.f,juce::jmax(1.f,width-labelWidth-1.f),left?x-15.f-labelWidth:x+15.f);
        const float labelY=juce::jlimit(1.f,juce::jmax(1.f,height-18.f),above?y-31.f:y+14.f);
        return {juce::AffineTransform::scale(left?-1.f:1.f,above?-1.f:1.f).translated(x,y),
                {labelX,labelY,labelWidth,17.f}};
    }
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
                root.repaint(place(it->second).damage());
                it=drawing.erase(it);
            }
        }
        size_t index=0;constexpr uint32_t colours[]{0xff57e8ff,0xffffcb58,0xffff7cd8};
        for(const auto& [peer,f]:s->cursors.frames){const auto colour=juce::Colour(colours[index++%3]);if(!f.visible)continue;juce::Point<float> wanted{static_cast<float>(f.x*root.getWidth()),static_cast<float>(f.y*root.getHeight())};
            if(f.target.isNotEmpty())for(const auto& e:targets())if(e.target==f.target&&e.control&&e.control->isShowing()){const auto b=root.getLocalArea(e.control,e.control->getLocalBounds());wanted={static_cast<float>(b.getX()+f.u*b.getWidth()),static_cast<float>(b.getY()+f.v*b.getHeight())};break;}
            auto [it,fresh]=drawing.try_emplace(peer);auto& d=it->second;if(fresh)d.at=wanted;const auto old=d.at;const auto next=old+(wanted-old)*.65f;const bool moved=next.getDistanceFrom(old)>.1f;const auto name=f.name.isEmpty()?juce::String("DJ"):f.name;
            if(fresh||moved||d.pressed!=f.pressed||d.name!=name||d.colour!=colour){
                const auto previous=fresh?juce::Rectangle<int>{}:place(d).damage();
                d.at=moved?next:wanted;d.pressed=f.pressed;d.name=name;d.colour=colour;
                root.repaint(previous.getUnion(place(d).damage()));
            }
        }
    }
    void clear(){for(const auto& [peer,d]:drawing)root.repaint(place(d).damage());drawing.clear();revision=0;seen=dirty=pressed=false;}
public:
    RemoteCursors(juce::Component& c,std::function<SharedSession*()> s,std::function<const std::vector<MappingOverlay::Entry>&()> t):root(c),session(std::move(s)),targets(std::move(t)){root.addMouseListener(this,true);}
    ~RemoteCursors()override{stopTimer();root.removeMouseListener(this);}
    void activate(){clear();startTimer(50);}
    void paint(juce::Graphics& g){
        for(const auto& [peer,d]:drawing){
            const auto placement=place(d);
            juce::Path p;
            p.startNewSubPath(0,0);p.lineTo(0,18);p.lineTo(4.5f,13);p.lineTo(8,21);
            p.lineTo(11,19.5f);p.lineTo(7.5f,12);p.lineTo(15,12);p.closeSubPath();
            p.applyTransform(placement.arrow);
            g.setColour(juce::Colour(0xff080a0d));g.strokePath(p,juce::PathStrokeType(2.5f));
            g.setColour(d.colour);g.fillPath(p);
            if(d.pressed)g.fillEllipse(juce::Rectangle<float>(17,3,5,5).transformedBy(placement.arrow));
            g.setColour(juce::Colour(0xdd101318));g.fillRoundedRectangle(placement.label,3);
            g.setColour(d.colour);g.setFont(11.f);
            g.drawText(d.name,placement.label.reduced(4,0).toNearestInt(),juce::Justification::centredLeft);
        }
    }
};
}
