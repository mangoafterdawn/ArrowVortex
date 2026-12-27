#include <Dialogs/Sections.h>

#include <Core/Canvas.h>
#include <Core/Draw.h>
#include <Core/GuiDraw.h>
#include <Core/Renderer.h>
#include <Core/StringUtils.h>
#include <Core/Text.h>
#include <Core/Utils.h>
#include <Core/Xmr.h>

#include <Editor/Common.h>
#include <Editor/Editor.h>
#include <Editor/Selection.h>
#include <Editor/View.h>

#include <Managers/ChartMan.h>
#include <Managers/SectionMan.h>
#include <Managers/TempoMan.h>

#include <System/System.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#define ROW_H gSystem->applyScaleFactor(20)

namespace Vortex {
namespace {

static int QuantStepRows(int idx) {
    int st = std::clamp(static_cast<int>(ST_4TH) + idx,
                        static_cast<int>(ST_4TH), static_cast<int>(ST_192TH));
    return sRowSnapTypes[st];
}

static int QuantFromIndex(int idx) {
    return ROWS_PER_MEASURE / std::max(1, QuantStepRows(idx));
}

static int IndexFromQuant(int quant) {
    for (int st = ST_4TH; st <= ST_192TH; ++st) {
        if (ROWS_PER_MEASURE / sRowSnapTypes[st] == quant) {
            return st - ST_4TH;
        }
    }
    return ST_16TH - ST_4TH;
}

static std::string FormatPosition(int row, int displayType) {
    if (displayType == 1) {
        return Str::val(static_cast<double>(row) / ROWS_PER_BEAT, 3, 3);
    } else if (displayType == 2) {
        return Str::val(row);
    }
    return Str::formatTime(gTempo->rowToTime(row));
}

};  // anonymous namespace

// ================================================================================================
// DialogSections :: ModButton.

void DialogSections::ModButton::onDraw() {
    if (!myShown) return;
    bool active = myPressed;
    TextStyle gs;
    gs.textFlags = Text::MARKUP;

    if (myLabel.empty()) {
        // Icon-only button sitting on the row tint.
        if (!active) {
            gs.textColor =
                isMouseOver() ? Colors::white : Color32a(Colors::white, 85);
            gs.shadowColor = Colors::blank;
        } else {
            Draw::fill(rect_, Color32a(Colors::white, 70));
            gs.textColor = Colors::white;
        }

        if (isMouseOver()) {
            Draw::fill(rect_, Color32a(Colors::white, 30));
            Draw::outline(rect_, Color32a(Colors::white, 30));
        }

        if (myIconIndex == -2 ||
            (myIconIndex >= 0 && myIconIndex < NUM_SECTION_GLYPHS)) {
            std::string icon =
                myIconIndex == -2 ? "T" : SectionGlyphTag(myIconIndex);
            Text::arrange(Text::MC, gs, icon.c_str());
            Text::draw(vec2i{rect_.x + rect_.w / 2, rect_.y + rect_.h / 2});
        }
        return;
    }

    // Labeled two-segment button (Modifiers section).
    auto& b = GuiDraw::getButton();
    b.base.draw(rect_, 0);
    if (!isEnabled()) {
        Draw::fill(rect_, Color32(0, 70));
    } else if (isCapturingMouse() || active) {
        b.pressed.draw(rect_, 0);
    } else if (isMouseOver()) {
        b.hover.draw(rect_, 0);
    }

    int iw = std::min(rect_.w, gSystem->applyScaleFactor(22));
    Draw::fill({rect_.x, rect_.y, iw, rect_.h},
               Color32a(Colors::white, active ? 46 : 14));
    if (rect_.w > iw) {
        Draw::fill({rect_.x + iw, rect_.y + 2, 1, rect_.h - 4},
                   Color32(0, 90));
    }

    gs.textColor = !isEnabled() ? Color32a(Colors::white, 60)
                   : active     ? Colors::white
                                : Color32a(Colors::white, 120);
    if (myIconIndex >= 0 && myIconIndex < NUM_SECTION_GLYPHS) {
        Text::arrange(Text::MC, gs, SectionGlyphTag(myIconIndex).c_str());
        Text::draw(vec2i{rect_.x + iw / 2, rect_.y + rect_.h / 2});
    }

    if (rect_.w > iw + 6) {
        TextStyle ts;
        ts.textFlags = Text::ELLIPSES;
        ts.textColor =
            isEnabled() ? Colors::white : GuiDraw::getMisc().colDisabled;
        recti lr = {rect_.x + iw + 6, rect_.y, rect_.w - iw - 10, rect_.h};
        Text::arrange(Text::ML, ts, lr.w, myLabel.c_str());
        Text::draw(lr);
    }
}

// ================================================================================================
// DialogSections :: GroupList.

DialogSections::GroupList::GroupList(GuiContext* gui, DialogSections* owner)
    : WgScrollRegion(gui), myOwner(owner) {
    setScrollType(SCROLL_NEVER, SCROLL_WHEN_NEEDED);

    Canvas c(32, 16);
    c.setColor(ToColor(0.8f, 0.8f));
    c.box(1, 1, 15, 15, 0.0f);
    c.box(17, 1, 31, 15, 3.5f);
    c.setColor(ToColor(0.6f, 0.8f));
    c.box(2, 2, 14, 14, 0.0f);
    c.box(18, 2, 30, 14, 2.5f);
    myPositionTex.texture = c.createTexture();
    myPositionTex.border = 4;
}

DialogSections::GroupList::~GroupList() {
    for (Row* r : myRows) {
        delete r->position;
        delete r->name;
        for (ModButton* b : r->icons) delete b;
        delete r;
    }
}

void DialogSections::GroupList::setSelected(int id) { mySelectedId = id; }

std::set<int> DialogSections::GroupList::idsBetween(int a, int b) const {
    int i = -1, j = -1;
    for (size_t k = 0; k < myRows.size(); ++k) {
        if (myRows[k]->id == a) i = static_cast<int>(k);
        if (myRows[k]->id == b) j = static_cast<int>(k);
    }
    if (i < 0 || j < 0) return {b};
    std::set<int> ids;
    for (int k = std::min(i, j); k <= std::max(i, j); ++k) {
        ids.insert(myRows[k]->id);
    }
    return ids;
}

void DialogSections::GroupList::refresh() {
    struct Entry {
        int id;
        bool isCopy;
        bool isLabel = false;
        uint32_t color;
        std::string name;
        std::string position;
        SectionMods mods;
        bool hasAlt;
    };
    std::vector<Entry> entries;

    if (gSectionMan && gChart && gChart->isOpen()) {
        auto groups = gSectionMan->getGroups();
        const auto& all = gSectionMan->getSections();
        for (const auto& g : groups) {
            const Section* base = gSectionMan->findSection(g.baseId);
            if (!base) continue;

            Entry e;
            e.id = base->id;
            e.isCopy = false;
            e.color = base->color;
            e.isLabel = base->isLabel;
            e.name = base->name;
            // Display number of copies of a base in its name. 
            //e.name = base->isLabel ? g.name
            //                        : g.name + " (" +
            //                              std::to_string(g.copyIds.size()) + ")";
            e.position = FormatPosition(SectionActiveRange(*base).first,
                                       myOwner->myDisplayType);
            e.mods = base->mods;
            e.hasAlt = false;
            entries.push_back(std::move(e));

            for (const Section& s : all) {
                if (s.isBase || s.groupId != g.baseId) continue;
                Entry c;
                c.id = s.id;
                c.isCopy = true;
                c.color = s.color;
                c.name = gSectionMan->getDisplayName(s.id);
                c.position = FormatPosition(SectionActiveRange(s).first,
                                            myOwner->myDisplayType);
                c.mods = s.mods;
                c.hasAlt = s.hasAlt;
                entries.push_back(std::move(c));
            }
        }
    }

    bool countChanged = (myRows.size() != entries.size());
    while (myRows.size() < entries.size()) {
        Row* r = new Row;
        r->position = new NameButton(getGui());
        r->name = new NameButton(getGui());
        for (int i = 0; i < NUM_MOD_ICONS; ++i) {
            r->icons[i] = new ModButton(getGui());
        }
        myRows.push_back(r);
    }
    while (myRows.size() > entries.size()) {
        delete myRows.back()->position;
        delete myRows.back()->name;
        for (ModButton* b : myRows.back()->icons) delete b;
        delete myRows.back();
        myRows.pop_back();
    }

    for (size_t i = 0; i < entries.size(); ++i) {
        const Entry& e = entries[i];
        Row* r = myRows[i];
        r->id = e.id;
        r->isCopy = e.isCopy;
        r->nameText = e.name;
        r->positionText = e.position;
        r->position->onPress.unbind();
        r->position->onPress.bind(myOwner, &DialogSections::myJumpToSection,
                                  e.id);
        r->nameColor = e.color;
        r->name->onPress.unbind();
        r->name->onPress.bind(myOwner, &DialogSections::mySelectSection, e.id);

        for (int k = 0; k < NUM_MOD_ICONS; ++k) {
            r->icons[k]->onPress.unbind();
            r->icons[k]->setShown(false);
            r->icons[k]->setEnabled(false);
            r->icons[k]->setPressed(false);
        }

        if (!e.isCopy) {
            r->icons[MOD_CROWN]->setup(
                e.isLabel ? -2 : SEC_GLYPH_BASE, "",
                e.isLabel ? "Text label"
                          : "Base section - source pattern for this group");
            r->icons[MOD_CROWN]->setShown(true);
            r->icons[MOD_CROWN]->setEnabled(true);
            r->icons[MOD_CROWN]->setPressed(true);
            r->icons[MOD_CROWN]->onPress.bind(
                myOwner, &DialogSections::mySelectSection, e.id);
            continue;
        }

        r->icons[MOD_H]->setup(SEC_GLYPH_MIRROR_H, "",
                               "Toggle horizontal mirror");
        r->icons[MOD_H]->setShown(true);
        r->icons[MOD_H]->setEnabled(true);
        r->icons[MOD_H]->setPressed(e.mods.mirrorH);
        r->icons[MOD_H]->onPress.bind(
            myOwner, &DialogSections::myToggleSectionMirror, e.id << 1);

        r->icons[MOD_V]->setup(SEC_GLYPH_MIRROR_V, "",
                               "Toggle vertical mirror");
        r->icons[MOD_V]->setShown(true);
        r->icons[MOD_V]->setEnabled(true);
        r->icons[MOD_V]->setPressed(e.mods.mirrorV);
        r->icons[MOD_V]->onPress.bind(
            myOwner, &DialogSections::myToggleSectionMirror, (e.id << 1) | 1);

        r->icons[MOD_SHIFT]->setup(
            e.mods.shiftSteps < 0 ? SEC_GLYPH_SHIFT_DOWN : SEC_GLYPH_SHIFT_UP,
            "", "Shift steps - click to edit");
        r->icons[MOD_SHIFT]->setShown(true);
        r->icons[MOD_SHIFT]->setEnabled(true);
        r->icons[MOD_SHIFT]->setPressed(e.mods.shiftSteps != 0);
        r->icons[MOD_SHIFT]->onPress.bind(
            myOwner, &DialogSections::myFocusShift, e.id);

        r->icons[MOD_CROP_S]->setup(SEC_GLYPH_CROP_START, "",
                                    "Crop start - click to edit");
        r->icons[MOD_CROP_S]->setShown(true);
        r->icons[MOD_CROP_S]->setEnabled(true);
        r->icons[MOD_CROP_S]->setPressed(e.mods.cropStart > 0);
        r->icons[MOD_CROP_S]->onPress.bind(
            myOwner, &DialogSections::myFocusCropStart, e.id);

        r->icons[MOD_CROP_E]->setup(SEC_GLYPH_CROP_END, "",
                                    "Crop end - click to edit");
        r->icons[MOD_CROP_E]->setShown(true);
        r->icons[MOD_CROP_E]->setEnabled(true);
        r->icons[MOD_CROP_E]->setPressed(e.mods.cropLength >= 0);
        r->icons[MOD_CROP_E]->onPress.bind(
            myOwner, &DialogSections::myFocusCropEnd, e.id);

        if (e.hasAlt) {
            r->icons[MOD_ALT]->setup(
                SEC_GLYPH_MODIFIED, "",
                "This copy has local (alternate) edits");
            r->icons[MOD_ALT]->setShown(true);
            r->icons[MOD_ALT]->setEnabled(true);
            r->icons[MOD_ALT]->setPressed(true);
            r->icons[MOD_ALT]->onPress.bind(
                myOwner, &DialogSections::mySelectSection, e.id);
        }
    }

    int gap = gSystem->applyScaleFactor(2);
    scroll_height_ =
        std::max(ROW_H, static_cast<int>(myRows.size()) * (ROW_H + gap));
    ClampScrollPositions();
    if (countChanged) updateSize();
}

void DialogSections::GroupList::onMouseScroll(MouseScroll& evt) {
    if (!is_vertical_scrollbar_active_ || evt.handled) return;
    vec2i mpos = gui_->getMousePos();
    if (IsInside(rect_, mpos.x, mpos.y)) {
        int page = getViewHeight();
        int delta = std::max(1, page / 4);
        if (evt.up) delta = -delta;
        scroll_position_y_ =
            std::clamp(scroll_position_y_ + delta, 0,
                       std::max(0, scroll_height_ - page));
        evt.handled = true;
    }
}

void DialogSections::GroupList::onUpdateSize() {
    int gap = gSystem->applyScaleFactor(2);
    scroll_height_ =
        std::max(ROW_H, static_cast<int>(myRows.size()) * (ROW_H + gap));
    setSize(gSystem->applyScaleFactor(340), gSystem->applyScaleFactor(140));
    ClampScrollPositions();
}

void DialogSections::GroupList::onTick() {
    PreTick();
    int viewW = getViewWidth() - 2 * is_vertical_scrollbar_active_;
    int viewH = getViewHeight();
    int gap = gSystem->applyScaleFactor(2);
    int iconW = gSystem->applyScaleFactor(20);
    int y = rect_.y - scroll_position_y_;
    vec2i mpos = gui_->getMousePos();
    bool mouseInView = IsInside({rect_.x, rect_.y, viewW, viewH}, mpos.x, mpos.y);

    for (Row* r : myRows) {
        // Position, then the base icon (copies leave its slot empty, which
        // indents them), then the title.
        int posW = gSystem->applyScaleFactor(64);
        r->position->arrange({rect_.x, y, posW, ROW_H});
        if (r->icons[MOD_CROWN]->isShown()) {
            r->icons[MOD_CROWN]->arrange({rect_.x + posW + 2, y + 1, iconW, ROW_H - 2});
        }
        int leftInset = posW + iconW + 2;

        int x = rect_.x + viewW - 2;
        int rightCount = 0;
        for (int i = NUM_MOD_ICONS - 1; i >= 0; --i) {
            ModButton* b = r->icons[i];
            if (i == MOD_CROWN || !b->isShown()) continue;
            x -= iconW;
            b->arrange({x, y + 1 , iconW, ROW_H - 2});
            // x -= gap;
            ++rightCount;
        }
        int inset = rightCount ? (rect_.x + viewW - 2 - x) : 0;
        int alpha = r->isCopy ? 45 : 90;
        r->name->set(r->nameText, r->nameColor, leftInset, inset, alpha);
        r->name->arrange({rect_.x, y, viewW, ROW_H});

        bool rowVisible = (y + ROW_H > rect_.y) && (y < rect_.y + viewH);
        bool rowCaptured = r->name->isCapturingMouse() ||
                           r->position->isCapturingMouse();
        for (ModButton* b : r->icons) {
            if (b->isCapturingMouse()) rowCaptured = true;
        }

        if ((rowVisible && mouseInView) || rowCaptured) {
            for (ModButton* b : r->icons) {
                if (b->isShown()) b->tick();
            }
            r->position->tick();
            if (r->position->isMouseOver()) {
                GuiMain::setCursorIcon(Cursor::HAND);
                GuiMain::setTooltip("Jump to section start");
            }
            r->name->tick();
        }
        y += ROW_H + gap;
    }
    PostTick();
}

void DialogSections::GroupList::onDraw() {
    auto& textbox = GuiDraw::getTextBox();
    textbox.base.draw(rect_);

    int w = getViewWidth() - 2 * is_vertical_scrollbar_active_;
    int h = getViewHeight();
    Renderer::pushScissorRect({rect_.x, rect_.y, w, h});
    if (myRows.empty()) {
        TextStyle ts;
        ts.textColor = GuiDraw::getMisc().colDisabled;
        Text::arrange(Text::MC, ts, "- no sections -");
        Text::draw(vec2i{rect_.x + w / 2, rect_.y + rect_.h / 2});
    } else {
        for (Row* r : myRows) {
            r->name->draw();
            // Drawn like a row of the Labels dialog.
            {
                recti p = r->position->getRect();
                GuiDraw::getButton().base.draw(p, 0);
                myPositionTex.draw(p, 0, RGBAtoColor32(139, 148, 148, 255));
                Text::arrange(Text::MR, r->positionText.c_str());
                Text::draw(vec2i{p.x + p.w - 6, p.y + p.h / 2});
                if (r->position->isMouseOver()) {
                    GuiDraw::getButton().hover.draw(p, 0);
                }
            }
            for (ModButton* b : r->icons) {
                if (b->isShown()) b->draw();
            }
            if (gSectionMan && gSectionMan->isSelected(r->id)) {
                recti row = {rect_.x, r->name->getRect().y, w, ROW_H};
                Draw::fill(row, Color32a(Colors::white, 25));
                Draw::outline(row, Color32a(Colors::white,
                                            r->id == mySelectedId ? 200 : 110));
            }
        }
    }
    Renderer::popScissorRect();
    WgScrollRegion::onDraw();
}

// ================================================================================================
// DialogSections.

DialogSections::~DialogSections() {
    if (gSectionMan && gSectionMan->isPreviewing()) {
        gSectionMan->previewCancel();
    }
    storeSettings();
}

DialogSections::DialogSections() {
    setTitle("SECTIONS");
    myCreateWidgets();
    myUpdateWidgets();
}

void DialogSections::myAddQuantItems(WgDroplist* list) {
    for (int st = ST_4TH; st <= ST_192TH; ++st) {
        list->addItem(ToString(static_cast<SnapType>(st)));
    }
}

void DialogSections::myCreateWidgets() {
    AddCollapsibleSection(
        myLayout, mySectionHeaders, "Create & Place", 340, [&] {
            myLayout.row().col(110).col(110).col(110);
            myCreateBaseBtn = myLayout.add<WgButton>();
            myCreateBaseBtn->text.set("Create Base");
            myCreateBaseBtn->onPress.bind(this, &DialogSections::myCreateBase);
            myCreateLabelBtn = myLayout.add<WgButton>();
            myCreateLabelBtn->text.set("Create Label");
            myCreateLabelBtn->onPress.bind(this,
                                           &DialogSections::myCreateLabel);
            myPlaceCopyBtn = myLayout.add<WgButton>();
            myPlaceCopyBtn->text.set("Place Copy");
            myPlaceCopyBtn->onPress.bind(this, &DialogSections::myPlaceCopy);
            
            myLayout.row().col(168).col(168);
            myConfirmBtn = myLayout.add<WgButton>();
            myConfirmBtn->text.set("Confirm Preview");
            myConfirmBtn->onPress.bind(this, &DialogSections::myConfirmPreview);
            myCancelBtn = myLayout.add<WgButton>();
            myCancelBtn->text.set("Cancel Preview");
            myCancelBtn->onPress.bind(this, &DialogSections::myCancelPreview);
            
        });

    AddCollapsibleSection(myLayout, mySectionHeaders, "Groups", 340, [&] {
        myLayout.row().col(340);
        myGroupList = new GroupList(getGui(), this);
        myLayout.add(myGroupList);

        myLayout.row().col(44).col(136).col(44).col(104);
        myRenameEdit = myLayout.add<WgLineEdit>("Name");
        myRenameEdit->text.bind(&myRenameText);
        myRenameEdit->onChange.bind(this, &DialogSections::myRenameChanged);

        myColorPicker = myLayout.add<WgColorPicker>("Color");
        myColorPicker->red.bind(&myColR);
        myColorPicker->green.bind(&myColG);
        myColorPicker->blue.bind(&myColB);
        myColorPicker->alpha.bind(&myColA);
        myColorPicker->onChange.bind(this, &DialogSections::myColorChanged);

        myLayout.row().col(96).col(64).col(172);
        myDisplayTypeBtn = myLayout.add<WgCycleButton>();
        myDisplayTypeBtn->addItem("Time");
        myDisplayTypeBtn->addItem("Beat");
        myDisplayTypeBtn->addItem("Row");
        myDisplayTypeBtn->value.bind(&myDisplayType);
        myDisplayTypeBtn->onChange.bind(
            this, &DialogSections::myOnDisplayTypeChanged);
        myDisplayTypeBtn->setTooltip("Change the unit used for positions.");
        myDeleteBtn=myLayout.add<WgButton>(); myDeleteBtn->text.set("{g:trash}");
        myDeleteBtn->setTooltip("Delete selected");
        myDeleteBtn->onPress.bind(this,&DialogSections::myDeleteSelected);
        myRevertBtn=myLayout.add<WgButton>(); myRevertBtn->text.set("Revert Section");
        myRevertBtn->onPress.bind(this,&DialogSections::myRevertSelected);
    });

    AddCollapsibleSection(myLayout, mySectionHeaders, "Modifiers", 340, [&] {
        myLayout.row().col(76).col(128).col(128);
        myLayout.add<WgLabel>()->text.set("Mirror");

        myMirrorHBtn = new ModButton(getGui());
        myMirrorHBtn->setup(
            SEC_GLYPH_MIRROR_H, "Horizontal",
            "Mirror columns, same as Notes > Mirror > Horizontally");
        myMirrorHBtn->onPress.bind(this, &DialogSections::myToggleMirrorH);
        myLayout.add(myMirrorHBtn);

        myMirrorVBtn = new ModButton(getGui());
        myMirrorVBtn->setup(
            SEC_GLYPH_MIRROR_V, "Vertical",
            "Mirror columns, same as Notes > Mirror > Vertically");
        myMirrorVBtn->onPress.bind(this, &DialogSections::myToggleMirrorV);
        myLayout.add(myMirrorVBtn);

        myLayout.row().col(76).col(192).col(64);
        myShiftStepsSpin = myLayout.add<WgSpinner>("Shift steps");
        myShiftStepsSpin->value.bind(&myShiftSteps);
        myShiftStepsSpin->setRange(-256, 256);
        myShiftStepsSpin->setStep(1);
        myShiftStepsSpin->setPrecision(0, 0);
        myShiftStepsSpin->onChange.bind(this, &DialogSections::myOnModsChanged);

        myShiftQuantList = myLayout.add<WgDroplist>();
        myAddQuantItems(myShiftQuantList);
        myShiftQuantList->value.bind(&myShiftQuant);
        myShiftQuantList->onChange.bind(this, &DialogSections::myOnModsChanged);

        myLayout.row().col(76).col(60).col(64).col(60).col(64);
        myCropStartSpin = myLayout.add<WgSpinner>("Crop start");
        myCropStartSpin->value.bind(&myCropStartSteps);
        myCropStartSpin->setRange(0, 4096);
        myCropStartSpin->setStep(1);
        myCropStartSpin->setPrecision(0, 2);
        myCropStartSpin->onChange.bind(this, &DialogSections::myOnModsChanged);

        myCropEndSpin = myLayout.add<WgSpinner>("Crop end");
        myCropEndSpin->value.bind(&myCropEndSteps);
        myCropEndSpin->setRange(0, 4096);
        myCropEndSpin->setStep(1);
        myCropEndSpin->setPrecision(0, 2);
        myCropEndSpin->onChange.bind(this, &DialogSections::myOnModsChanged);

        myCropQuantList = myLayout.add<WgDroplist>();
        myAddQuantItems(myCropQuantList);
        myCropQuantList->value.bind(&myCropQuant);
        myCropQuantList->onChange.bind(
            this, &DialogSections::myOnCropQuantChanged);
    });
}

const Section* DialogSections::myTargetSection() const {
    if (!gSectionMan) return nullptr;
    if (gSectionMan->isPreviewing()) return gSectionMan->getPreviewCopy();
    return gSectionMan->findSection(mySelectedSectionId);
}

int DialogSections::myBaseLengthFor(const Section* s) const {
    if (!s) return ROWS_PER_MEASURE;
    if (s->isBase) return s->lengthRows;
    const Section* b = gSectionMan->findSection(s->groupId);
    return b ? b->lengthRows : s->lengthRows;
}

void DialogSections::myResetModsUI() {
    myMirrorH = false;
    myMirrorV = false;
    myShiftSteps = 0.0;
    myShiftQuant = ST_16TH - ST_4TH;
    myCropStartSteps = 0.0;
    myCropEndSteps = 0.0;
    myCropQuant = ST_16TH - ST_4TH;
}

void DialogSections::myLoadModsIntoUI(const Section& s) {
    myMirrorH = s.mods.mirrorH;
    myMirrorV = s.mods.mirrorV;
    myShiftSteps = s.mods.shiftSteps;
    myShiftQuant = IndexFromQuant(s.mods.shiftQuant);
    myCropQuant = IndexFromQuant(s.mods.cropQuant);

    int step = QuantStepRows(myCropQuant);
    int baseLen = myBaseLengthFor(&s);
    int len = (s.mods.cropLength >= 0)
                  ? s.mods.cropLength
                  : std::max(0, baseLen - s.mods.cropStart);
    myCropStartSteps = static_cast<double>(s.mods.cropStart) / step;
    myCropEndSteps =
        static_cast<double>(std::max(0, baseLen - s.mods.cropStart - len)) /
        step;
}

void DialogSections::myReloadTargetUI() {
    const Section* t = myTargetSection();
    if (t) {
        myLoadModsIntoUI(*t);
    } else {
        myResetModsUI();
    }
}

void DialogSections::myApplyMods() {
    if (!gSectionMan || gChart->isClosed()) return;
    const Section* t = myTargetSection();
    if (!t) return;

    SectionMods m;
    m.mirrorH = myMirrorH;
    m.mirrorV = myMirrorV;
    m.shiftSteps = static_cast<int>(std::lround(myShiftSteps));
    m.shiftQuant = QuantFromIndex(myShiftQuant);
    m.cropQuant = QuantFromIndex(myCropQuant);

    int step = QuantStepRows(myCropQuant);
    int baseLen = myBaseLengthFor(t);
    int cs = std::clamp(
        static_cast<int>(std::lround(myCropStartSteps)) * step, 0,
        std::max(0, baseLen - step));
    int te =
        std::max(0, static_cast<int>(std::lround(myCropEndSteps)) * step);
    int len = std::max(step, baseLen - cs - te);
    m.cropStart = cs;
    m.cropLength = (cs + len >= baseLen) ? -1 : len;

    if (gSectionMan->isPreviewing()) {
        gSectionMan->previewUpdateCopy(-1, m);
    } else if (!t->isBase) {
        gSectionMan->modifyCopy(t->id, m);
    }
}

void DialogSections::myUpdateWidgets() {
    if (!gSectionMan) return;

    uint64_t curVersion = gSectionMan->getVersion();
    bool needsListRefresh = (curVersion != myLastSectionVersion) ||
                            (myDisplayType != myLastDisplayType);

    if (gChart->isClosed()) {
        myCreateBaseBtn->setEnabled(false);
        myCreateLabelBtn->setEnabled(false);
        myPlaceCopyBtn->setEnabled(false);
        myConfirmBtn->setEnabled(false);
        myCancelBtn->setEnabled(false);
        myConfirmBtn->setEnabled(false);
        myCancelBtn->setEnabled(false);
        myDeleteBtn->setEnabled(false);
        myRenameEdit->setEnabled(false);
        myColorPicker->setEnabled(false);
        myMirrorHBtn->setEnabled(false);
        myMirrorVBtn->setEnabled(false);
        myShiftStepsSpin->setEnabled(false);
        myShiftQuantList->setEnabled(false);
        myCropStartSpin->setEnabled(false);
        myCropEndSpin->setEnabled(false);
        myCropQuantList->setEnabled(false);
        if (!myRenameEdit->isCapturingText()) myRenameText.clear();
        if (myGroupList && needsListRefresh) {
            myGroupList->refresh();
            myLastSectionVersion = curVersion;
            myLastDisplayType = myDisplayType;
        }
        return;
    }

    auto reg = gSelection->getSelectedRegion();
    bool hasReg = !reg.isEmpty() && reg.endRow > reg.beginRow;

    myCreateBaseBtn->setEnabled(hasReg);
    myCreateLabelBtn->setEnabled(hasReg);
    
    // The selection can also change from the notefield.
    mySelectedSectionId = gSectionMan->getPrimarySelection();
    const Section* sel = gSectionMan->findSection(mySelectedSectionId);
    const bool multi = gSectionMan->getSelection().size() > 1;

    bool prev = gSectionMan->isPreviewing();
    int baseForPlace = sel ? (sel->isBase ? sel->id : sel->groupId) : -1;
    myPlaceCopyBtn->setEnabled(baseForPlace >= 0 && !prev && !multi &&
                               !sel->isLabel);
    myConfirmBtn->setEnabled(prev);
    myCancelBtn->setEnabled(prev);
    myDeleteBtn->setEnabled(sel!=nullptr);
    myRenameEdit->setEnabled(sel!=nullptr && !multi);
    myColorPicker->setEnabled(sel!=nullptr);
    if (myRevertBtn) {
        bool hasSel = !gNotes->noneSelected();
        bool canRevert = false;
        if (gSectionMan && gChart->isOpen()) {
            if (hasSel) {
                NoteList selected;
                gSelection->getSelectedNotes(selected);
                canRevert = gSectionMan->selectionHasAlts(selected);
            } else if (sel && !sel->isBase && sel->hasAlt) {
                canRevert = true;
            }
        }
        myRevertBtn->setEnabled(canRevert);
        myRevertBtn->text.set(hasSel ? "Revert Selected" : "Revert Section");
    }

    const Section* t = myTargetSection();
    bool en = t && (prev || !t->isBase) && (prev || !multi);
    bool canMirror = en;
    if (multi && !prev) {
        for (int id : gSectionMan->getSelection()) {
            const Section* s = gSectionMan->findSection(id);
            if (s && !s->isBase) canMirror = true;
        }
    }
    myMirrorHBtn->setEnabled(canMirror);
    myMirrorVBtn->setEnabled(canMirror);
    myShiftStepsSpin->setEnabled(en);
    myShiftQuantList->setEnabled(en);
    myCropStartSpin->setEnabled(en);
    myCropEndSpin->setEnabled(en);
    myCropQuantList->setEnabled(en);

    int uiId = prev ? -1 : mySelectedSectionId;
    std::vector<int> sig;
if (t) {
        sig = {t->mods.mirrorH ? 1 : 0, t->mods.mirrorV ? 1 : 0,
               t->mods.shiftSteps,      t->mods.shiftQuant,
               t->mods.cropStart,       t->mods.cropLength,
               t->mods.cropQuant};
    }
    if (uiId != myLoadedUiId || sig != myLastSig) {
        myLoadedUiId = uiId;
        myLastSig = sig;
        myReloadTargetUI();
    }
    myMirrorHBtn->setPressed(myMirrorH);
    myMirrorVBtn->setPressed(myMirrorV);

    if (sel) {
        if (!myRenameEdit->isCapturingText()) {
            myRenameText = gSectionMan->getDisplayName(sel->id);
        }
        if (sel->id != myLoadedColorId || sel->color != myLoadedColor) {
            myLoadedColorId = sel->id;
            myLoadedColor = sel->color;
            colorf cf = ToColorf(sel->color);
            mySyncingColor = true;
            myColR = cf.r;
            myColG = cf.g;
            myColB = cf.b;
            myColA = (cf.a <= 0.0f) ? 1.0f : cf.a;
            mySyncingColor = false;
        }
    } else {
        myLoadedColorId = -2;
        if (!myRenameEdit->isCapturingText()) myRenameText.clear();
    }

    if (myGroupList) {
        myGroupList->setSelected(mySelectedSectionId);
        if (needsListRefresh) {
            myGroupList->refresh();
            myLastSectionVersion = curVersion;
            myLastDisplayType = myDisplayType;
        }
    }
}

void DialogSections::onChanges(int changes) {
    if (changes & (VCM_NOTES_CHANGED | VCM_CHART_CHANGED | VCM_FILE_CHANGED |
                   VCM_SELECTION_CHANGED | VCM_CHART_PROPERTIES_CHANGED)) {
        myUpdateWidgets();
    }
}

void DialogSections::onTick() {
    myUpdateWidgets();
    EditorDialog::onTick();
}

void DialogSections::setFocus(const char* name) {
    if (!name || name[0] == '\0' || std::strcmp(name, "initial") == 0) {
        EditorDialog::setFocus(name);
        return;
    }

    // Expected format: "<sectionId>:<field>", where field is "",
    // "shift", "cropStart", or "cropEnd".
    char* end = nullptr;
    long id = std::strtol(name, &end, 10);
    if (end == name || id < 0) {
        EditorDialog::setFocus(name);
        return;
    }

    mySetSelected(static_cast<int>(id));
    myLoadedUiId = -2;
    myLoadedColorId = -2;
    myUpdateWidgets();

    if (*end == ':') {
        const char* field = end + 1;
        if (std::strcmp(field, "shift") == 0 && myShiftStepsSpin) {
            myShiftStepsSpin->setFocus();
        } else if (std::strcmp(field, "cropStart") == 0 && myCropStartSpin) {
            myCropStartSpin->setFocus();
        } else if (std::strcmp(field, "cropEnd") == 0 && myCropEndSpin) {
            myCropEndSpin->setFocus();
        }
    }
}

void DialogSections::myOnModsChanged() { myApplyMods(); }

void DialogSections::myOnCropQuantChanged() {
    if (gSectionMan && gChart && gChart->isOpen()) {
        if (const Section* t = myTargetSection()) {
            if (gSectionMan->isPreviewing() || !t->isBase) {
                gSectionMan->setCopyCropQuant(
                    gSectionMan->isPreviewing() ? -1 : t->id,
                    QuantFromIndex(myCropQuant));
            }
        }
    }
    myReloadTargetUI();
}

void DialogSections::myToggleMirrorH() {
    if (!gSectionMan->isPreviewing() && gSectionMan->getSelection().size() > 1) {
        gSectionMan->toggleMirror(gSectionMan->getSelection(), false);
        myUpdateWidgets();
        return;
    }
    myMirrorH = !myMirrorH;
    myMirrorHBtn->setPressed(myMirrorH);
    myApplyMods();
}

void DialogSections::myToggleMirrorV() {
    if (!gSectionMan->isPreviewing() && gSectionMan->getSelection().size() > 1) {
        gSectionMan->toggleMirror(gSectionMan->getSelection(), true);
        myUpdateWidgets();
        return;
    }
    myMirrorV = !myMirrorV;
    myMirrorVBtn->setPressed(myMirrorV);
    myApplyMods();
}

void DialogSections::myOnDisplayTypeChanged() { myUpdateWidgets(); }

void DialogSections::mySetSelected(int id) {
    mySelectedSectionId = id;
    if (gSectionMan) gSectionMan->select(id);
}

void DialogSections::myJumpToSection(int id) {
    if (!gSectionMan) return;
    const Section* s = gSectionMan->findSection(id);
    if (!s) return;
    gView->setCursorRow(SectionActiveRange(*s).first);
    mySetSelected(id);
    myUpdateWidgets();
}

// A click on a list row: Ctrl toggles, Shift selects a range.
void DialogSections::mySelectSection(int id) {
    if (!gSectionMan) return;
    const int keys = gSystem->getKeyFlags();
    std::set<int> ids = gSectionMan->getSelection();
    int primary = gSectionMan->getPrimarySelection();
    if (keys & Keyflag::CTRL) {
        if (ids.count(id)) {
            ids.erase(id);
        } else {
            ids.insert(id);
            primary = id;
        }
    } else if ((keys & Keyflag::SHIFT) && primary >= 0) {
        ids = myGroupList->idsBetween(primary, id);
    } else {
        ids = {id};
        primary = id;
    }
    gSectionMan->setSelection(ids, primary);
    myLoadedUiId = -2;
    myLoadedColorId = -2;
    myUpdateWidgets();
}

void DialogSections::myToggleSectionMirror(int args) {
    int id = args >> 1;
    bool v = (args & 1) != 0;
    if (!gSectionMan) return;
    const Section* s = gSectionMan->findSection(id);
    if (!s || s->isBase) return;
    if (gSectionMan->isSelected(id) && gSectionMan->getSelection().size() > 1) {
        gSectionMan->toggleMirror(gSectionMan->getSelection(), v);
        myUpdateWidgets();
        return;
    }
    mySetSelected(id);
    SectionMods m = s->mods;
    if (v) {
        m.mirrorV = !m.mirrorV;
    } else {
        m.mirrorH = !m.mirrorH;
    }
    gSectionMan->modifyCopy(id, m);
    myLoadedUiId = -2;
    myUpdateWidgets();
}

void DialogSections::myFocusShift(int id) {
    mySetSelected(id);
    myUpdateWidgets();
    if (myShiftStepsSpin) myShiftStepsSpin->setFocus();
}

void DialogSections::myFocusCropStart(int id) {
    mySetSelected(id);
    myUpdateWidgets();
    if (myCropStartSpin) myCropStartSpin->setFocus();
}

void DialogSections::myFocusCropEnd(int id) {
    mySetSelected(id);
    myUpdateWidgets();
    if (myCropEndSpin) myCropEndSpin->setFocus();
}

void DialogSections::myRenameChanged() {
    if (!gSectionMan || mySelectedSectionId < 0) return;
    gSectionMan->renameSection(mySelectedSectionId, myRenameText);
}

void DialogSections::myColorChanged() {
    if (mySyncingColor || !gSectionMan || mySelectedSectionId < 0) return;
    float a = (myColA <= 0.0f) ? 1.0f : myColA;
    uint32_t c = ToColor32(myColR, myColG, myColB, a);
    gSectionMan->setSectionColor(mySelectedSectionId, c);
    for (int id : gSectionMan->getSelection()) {
        gSectionMan->setSectionColor(id, c);
    }
    myLoadedColorId = mySelectedSectionId;
    myLoadedColor = c;
}

void DialogSections::myCreateBase() {
    if (!gSectionMan || gChart->isClosed()) return;
    auto r = gSelection->getSelectedRegion();
    if (r.isEmpty() || r.endRow <= r.beginRow) {
        HudWarning("Select a region first.");
        return;
    }
    auto groups = gSectionMan->getGroups();
    int n = 1;
    while (true) {
        std::string name = "Section " + std::to_string(n);
        bool used = false;
        for (const auto& g : groups) {
            if (g.name == name) {
                used = true;
                break;
            }
        }
        if (!used) {
            int id = gSectionMan->createBase(r.beginRow, r.endRow, name);
            if (id > 0) {
                mySetSelected(id);
                myLoadedUiId = -2;
                myLoadedColorId = -2;
                myUpdateWidgets();
            }
            break;
        }
        ++n;
    }
}

void DialogSections::myCreateLabel() {
    if (!gSectionMan || gChart->isClosed()) return;
    auto r = gSelection->getSelectedRegion();
    if (r.isEmpty() || r.endRow <= r.beginRow) {
        HudWarning("Select a region first.");
        return;
    }
    int n = 1;
    for (const Section& s : gSectionMan->getSections()) {
        if (s.isLabel) ++n;
    }
    int id = gSectionMan->createLabel(r.beginRow, r.endRow,
                                      "Label " + std::to_string(n));
    if (id > 0) {
        mySetSelected(id);
        myLoadedUiId = -2;
        myLoadedColorId = -2;
        myUpdateWidgets();
    }
}

void DialogSections::myPlaceCopy() {
    if (!gSectionMan || gChart->isClosed()) return;
    const Section* sel = gSectionMan->findSection(mySelectedSectionId);
    if (!sel) return;
    int baseId = sel->isBase ? sel->id : sel->groupId;
    int row = gView->snapRow(gView->getCursorRow(), View::SNAP_CLOSEST);
    gSectionMan->previewPlaceCopy(baseId, row);
    myLoadedUiId = -2;
    myResetModsUI();
    myUpdateWidgets();
}

void DialogSections::myConfirmPreview() {
    if (!gSectionMan || !gSectionMan->isPreviewing()) return;
    const Section* p = gSectionMan->getPreviewCopy();
    int baseId = p ? p->groupId : -1;
    gSectionMan->previewConfirm();
    mySetSelected(baseId);
    myLoadedUiId = -2;
    myUpdateWidgets();
}

void DialogSections::myCancelPreview() {
    if (!gSectionMan || !gSectionMan->isPreviewing()) return;
    gSectionMan->previewCancel();
    myLoadedUiId = -2;
    myUpdateWidgets();
}

void DialogSections::myRevertSelected(){
    if(!gSectionMan||mySelectedSectionId<0) return;
    const Section* sel=gSectionMan->findSection(mySelectedSectionId);
    if(!sel||sel->isBase||!sel->hasAlt) return;
    NoteList selected; gSelection->getSelectedNotes(selected);
    if(selected.empty()){
        gSectionMan->revertAllAlts(sel->id);
        HudInfo("Reverted all alternate changes.");
    } else {
        auto ar=SectionActiveRange(*sel);
        int minR=ar.first, maxR=ar.first+ar.second;
        std::vector<Note> inRange;
        for(const Note& n : selected){
            int r=static_cast<int>(n.row);
            if(r>=minR&&r<maxR) inRange.push_back(n);
        }
        if(!inRange.empty()){
            gSectionMan->revertAltsForNotes(sel->id, inRange);
            HudInfo("Reverted alternate changes for selection.");
        } else {
            HudInfo("Selection has no alternate notes in this section.");
        }
    }
    myLoadedUiId=-2; myUpdateWidgets();
}

void DialogSections::myDeleteSelected() {
    if (!gSectionMan || mySelectedSectionId < 0) return;
    if (gSectionMan->isPreviewing()) gSectionMan->previewCancel();
    if (gSectionMan->getSelection().size() > 1) {
        gSectionMan->deleteSections(gSectionMan->getSelection());
    } else {
        gSectionMan->deleteSection(mySelectedSectionId);
    }
    mySelectedSectionId = -1;
    myLoadedUiId = -2;
    myLoadedColorId = -2;
    myUpdateWidgets();
}

void DialogSections::loadSettings(const XmrNode& o) {
    for (size_t i = 0; i < mySectionHeaders.size(); ++i) {
        std::string k = "section" + std::to_string(i);
        mySectionHeaders[i]->setCollapsed(o.get(k.c_str(), false));
    }
    myDisplayType = std::clamp(o.get("displayType", myDisplayType), 0, 2);
}

void DialogSections::saveSettings(XmrNode& o) const {
    for (size_t i = 0; i < mySectionHeaders.size(); ++i) {
        std::string k = "section" + std::to_string(i);
        o.addAttrib(k.c_str(), mySectionHeaders[i]->isCollapsed());
    }
    o.addAttrib("displayType", static_cast<long>(myDisplayType));
}

};  // namespace Vortex