#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include "EngineFileHost.h"
#include "HarmonicKey.h"
#include <set>
#include <map>
#include <unordered_map>
#include <vector>
namespace syzygy {
inline bool isUsbTrackDrag(const juce::var& value){
    const double id=value["trackId"];
    return value["type"].toString()=="syzygy.usb-track" && juce::File::isAbsolutePath(value["root"].toString())
        && ((value["sourceKind"].toString()!="collection"&&value["sourceKind"].toString()!="onelibrary") || (value["contentId"].toString().isNotEmpty()&&value["contentId"].toString().length()<=128))
        && std::isfinite(id) && id>0 && id<=2147483647 && id==std::floor(id);
}
class UsbBrowser final : public juce::Component, public juce::TableListBoxModel {
    juce::File catalogueSource;
    juce::String catalogueNotice;
    double encoderRemainder=0;
    HarmonicKey referenceKey;
    int referenceDeck=-1;
public:
    juce::ComboBox drives,playlists,target;
    juce::TextEditor search;
    juce::TextButton refresh{"REFRESH"},choose{"LOCATE"},file{"OPEN FILE"},load{"LOAD SELECTED"};
    juce::Label status;
    juce::TableListBox table;
    std::vector<juce::File> roots;
    juce::var catalog;
    std::vector<int> visible;
    // Cached once per catalogue so filtering does not rebuild var strings or
    // the track-id map on every keystroke/playlist change.
    std::vector<juce::String> searchIndex;
    std::unordered_map<int,int> trackIndexById;
    bool searchIndexValid=false,trackIndexValid=false;
    std::function<void()> refreshRequested,chooseRequested,fileRequested;
    std::function<void(juce::File)> openRequested;
    std::function<void(juce::File,int,int,juce::String)> loadRequested;
    UsbBrowser(){for(auto* c:std::initializer_list<juce::Component*>{&drives,&playlists,&target,&search,&refresh,&choose,&file,&load,&status,&table})addAndMakeVisible(c);
        table.setColour(juce::ListBox::backgroundColourId,juce::Colour(0xff161718));
        table.getHeader().setColour(juce::TableHeaderComponent::backgroundColourId,juce::Colour(0xff252627));
        table.getHeader().setColour(juce::TableHeaderComponent::textColourId,juce::Colour(0xffe0e1e2));
        table.getHeader().setColour(juce::TableHeaderComponent::outlineColourId,juce::Colour(0xff343637));
        table.setModel(this);table.setMultipleSelectionEnabled(false);table.setTooltip("Enter or double-click to load. Drag a track onto a paused deck.");auto& h=table.getHeader();h.addColumn("TITLE",1,280);h.addColumn("ARTIST",2,200);h.addColumn("BPM",3,75);h.addColumn("KEY",4,60);
        search.setTextToShowWhenEmpty("Search library tracks...",juce::Colours::grey);search.onTextChange=[this]{filter();};
        search.onReturnKey=[this]{
            if(!search.hasKeyboardFocus(false)||!catalogueMatches(selectedSource())||getNumRows()==0)return;
            if(table.getSelectedRow()<0)table.selectRow(0);
            table.grabKeyboardFocus();
        };
        file.setTooltip("Open a local audio file on the selected deck");
        file.onClick=[this]{if(fileRequested)fileRequested();};
        target.addItemList({"DECK A","DECK B","DECK C","DECK D"},1);target.setSelectedId(1);
        refresh.onClick=[this]{if(refreshRequested)refreshRequested();};load.onClick=[this]{loadSelected();};choose.setTooltip("Locate your Rekordbox collection (master.db)");choose.onClick=[this]{if(chooseRequested)chooseRequested();};
        drives.onChange=[this]{const auto source=selectedSource();if(source!=juce::File{}&&openRequested)openRequested(source);};
        playlists.onChange=[this]{filter();};showCatalogueNotice("Select an installed collection or USB export");
    }
    ~UsbBrowser()override{table.setModel(nullptr);}
    juce::File selectedSource()const{
        const int index=drives.getSelectedItemIndex();
        return index>=0&&static_cast<size_t>(index)<roots.size()?roots[static_cast<size_t>(index)]:juce::File{};
    }
    bool catalogueMatches(const juce::File& source)const{return source!=juce::File{}&&source==catalogueSource;}
    void showCatalogueNotice(juce::String text){
        catalogueNotice=std::move(text);
        status.setText(catalogueNotice,juce::dontSendNotification);
    }
    void setRoots(std::vector<juce::File> files,bool preserve=false){
        const auto previous=selectedSource();
        const bool keepSelection=preserve&&std::find(files.begin(),files.end(),previous)!=files.end();
        const bool keepCatalogue=keepSelection&&catalogueMatches(previous);
        if(!keepCatalogue)setCatalog({});
        roots=std::move(files);
        drives.clear(juce::dontSendNotification);
        for(size_t i=0;i<roots.size();++i)drives.addItem(roots[i].hasFileExtension("db")?"Rekordbox collection ("+roots[i].getFullPathName()+")":roots[i].getVolumeLabel()+" ("+roots[i].getFullPathName()+")",static_cast<int>(i+1));
        if(!keepSelection)showCatalogueNotice(roots.empty()?"No collection or USB export detected. Use LOCATE or connect a USB.":"Select a library source");
        for(size_t i=0;i<roots.size();++i)if(roots[i]==previous){
            drives.setSelectedId(static_cast<int>(i+1),keepSelection?juce::dontSendNotification:juce::sendNotificationAsync);
            return;
        }
        if(roots.size()==1)drives.setSelectedId(1);else{int onlyUsb=-1;for(size_t i=0;i<roots.size();++i)if(!roots[i].hasFileExtension("db")){if(onlyUsb>=0){onlyUsb=-2;break;}onlyUsb=static_cast<int>(i);}if(onlyUsb>=0)drives.setSelectedId(onlyUsb+1);}
    }
    void buildSearchIndex(){searchIndex.clear();auto* tracks=catalog["tracks"].getArray();if(!tracks){searchIndexValid=true;return;}
        searchIndex.reserve(static_cast<size_t>(tracks->size()));
        for(int i=0;i<tracks->size();++i){const auto& track=(*tracks)[i];
            searchIndex.push_back((track["title"].toString()+" "+track["artist"].toString()).toLowerCase());}
        searchIndexValid=true;}
    void buildTrackIndex(){trackIndexById.clear();auto* tracks=catalog["tracks"].getArray();if(!tracks){trackIndexValid=true;return;}
        trackIndexById.reserve(static_cast<size_t>(tracks->size()));
        for(int i=0;i<tracks->size();++i)trackIndexById[static_cast<int>((*tracks)[i]["id"])]=i;
        trackIndexValid=true;}
    size_t indexBytes()const{
        size_t bytes=searchIndex.capacity()*sizeof(juce::String);
        for(const auto& value:searchIndex)bytes+=value.getNumBytesAsUTF8();
        bytes+=trackIndexById.bucket_count()*sizeof(void*);
        bytes+=trackIndexById.size()*(sizeof(std::pair<const int,int>)+sizeof(void*));
        return bytes;
    }
    size_t searchIndexEntries()const{return searchIndex.size();}
    size_t trackIndexEntries()const{return trackIndexById.size();}
    // Worker-side preparation. The catalogue var is immutable after the reader
    // returns it, so the background catalogue job can build the same index the
    // UI would otherwise build on the first keystroke.
    static void buildIndex(const juce::var& data,std::vector<juce::String>& search,
                           std::unordered_map<int,int>& ids){
        search.clear();ids.clear();auto* tracks=data["tracks"].getArray();if(!tracks)return;
        search.reserve(static_cast<size_t>(tracks->size()));
        ids.reserve(static_cast<size_t>(tracks->size()));
        for(int i=0;i<tracks->size();++i){const auto& track=(*tracks)[i];
            search.push_back((track["title"].toString()+" "+track["artist"].toString()).toLowerCase());
            ids[static_cast<int>(track["id"])]=i;}
    }
    void setCatalog(juce::var data,bool preserve=false,std::vector<juce::String>* preparedSearch=nullptr,
                    std::unordered_map<int,int>* preparedIds=nullptr){juce::String selectedPlaylist,selectedTrack;const int oldList=playlists.getSelectedId()-2;const int oldRow=table.getSelectedRow();if(preserve){if(auto* lists=catalog["playlists"].getArray())if(oldList>=0&&oldList<lists->size())selectedPlaylist=(*lists)[oldList]["contentId"].toString();if(auto* tracks=catalog["tracks"].getArray())if(oldRow>=0&&oldRow<getNumRows())selectedTrack=(*tracks)[visible[static_cast<size_t>(oldRow)]]["contentId"].toString();}
        table.deselectAllRows();
        const bool sameCatalog=data.isObject()&&data.getDynamicObject()==catalog.getDynamicObject();
        catalogueSource=data.isObject()?selectedSource():juce::File{};
        catalog=std::move(data);
        catalogueNotice.clear();
        if(preparedSearch&&preparedIds){
            searchIndex=std::move(*preparedSearch);trackIndexById=std::move(*preparedIds);
            searchIndexValid=true;trackIndexValid=true;
        }else if(!sameCatalog){
            // A different catalogue must not keep the previous search strings
            // or id map alive, even when no filter is active to rebuild them.
            std::vector<juce::String>().swap(searchIndex);
            std::unordered_map<int,int>().swap(trackIndexById);
            searchIndexValid=false;trackIndexValid=false;
        }
        playlists.clear(juce::dontSendNotification);playlists.addItem("ALL TRACKS",1);
        if(auto* rows=catalog["playlists"].getArray())for(int i=0;i<rows->size();++i)if(!static_cast<bool>((*rows)[i]["isFolder"])){
            auto name=(*rows)[i]["name"].toString();int parent=(*rows)[i]["parentId"];
            for(int depth=0;parent&&depth<32;++depth){bool found=false;for(const auto& folder:*rows)if(static_cast<int>(folder["id"])==parent){name=folder["name"].toString()+" / "+name;parent=folder["parentId"];found=true;break;}if(!found)break;}
            playlists.addItem(name,i+2);}
        playlists.setSelectedId(1,juce::dontSendNotification);if(selectedPlaylist.isNotEmpty())if(auto* lists=catalog["playlists"].getArray())for(int i=0;i<lists->size();++i)if((*lists)[i]["contentId"].toString()==selectedPlaylist)playlists.setSelectedId(i+2,juce::dontSendNotification);filter();if(selectedTrack.isNotEmpty())if(auto* tracks=catalog["tracks"].getArray())for(int i=0;i<getNumRows();++i)if((*tracks)[visible[static_cast<size_t>(i)]]["contentId"].toString()==selectedTrack)table.selectRow(i);}
    void filter(){
        encoderRemainder=0;
        // A table row is a position in the filtered view, not a track identity.
        const int previousRow=table.getSelectedRow();
        const int selectedIndex=previousRow>=0&&previousRow<getNumRows()?visible[static_cast<size_t>(previousRow)]:-1;
        visible.clear();auto* tracks=catalog["tracks"].getArray();if(!tracks){table.updateContent();return;}
        const auto query=search.getText().trim().toLowerCase();std::vector<int> candidates;
        const int selected=playlists.getSelectedId()-2;
        if(!query.isEmpty()&&!searchIndexValid)buildSearchIndex();
        if(selected>=0&&!trackIndexValid)buildTrackIndex();
        if(selected>=0)if(auto* list=catalog["playlists"].getArray())if(selected<list->size()){
            const auto id=static_cast<int>((*list)[selected]["id"]);std::vector<std::pair<int,int>> ordered;
            if(auto* entries=catalog["entries"].getArray())for(const auto& e:*entries)if(static_cast<int>(e["playlistId"])==id)ordered.emplace_back(static_cast<int>(e["entryIndex"]),static_cast<int>(e["trackId"]));
            std::sort(ordered.begin(),ordered.end());
            for(const auto& [order,track]:ordered){juce::ignoreUnused(order);const auto found=trackIndexById.find(track);if(found!=trackIndexById.end())candidates.push_back(found->second);}}
        if(selected<0)for(int i=0;i<tracks->size();++i)candidates.push_back(i);
        int selectedRow=-1;
        for(int i:candidates){
            if(!query.isEmpty()&&!searchIndex[static_cast<size_t>(i)].contains(query))continue;
            if(i==selectedIndex&&selectedRow<0)selectedRow=getNumRows();
            visible.push_back(i);}
        if(selectedRow!=previousRow)table.deselectAllRows();
        table.updateContent();
        if(selectedRow>=0&&selectedRow!=previousRow)table.selectRow(selectedRow,true);
        table.repaint();
        if(catalogueNotice.isEmpty())status.setText(juce::String(static_cast<int>(visible.size()))+" tracks | read-only "+juce::String(catalog["sourceKind"].toString()=="collection"?"rekordbox collection":catalog["sourceKind"].toString()=="onelibrary"?"OneLibrary export":"rekordbox export"),juce::dontSendNotification);}
    int getNumRows()override{return static_cast<int>(visible.size());}
    void setKeyReference(int deck,HarmonicKey key){
        if(referenceDeck==deck&&referenceKey==key)return;
        referenceDeck=deck;
        referenceKey=key;
        table.getHeader().setColumnName(4,deck<0?"KEY":"KEY / "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+deck)));
        table.repaint();
    }
    HarmonicKey keyAt(int row) const {
        auto* tracks=catalog["tracks"].getArray();
        if(!tracks||row<0||static_cast<size_t>(row)>=visible.size())return {};
        return HarmonicKey::parse((*tracks)[visible[static_cast<size_t>(row)]]["key"].toString());
    }
    KeyMatch keyMatchAt(int row) const{return matchHarmonicKey(referenceKey,keyAt(row));}
    juce::String getCellTooltip(int row,int column)override{
        if(column!=4||!referenceKey||!keyAt(row))return {};
        const auto reference="Deck "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+referenceDeck))+" ("+referenceKey.label()+")";
        const auto match=keyMatchAt(row);
        if(match==KeyMatch::exact)return "Same key as "+reference;
        if(match==KeyMatch::compatible)return "Compatible with "+reference;
        return "No basic Camelot match with "+reference;
    }
    void paintRowBackground(juce::Graphics& g,int row,int,int height,bool selected)override{g.fillAll(selected?juce::Colour(0xff334337):juce::Colour(row%2?0xff17191c:0xff111316));g.setColour(juce::Colour(0xff292b2e));g.drawHorizontalLine(height-1,0,2000);}
    void paintCell(juce::Graphics& g,int row,int column,int width,int height,bool)override{auto* tracks=catalog["tracks"].getArray();if(!tracks||row<0||row>=getNumRows())return;
        const auto& t=(*tracks)[visible[static_cast<size_t>(row)]];const char* key=column==1?"title":column==2?"artist":column==3?"bpm":"key";
        if(column==4){
            const auto harmonic=keyAt(row);
            if(harmonic){
                const auto colour=harmonic.colour();
                const auto match=matchHarmonicKey(referenceKey,harmonic);
                const auto chip=juce::Rectangle<int>{3,2,juce::jmax(0,juce::jmin(width-6,44)),juce::jmax(0,height-4)};
                if(match==KeyMatch::exact){
                    g.setColour(colour);
                    g.fillRoundedRectangle(chip.toFloat(),3.f);
                }else if(match==KeyMatch::compatible){
                    g.setColour(colour.withAlpha(.85f));
                    g.drawRoundedRectangle(chip.toFloat().reduced(.5f),3.f,1.f);
                }
                g.setColour(match==KeyMatch::exact?juce::Colour(0xff131518):colour);
                g.drawText(harmonic.label(),chip,juce::Justification::centred,false);
                return;
            }
        }
        const auto text=column==3?juce::String(static_cast<double>(t[key]),2):t[key].toString();
        g.setColour(juce::Colour(0xffdedfe2));g.drawText(text,5,0,width-10,height,juce::Justification::centredLeft);}
    void cellDoubleClicked(int row,int,const juce::MouseEvent&)override{loadRow(row);}
    void returnKeyPressed(int row)override{loadRow(row);}
    void visibilityChanged()override{encoderRemainder=0;}
    void stepSelection(double delta){
        const auto count=getNumRows();
        if(count==0||!catalogueMatches(selectedSource())||!std::isfinite(delta))return;
        const double limit=count;
        const double accumulated=encoderRemainder+juce::jlimit(-limit,limit,delta);
        const auto whole=std::trunc(accumulated);
        encoderRemainder=accumulated-whole;
        if(whole==0)return;
        const auto selected=table.getSelectedRow();
        const auto start=selected>=0?selected:whole>0?-1:count;
        const auto row=static_cast<int>(juce::jlimit(0.0,limit-1.0,start+whole));
        table.selectRow(row);
    }
    juce::var getDragSourceDescription(const juce::SparseSet<int>& selected)override{
        auto* tracks=catalog["tracks"].getArray();
        // The source selector updates immediately, while its callback and
        // catalogue worker can still be pending.
        if(selected.size()!=1||!catalogueMatches(selectedSource())||!tracks)return {};
        const int row=selected[0];if(row<0||row>=getNumRows())return {};
        const auto& track=(*tracks)[visible[static_cast<size_t>(row)]];
        // Freeze identity at drag start; filtering/selection changes cannot
        // turn a drop into a different track. Never transfer decoded audio here.
        auto value=object({{"type","syzygy.usb-track"},{"root",catalogueSource.getFullPathName()},
            {"trackId",track["id"]},{"title",track["title"]},{"sourceKind",catalog["sourceKind"]},{"contentId",track["contentId"]}});
        return isUsbTrackDrag(value)?value:juce::var{};
    }
    bool mayDragToExternalWindows()const override{return false;}
    void loadSelected(){loadRow(table.getSelectedRow());}
