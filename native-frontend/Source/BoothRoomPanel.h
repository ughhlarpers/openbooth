#pragma once
File nativeRoomPreferences(){const auto home=SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");return (home.isEmpty()?File::getSpecialLocation(File::userApplicationDataDirectory):File(home)).getChildFile("SyzygyNativePreview/room.json");}
var Booth::roomPanelStatus()const{
    if(roomEntryPreparation)return syzygy::object({{"phase","preparing"}});
    return shared?shared->connectionStatus():syzygy::object({{"phase","offline"}});
}
void Booth::refreshRoom(){
    const auto r=roomPanelStatus();const auto phase=r["phase"].toString();
    const bool mismatch=phase=="joined"&&static_cast<int>(r["incompatiblePeers"])>0;
    roomState.setText(mismatch?"Room | Version mismatch":phase=="joined"?"Room "+r["room"].toString()+(r["legacyJogMode"]==var(true)?" | VINYL local":""):phase=="offline"?"Offline Solo":phase=="failed"?"Room unavailable":phase=="preparing"?"Preparing room tracks...":"Room: "+phase,dontSendNotification);
    roomState.setTooltip(mismatch?"Open Room for details":r["legacyJogMode"]==var(true)?"Match VINYL manually on the older DJ build":String{});
    if(roomWindow)roomWindow->panel->refresh();
}
void Booth::showRoom(){
    if(!roomWindow){roomWindow=std::make_unique<syzygy::RoomWindow>();roomWindow->setLookAndFeel(&skin);auto* panel=roomWindow->panel;var saved;const auto file=nativeRoomPreferences();try{if(file.existsAsFile()&&file.getSize()<8192)saved=syzygy::readJson(file);}catch(...){}
        roomPeer=saved["peer"].toString();if(!syzygy::validPeer(roomPeer))roomPeer=Uuid().toString().removeCharacters("-").substring(0,8);
        panel->djName.setText(saved["name"].toString().isNotEmpty()?saved["name"].toString().substring(0,32):String("DJ"),false);
        const auto endpoint=SystemStats::getEnvironmentVariable("SYZYGY_ROOM_SERVICE_URL","");panel->service.setText(endpoint.isNotEmpty()?endpoint:saved["service"].toString().isNotEmpty()?saved["service"].toString():String("https://rooms.alexspi.nz"),false);
        panel->state=[this]{return roomPanelStatus();};
        panel->enter=[this,panel](const var& config){auto c=config.clone();c.getDynamicObject()->setProperty("peer",roomPeer);const bool ok=enterRoom(c);if(!ok){panel->showMessage(status.getText());return false;}try{const auto file=nativeRoomPreferences();if(!file.getParentDirectory().createDirectory())throw std::runtime_error("Cannot create preferences directory");syzygy::writeJson(file,syzygy::object({{"name",c["name"]},{"service",c["service"]},{"peer",roomPeer}}));}catch(const std::exception& e){panel->showMessage("Room preferences could not be saved: "+String(e.what()));}return true;};
        panel->exit=[this,panel]{const bool ok=leaveShared();if(!ok)panel->showMessage(status.getText());return ok;};
    }themeWindow(*roomWindow,skin);roomWindow->setVisible(true);roomWindow->toFront(true);roomWindow->panel->begin();refreshRoom();
}
