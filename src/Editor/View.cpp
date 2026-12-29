#include <Managers/NoteMan.h>
#include <algorithm>
#include <cmath>

#include <Core/Draw.h>
#include <Core/Gui.h>
#include <Core/Utils.h>
#include <Core/Xmr.h>

#include <Dialogs/Dialog.h>

#include <System/System.h>

#include <Editor/Action.h>
#include <Editor/Editor.h>
#include <Editor/Menubar.h>
#include <Editor/Music.h>
#include <Editor/View.h>

#include <Managers/ChartMan.h>
#include <Managers/MetadataMan.h>
#include <Managers/NoteskinMan.h>
#include <Managers/SectionMan.h>
#include <Managers/SimfileMan.h>
#include <Managers/StyleMan.h>
#include <Managers/TempoMan.h>

#include <Editor/Common.h>
#include <Editor/Editing.h>
#include <Editor/Minimap.h>
#include <Editor/Notefield.h>
#include <Editor/NotefieldPreview.h>
#include <Editor/Selection.h>
#include <Editor/Waveform.h>

namespace Vortex {

namespace {};  // anonymous namespace

// ================================================================================================
// ViewImpl :: member data.

struct ViewImpl : public View, public InputHandler {
    recti rect_;
    double myChartTopY = 0.0;
    double myPixPerSec = 32;
    double myPixPerRow = 16 * BEATS_PER_ROW;
    int myCursorRow = 0;
    double myCursorTime = 0.0, myCursorBeat = 0.0;
    int myHoveredRow = 0;
    double myHoveredTime = 0.0, myHoveredBeat = 0.0;
    int myReceptorY = 192, myReceptorX = 0, myPreviewOffset = 640;
    double myZoomLevel = 8, myScaleLevel = 4;
    bool myIsDraggingReceptors = false, myIsDraggingReceptorsPreview = false;
    bool myUseTimeBasedView = true;
    bool myUseReverseScroll = false;
    bool myUseChartPreview = false;
    int myCustomSnap = 20;
    int myCustomSnapSteps[193];
    SnapType mySnapType = ST_4TH;

    // Section crop-handle dragging.
    bool myIsDraggingCrop = false;
    int myCropDragSectionId = -1;  // -1 == the placement preview copy
    bool myCropDragStart = false;
    bool myCropDragIsBase = false;
    SectionMods myCropDragOrigMods;
    int myCropDragOrigLengthRows = 0;

    // Section shift-icon dragging.
    bool myIsDraggingShift = false;
    int myShiftDragSectionId = -1;

    const Chart* myRegionShiftChart = nullptr;  // Set while shifting.
    NoteList myRegionShiftNotes;
    SelectionRegion myRegionShiftRegion = {0, 0};
    int myRegionShiftStartY = 0;
    int myRegionShiftRows = 0;

    int myMoveDragId = 0;
    int myMoveDragPressRow = 0;
    int myMoveDragPressY = 0;
    int myMoveDragOrigStart = 0;
    int myMoveDragOrigCrop = 0;
    bool myMoveDragMoved = false;
    int myShiftDragStartY = 0;
    int myShiftDragLastSteps = 0;
    bool myShiftDragMoved = false;
    SectionMods myShiftDragOrigMods;

    // ============================================================================================
    // ViewImpl :: constructor / destructor.

    ~ViewImpl() = default;

    ViewImpl() {
        vec2i windowSize = gSystem->getWindowSize();
        rect_ = {0, 0, windowSize.x, windowSize.y};
    }

    // ============================================================================================
    // ViewImpl :: load / save settings.

    void loadSettings(XmrNode& settings) {
        XmrNode* view = settings.child("view");
        if (view) {
            view->get("useTimeBasedView", &myUseTimeBasedView);
            view->get("useReverseScroll", &myUseReverseScroll);
            view->get("useChartPreview", &myUseChartPreview);
            view->get("customSnap", &myCustomSnap);
            view->get("zoomLevel", &myZoomLevel);
            view->get("scaleLevel", &myScaleLevel);
            view->get("receptorX", &myReceptorX);
            view->get("receptorY", &myReceptorY);
            view->get("previewOffset", &myPreviewOffset);

            int snapType_ = mySnapType;
            view->get("snapType", &snapType_);
            mySnapType = static_cast<SnapType>(
                std::clamp(snapType_, 0, NUM_SNAP_TYPES - 1));
            myCustomSnap = std::clamp(myCustomSnap, 5, 191);
            myZoomLevel = std::clamp(myZoomLevel, -2.0, 16.0);
            myScaleLevel = std::clamp(myScaleLevel, 1.0, 10.0);
        }
        updateScrollValues();
        updateCustomSnapSteps();
    }

    void saveSettings(XmrNode& settings) override {
        XmrNode* view = settings.child("view");
        if (!view) view = settings.addChild("view");
        view->addAttrib("useTimeBasedView", myUseTimeBasedView);
        view->addAttrib("useReverseScroll", myUseReverseScroll);
        view->addAttrib("useChartPreview", myUseChartPreview);
        view->addAttrib("customSnap", static_cast<long>(myCustomSnap));
        view->addAttrib("zoomLevel", static_cast<long>(myZoomLevel));
        view->addAttrib("scaleLevel", static_cast<long>(myScaleLevel));
        view->addAttrib("receptorX", static_cast<long>(myReceptorX));
        view->addAttrib("receptorY", static_cast<long>(myReceptorY));
        view->addAttrib("previewOffset", static_cast<long>(myPreviewOffset));
        view->addAttrib("snapType", static_cast<long>(mySnapType));
    }

