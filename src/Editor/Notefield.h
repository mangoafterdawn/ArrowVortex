#pragma once

#include <Editor/Common.h>


namespace Vortex {

struct BatchSprite;
struct QuadBatchT;
struct QuadBatchTC;

void DrawHoldBody(QuadBatchT* batch, BatchSprite& body, int x, int y1, int y2);
void DrawHoldBody(QuadBatchTC* batch, BatchSprite& body, int x, int y1, int y2,
                  uint8_t alpha = 255);

struct Notefield {
    static void create(XmrNode& settings);
    static void destroy();

    virtual void saveSettings(XmrNode& settings) = 0;

    /// Called by the editor when changes were made to the simfile.
    virtual void onChanges(int changes) = 0;

    virtual void setBgAlpha(int percent) = 0;
    virtual int getBgAlpha() = 0;

    virtual void draw() = 0;

    virtual void drawGhostNote(const Note& n) = 0;

    virtual void toggleShowWaveform() = 0;
    virtual void toggleShowBeatLines() = 0;
    virtual void toggleShowBeatLinesSnap() = 0;
    virtual void toggleShowBeatLinesColor() = 0;
    virtual void toggleShowBeatLinesHover() = 0;
    virtual void toggleShowNotes() = 0;
    virtual void toggleShowCandleLabels() = 0;
    virtual void toggleShowCandleNotes() = 0;
    virtual void toggleShowFacing() = 0;
    virtual void toggleShowSongPreview() = 0;
    virtual void setVisualSyncBeatline(bool value) = 0;

    virtual bool hasShowWaveform() = 0;
    virtual bool hasShowBeatLines() = 0;
    virtual bool hasShowBeatLinesSnap() = 0;
    virtual bool hasShowBeatLinesColor() = 0;
    virtual bool hasShowBeatLinesHover() = 0;
    virtual bool hasVisualSyncBeatline() = 0;
    virtual bool hasShowNotes() = 0;
    virtual bool hasShowCandleLabels() = 0;
    virtual bool hasShowCandleNotes() = 0;
    virtual bool hasShowFacing() = 0;
    virtual bool hasShowSongPreview() = 0;

    virtual bool needVisualSyncBeatlines() = 0;

    virtual int getCandleLabelRowAt(int x, int y) = 0;

    virtual bool clickSectionButton(int x, int y) = 0;
    virtual bool getSectionCropEdgeAt(int x, int y, int* outSectionId,
                                      bool* outStart) = 0;
    virtual bool getSectionShiftButtonAt(int x, int y, int* outSectionId) = 0;
    virtual void setActiveShiftDrag(int sectionId) = 0;

    /// Section whose title bar is under the point, or -1.
    virtual int getSectionTitleAt(int x, int y) = 0;
    /// Button on the selected region under the point: 0 none,
    /// 1 mirror horizontally, 2 mirror vertically, 3 shift.
    virtual int getRegionButtonAt(int x, int y) = 0;
    /// Section whose area is under the point, 0 if the point is on the
    /// notefield outside every section, or -1 if it is off the notefield.
    virtual int getSectionAreaAt(int x, int y) = 0;
};

extern Notefield* gNotefield;

};  // namespace Vortex