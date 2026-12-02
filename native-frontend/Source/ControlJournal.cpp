#include "ControlJournal.h"
namespace syzygy {
ControlJournal::Result ControlJournal::ingest(const juce::var& event,bool repairSameStamp){if(!validControl(event))return Result::invalid;const auto path=event["path"].toString();const auto stamp=eventStamp(event);auto& authors=facts[path];const auto old=authors.find(stamp.peer);
        if(old!=authors.end()&&!newer(eventStamp(old->second),stamp)&&!(repairSameStamp&&stamp.seq==eventStamp(old->second).seq&&stamp.at==eventStamp(old->second).at&&(old->second["value"]!=event["value"]||old->second["ramp"]!=event["ramp"])))return Result::duplicate;
        if(old==authors.end()&&authors.size()>=sharedControlAuthorLimit)return Result::invalid;authors[stamp.peer]=event.clone();juce::var winning;std::optional<EventStamp> greatest;
        for(const auto& [peer,candidate]:authors){const auto s=eventStamp(candidate);if(!greatest||s.at>greatest->at||(s.at==greatest->at&&s.peer>greatest->peer)){greatest=s;winning=candidate;}}
        const auto previous=winners.find(path);const bool changed=previous==winners.end()||eventStamp(previous->second).peer!=greatest->peer||eventStamp(previous->second).seq!=greatest->seq||previous->second["value"]!=winning["value"]||previous->second["ramp"]!=winning["ramp"];
        winners[path]=winning;return changed?Result::changed:Result::retained;
    }
}