    // ============================================================================================
    // ViewImpl :: event handling.

    void onMouseScroll(MouseScroll& evt) override {
        if (evt.handled) return;
        if (gTempo->getTweakMode() &&
            (evt.keyflags & (Keyflag::CTRL | Keyflag::ALT))) {
            return;
        }
        if (mySnapType > 0) {
            setCursorRow(snapRow(myCursorRow, evt.up ? SNAP_UP : SNAP_DOWN));
        } else {
            double delta = evt.up ? -128.0 : 128.0;
            if (myUseTimeBasedView) {
                setCursorTime(myCursorTime + delta / myPixPerSec);
            } else {
                setCursorRow(myCursorRow +
                             static_cast<int>(delta / myPixPerRow));
            }
        }
        evt.handled = true;
    }

    void onMousePress(MousePress& evt) override {
        if (evt.handled) return;

        if (myMoveDragId > 0 && evt.button == Mouse::RMB) {
            finishMoveDrag(false);
            evt.handled = true;
            return;
        }

        if (myIsDraggingShift && evt.button == Mouse::RMB) {
            cancelShiftDrag();
            evt.handled = true;
            return;
        }

        if (myIsDraggingCrop && evt.button == Mouse::RMB) {
            cancelCropDrag();
            evt.handled = true;
            return;
        }

        if (evt.button == Mouse::LMB && gNotefield &&
            gNotefield->clickSectionButton(evt.x, evt.y)) {
            evt.handled = true;
            return;
        }

        if (evt.button == Mouse::LMB && tryStartShiftDrag(evt.x, evt.y)) {
            evt.handled = true;
            return;
        }
        
        // Buttons on the selected region.
        if (evt.button == Mouse::LMB && gNotefield) {
            int button = gNotefield->getRegionButtonAt(evt.x, evt.y);
            if (button != 0) {
                if (button == 3) {
                    startRegionShift(evt.y);
                } else {
                    gEditing->mirrorNotes(button == 1 ? Editing::MIRROR_H
                                                      : Editing::MIRROR_V);
                }
                evt.handled = true;
                return;
            }
        }
        if (evt.button == Mouse::RMB && myRegionShiftChart) {
            finishRegionShift(false);
            evt.handled = true;
            return;
        }

        if (evt.button == Mouse::LMB && tryStartCropDrag(evt.x, evt.y)) {
            evt.handled = true;
            return;
        }

        if (evt.button == Mouse::LMB && tryStartMoveDrag(evt.x, evt.y)) {
            evt.handled = true;
            return;
        }

        if (evt.button == Mouse::LMB && gNotefield) {
            int candleRow = gNotefield->getCandleLabelRowAt(evt.x, evt.y);
            if (candleRow != -1) {
                setCursorRow(candleRow);
                evt.handled = true;
                return;
            }
        }

        // Clicking in a section selects it, clicking anywhere else in the
        // view clears the selection. The event isn't consumed, so box
        // selection still works.
        if (evt.button == Mouse::LMB && gNotefield && gSectionMan &&
            !isMouseOverReceptors(evt.x, evt.y)) {
            int id = gNotefield->getSectionAreaAt(evt.x, evt.y);
            if (id > 0) {
                gSectionMan->select(id);
            } else {
                gSectionMan->setSelection({}, -1);
            }
        }

        // Dragging the preview receptors.
        if (evt.button == Mouse::LMB &&
            isMouseOverReceptorsPreview(evt.x, evt.y) && !evt.handled) {
            myIsDraggingReceptorsPreview = true;
            evt.handled = true;
        }
        // Dragging the receptors.
        else if (evt.button == Mouse::LMB &&
                 isMouseOverReceptors(evt.x, evt.y) && !evt.handled) {
            myIsDraggingReceptors = true;
            evt.handled = true;
        }

        if (!evt.handled && evt.button == Mouse::MMB) {
            Vortex::vec2i mouse_pos = gSystem->getMousePos();
            Vortex::ChartOffset ofs = gView->yToOffset(mouse_pos.y);
            setCursorRow(snapRow(offsetToRow(ofs), SnapDir::SNAP_CLOSEST));
            evt.handled = true;
        }
    }

    void onMouseRelease(MouseRelease& evt) override {
        
        if (myRegionShiftChart && evt.button == Mouse::LMB) {
            finishRegionShift(true);
            evt.handled = true;
            return;
        }

        // Finish moving a section
        if (myMoveDragId > 0 && evt.button == Mouse::LMB) {
            finishMoveDrag(true);
            evt.handled = true;
            return;
        }

        // Finish a section shift drag
        if (myIsDraggingShift && evt.button == Mouse::LMB) {
            finishShiftDrag(true);
            evt.handled = true;
            return;
        }

        // Finish a section crop drag
        if (myIsDraggingCrop && evt.button == Mouse::LMB) {
            finishCropDrag(true);
            evt.handled = true;
            return;
        }

        // Finish receptor dragging.
        if (evt.button == Mouse::LMB && myIsDraggingReceptors) {
            myIsDraggingReceptors = false;
        }
        // Finish preview receptor dragging.
        else if (evt.button == Mouse::LMB && myIsDraggingReceptorsPreview) {
            myIsDraggingReceptorsPreview = false;
        }
    }

