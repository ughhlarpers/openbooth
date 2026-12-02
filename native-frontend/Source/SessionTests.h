#pragma once
#include "ControlJournal.h"
namespace syzygy {
juce::var followJournalTests();
juce::var cursorPresenceTests();
juce::var localSyncTests();
juce::var syncCarryTests();
juce::var launchQuantizationTests();
juce::var gridJumpTests();
juce::var gridJumpFixture(const juce::var&);
juce::var syncFixture(const juce::var& fixture);
juce::var clockFixture(const juce::var& fixture);
juce::var servoFixture(const juce::var& fixture);
juce::var journalTests();
juce::var deckTimelineTests();
juce::var queueRetirementTests();
juce::var cueJournalTests();
juce::var jogJournalTests();
juce::var gridJournalTests();
juce::var sharedAnalysisTests();
juce::var nativeTimingTests();
juce::var stampFixture(const juce::var& fixture);
}
