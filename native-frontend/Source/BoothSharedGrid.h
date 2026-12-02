#pragma once
// Session grid overrides never modify the immutable track analysis or a library.
void Booth::publishSharedGrid(size_t i,bool final){
    if(!sharedTrackMode()||applyingShared||!decks[i].track)return;const auto load=shared->timelines.load(static_cast<int>(i));const auto& g=decks[i].grid.value;
    const auto patch=syzygy::object({{"bpm",g.bpm},{"origin",g.origin},{"variable",g.variable}});
    if(!shared->clock.synced()||localPreparing[i]||installedAsset[i]!=assetKey(load)||!syzygy::validGridPatch(patch)||(g.variable&&(!decks[i].grid.original.variable||decks[i].grid.original.beats.size()<2))){applySharedGrid(i,true);status.setText("Wait for shared track/grid and clock readiness before editing",dontSendNotification);return;}
    pendingSharedGrids[i]=PendingSharedGrid{patch,loadStamp(load),shared->now()};const auto local=syzygy::SharedSession::localNow();
    if(final||!audioReady||local-lastSharedGridSend[i]>=33)flushSharedGrid(i);else if(getTimerInterval()!=16)startTimerHz(60);
}
void Booth::flushSharedGrid(size_t i){
    if(!pendingSharedGrids[i])return;auto p=*pendingSharedGrids[i];pendingSharedGrids[i].reset();if(!sharedTrackMode()||p.load!=loadStamp(shared->timelines.load(static_cast<int>(i))))return;
    const auto current=shared->grids.winner(shared->timelines.load(static_cast<int>(i)),decks[i].grid.original.variable&&decks[i].grid.original.beats.size()>1);const auto base=decks[i].grid.original;
    const auto existing=current.isObject()?current["grid"]:syzygy::object({{"bpm",base.bpm},{"origin",base.origin},{"variable",base.variable}});
    if(existing["bpm"]==p.patch["bpm"]&&existing["origin"]==p.patch["origin"]&&existing["variable"]==p.patch["variable"])return;
    lastSharedGridSend[i]=syzygy::SharedSession::localNow();const auto own=shared->nextAuthorSequence();if(shared->editGrid(static_cast<int>(i),p.patch,p.at)){++sharedGridSent[i];const auto resolved=shared->grids.winner(shared->timelines.load(static_cast<int>(i)),decks[i].grid.original.variable&&decks[i].grid.original.beats.size()>1);if(resolved["peer"].toString()!=shared->peerId()||static_cast<int64>(resolved["seq"])!=own)applySharedGrid(i,true);}else{applySharedGrid(i,true);status.setText("Shared grid edit could not be retained",dontSendNotification);}
}
void Booth::tickSharedGrid(){for(size_t i=0;i<4;++i)if(pendingSharedGrids[i]&&syzygy::SharedSession::localNow()-lastSharedGridSend[i]>=33)flushSharedGrid(i);}
void Booth::applySharedGrid(size_t i,bool force){
    if(!sharedTrackMode()||!decks[i].track||localPreparing[i]||installedAsset[i]!=assetKey(shared->timelines.load(static_cast<int>(i))))return;auto& d=decks[i];const auto load=shared->timelines.load(static_cast<int>(i));const auto fact=shared->grids.winner(load,d.grid.original.variable&&d.grid.original.beats.size()>1);const auto stamp=loadStamp(load)+":"+(fact.isObject()?loadStamp(fact):String("base"));if(!force&&gridProjection[i]==stamp)return;gridProjection[i]=stamp;
    auto g=d.grid.original;if(fact.isObject()){g.bpm=fact["grid"]["bpm"];g.origin=fact["grid"]["origin"];g.variable=fact["grid"]["variable"];if(g.variable){const double delta=g.origin-d.grid.original.origin;for(auto& beat:g.beats)beat+=delta;}else g.beats.clear();}
    ScopedValueSetter<bool> applying(applyingShared,true);ScopedValueSetter<bool> setting(d.settingGrid,true);const bool same=g.bpm==d.grid.value.bpm&&g.origin==d.grid.value.origin&&g.variable==d.grid.value.variable;d.grid.value=std::move(g);d.grid.notify(!same);if(static_cast<int>(i)==fx.source.getSelectedId()-1){applyFx();sendFxGrid();}
}