    void onKeyPress(KeyPress& evt) override {
        if (evt.handled) return;
        Key::Code kc = evt.key;

        // Starting/pausing the song.
        if (kc == Key::SPACE) {
            if (gMusic->isPaused()) {
                gMusic->play();
            } else {
                gMusic->pause();
            }
            evt.handled = true;
            return;
        }
    }

    void onKeyRelease(KeyRelease& evt) override {
        if (evt.handled) return;
    }

    // ============================================================================================
    // ViewImpl :: section crop-handle dragging.

    int cropStepRows() {
        int q = std::max(1, getSnapQuant());
        return std::max(1, ROWS_PER_MEASURE / q);
    }

    bool tryStartCropDrag(int x, int y) {
        int sid = 0;
        bool isStartEdge = false;
        if (!gNotefield ||
            !gNotefield->getSectionCropEdgeAt(x, y, &sid, &isStartEdge)) {
            return false;
        }

        if (sid == -1) {
            const Section* p = gSectionMan->getPreviewCopy();
            if (!p) return false;
            myIsDraggingCrop = true;
            myCropDragSectionId = -1;
            myCropDragStart = isStartEdge;
            myCropDragIsBase = false;
            myCropDragOrigMods = p->mods;
            myCropDragOrigLengthRows = p->lengthRows;
            return true;
        }

        const Section* s = gSectionMan->findSection(sid);
        if (!s) return false;
        myIsDraggingCrop = true;
        myCropDragSectionId = sid;
        myCropDragStart = isStartEdge;
        myCropDragIsBase = s->isBase;
        myCropDragOrigMods = s->mods;
        myCropDragOrigLengthRows = s->lengthRows;
        gSectionMan->beginSectionModify(sid);
        return true;
    }

    void updateCropDrag(int snappedRow) {
        if (!gSectionMan || !myIsDraggingCrop) return;

        const Section* s = (myCropDragSectionId == -1)
                               ? gSectionMan->getPreviewCopy()
                               : gSectionMan->findSection(myCropDragSectionId);
        if (!s) {
            cancelCropDrag();
            return;
        }

        if (myCropDragIsBase) {
            int baseStart = s->startRow;
            int baseLen = s->lengthRows;
            int baseEnd = baseStart + baseLen;

            int q = std::max(1, getSnapQuant());
            int minLen = std::max(1, 192 / q);

            if (myCropDragStart) {
                int newStart = std::clamp(snappedRow, 0, baseEnd - minLen);
                int newLen = baseEnd - newStart;
                gSectionMan->applyBaseRangeSilent(s->id, newStart, newLen);
            } else {
                int newEnd = std::max(baseStart + minLen, snappedRow);
                int newLen = newEnd - baseStart;
                gSectionMan->applyBaseLengthSilent(s->id, newLen);
            }
            return;
        }

        int baseStart = s->startRow;
        int fullLen = myCropDragOrigLengthRows;
        int cropQuant = std::max(1, myCropDragOrigMods.cropQuant);
        int cropStep = std::max(1, ROWS_PER_MEASURE / cropQuant);
        int origCropStart = std::max(0, myCropDragOrigMods.cropStart);
        int origLen = (myCropDragOrigMods.cropLength >= 0)
                          ? myCropDragOrigMods.cropLength
                          : std::max(0, fullLen - origCropStart);
        int origStart = baseStart + origCropStart;
        int origEnd = origStart + origLen;

        auto snapToCropQuant = [&](int row) {
            int rel = row - baseStart;
            int snapped =
                static_cast<int>(std::round(static_cast<double>(rel) /
                                            cropStep)) *
                cropStep;
            return baseStart + snapped;
        };
        int cropSnappedRow = snapToCropQuant(snappedRow);

        SectionMods mods = myCropDragOrigMods;
        if (myCropDragStart) {
            // Trim from the start; the end stays pinned.
            int newStart =
                std::clamp(cropSnappedRow, baseStart, origEnd - cropStep);
            int newCropStart = newStart - baseStart;
            int newLen = std::min(origEnd - newStart, fullLen - newCropStart);
            mods.cropStart = newCropStart;
            mods.cropLength = (newCropStart + newLen >= fullLen) ? -1 : newLen;
        } else {
            // Trim from the end; the start stays pinned.
            int newEnd = std::clamp(cropSnappedRow, origStart + cropStep,
                                    baseStart + fullLen);
            int newLen = newEnd - origStart;
            mods.cropStart = origCropStart;
            mods.cropLength =
                (origCropStart + newLen >= fullLen) ? -1 : newLen;
        }

        if (myCropDragSectionId == -1) {
            gSectionMan->previewUpdateCopy(-1, mods);
        } else {
            gSectionMan->applyCopyModsSilent(s->id, mods);
        }
    }

    void finishCropDrag(bool commit) {
        if (myIsDraggingCrop && gSectionMan && myCropDragSectionId != -1) {
            gSectionMan->endSectionModify(commit);
        }
        myIsDraggingCrop = false;
        myCropDragSectionId = -1;
    }

    void cancelCropDrag() { finishCropDrag(false); }

    bool tryStartShiftDrag(int x, int y) {
        int sid = -2;
        if (!gNotefield || !gNotefield->getSectionShiftButtonAt(x, y, &sid)) {
            return false;
        }
        const Section* s = (sid == -1) ? gSectionMan->getPreviewCopy()
                                       : gSectionMan->findSection(sid);
        if (!s || s->isBase) return false;
        myIsDraggingShift = true;
        myShiftDragSectionId = sid;
        myShiftDragStartY = y;
        myShiftDragLastSteps = s->mods.shiftSteps;
        myShiftDragMoved = false;
        myShiftDragOrigMods = s->mods;
        if (sid != -1) gSectionMan->beginSectionModify(sid);
        gNotefield->setActiveShiftDrag(sid);
        return true;
    }

