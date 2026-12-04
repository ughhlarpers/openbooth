#pragma once
#include "BoothAppearance.h"
#include "EngineFileHost.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace syzygy {
inline juce::File recordingFolderPreferenceFile() {
    const auto home=juce::SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");
    const auto profile=home.isEmpty()?juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory):juce::File(home);
    return profile.getChildFile("SyzygyNativePreview/recording-folder-v1.json");
}

inline juce::File readRecordingFolder() {
    const auto file=recordingFolderPreferenceFile();
    try{
        if(!file.existsAsFile()||file.getSize()>65536)return {};
        const auto value=readJson(file);
        if(!value["folder"].isString())return {};
        const auto path=value["folder"].toString();
        if(juce::File::isAbsolutePath(path)&&!path.containsAnyOf("\r\n"))return juce::File(path);
    }catch(const std::exception&){}
    return {};
}

inline void saveRecordingFolder(const juce::File& folder) {
    const auto file=recordingFolderPreferenceFile();
    if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create the recording preferences folder");
    juce::TemporaryFile staged(file);
    const auto path=folder==juce::File{}?juce::String{}:folder.getFullPathName();
    writeJson(staged.getFile(),object({{"folder",path}}));
    if(staged.getFile().getSize()>65536||!staged.overwriteTargetFileWithTemporary())
        throw std::runtime_error("Cannot save the recording folder");
}

class RecordingPanel final : public juce::Component {
public:
    juce::Label status, detail, folderLabel{"","Recording folder"};
    juce::TextEditor location, folderLocation;
    juce::TextButton reveal{"Show file"}, recover{"Recover WAV..."};
    juce::TextButton chooseFolder{"Change folder"}, resetFolder{"Use default"};
    juce::File take;
    bool hasFile = false;

    RecordingPanel() {
        for (auto* child : std::initializer_list<juce::Component*>{&status, &detail, &location, &reveal, &recover,
                                                                  &folderLabel, &folderLocation, &chooseFolder, &resetFolder})
            addAndMakeVisible(child);
        status.setFont(juce::FontOptions(22.0f, juce::Font::bold));
        detail.setJustificationType(juce::Justification::topLeft);
        location.setReadOnly(true);
        location.setSelectAllWhenFocused(true);
        location.setTitle("Programme WAV location");
        folderLocation.setReadOnly(true);
        folderLocation.setSelectAllWhenFocused(true);
        folderLocation.setTitle("Recording folder for new takes");
        reveal.onClick = [this] { if (hasFile && take.existsAsFile()) take.revealToUser(); };
        recover.setTooltip("Save a separate copy of an interrupted OpenBooth recording");
        setSize(552, 270);
    }

    void updateFolder(const juce::File& folder,bool custom,bool busy) {
        if(folderLocation.getText()!=folder.getFullPathName())folderLocation.setText(folder.getFullPathName(),false);
        chooseFolder.setEnabled(!busy);
        resetFolder.setEnabled(!busy&&custom);
        recover.setEnabled(!busy);
    }

    void update(const juce::String& title, const juce::String& message, const juce::File& file,
                bool fileAvailable, bool warning) {
        take = file;
        hasFile = fileAvailable;
        status.setText(title, juce::dontSendNotification);
        status.setColour(juce::Label::textColourId, themeColour(*this,warning?ThemeRole::warning:ThemeRole::text));
        detail.setText(message, juce::dontSendNotification);
        const auto path = file == juce::File{} ? juce::String{} : file.getFullPathName();
        if (location.getText() != path) location.setText(path, false);
        location.setVisible(path.isNotEmpty());
        reveal.setEnabled(hasFile);
    }

    void paint(juce::Graphics& graphics) override { graphics.fillAll(themeColour(*this,ThemeRole::panel)); }
    void resized() override {
        auto area = getLocalBounds().reduced(20, 14);
        status.setBounds(area.removeFromTop(36));
        detail.setBounds(area.removeFromTop(50));
        location.setBounds(area.removeFromTop(34));
        area.removeFromTop(10);
        auto actions=area.removeFromTop(34);
        reveal.setBounds(actions.removeFromLeft(130));
        actions.removeFromLeft(8);
        recover.setBounds(actions.removeFromLeft(150));
        folderLabel.setBounds(area.removeFromTop(24));
        auto folderRow=area.removeFromTop(34);
        folderLocation.setBounds(folderRow.removeFromLeft(folderRow.getWidth()-206));
        folderRow.removeFromLeft(6);
        chooseFolder.setBounds(folderRow.removeFromLeft(106));
        folderRow.removeFromLeft(4);
        resetFolder.setBounds(folderRow);
    }
};

class RecordingWindow final : public juce::DocumentWindow {
public:
    RecordingPanel* panel = nullptr;
    RecordingWindow() : DocumentWindow("OpenBooth / Recording", juce::Colour(0xff17191b), closeButton) {
        setUsingNativeTitleBar(true);
        panel = new RecordingPanel;
        setContentOwned(panel, true);
        centreWithSize(panel->getWidth(), panel->getHeight());
        setResizable(false, false);
    }
    void closeButtonPressed() override { setVisible(false); }
};
}
