#pragma once
#include <juce_gui_extra/juce_gui_extra.h>

namespace syzygy {
class RecordingPanel final : public juce::Component {
public:
    juce::Label status, detail;
    juce::TextEditor location;
    juce::TextButton reveal{"Show file"};
    juce::File take;
    bool hasFile = false;

    RecordingPanel() {
        for (auto* child : std::initializer_list<juce::Component*>{&status, &detail, &location, &reveal})
            addAndMakeVisible(child);
        status.setFont(juce::FontOptions(22.0f, juce::Font::bold));
        detail.setJustificationType(juce::Justification::topLeft);
        location.setReadOnly(true);
        location.setSelectAllWhenFocused(true);
        location.setTitle("Programme WAV location");
        reveal.onClick = [this] { if (hasFile && take.existsAsFile()) take.revealToUser(); };
        setSize(552, 208);
    }

    void update(const juce::String& title, const juce::String& message, const juce::File& file,
                bool fileAvailable, bool warning) {
        take = file;
        hasFile = fileAvailable;
        status.setText(title, juce::dontSendNotification);
        status.setColour(juce::Label::textColourId, warning ? juce::Colour(0xffffc675) : juce::Colours::white);
        detail.setText(message, juce::dontSendNotification);
        const auto path = file == juce::File{} ? juce::String{} : file.getFullPathName();
        if (location.getText() != path) location.setText(path, false);
        location.setVisible(path.isNotEmpty());
        reveal.setEnabled(hasFile);
    }

    void paint(juce::Graphics& graphics) override { graphics.fillAll(juce::Colour(0xff17191b)); }
    void resized() override {
        auto area = getLocalBounds().reduced(20, 14);
        status.setBounds(area.removeFromTop(36));
        detail.setBounds(area.removeFromTop(50));
        location.setBounds(area.removeFromTop(34));
        area.removeFromTop(10);
        reveal.setBounds(area.removeFromTop(34).removeFromLeft(130));
    }
};

class RecordingWindow final : public juce::DocumentWindow {
public:
    RecordingPanel* panel = nullptr;
    RecordingWindow() : DocumentWindow("Syzygy / Recording", juce::Colour(0xff17191b), closeButton) {
        setUsingNativeTitleBar(true);
        panel = new RecordingPanel;
        setContentOwned(panel, true);
        centreWithSize(panel->getWidth(), panel->getHeight());
        setResizable(false, false);
    }
    void closeButtonPressed() override { setVisible(false); }
};
}