    void updateShiftDrag(int mouseY) {
        if (!gSectionMan || !myIsDraggingShift) return;
        int pxPerStep = std::max(4, gSystem->applyScaleFactor(10));
        int deltaSteps = (myShiftDragStartY - mouseY) / pxPerStep;
        if (deltaSteps != 0) myShiftDragMoved = true;

        int newSteps =
            std::clamp(myShiftDragOrigMods.shiftSteps + deltaSteps, -256, 256);
        if (newSteps == myShiftDragLastSteps) return;
        myShiftDragLastSteps = newSteps;

        SectionMods mods = myShiftDragOrigMods;
        mods.shiftSteps = newSteps;
        if (myShiftDragSectionId == -1) {
            gSectionMan->previewUpdateCopy(-1, mods);
        } else {
            gSectionMan->applyCopyModsSilent(myShiftDragSectionId, mods);
        }
    }

    void finishShiftDrag(bool commit) {
        if (!myIsDraggingShift) return;
        int sid = myShiftDragSectionId;
        bool moved = myShiftDragMoved;
        if (gSectionMan) {
            if (sid == -1) {
                if (!commit) {
                    gSectionMan->previewUpdateCopy(-1, myShiftDragOrigMods);
                }
            } else {
                gSectionMan->endSectionModify(commit && moved);
            }
        }
        if (gNotefield) gNotefield->setActiveShiftDrag(0);
        myIsDraggingShift = false;
        myShiftDragSectionId = -1;
        myShiftDragMoved = false;

        if (commit && !moved && sid >= -1) {
            gEditor->openDialog(DIALOG_SECTIONS);
            std::string focus = std::to_string(sid) + ":shift";
            gEditor->setDialogFocus(DIALOG_SECTIONS, focus.c_str());
        }
    }

    void cancelShiftDrag() { finishShiftDrag(false); }

    // ============================================================================================
    // ViewImpl :: section title dragging.

    // Only copies can be moved. Bases are selected by their title bar.
    bool tryStartMoveDrag(int x, int y) {
        if (!gNotefield || !gSectionMan) return false;
        int id = gNotefield->getSectionTitleAt(x, y);
        if (id <= 0) return false;
        const Section* s = gSectionMan->findSection(id);
        if (!s) return false;
        if ((s->isBase && !s->isLabel) || gSectionMan->isPreviewing()) {
            gSectionMan->select(id);
            return true;
        }
        myMoveDragId = id;
        myMoveDragPressRow = offsetToRow(yToOffset(y));
        myMoveDragPressY = y;
        myMoveDragOrigStart = s->startRow;
        myMoveDragOrigCrop = s->mods.cropStart;
        myMoveDragMoved = false;
        gSectionMan->beginSectionModify(id);
        return true;
    }

    void updateMoveDrag(int mouseY) {
        // Ignore small jitters, so a click doesn't move anything.
        if (!myMoveDragMoved && std::abs(mouseY - myMoveDragPressY) < 4) return;
        myMoveDragMoved = true;

        int delta = offsetToRow(yToOffset(mouseY)) - myMoveDragPressRow;
        int visible = myMoveDragOrigStart + myMoveDragOrigCrop + delta;
        visible = snapRow(std::max(0, visible), SNAP_CLOSEST);
        gSectionMan->moveCopySilent(myMoveDragId,
                                    visible - myMoveDragOrigCrop);
        gSystem->setCursor(Cursor::SIZE_NS);
    }

    void finishMoveDrag(bool commit) {
        if (myMoveDragId <= 0) return;
        myMoveDragId = 0;  // Cleared first: the dialog below pumps events.
        if (commit && gSectionMan->moveOverwritesNotes()) {
            auto answer = gSystem->showMessageDlg(
                "Move section",
                "Moving the section here overwrites existing notes. Continue?",
                System::T_YES_NO, System::I_WARNING);
            commit = (answer == System::R_YES);
        }
        // A plain click changed nothing, so there is nothing to roll back.
        gSectionMan->endSectionModify(commit || !myMoveDragMoved);
    }

    // ============================================================================================
    // ViewImpl :: region shifting.

    // Works like a section's shift button: notes move in time within the
    // region, in steps of the current snap (16ths if snapping is off).
    void startRegionShift(int y) {
        if (!gChart || gChart->isClosed()) return;
        myRegionShiftRegion = gSelection->getSelectedRegion();
        myRegionShiftNotes = gChart->get()->notes;
        myRegionShiftChart = gChart->get();
        myRegionShiftStartY = y;
        myRegionShiftRows = 0;
    }

    // Splits the original notes into the whole shifted chart and the edit that
    // produces it. Returns the number of notes pushed out of the region.
    int buildRegionShift(int rows, NoteList& chartOut, NoteEdit& edit) {
        const int begin = myRegionShiftRegion.beginRow;
        const int end = myRegionShiftRegion.endRow;
        std::vector<Note> result;
        int dropped = 0;
        for (const Note& n : myRegionShiftNotes) {
            if (n.row < begin || n.row > end) {
                result.push_back(n);
                continue;
            }
            edit.rem.append(n);
            Note m = n;
            m.row += rows;
            m.endrow += rows;
            if (m.row < begin || m.row > end) {
                ++dropped;
                continue;
            }
            if (n.endrow <= end) m.endrow = std::min(m.endrow, end);
            edit.add.append(m);
            result.push_back(m);
        }
        std::sort(result.begin(), result.end(), LessThanRowCol<Note, Note>);
        for (const Note& n : result) chartOut.append(n);
        return dropped;
    }