private:
    void loadRow(int row){auto* tracks=catalog["tracks"].getArray();
        const int deck=target.getSelectedId()-1;
        if(tracks&&row>=0&&row<getNumRows()&&deck>=0&&deck<4&&catalogueMatches(selectedSource())&&loadRequested){
            const auto& track=(*tracks)[visible[static_cast<size_t>(row)]];
            loadRequested(catalogueSource,track["id"],deck,track["contentId"].toString());
        }}
public:
    static bool narrowToolbar(int width) noexcept { return width < 1000; }

    void resized() override {
        const bool compact=getHeight()<140;
        const int rowHeight=compact?26:30;
        auto r=getLocalBounds().reduced(5,compact?2:5);
        auto top=r.removeFromTop(rowHeight);
        const bool narrow=narrowToolbar(getWidth());
        if(narrow&&getHeight()>=120){
            choose.setBounds(top.removeFromRight(80).reduced(2));
            refresh.setBounds(top.removeFromRight(80).reduced(2));
            drives.setBounds(top.removeFromLeft(top.getWidth()/2).reduced(2));
            playlists.setBounds(top.reduced(2));
            auto actions=r.removeFromTop(rowHeight);
            load.setBounds(actions.removeFromRight(130).reduced(2));
            target.setBounds(actions.removeFromRight(100).reduced(2));
            file.setBounds(actions.removeFromRight(78).reduced(2));
            search.setBounds(actions.reduced(2));
        }else{
            const bool shortRow=getWidth()<1150;
            drives.setBounds(top.removeFromLeft(shortRow?110:188).reduced(2));
            refresh.setBounds(top.removeFromLeft(narrow?54:80).reduced(2));
            choose.setBounds(top.removeFromLeft(narrow?54:80).reduced(2));
            playlists.setBounds(top.removeFromLeft(shortRow?95:162).reduced(2));
            target.setBounds(top.removeFromRight(narrow?86:100).reduced(2));
            load.setBounds(top.removeFromRight(narrow?112:130).reduced(2));
            file.setBounds(top.removeFromRight(78).reduced(2));
            search.setBounds(top.reduced(2));
        }
        status.setBounds(r.removeFromBottom(compact?14:20));
        table.setHeaderHeight(compact?20:28);
        table.setBounds(r);
        const auto width=r.getWidth();
        table.getHeader().setColumnWidth(1,static_cast<int>((width-180)*.55));
        table.getHeader().setColumnWidth(2,static_cast<int>((width-180)*.45));
        table.getHeader().setColumnWidth(3,90);
        table.getHeader().setColumnWidth(4,75);
    }
};
}
