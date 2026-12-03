#pragma once
#include "RoomPanel.h"

namespace syzygy {
struct RoomCodeCopyTest {
    static juce::var run(){
        RoomPanel panel;
        juce::String phase="offline", code="ABCDEFGHJK", written;
        int writes=0;
        bool clipboardAvailable=true;
        panel.state=[&]{return object({{"phase",phase},{"room",code}});};
        panel.writeClipboard=[&](const juce::String& text){
            ++writes;
            written=text;
            return clipboardAvailable;
        };

        panel.refresh();
        panel.copy.onClick();
        const bool offline=!panel.copy.isEnabled()&&panel.displayedCode.getText().isEmpty()&&writes==0;
        phase="joined";
        panel.refresh();
        const bool selectable=panel.displayedCode.isReadOnly()&&panel.displayedCode.getText()==code;
        panel.copy.onClick();
        const bool copied=written==code&&writes==1&&panel.copy.getButtonText()=="Copied";

        clipboardAvailable=false;
        panel.copy.onClick();
        panel.refresh();
        const bool busy=writes==2&&panel.displayedCode.getHighlightedText()==code
            &&panel.note.getText()=="Clipboard busy. Copy the selected room code.";

        // Click before the next UI refresh after room state changes.
        phase="reconnecting";
        code="BCDEFGHJKL";
        clipboardAvailable=true;
        panel.copy.onClick();
        const bool newCode=written==code&&writes==3&&panel.displayedCode.getText()==code;
        phase="failed";
        panel.refresh();
        panel.copy.onClick();
        const bool failed=!panel.copy.isEnabled()&&panel.displayedCode.getText().isEmpty()
            &&panel.copy.getButtonText()=="Copy code"&&writes==3;
        return object({{"status",offline&&selectable&&copied&&busy&&newCode&&failed?"PASS":"FAIL"},
            {"offlineNoCopy",offline},{"readOnlyCode",selectable},{"copiedFeedback",copied},
            {"busyClipboardSelection",busy},{"freshCodeOnClick",newCode},{"clearedOnFailure",failed}});
    }
};
}