    void updateRegionShift(int mouseY) {
        if (!gChart || gChart->get() != myRegionShiftChart) {
            myRegionShiftChart = nullptr;
            return;
        }
        int quant = (getSnapType() == ST_NONE) ? 16 : getSnapQuant();
        int stepRows = std::max(1, ROWS_PER_MEASURE / std::max(1, quant));
        int px = std::max(4, gSystem->applyScaleFactor(10));
        // Dragging up moves notes earlier, as with sections.
        int rows = -((myRegionShiftStartY - mouseY) / px) * stepRows;
        gSystem->setCursor(Cursor::SIZE_NS);
        if (rows == myRegionShiftRows) return;
        myRegionShiftRows = rows;

        NoteList shifted;
        NoteEdit edit;
        buildRegionShift(rows, shifted, edit);
        gNotes->replaceAllNotes(shifted);
    }

    void finishRegionShift(bool commit) {
        const Chart* chart = myRegionShiftChart;
        myRegionShiftChart = nullptr;  // Cleared first: the dialog pumps events.
        if (!gChart || gChart->get() != chart) return;
        if (myRegionShiftRows == 0) return;

        // Put the chart back, then apply the shift as one undoable edit.
        gNotes->replaceAllNotes(myRegionShiftNotes);
        if (!commit) return;

        NoteList shifted;
        NoteEdit edit;
        int dropped = buildRegionShift(myRegionShiftRows, shifted, edit);
        if (dropped > 0 &&
            gSystem->showMessageDlg(
                "Shift region",
                "Notes shifted past the region's edge will be removed. "
                "Continue?",
                System::T_YES_NO, System::I_WARNING) != System::R_YES) {
            return;
        }
        gNotes->modify(edit, false, nullptr);
    }

    // ============================================================================================
    // ViewImpl :: section jumps.

    void jumpSection(int direction) override {
        if (!gSectionMan) return;
        int cursor = getCursorRow(), target = -1;
        for (const Section& s : gSectionMan->getSections()) {
            int row = SectionActiveRange(s).first;
            if ((row - cursor) * direction <= 0) continue;
            if (target < 0 || (row - target) * direction < 0) target = row;
        }
        if (target >= 0) setCursorRow(target);
    }

    void jumpSectionEdge(bool toEnd) override {
        if (!gSectionMan) return;
        int cursor = getCursorRow();
        const Section* found = nullptr;
        for (const Section& s : gSectionMan->getSections()) {
            auto r = SectionActiveRange(s);
            if (cursor < r.first || cursor > r.first + r.second) continue;
            if (!found || s.order > found->order) found = &s;
        }
        if (!found) return;
        auto r = SectionActiveRange(*found);
        setCursorRow(toEnd ? r.first + r.second : r.first);
    }

    // ============================================================================================
    // ViewImpl :: member functions.

    double getZoomLevel() const override { return myZoomLevel; }
    double getScaleLevel() const override { return myScaleLevel; }
    int getCustomSnap() const override { return myCustomSnap; }
    SnapType getSnapType() const override { return mySnapType; }

    int getSnapQuant() override {
        if (mySnapType == ST_CUSTOM) {
            return myCustomSnap;
        } else {
            return 192 / sRowSnapTypes[mySnapType];
        }
    }

    bool isTimeBased() const override { return myUseTimeBasedView; }
    bool hasReverseScroll() const override { return myUseReverseScroll; }
    bool hasChartPreview() const override { return myUseChartPreview; }
    double getPixPerSec() const override { return myPixPerSec; }
    double getPixPerRow() const override { return myPixPerRow; }
    double getPixPerOfs() const override {
        return myUseTimeBasedView ? myPixPerSec : myPixPerRow;
    }

    int getCursorRow() const override { return myCursorRow; }
    double getCursorTime() const override { return myCursorTime; }
    double getCursorBeat() const override { return myCursorBeat; }
    double getCursorOffset() const override {
        return myUseTimeBasedView ? myCursorTime : myCursorRow;
    }

    int getHoveredRow() const override { return myHoveredRow; }
    double getHoveredTime() const override { return myHoveredTime; }
    double getHoveredBeat() const override { return myHoveredBeat; }

    void onChanges(int changes) override {
        if (changes & (VCM_FILE_CHANGED | VCM_CHART_CHANGED)) {
            cancelCropDrag();
            cancelShiftDrag();
        }
        if (changes & VCM_TEMPO_CHANGED) {
            myCursorTime = gTempo->rowToTime(myCursorRow);
        }
    }

