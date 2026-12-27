#pragma once

#include <Core/Widgets.h>
#include <Core/WidgetsLayout.h>

#include <Dialogs/Dialog.h>

#include <Editor/Common.h>

#include <Managers/SectionMan.h>

#include <System/System.h>

#include <set>
#include <string>
#include <vector>

namespace Vortex {

class DialogSections : public EditorDialog {
   public:
    ~DialogSections();
    DialogSections();

    void onChanges(int changes) override;
    void onTick() override;
    void setFocus(const char* name) override;

   protected:
    void loadSettings(const XmrNode& options) override;
    void saveSettings(XmrNode& options) const override;

   private:
    class ModButton;
    class NameButton;
    class GroupList;

    enum ModIcon {
        MOD_H = 0,
        MOD_V,
        MOD_SHIFT,
        MOD_CROP_S,
        MOD_CROP_E,
        MOD_ALT,
        MOD_CROWN,
        NUM_MOD_ICONS
    };

    void myCreateWidgets();
    void myUpdateWidgets();
    void myAddQuantItems(WgDroplist* list);
    const Section* myTargetSection() const;
    int myBaseLengthFor(const Section* s) const;
    void myLoadModsIntoUI(const Section& s);
    void myResetModsUI();
    void myReloadTargetUI();
    void myApplyMods();
    void myOnModsChanged();
    void myOnCropQuantChanged();
    void myToggleMirrorH();
    void myToggleMirrorV();
    void myOnDisplayTypeChanged();
    void myCreateBase();
    void myCreateLabel();
    void myPlaceCopy();
    void myConfirmPreview();
    void myCancelPreview();
    void myDeleteSelected();
    void myRenameChanged();
    void myColorChanged();
    void mySelectSection(int id);
    void mySetSelected(int id);
    void myJumpToSection(int id);
    void myToggleSectionMirror(int args);
    void myFocusShift(int id);
    void myFocusCropStart(int id);
    void myFocusCropEnd(int id);
    void myRevertSelected();

    int mySelectedSectionId = -1;
    int myLoadedUiId = -2;
    int myLoadedColorId = -2;
    uint32_t myLoadedColor = 0;
    uint64_t myLastSectionVersion = 0;
    std::vector<int> myLastSig;
    int myDisplayType = 0;  // Time, beat or row, as in the Labels dialog.
    int myLastDisplayType = -1;
    bool mySyncingColor = false;

    bool myMirrorH = false;
    bool myMirrorV = false;
    double myShiftSteps = 0.0;
    int myShiftQuant = ST_16TH - ST_4TH;
    double myCropStartSteps = 0.0;
    double myCropEndSteps = 0.0;
    int myCropQuant = ST_16TH - ST_4TH;
    std::string myRenameText;
    float myColR = 1.f;
    float myColG = 0.4f;
    float myColB = 0.4f;
    float myColA = 1.f;

    WgCycleButton* myDisplayTypeBtn = nullptr;
    WgButton* myCreateBaseBtn = nullptr;
    WgButton* myCreateLabelBtn = nullptr;
    WgButton* myPlaceCopyBtn = nullptr;
    WgButton* myDeleteBtn = nullptr;
    GroupList* myGroupList = nullptr;
    WgLineEdit* myRenameEdit = nullptr;
    WgColorPicker* myColorPicker = nullptr;
    ModButton* myMirrorHBtn = nullptr;
    ModButton* myMirrorVBtn = nullptr;
    WgSpinner* myShiftStepsSpin = nullptr;
    WgDroplist* myShiftQuantList = nullptr;
    WgSpinner* myCropStartSpin = nullptr;
    WgSpinner* myCropEndSpin = nullptr;
    WgDroplist* myCropQuantList = nullptr;
    WgButton* myConfirmBtn = nullptr;
    WgButton* myCancelBtn = nullptr;
    WgButton* myRevertBtn = nullptr;
    std::vector<WgCollapsibleHeader*> mySectionHeaders;
};

class DialogSections::ModButton : public WgButton {
   public:
    explicit ModButton(GuiContext* gui) : WgButton(gui) {}

    void setup(int iconIndex, const std::string& label,
               const std::string& tip) {
        myIconIndex = iconIndex;
        myLabel = label;
        myTip = tip;
        setSize(label.empty() ? gSystem->applyScaleFactor(24)
                              : gSystem->applyScaleFactor(132),
                gSystem->applyScaleFactor(20));
    }

    void setPressed(bool pressed) { myPressed = pressed; }
    void setShown(bool shown) { myShown = shown; }
    bool isShown() const { return myShown; }

    void onTick() override {
        if (!myShown) return;
        WgButton::onTick();
        if (isMouseOver() && isEnabled()) {
            GuiMain::setCursorIcon(Cursor::HAND);
        }
        if (isMouseOver() && !myTip.empty()) {
            GuiMain::setTooltip(myTip);
        }
    }

    void onDraw() override;

   private:
    std::string myLabel;
    std::string myTip;
    int myIconIndex = -1;
    bool myPressed = false;
    bool myShown = true;
};

class DialogSections::NameButton : public WgButton {
   public:
    explicit NameButton(GuiContext* gui) : WgButton(gui) {}

    void set(const std::string& text, uint32_t color, int indent,
             int rightInset, int fillAlpha) {
        myText = text;
        myColor = color;
        myIndent = indent;
        myRightInset = rightInset;
        myFillAlpha = fillAlpha;
    }

    void onDraw() override {
        auto& b = GuiDraw::getButton();
        b.base.draw(rect_, 0);
        // Inset, so the button's edges stay crisp.
        Draw::fill(Shrink(rect_, 1), Color32a(myColor, myFillAlpha));
        if (isCapturingMouse()) {
            b.pressed.draw(rect_, 0);
        } else if (isMouseOver()) {
            b.hover.draw(rect_, 0);
        }

        TextStyle ts;
        ts.textFlags = Text::ELLIPSES;
        ts.textColor = Colors::white;
        int tx = rect_.x + 6 + myIndent;
        int tw = std::max(4, rect_.w - (tx - rect_.x) - myRightInset - 6);
        Text::arrange(Text::ML, ts, tw, myText.c_str());
        Text::draw(recti{tx, rect_.y, tw, rect_.h});
    }

   private:
    std::string myText;
    uint32_t myColor = 0;
    int myIndent = 0;
    int myRightInset = 0;
    int myFillAlpha = 70;
};

class DialogSections::GroupList : public WgScrollRegion {
   public:
    GroupList(GuiContext* gui, DialogSections* owner);
    ~GroupList() override;

    void refresh();
    void setSelected(int id);
    /// Ids of every row between the two given sections, inclusive.
    std::set<int> idsBetween(int a, int b) const;
    void onUpdateSize() override;
    void onTick() override;
    void onDraw() override;
    void onMouseScroll(MouseScroll& evt) override;

   private:
    struct Row {
        int id = -1;
        bool isCopy = false;
        std::string nameText;
        uint32_t nameColor = 0;
        NameButton* position = nullptr;
        NameButton* name = nullptr;
        std::string positionText;
        ModButton* icons[NUM_MOD_ICONS] = {};
    };

    DialogSections* myOwner;
    TileRect2 myPositionTex;  // Same bar as the Labels dialog.
    std::vector<Row*> myRows;
    int mySelectedId = -1;
};

};  // namespace Vortex