    void tick() override {
        vec2i mpos = gSystem->getMousePos();
        vec2i windowSize = gSystem->getWindowSize();
        Coords notefieldCoords = getNotefieldCoords();
        rect_ = {0, 0, windowSize.x, windowSize.y};

        handleInputs(gSystem->getEvents());

        // Continue a section crop drag.
        if (myIsDraggingCrop) {
            int row = offsetToRow(yToOffset(mpos.y));
            updateCropDrag(myCropDragIsBase ? snapRow(row, SNAP_CLOSEST) : row);
            gSystem->setCursor(Cursor::SIZE_NS);
        }

        if (myMoveDragId > 0) {
            updateMoveDrag(mpos.y);
        }
        if (myRegionShiftChart) {
            updateRegionShift(mpos.y);
        }

        if (myIsDraggingShift) {
            updateShiftDrag(mpos.y);
            gSystem->setCursor(Cursor::SIZE_NS);
        }

        // Handle receptor dragging.
        if (myIsDraggingReceptors) {
            myReceptorX = mpos.x - CenterX(rect_);
            myReceptorY = mpos.y - rect_.y;
        }
        // Handle preview receptor dragging.
        else if (myIsDraggingReceptorsPreview) {
            auto mx = mpos.x - CenterX(rect_) - myReceptorX;
            auto ofs =
                (mx << 8) / gSystem->applyScaleFactor(64 * myScaleLevel);
            myPreviewOffset = ofs;
        }

        // Set cursor to arrows when hovering over/dragging the receptors.
        if (myIsDraggingReceptors || isMouseOverReceptors(mpos.x, mpos.y) ||
            myIsDraggingReceptorsPreview ||
            isMouseOverReceptorsPreview(mpos.x, mpos.y)) {
            gSystem->setCursor(Cursor::SIZE_ALL);
        }

        // Update the cursor time.
        if (!gMusic->isPaused()) {
            int endrow = gSimfile->getEndRow();
            double begintime = gTempo->rowToTime(0);
            double endtime = gTempo->rowToTime(endrow);
            if (myCursorTime > endtime) {
                myCursorTime = endtime;
                myCursorRow = endrow;
                myCursorBeat = endrow * BEATS_PER_ROW;
                gMusic->pause();
            } else {
                double time = gMusic->getPlayTime();
                myCursorTime = std::clamp(time, begintime, endtime);
                myCursorBeat = gTempo->timeToBeat(myCursorTime);
                myCursorRow = static_cast<int>(myCursorBeat * ROWS_PER_BEAT);
            }
        }

        // Update the hovered row.
        if (mpos.x >= notefieldCoords.xl && mpos.x <= notefieldCoords.xr) {
            auto offsetrow = gView->offsetToRow(gView->yToOffset(mpos.y));
            int row = gView->snapRow(offsetrow, SNAP_CLOSEST);
            if (myHoveredRow != row) {
                myHoveredRow = row;
                myHoveredBeat = static_cast<double>(row) / ROWS_PER_BEAT;
                myHoveredTime = gTempo->rowToTime(row);
            }
        } else {
            myHoveredRow = myHoveredBeat = myHoveredTime = -1;
        }

        // Clamp the receptor X and Y to the view region.
        int minRecepX = rect_.x - rect_.w / 2;
        int maxRecepX = RightX(rect_) - rect_.w / 2;
        myReceptorY = std::clamp(myReceptorY, rect_.y, BottomY(rect_));
        myReceptorX = std::clamp(myReceptorX, minRecepX, maxRecepX);

        // Store the y-position of time zero.
        if (myUseTimeBasedView) {
            myChartTopY = std::floor(static_cast<double>(myReceptorY) -
                                     myCursorTime * myPixPerSec);
        } else {
            myChartTopY =
                std::floor(static_cast<double>(myReceptorY) -
                           myCursorBeat * ROWS_PER_BEAT * myPixPerRow);
        }
    }

    void updateScrollValues() {
        myPixPerSec = std::round(21.077 * std::pow(1.518, myZoomLevel));
        myPixPerRow =
            std::round(11.588 * std::pow(1.48, myZoomLevel)) * BEATS_PER_ROW;
        if (myUseReverseScroll) {
            myPixPerSec = -myPixPerSec;
            myPixPerRow = -myPixPerRow;
        }
    }

    void updateCustomSnapSteps() {
        double inc = 192.0 / myCustomSnap;
        for (int i = 0; i <= myCustomSnap; ++i) {
            myCustomSnapSteps[i] = static_cast<int>(std::round(inc * i));
        }
    }

    void toggleReverseScroll() override {
        myUseReverseScroll = !myUseReverseScroll;
        myReceptorY = rect_.h - myReceptorY;
        updateScrollValues();
        gMenubar->update(Menubar::USE_REVERSE_SCROLL);
    }

    void toggleChartPreview() override {
        myUseChartPreview = !myUseChartPreview;
        gMenubar->update(Menubar::USE_CHART_PREVIEW);
    }

    void setTimeBased(bool enabled) override {
        if (myUseTimeBasedView != enabled) {
            myUseTimeBasedView = enabled;
            gMenubar->update(Menubar::VIEW_MODE);
            gEditor->reportChanges(VCM_VIEW_CHANGED);
        }
    }

    void setZoomLevel(double level) override {
        level = std::clamp(level, -2.0, 16.0);
        if (myZoomLevel != level) {
            myZoomLevel = level;
            updateScrollValues();
            gEditor->reportChanges(VCM_ZOOM_CHANGED);
        }
    }

    void setScaleLevel(double level) override {
        level = std::clamp(level, 1.0, 10.0);
        if (myScaleLevel != level) {
            myScaleLevel = level;
            gEditor->reportChanges(VCM_ZOOM_CHANGED);
        }
    }

    void setSnapType(int type) override {
        if (type < 0) type = NUM_SNAP_TYPES - 1;
        if (type > NUM_SNAP_TYPES - 1) type = 0;
        if (mySnapType != type) {
            mySnapType = static_cast<SnapType>(type);
            HudNote("Snap: %s", ToString(mySnapType));
        }
    }

    void setCustomSnap(int size) override {
        if (size < 4) size = 4;
        if (size > 192) size = 192;
        for (int i = 0; i < ST_CUSTOM; i++) {
            if (192 / sRowSnapTypes[i] == size) {
                setSnapType(i);
                return;
            }
        }
        if (myCustomSnap != size) {
            myCustomSnap = size;
            updateCustomSnapSteps();
            HudNote("Custom Snap: %s", OrdinalSuffix(myCustomSnap).c_str());
            setSnapType(ST_CUSTOM);
        }
    }

    void setCursorTime(double time) override {
        double begintime = gTempo->rowToTime(0);
        double endtime = gTempo->rowToTime(gSimfile->getEndRow());
        myCursorTime = std::clamp(time, begintime, endtime);
        myCursorBeat = gTempo->timeToBeat(myCursorTime);
        myCursorRow = static_cast<int>(myCursorBeat * ROWS_PER_BEAT);
        gMusic->seek(myCursorTime);
    }

    void setCursorRow(int row) override {
        myCursorRow = std::clamp(row, 0, gSimfile->getEndRow());
        myCursorBeat = myCursorRow * BEATS_PER_ROW;
        myCursorTime = gTempo->rowToTime(myCursorRow);
        gMusic->seek(myCursorTime);
    }

    void setCursorOffset(ChartOffset ofs) override {
        if (myUseTimeBasedView) {
            setCursorTime(ofs);
        } else {
            setCursorRow(static_cast<int>(ofs + 0.5));
        }
    }

    void setCursorToNextInterval(int rows) override {
        if (gView->hasReverseScroll()) rows = rows * -1;
        int rowsInInterval = abs(rows);
        if (rows < 0) {
            int delta = myCursorRow % rowsInInterval;
            if (delta == 0 ||
                (delta < rowsInInterval / 2 && !gMusic->isPaused())) {
                delta += rowsInInterval;
            }
            setCursorRow(myCursorRow - delta);
        } else {
            int delta = rowsInInterval - myCursorRow % rowsInInterval;
            setCursorRow(myCursorRow + delta);
        }
    }

    void setCursorToStream(bool top) override {
        if (gNotes->empty()) return;
        if (gView->hasReverseScroll()) top = !top;
        auto first = gNotes->begin(), n = first;
        auto last = gNotes->end() - 1;
        if (first >= last) return;
        if (top) {
            while (n != last && n->row < myCursorRow) ++n;
            if (n != first) {
                int interval = n->row - (n - 1)->row;
                while (n != first && (n->row - (n - 1)->row) == interval) --n;
            }
        } else {
            while (n != last && (n + 1)->row <= myCursorRow) ++n;
            if (n != last) {
                int interval = n->row - (n + 1)->row;
                while (n != last && (n->row - (n + 1)->row) == interval) ++n;
            }
        }
        setCursorRow(n->row);
    }

    void setCursorToSelection(bool top) override {
        if (gView->hasReverseScroll()) top = !top;
        auto region = gSelection->getSelectedRegion();
        if (!region.isEmpty()) {
            setCursorRow(top ? region.beginRow : region.endRow);
        } else {
            NoteList notes;
            gSelection->getSelectedNotes(notes);
            if (notes.size()) {
                setCursorRow(top ? notes.begin()->row : (notes.end() - 1)->row);
            }
        }
    }

    int getRowY(int row) const {
        if (myUseTimeBasedView) {
            return static_cast<int>(myChartTopY +
                                    gTempo->rowToTime(row) * myPixPerSec);
        } else {
            return static_cast<int>(myChartTopY +
                                    static_cast<double>(row) * myPixPerRow);
        }
    }

    int getTimeY(double time) const {
        if (myUseTimeBasedView) {
            return static_cast<int>(myChartTopY + time * myPixPerSec);
        } else {
            return static_cast<int>(myChartTopY + gTempo->timeToBeat(time) *
                                                      ROWS_PER_BEAT *
                                                      myPixPerRow);
        }
    }

    Coords getReceptorCoords() const override {
        Coords out;
        auto noteskin = gNoteskin->get();
        out.y = rect_.y + myReceptorY;
        out.xc = rect_.x + rect_.w / 2 + myReceptorX;
        if (noteskin) {
            out.xl = out.xc +
                     gSystem->applyScaleFactor(applyZoom(noteskin->leftX));
            out.xr = out.xc +
                     gSystem->applyScaleFactor(applyZoom(noteskin->rightX));
        } else {
            int w = gSystem->applyScaleFactor(applyZoom(128));
            out.xl = out.xc - w;
            out.xr = out.xc + w;
        }
        return out;
    }

    Coords getNotefieldCoords() const override {
        Coords out = getReceptorCoords();
        int ofs = gView->applyZoom(32);
        out.xl -= ofs, out.xr += ofs;
        if (myUseTimeBasedView && gNotefield->hasShowWaveform()) {
            int w = gWaveform->getWidth() / 2;
            out.xl = std::min(out.xl, out.xc - w - 4);
            out.xr = std::max(out.xr, out.xc + w + 4);
        }
        return out;
    }

    int columnToX(int col) const override {
        auto noteskin = gNoteskin->get();
        int cx = rect_.x + rect_.w / 2 + myReceptorX;
        if (!noteskin) return cx;
        int x = (col < gStyle->getNumCols()) ? noteskin->colX[col] : 0;
        return cx + gSystem->applyScaleFactor(applyZoom(x));
    }

    int rowToY(int row) const override {
        if (myUseTimeBasedView) {
            return static_cast<int>(myChartTopY +
                                    gTempo->rowToTime(row) * myPixPerSec);
        } else {
            return static_cast<int>(myChartTopY +
                                    static_cast<double>(row) * myPixPerRow);
        }
    }

    int timeToY(double time) const override {
        if (myUseTimeBasedView) {
            return static_cast<int>(myChartTopY + time * myPixPerSec);
        } else {
            return static_cast<int>(myChartTopY + gTempo->timeToBeat(time) *
                                                      ROWS_PER_BEAT *
                                                      myPixPerRow);
        }
    }

    int offsetToY(ChartOffset ofs) override {
        if (myUseTimeBasedView) {
            return static_cast<int>(myChartTopY + ofs * myPixPerSec);
        } else {
            return static_cast<int>(myChartTopY + ofs * myPixPerRow);
        }
    }

    ChartOffset yToOffset(int viewY) const override {
        return (static_cast<ChartOffset>(viewY) - myChartTopY) / getPixPerOfs();
    }

    ChartOffset rowToOffset(int row) const override {
        return myUseTimeBasedView ? gTempo->rowToTime(row)
                                  : static_cast<ChartOffset>(row);
    }

    ChartOffset timeToOffset(double time) const override {
        return myUseTimeBasedView ? time
                                  : (gTempo->timeToBeat(time) * ROWS_PER_BEAT);
    }

    int offsetToRow(ChartOffset ofs) const override {
        return myUseTimeBasedView ? gTempo->timeToRow(ofs)
                                  : static_cast<int>(ofs + 0.5);
    }

    double offsetToTime(ChartOffset ofs) const override {
        return myUseTimeBasedView ? ofs
                                  : gTempo->beatToTime(ofs * BEATS_PER_ROW);
    }

    int getWidth() const override { return rect_.w; }
    int getHeight() const override { return rect_.h; }
    const recti& getRect() const override { return rect_; }

    void adjustForPreview(bool enabled) override {
        myReceptorX +=
            applyZoom(enabled ? -myPreviewOffset : myPreviewOffset) / 2;
    }

    int getPreviewOffset() const override {
        return gSystem->applyScaleFactor(applyZoom(myPreviewOffset));
    }

    int applyZoom(int v) const override {
        return (v * static_cast<int>(64 * myScaleLevel)) >> 8;
    }

    int getNoteScale() const override { return 64 * myScaleLevel; }

    int snapRow(int row, SnapDir dir) override {
        if (dir == SNAP_CLOSEST) {
            if (isAlignedToSnap(row)) {
                return row;
            } else {
                int uprow = snapRow(row, SNAP_UP);
                int downrow = snapRow(row, SNAP_DOWN);
                int up = abs(row - uprow), down = abs(row - downrow);
                return (up < down) ? uprow : downrow;
            }
        } else {
            if (gView->hasReverseScroll()) {
                switch (dir) {
                    case SNAP_UP:
                        dir = SNAP_DOWN;
                        break;
                    case SNAP_DOWN:
                        dir = SNAP_UP;
                        break;
                };
            }
            row = row + ((dir == SNAP_UP) ? -1 : 1);

            if (mySnapType == ST_CUSTOM) {
                int measure = row / 192, measurerow = row % 192;
                if (dir == SNAP_UP) {
                    for (int i = myCustomSnap; i >= 0; --i) {
                        if (myCustomSnapSteps[i] <= measurerow) {
                            measurerow = myCustomSnapSteps[i];
                            break;
                        }
                    }
                } else {
                    for (int i = 0; i <= myCustomSnap; ++i) {
                        if (myCustomSnapSteps[i] >= measurerow) {
                            measurerow = myCustomSnapSteps[i];
                            break;
                        }
                    }
                }
                row = measure * 192 + measurerow;
            } else {
                int snap = sRowSnapTypes[mySnapType];
                if (row % snap && dir != SNAP_UP) row += snap;
                row -= row % snap;
            }
            return row;
        }
    }

    bool isAlignedToSnap(int row) override {
        int snap = sRowSnapTypes[mySnapType];
        if (snap == 0) {
            return std::find(myCustomSnapSteps,
                             myCustomSnapSteps + myCustomSnap,
                             row % 192) != myCustomSnapSteps + myCustomSnap;
        }
        return (row % snap == 0);
    }

    bool isMouseOverReceptors(int x, int y) const {
        if (!GuiMain::isCapturingMouse()) {
            auto c = getReceptorCoords();
            int dy = applyZoom(gChart->isClosed() ? 8 : 32);
            return (x >= c.xl && x < c.xr && abs(y - myReceptorY) <= dy);
        }
        return false;
    }

    bool isMouseOverReceptorsPreview(int x, int y) const {
        if (!GuiMain::isCapturingMouse()) {
            auto c = getReceptorCoords();
            int dy = applyZoom(gChart->isClosed() ? 8 : 32);
            return (x >= c.xl + getPreviewOffset() &&
                    x < c.xr + getPreviewOffset() &&
                    abs(y - gNotefieldPreview->getY()) <= dy);
        }
        return false;
    }
};  // ViewImpl

// ================================================================================================
// View API.

View* gView = nullptr;

void View::create(XmrNode& settings) {
    gView = new ViewImpl;
    static_cast<ViewImpl*>(gView)->loadSettings(settings);
}

void View::destroy() {
    delete static_cast<ViewImpl*>(gView);
    gView = nullptr;
}

};  // namespace Vortex