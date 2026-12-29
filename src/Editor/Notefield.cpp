#include <Editor/Notefield.h>

#include <Core/Draw.h>
#include <Core/Gui.h>
#include <Core/GuiDraw.h>
#include <Core/ImageLoader.h>
#include <Core/QuadBatch.h>
#include <Core/Reference.h>
#include <Core/StringUtils.h>
#include <Core/Text.h>
#include <Core/Utils.h>
#include <Core/Xmr.h>

#include <Dialogs/Dialog.h>

#include <Editor/Action.h>
#include <Editor/Common.h>
#include <Editor/Editing.h>
#include <Editor/Editor.h>
#include <Editor/Menubar.h>
#include <Editor/Music.h>
#include <Editor/NotefieldPreview.h>
#include <Editor/Selection.h>
#include <Editor/TempoBoxes.h>
#include <Editor/TextOverlay.h>
#include <Editor/View.h>
#include <Editor/Waveform.h>

#include <Managers/ChartMan.h>
#include <Managers/MetadataMan.h>
#include <Managers/NoteskinMan.h>
#include <Managers/SectionMan.h>
#include <Managers/SimfileMan.h>
#include <Managers/StyleMan.h>
#include <Managers/TempoMan.h>

#include <Simfile/SegmentGroup.h>
#include <Simfile/TimingData.h>

#include <System/File.h>
#include <System/System.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace Vortex {

// ================================================================================================
// Shared hold-body drawing helpers.

void DrawHoldBody(QuadBatchT* batch, BatchSprite& body, int x, int y1, int y2) {
    if (body.height == 0) {
        int len = y2 - y1;
        int absLen = std::abs(len);
        int dir = (len < 0) ? -1 : 1;
        const int tileH = 64;
        for (int i = 0; i < absLen; i += tileH) {
            int chunk = std::min(tileH, absLen - i);
            int startY = y1 + (i * dir);
            body.draw(batch, x, startY, startY + (chunk * dir));
        }
    } else {
        body.draw(batch, x, y1, y2);
    }
}

void DrawHoldBody(QuadBatchTC* batch, BatchSprite& body, int x, int y1, int y2,
                  uint8_t alpha) {
    if (body.height == 0) {
        int len = y2 - y1;
        int absLen = std::abs(len);
        int dir = (len < 0) ? -1 : 1;
        const int tileH = 64;
        for (int i = 0; i < absLen; i += tileH) {
            int chunk = std::min(tileH, absLen - i);
            int startY = y1 + (i * dir);
            body.draw(batch, x, startY, startY + (chunk * dir), alpha);
        }
    } else {
        body.draw(batch, x, y1, y2, alpha);
    }
}

namespace {

// ================================================================================================
// Section helpers.

struct SecBtns {
    recti r[8];
    int action[8];
    int glyph[8];
    bool onLeft[8];
    int n = 0;
};

static void GetSectionLayoutBounds(int& outFieldX, int& outFieldW,
                                   int& outLabelH) {
    auto nf = gView->getNotefieldCoords();
    const int pad = gSystem->applyScaleFactor(6);
    outFieldX = nf.xl - pad;
    outFieldW = (nf.xr - nf.xl) + pad * 2;
    outLabelH = gSystem->applyScaleFactor(18);
}

static const Section* FindStickySection(
    const std::vector<const Section*>& secs, int viewTop, int labelH,
    int* outY) {
    const Section* stickySec = nullptr;
    int stickyY = viewTop;
    for (const Section* s : secs) {
        auto ar = SectionActiveRange(*s);
        int yStart = gView->rowToY(ar.first);
        int yEnd = gView->rowToY(ar.first + ar.second);
        int yMin = std::min(yStart, yEnd);
        int yMax = std::max(yStart, yEnd);
        if (yMin < viewTop && yMax > viewTop) {
            if (!stickySec || s->order > stickySec->order) {
                stickySec = s;
                stickyY = std::min(viewTop, yMax - labelH);
            }
        }
    }
    if (outY) *outY = stickyY;
    return stickySec;
}

static void SectionButtonRects(const Section& s, int fieldX, int fieldW, int y0,
                               int labelH, bool shiftHeld, SecBtns* out) {
    int iconW = gSystem->applyScaleFactor(18);
    int pad = gSystem->applyScaleFactor(4);
    out->n = 0;
    int rightCount =
        (s.isBase ? 0 : 5 + (s.hasAlt ? 1 : 0)) + (shiftHeld ? 1 : 0);
    int leftX = fieldX + pad;
    int x = fieldX + fieldW - pad - rightCount * iconW;
    auto push = [&](int action, int glyph, bool left) {
        int i = out->n++;
        out->action[i] = action;
        out->glyph[i] = glyph;
        out->onLeft[i] = left;
        if (left) {
            out->r[i] = {leftX, y0, iconW, labelH};
            leftX += iconW;
        } else {
            out->r[i] = {x, y0, iconW, labelH};
            x += iconW;
        }
    };
    if (s.isBase) {
        push(0, s.isLabel ? -2 : SEC_GLYPH_BASE, true);
    } else {
        push(0, SEC_GLYPH_MIRROR_H, false);
        push(1, SEC_GLYPH_MIRROR_V, false);
        push(2,
             s.mods.shiftSteps < 0 ? SEC_GLYPH_SHIFT_DOWN : SEC_GLYPH_SHIFT_UP,
             false);
        push(3, SEC_GLYPH_CROP_START, false);
        push(4, SEC_GLYPH_CROP_END, false);
        if (s.hasAlt) {
            push(5, shiftHeld ? SEC_GLYPH_REFRESH : SEC_GLYPH_MODIFIED, false);
        }
    }
    if (shiftHeld) push(6, -1, false);
}

static void OpenSectionsAndSelect(int id, const char* field) {
    gEditor->openDialog(DIALOG_SECTIONS);
    std::string focus = std::to_string(id) + ":" + (field ? field : "");
    gEditor->setDialogFocus(DIALOG_SECTIONS, focus.c_str());
}

static void DoSectionButton(const Section& s, int action) {
    if (s.id != -1 && action != 6) gSectionMan->select(s.id);
    if (action == 6) {
        if (s.id == -1) {
            gSectionMan->previewCancel();
        } else {
            gSectionMan->deleteSection(s.id);
        }
        return;
    }
    if (s.isBase) {
        OpenSectionsAndSelect(s.id, "");
        return;
    }
    switch (action) {
        case 0: {
            SectionMods m = s.mods;
            m.mirrorH = !m.mirrorH;
            if (s.id == -1) {
                gSectionMan->previewUpdateCopy(-1, m);
            } else {
                gSectionMan->modifyCopy(s.id, m);
            }
            break;
        }
        case 1: {
            SectionMods m = s.mods;
            m.mirrorV = !m.mirrorV;
            if (s.id == -1) {
                gSectionMan->previewUpdateCopy(-1, m);
            } else {
                gSectionMan->modifyCopy(s.id, m);
            }
            break;
        }
        case 2:
            OpenSectionsAndSelect(s.id, "shift");
            break;
        case 3:
            OpenSectionsAndSelect(s.id, "cropStart");
            break;
        case 4:
            OpenSectionsAndSelect(s.id, "cropEnd");
            break;
        case 5: {
            auto transformAltNote = [&](const Note& src, Note* out) -> bool {
                return gSectionMan->transformNoteForCopy(s.id, src, out);
            };

            bool sh = (gSystem->getKeyFlags() & Keyflag::SHIFT) != 0;
            if (sh) {
                NoteList selected;
                gSelection->getSelectedNotes(selected);
                if (selected.empty()) {
                    gSectionMan->revertAllAlts(s.id);
                    HudInfo("Reverted all alternate changes.");
                } else {
                    auto ar = SectionActiveRange(s);
                    int minR = ar.first;
                    int maxR = ar.first + ar.second;
                    std::vector<Note> inRange;
                    for (const Note& n : selected) {
                        int r = static_cast<int>(n.row);
                        if (r >= minR && r < maxR) inRange.push_back(n);
                    }
                    if (!inRange.empty()) {
                        gSectionMan->revertAltsForNotes(s.id, inRange);
                        HudInfo("Reverted alternate changes for selection.");
                    } else {
                        HudInfo("Selection has no alternate notes here.");
                    }
                }
            } else {
                NoteList altNotes;
                for (const auto& ap : s.alt) {
                    if (!ap.isAdd) continue;
                    Note n;
                    if (!transformAltNote(ap.note, &n)) continue;
                    altNotes.append(n);
                }
                if (!altNotes.empty()) {
                    gNotes->select(SELECT_SET, altNotes.begin(),
                                   altNotes.size(), true);
                    HudInfo("Selected %i alternate note(s).",
                            altNotes.size());
                } else {
                    HudInfo("No alternate notes in this section.");
                }
            }
            break;
        }
    }
}

static void GatherSectionsWithPreview(std::vector<const Section*>& out) {
    out.clear();
    if (!gSectionMan) return;
    for (const Section& s : gSectionMan->getSections()) out.push_back(&s);
    if (gSectionMan->isPreviewing()) {
        if (const Section* p = gSectionMan->getPreviewCopy()) out.push_back(p);
    }
}

// ================================================================================================
// Misc helpers.

static int RoundUp(int value, int multiple) {
    return ((value + multiple - 1) / multiple) * multiple;
}

struct TweakInfoBox : public InfoBox {
    void draw(recti r) override;
    int height() override { return gSystem->applyScaleFactor(100); }
};

struct DrawPosHelper {
    DrawPosHelper()
        : tracker(gTempo->getTimingData()),
          baseY(gView->offsetToY(0)),
          deltaY(gView->getPixPerOfs()) {
        if (gView->isTimeBased()) {
            advanceFunc = TimeBasedAdvance;
            getFunc = TimeBasedGet;
        } else {
            advanceFunc = RowBasedAdvance;
            getFunc = RowBasedGet;
        }
    }

    inline int advance(int row) { return advanceFunc(this, row); }
    inline int get(int row, double time) const {
        return getFunc(this, row, time);
    }

    static int RowBasedAdvance(DrawPosHelper* dp, int row) {
        return static_cast<int>(dp->baseY +
                                dp->deltaY * static_cast<double>(row));
    }
    static int RowBasedGet(const DrawPosHelper* dp, int row, double time) {
        return static_cast<int>(dp->baseY + dp->deltaY * row);
    }
    static int TimeBasedAdvance(DrawPosHelper* dp, int row) {
        return static_cast<int>(dp->baseY +
                                dp->deltaY * dp->tracker.advance(row));
    }
    static int TimeBasedGet(const DrawPosHelper* dp, int row, double time) {
        return static_cast<int>(dp->baseY + dp->deltaY * time);
    }

    typedef int (*AdvanceFunc)(DrawPosHelper*, int);
    typedef int (*GetFunc)(const DrawPosHelper*, int, double);

    double baseY, deltaY;
    TempoTimeTracker tracker;
    AdvanceFunc advanceFunc;
    GetFunc getFunc;
};

};  // anonymous namespace

// ================================================================================================
// NotefieldImpl :: member data.

struct NotefieldImpl : public Notefield {
    Texture mySongBg;
    Texture mySelectionTex;
    Texture mySnapIconsTex;
    Texture myTempoIconsTex;
    Texture myNoteLabelsTex;

    BatchSprite mySnapIcons[NUM_SNAP_TYPES];
    BatchSprite myNoteLabels[2];

    Reference<TweakInfoBox> myTweakInfoBox;

    uint32_t mySongBgColor;
    int myBgBrightness;
    int myScale;
    int myShiftDragSectionId = 0;  // 0 = none; -1 is the preview.

    int myColX[SIM_MAX_COLUMNS], myCX, myX, myY, myW;
    double myFirstVisibleTor, myLastVisibleTor;

    bool myShowWaveform;
    bool myShowBeatLines;
    bool myShowBeatLinesSnap;
    bool myShowBeatLinesColor;
    bool myShowBeatLinesHover;
    bool myVisualSyncBeatlines;
    bool myShowNotes;
    bool myShowSongPreview;
    bool myShowCandleLabels;
    bool myShowCandleNotes;
    bool myShowFacing;

    struct CandleHitRect {
        int row;
        recti rect;
    };
    std::vector<CandleHitRect> myCandleHitRects;

    // ============================================================================================
    // NotefieldImpl :: constructor and destructor.

    ~NotefieldImpl() = default;

    NotefieldImpl() {
        mySongBgColor = RGBAtoColor32(255, 255, 255, 255);
        myBgBrightness = 50;

        myShowWaveform = true;
        myShowBeatLines = true;
        myShowBeatLinesSnap = false;
        myShowBeatLinesColor = false;
        myShowBeatLinesHover = false;
        myVisualSyncBeatlines = false;
        myShowNotes = true;
        myShowSongPreview = false;
        myShowCandleLabels = true;
        myShowCandleNotes = false;
        myShowFacing = true;

        mySelectionTex = Texture("assets/selection box.png", true);
        mySnapIconsTex = Texture("assets/icons snap.png", false);
        myNoteLabelsTex = Texture("assets/note labels.png", false);

        BatchSprite::init(mySnapIcons, NUM_SNAP_TYPES, 4, 4, 32, 32);
        BatchSprite::init(myNoteLabels, 2, 2, 1, 32, 32);
    }

    // ============================================================================================
    // NotefieldImpl :: load / save settings.

    void loadSettings(XmrNode& settings) {
        XmrNode* notefield = settings.child("notefield");
        if (notefield) {
            notefield->get("showWaveform", &myShowWaveform);
            notefield->get("showBeatLines", &myShowBeatLines);
            notefield->get("showBeatLinesSnap", &myShowBeatLinesSnap);
            notefield->get("showBeatLinesColor", &myShowBeatLinesColor);
            notefield->get("showBeatLinesHover", &myShowBeatLinesHover);
            notefield->get("showNotes", &myShowNotes);
            notefield->get("showCandleLabels", &myShowCandleLabels);
            notefield->get("showCandleNotes", &myShowCandleNotes);
            notefield->get("showFacing", &myShowFacing);
        }
    }

    void saveSettings(XmrNode& settings) override {
        XmrNode* notefield = settings.child("notefield");
        if (!notefield) notefield = settings.addChild("notefield");

        notefield->addAttrib("showWaveform", myShowWaveform);
        notefield->addAttrib("showBeatLines", myShowBeatLines);
        notefield->addAttrib("showBeatLinesSnap", myShowBeatLinesSnap);
        notefield->addAttrib("showBeatLinesColor", myShowBeatLinesColor);
        notefield->addAttrib("showBeatLinesHover", myShowBeatLinesHover);
        notefield->addAttrib("showNotes", myShowNotes);
        notefield->addAttrib("showCandleLabels", myShowCandleLabels);
        notefield->addAttrib("showCandleNotes", myShowCandleNotes);
        notefield->addAttrib("showFacing", myShowFacing);
    }

    // ============================================================================================
    // NotefieldImpl :: member functions.

    void onChanges(int changes) override {
        if (changes & VCM_BACKGROUND_PATH_CHANGED) {
            mySongBg = Texture();
            std::string filename;
            if (gSimfile->isOpen()) {
                filename = gSimfile->get()->background;
            }
            if (filename.length()) {
                fs::path path = utf8ToPath(gSimfile->getDir());
                path.append(stringToUtf8(filename));
                ImageLoader::Data img =
                    ImageLoader::load(path, ImageLoader::RGBA);
                if (img.pixels == nullptr) {
                    HudWarning("Could not open \"%s\".", filename.c_str());
                } else {
                    const uint8_t* src = img.pixels;
                    int64_t rsum = 0, gsum = 0, bsum = 0;
                    int numPixels = img.width * img.height;
                    for (int i = 0; i < numPixels; ++i) {
                        rsum += src[0];
                        gsum += src[1];
                        bsum += src[2];
                        src += 4;
                    }
                    int r = static_cast<int>(0.5f * static_cast<float>(rsum) /
                                             static_cast<float>(numPixels));
                    int g = static_cast<int>(0.5f * static_cast<float>(gsum) /
                                             static_cast<float>(numPixels));
                    int b = static_cast<int>(0.5f * static_cast<float>(bsum) /
                                             static_cast<float>(numPixels));
                    mySongBgColor = RGBAtoColor32(r, g, b, 255);
                    mySongBg = Texture(img.width, img.height, img.pixels, false,
                                       Texture::RGBA);
                    ImageLoader::release(img);
                }
            }
        }
        if (changes & (VCM_ZOOM_CHANGED | VCM_MUSIC_IS_LOADED)) {
            gWaveform->clearBlocks();
        }
        if (changes & (VCM_CHART_CHANGED | VCM_NOTES_CHANGED |
                       VCM_TEMPO_CHANGED | VCM_FILE_CHANGED)) {
            if (gChart && (myShowCandleLabels || myShowCandleNotes || myShowFacing)) {
                gChart->updateCandles();
            }
        }
    }

    void setBgAlpha(int percent) override {
        percent = std::clamp(percent, 0, 100);
        if (myBgBrightness != percent) {
            myBgBrightness = percent;
            HudNote("BG Brightness: %i%%", percent);
        }
    }

    int getBgAlpha() override { return myBgBrightness; }

    // ============================================================================================
    // NotefieldImpl :: section hit-testing.

    bool getSectionCropEdgeAt(int x, int y, int* outSectionId,
                              bool* outStart) override {
        if (!gSectionMan || gChart->isClosed() || !gNotes) return false;
        auto nf = gView->getNotefieldCoords();
        const int hx0 = nf.xl - gSystem->applyScaleFactor(16);
        const int hx1 = nf.xl;
        const int hxR0 = nf.xr;
        const int hxR1 = nf.xr + gSystem->applyScaleFactor(16);
        if (x < hx0 || x > hxR1) return false;

        const bool inHandleX =
            (x >= hx0 && x <= hx1) || (x >= hxR0 && x <= hxR1);

        auto noteBlocks = [&](int row) {
            if (inHandleX) return false;
            int numCols = gStyle ? gStyle->getNumCols() : 0;
            if (numCols <= 0) return false;
            int best = 0, bestD = INT_MAX;
            for (int c = 0; c < numCols; ++c) {
                int d = std::abs(x - gView->columnToX(c));
                if (d < bestD) { bestD = d; best = c; }
            }
            int spacing = (numCols > 1)
                              ? std::abs(gView->columnToX(1) -
                                         gView->columnToX(0))
                              : gSystem->applyScaleFactor(
                                    gView->applyZoom(64));
            int halfGlyph =
                std::max(6, spacing / 2 - gSystem->applyScaleFactor(4));
            if (bestD > halfGlyph) return false;
            return gNotes->getNoteIntersecting(row, best) != nullptr;
        };

        const int edgeSize = gSystem->applyScaleFactor(8);

        auto test = [&](const Section& s, int id) -> bool {
            auto ar = SectionActiveRange(s);
            int yStart = gView->rowToY(ar.first);
            int yEnd = gView->rowToY(ar.first + ar.second);
            if (yStart > yEnd) std::swap(yStart, yEnd);

            // Top edge band: strictly inside the section, starting at yStart.
            // Base sections can now be dragged from the top too.
            if (y >= yStart && y <= yStart + edgeSize &&
                !noteBlocks(ar.first)) {
                *outSectionId = id;
                *outStart = true;
                return true;
            }
            // Bottom edge band: strictly inside, exclusive of the boundary row.
            if (y >= yEnd - edgeSize && y < yEnd &&
                !noteBlocks(ar.first + ar.second)) {
                *outSectionId = id;
                *outStart = false;
                return true;
            }
            return false;
        };

        if (gSectionMan->isPreviewing()) {
            const Section* p = gSectionMan->getPreviewCopy();
            if (p && test(*p, -1)) return true;
        }

        std::vector<const Section*> secs;
        for (const Section& s : gSectionMan->getSections()) secs.push_back(&s);
        std::sort(secs.begin(), secs.end(),
                  [](const Section* a, const Section* b) {
                      return a->order > b->order;
                  });
        for (const Section* s : secs) {
            if (test(*s, s->id)) return true;
        }
        return false;
    }

    bool clickSectionButton(int x, int y) override {
        if (!gSectionMan || gChart->isClosed()) return false;
        int fieldX = 0, fieldW = 0, labelH = 0;
        GetSectionLayoutBounds(fieldX, fieldW, labelH);
        
        const recti viewRect = gView->getRect();
        const int viewTop = viewRect.y;
        const int viewBottom = viewTop + gView->getHeight();
        
        std::vector<const Section*> secs;
        for (const Section& s : gSectionMan->getSections()) secs.push_back(&s);

        GatherSectionsWithPreview(secs);
        bool shiftHeld = (gSystem->getKeyFlags() & Keyflag::SHIFT) != 0;
        
        int stickyY = viewTop;
        const Section* stickySec =
            FindStickySection(secs, viewTop, labelH, &stickyY);

        std::sort(secs.begin(), secs.end(),
                  [](const Section* a, const Section* b) {
                      return a->order > b->order;
                  });
        for (const Section* s : secs) {
            if (s == stickySec) continue;
            auto ar = SectionActiveRange(*s);
            int yMin = std::min(gView->rowToY(ar.first),
                                gView->rowToY(ar.first + ar.second));
            if (yMin < viewTop || yMin >= viewBottom) continue;
            SecBtns b;
            SectionButtonRects(*s, fieldX, fieldW, yMin, labelH, shiftHeld, &b);
            for (int i = 0; i < b.n; ++i) {
                if (IsInside(b.r[i], x, y)) {
                    if (b.action[i] == 2) continue; // let View start shift drag
                    DoSectionButton(*s, b.action[i]);
                    return true;
                }
            }
        }

        if (stickySec) {
            SecBtns b;
            SectionButtonRects(*stickySec, fieldX, fieldW, stickyY, labelH, shiftHeld, &b);
            for (int i = 0; i < b.n; ++i) {
                if (IsInside(b.r[i], x, y)) {
                    if (b.action[i] == 2) continue;
                    DoSectionButton(*stickySec, b.action[i]);
                    return true;
                }
            }
        }
        return false;
    }

    bool getSectionShiftButtonAt(int x, int y, int* outSectionId) override {
        if (!gSectionMan || gChart->isClosed()) return false;
        int fieldX = 0, fieldW = 0, labelH = 0;
        GetSectionLayoutBounds(fieldX, fieldW, labelH);
   
        const recti viewRect = gView->getRect();
        const int viewTop = viewRect.y;
        const int viewBottom = viewTop + gView->getHeight();
   
        std::vector<const Section*> secs;
        for (const Section& s : gSectionMan->getSections()) secs.push_back(&s);

        GatherSectionsWithPreview(secs);
        bool shiftHeld = (gSystem->getKeyFlags() & Keyflag::SHIFT) != 0;
   
        int stickyY = viewTop;
        const Section* stickySec =
            FindStickySection(secs, viewTop, labelH, &stickyY);
   
        std::sort(secs.begin(), secs.end(),
                  [](const Section* a, const Section* b) {
                      return a->order > b->order;
                  });
        auto testSec = [&](const Section* s, int labelY) -> bool {
            if (s->isBase) return false;
            SecBtns b;
            SectionButtonRects(*s, fieldX, fieldW, labelY, labelH, shiftHeld, &b);
            for (int i = 0; i < b.n; ++i) {
                if (b.action[i] == 2 && IsInside(b.r[i], x, y)) {
                    if (outSectionId) *outSectionId = s->id;
                    return true;
                }
            }
            return false;
        };
   
        for (const Section* s : secs) {
            if (s == stickySec) continue;
            auto ar = SectionActiveRange(*s);
            int yMin = std::min(gView->rowToY(ar.first),
                                gView->rowToY(ar.first + ar.second));
            if (yMin < viewTop || yMin >= viewBottom) continue;
            if (testSec(s, yMin)) return true;
        }
        if (stickySec && testSec(stickySec, stickyY)) return true;
        return false;
    }
   
    // Places the three buttons in the region's top right corner, staying on screen
    // while any of the region is visible.
    bool getRegionButtonRects(recti (&out)[3]) {
        if (!gSelection || gChart->isClosed()) return false;
        SelectionRegion r = gSelection->getSelectedRegion();
        if (r.isEmpty() || r.endRow <= r.beginRow) return false;

        int fieldX = 0, fieldW = 0, labelH = 0;
        GetSectionLayoutBounds(fieldX, fieldW, labelH);
        const int viewTop = gView->getRect().y;
        const int viewBottom = viewTop + gView->getHeight();
        int y0 = gView->rowToY(r.beginRow), y1 = gView->rowToY(r.endRow);
        if (std::max(y0, y1) < viewTop || std::min(y0, y1) >= viewBottom) {
            return false;
        }
        int y = std::max(viewTop, std::min(y0, y1));
        int w = gSystem->applyScaleFactor(18);
        // The same right edge as the region highlight.
        int x = gView->getReceptorCoords().xr - 3 * w;
        for (int i = 0; i < 3; ++i) out[i] = {x + i * w, y, w, labelH};
        return true;
    }

    int getRegionButtonAt(int x, int y) override {
        recti r[3];
        if (!getRegionButtonRects(r)) return 0;
        for (int i = 0; i < 3; ++i) {
            if (IsInside(r[i], x, y)) return i + 1;
        }
        return 0;
    }

    void drawRegionButtons() {
        recti r[3];
        if (!getRegionButtonRects(r)) return;
        const int glyphs[3] = {SEC_GLYPH_MIRROR_H, SEC_GLYPH_MIRROR_V,
                               SEC_GLYPH_SHIFT_UP};
        const char* tips[3] = {"Mirror region horizontally",
                               "Mirror region vertically",
                               "Drag up or down to shift the region's notes"};
        Draw::fill({r[0].x, r[0].y, r[2].x + r[2].w - r[0].x, r[0].h},
                   RGBAtoColor32(60, 110, 60, 220));
        vec2i mpos = gSystem->getMousePos();
        TextStyle ts;
        ts.textColor = Colors::white;
        ts.textFlags = Text::MARKUP;  // Turns the glyph tags into icons.
        for (int i = 0; i < 3; ++i) {
            if (IsInside(r[i], mpos.x, mpos.y)) {
                Draw::fill(r[i], Color32a(Colors::white, 60));
                gSystem->setCursor(Cursor::HAND);
                GuiMain::setTooltip(tips[i]);
            }
            std::string icon = SectionGlyphTag(glyphs[i]);
            Text::arrange(Text::MC, ts, icon.c_str());
            Text::draw(vec2i{r[i].x + r[i].w / 2, r[i].y + r[i].h / 2});
        }
    }

    int getSectionTitleAt(int x, int y) override {
        if (!gSectionMan || gChart->isClosed()) return -1;
        int fieldX = 0, fieldW = 0, labelH = 0;
        GetSectionLayoutBounds(fieldX, fieldW, labelH);
        if (x < fieldX || x >= fieldX + fieldW) return -1;

        const recti viewRect = gView->getRect();
        const int viewTop = viewRect.y;
        const int viewBottom = viewTop + gView->getHeight();

        std::vector<const Section*> secs;
        for (const Section& s : gSectionMan->getSections()) secs.push_back(&s);
        std::sort(secs.begin(), secs.end(),
                  [](const Section* a, const Section* b) {
                      return a->order > b->order;
                  });
        int stickyY = viewTop;
        const Section* sticky =
            FindStickySection(secs, viewTop, labelH, &stickyY);

        for (const Section* s : secs) {
            auto ar = SectionActiveRange(*s);
            int labelY = std::min(gView->rowToY(ar.first),
                                  gView->rowToY(ar.first + ar.second));
            if (s == sticky) {
                labelY = stickyY;
            } else if (labelY < viewTop || labelY >= viewBottom) {
                continue;
            }
            if (y >= labelY && y < labelY + labelH) return s->id;
        }
        return -1;
    }

    int getSectionAreaAt(int x, int y) override {
        if (!gSectionMan || gChart->isClosed()) return -1;
        int fieldX = 0, fieldW = 0, labelH = 0;
        GetSectionLayoutBounds(fieldX, fieldW, labelH);
        if (x < fieldX || x >= fieldX + fieldW) return -1;

        const Section* top = nullptr;
        for (const Section& s : gSectionMan->getSections()) {
            auto ar = SectionActiveRange(s);
            int y0 = gView->rowToY(ar.first);
            int y1 = gView->rowToY(ar.first + ar.second);
            if (y < std::min(y0, y1) || y >= std::max(y0, y1)) continue;
            if (!top || s.order > top->order) top = &s;
        }
        return top ? top->id : 0;
    }

    void setActiveShiftDrag(int sectionId) override {
        myShiftDragSectionId = sectionId;
    }

    // ============================================================================================
    // NotefieldImpl :: drawing routines.

    void draw() override {
        myScale = gSystem->applyScaleFactor(gView->getNoteScale());
        bool drawWaveform = myShowWaveform && gView->isTimeBased();

        // Update the tweak info box if necessary.
        TempoMan::TweakMode mode = gTempo->getTweakMode();
        if (mode == TempoMan::TWEAK_NONE &&
            static_cast<TweakInfoBox*>(myTweakInfoBox)) {
            myTweakInfoBox.destroy();
        } else if (mode != TempoMan::TWEAK_NONE &&
                   !static_cast<TweakInfoBox*>(myTweakInfoBox)) {
            myTweakInfoBox.create();
        }

        BatchSprite::setScale(myScale);

        // Calculate the x-position of each note column.
        auto noteskin = gNoteskin->get();
        if (noteskin) {
            for (int c = 0; c < gStyle->getNumCols(); ++c) {
                myColX[c] = gView->columnToX(c);
            }
            for (int c = gStyle->getNumCols(); c < SIM_MAX_COLUMNS; ++c) {
                myColX[c] = 0;
            }
        }

        auto coords = gView->getNotefieldCoords();
        myX = coords.xl, myY = coords.y;
        myCX = coords.xc;
        myW = coords.xr - coords.xl;

        // Determine the first and last time/row visible on screen.
        myFirstVisibleTor = gView->yToOffset(-20);
        myLastVisibleTor = gView->yToOffset(gView->getHeight() + 20);
        if (myFirstVisibleTor > myLastVisibleTor) {
            std::swap(myFirstVisibleTor, myLastVisibleTor);
        }

        drawBackground();

        gNotefieldPreview->draw();

        if (myShowBeatLines || myVisualSyncBeatlines) drawBeatLines();
        if (drawWaveform) gWaveform->drawPeaks();
        if (gTempoBoxes->hasShowBoxes()) drawStopsAndWarps();

        drawReceptors();
        if (gChart->isOpen() && gSectionMan) {
            drawSections();
            const Section* preview = gSectionMan->getPreviewCopy();
            if (preview) drawPreviewSection(*preview);
            drawSectionLabels();
            drawRegionButtons();
        }
        drawSnapDiamonds();

        if (gChart->isOpen()) {
            if (myShowNotes) {
                drawNotes();
                if (gSectionMan && gSectionMan->isPreviewing()) {
                    drawPreviewNotes();
                }
            }
            if (!gMusic->isPaused()) drawReceptorGlow();
            if (myShowCandleLabels || myShowCandleNotes) drawCandles();
            if (myShowFacing) drawFacingIndicator();
        }

        if (myShowSongPreview) drawSongPreviewArea();

        gEditing->drawGhostNotes();

        gTempoBoxes->draw();

        gSelection->drawRegionSelection();
        gSelection->drawSelectionBox();
    }

    void drawBackground() {
        recti view = gView->getRect();

        // Background image.
        auto style =
            static_cast<BackgroundStyle>(gEditor->getBackgroundStyle());
        if (mySongBg.handle() && myBgBrightness != 0) {
            recti r = view;
            vec2i size = mySongBg.size();
            if (style == BG_STYLE_LETTERBOX || style == BG_STYLE_CROP) {
                double bgRatio =
                    static_cast<double>(size.x) / static_cast<double>(size.y);
                double viewRatio =
                    static_cast<double>(r.w) / static_cast<double>(r.h);

                if ((bgRatio > viewRatio) == (style == BG_STYLE_LETTERBOX)) {
                    r.h = size.y * r.w / size.x;
                    r.y = view.h / 2 - r.h / 2;
                } else {
                    r.w = size.x * r.h / size.y;
                    r.x = view.w / 2 - r.w / 2;
                }
            }

            int alpha = myBgBrightness * 255 / 100;
            if (style == BG_STYLE_LETTERBOX) {
                mySongBgColor = Color32a(mySongBgColor, alpha);
                Draw::fill(view, mySongBgColor);
            }
            Draw::fill(r, Color32(alpha), mySongBg.handle());
        }

        // Faded notefield overlay.
        if (myShowWaveform && gView->isTimeBased()) {
            gWaveform->drawBackground();
        } else {
            Draw::fill({myX, view.y, myW, view.h}, RGBAtoColor32(0, 0, 0, 128));
        }
    }

    void drawBeatLines() {
        Renderer::resetColor();
        Renderer::bindShader(Renderer::SH_COLOR);

        bool zoomedIn = (gView->getZoomLevel() >= 4);

        struct MeasureLabel {
            int measure, y;
        };
        std::vector<MeasureLabel> labels;

        int drawBeginRow = std::max(0, gView->offsetToRow(myFirstVisibleTor));
        int drawEndRow = std::min(gView->offsetToRow(myLastVisibleTor),
                                  gSimfile->getEndRow()) +
                         1;

        auto& sigs = gTempo->getTimingData().sigs;
        auto it = sigs.begin(), end = sigs.end();

        auto next = it + 1;
        while (next != end && next->row <= drawBeginRow) {
            it = next, ++next;
        }

        int measure = it->measure, row = it->row;
        if (drawBeginRow > row + it->rowsPerMeasure) {
            int skip = (drawBeginRow - it->row - it->rowsPerMeasure) /
                       it->rowsPerMeasure;
            measure += skip;
            row += skip * it->rowsPerMeasure;
        }

        auto batch = Renderer::batchC();
        uint32_t halfColor = ToColor32({1, 1, 1, 0.5f});
        uint32_t fullColor = myShowBeatLinesColor || myVisualSyncBeatlines
                                 ? ToRowTypeColor(0)
                                 : ToColor32({1, 1, 1, 0.7f});

        double snapStep =
            myShowBeatLinesSnap ||
                    (myVisualSyncBeatlines && gView->getSnapType() > ST_4TH)
                ? 192.0f / gView->getSnapQuant()
                : ROWS_PER_BEAT;

        DrawPosHelper drawPos;
        while (it != end && row < drawEndRow) {
            int endRow = drawEndRow;
            if (next != end) endRow = std::min(endRow, next->row);
            while (row < endRow) {
                int y = drawPos.advance(row);
                Draw::fill(&batch, {myX, y, myW, 1}, fullColor);
                labels.emplace_back(measure, y);

                if (zoomedIn) {
                    double beatRow = row + snapStep;
                    int measureEnd = row + it->rowsPerMeasure;
                    while (beatRow < measureEnd) {
                        if (beatRow > drawEndRow) break;

                        int r = static_cast<int>(round(beatRow));
                        uint32_t color =
                            myShowBeatLinesColor || myVisualSyncBeatlines
                                ? (ToRowTypeColor(ToRowType(r)) & halfColor)
                                : halfColor;

                        int y = drawPos.advance(r);
                        Draw::fill(&batch, {myX, y, myW, 1}, color);
                        beatRow += snapStep;
                    }
                }

                ++measure;
                row += it->rowsPerMeasure;
            }
            it = next;
            if (next == end) break;
            ++next;
        }

        if (myShowBeatLinesHover || myVisualSyncBeatlines) {
            int hoverRow = gView->getHoveredRow();
            if (hoverRow >= 0) {
                uint32_t hoverColor =
                    myShowBeatLinesColor
                        ? ToRowTypeColor(ToRowType(hoverRow)) & halfColor
                        : halfColor;
                int y = drawPos.get(hoverRow, gTempo->rowToTime(hoverRow));
                Draw::fill(&batch, {myX, y - 1, myW, 3}, hoverColor);
            }
        }

        batch.flush();

        TextStyle textStyle;
        int dist = gView->applyZoom(10) + 2;
        if (!zoomedIn) textStyle.fontSize = 9;
        for (const auto& label : labels) {
            std::string info = Str::val(label.measure);
            Text::arrange(Text::MR, textStyle, info.c_str());
            Text::draw(vec2i{myX - dist, label.y});
        }
    }

    // ============================================================================================
    // NotefieldImpl :: segments.

    bool validSegmentRegion(int& t, int& b, int viewTop, int viewBtm) {
        bool draw =
            (t > viewTop && t < viewBtm) || (b > viewTop && b < viewBtm) ||
            (t > viewTop && b < viewBtm) || (b > viewTop && t < viewBtm);
        if (draw) {
            t = std::clamp(t, viewTop, viewBtm);
            b = std::clamp(b, viewTop, viewBtm);
            return true;
        }
        return false;
    }

    void drawStopsAndWarps() {
        Renderer::resetColor();
        Renderer::bindShader(Renderer::SH_COLOR);

        double oy = gView->offsetToY(0.0);
        double dy = gView->getPixPerOfs();
        int viewTop = gView->getRect().y;
        int viewBtm = viewTop + gView->getHeight();

        auto& events = gTempo->getTimingData().events;
        auto batch = Renderer::batchC();
        if (gView->isTimeBased()) {
            for (const auto& event : events) {
                if (event.rowTime > event.time) {
                    int t = static_cast<int>(oy + dy * event.time);
                    int b = static_cast<int>(oy + dy * event.rowTime);
                    if (validSegmentRegion(t, b, viewTop, viewBtm)) {
                        uint32_t col = RGBAtoColor32(26, 128, 128, 128);
                        Draw::fill(&batch, {myX, t, myW, b - t}, col);
                    }
                }
                if (event.endTime > event.rowTime) {
                    int t = static_cast<int>(oy + dy * event.rowTime);
                    int b = static_cast<int>(oy + dy * event.endTime);
                    if (validSegmentRegion(t, b, viewTop, viewBtm)) {
                        uint32_t col = RGBAtoColor32(128, 128, 51, 128);
                        Draw::fill(&batch, {myX, t, myW, b - t}, col);
                    }
                }
            }
        } else {
            for (auto it = events.begin(), last = events.end() - 1; it < last;
                 ++it) {
                if (it->spr == 0.0) {
                    int t = static_cast<int>(oy + dy * it->row);
                    int b = static_cast<int>(oy + dy * (it + 1)->row);
                    if (validSegmentRegion(t, b, viewTop, viewBtm)) {
                        uint32_t col = RGBAtoColor32(128, 26, 51, 128);
                        Draw::fill(&batch, {myX, t, myW, b - t}, col);
                    }
                }
            }
        }
        batch.flush();
    }

    void drawReceptors() {
        const int cols = gStyle->getNumCols();

        if (gChart->isOpen()) {
            auto noteskin = gNoteskin->get();

            Renderer::resetColor();
            Renderer::bindShader(Renderer::SH_TEXTURE);
            Renderer::bindTexture(noteskin->recepTex.handle());

            double beat = gTempo->timeToBeat(gView->getCursorTime());
            float beatfrac = static_cast<float>(beat - floor(beat));
            uint8_t beatpulse = static_cast<uint8_t>(
                std::clamp(static_cast<int>((2 - beatfrac * 4) * 255), 0, 255));

            auto batch = Renderer::batchTC();
            for (int c = 0; c < cols; ++c) {
                noteskin->recepOff[c].draw(&batch, myColX[c], myY,
                                           static_cast<uint8_t>(255));
                noteskin->recepOn[c].draw(&batch, myColX[c], myY, beatpulse);
            }
            batch.flush();
        } else {
            auto c = gView->getReceptorCoords();
            Draw::fill({c.xl, c.y, c.xr - c.xl, 1}, Colors::white);
        }
    }

    void drawReceptorGlow() {
        if (gChart->isClosed()) return;

        auto noteskin = gNoteskin->get();
        const int numCols = gStyle->getNumCols();
        double time = gView->getCursorTime();
        auto prevNotes = gNotes->getNotesBeforeTime(time);

        Renderer::resetColor();
        Renderer::bindShader(Renderer::SH_TEXTURE);
        Renderer::bindTexture(noteskin->glowTex.handle());

        auto batch = Renderer::batchTC();
        for (int c = 0; c < numCols; ++c) {
            auto note = prevNotes[c];
            if (!note) continue;

            double lum = 1.5 - (time - note->endtime) * 6.0;
            uint8_t alpha = static_cast<uint8_t>(
                std::clamp(static_cast<int>(lum * 255.0), 0, 255));
            if (alpha > 0) {
                noteskin->recepGlow[c].draw(&batch, myColX[c], myY, alpha);
            }
        }
        batch.flush();
    }

    void drawSnapDiamonds() {
        SnapType snapType = gView->getSnapType();

        auto coords = gView->getReceptorCoords();
        int x[2] = {coords.xl, coords.xr};

        Renderer::resetColor();
        Renderer::bindShader(Renderer::SH_TEXTURE);
        Renderer::bindTexture(mySnapIconsTex.handle());

        auto batch = Renderer::batchT();
        for (int i = 0; i < 2; ++i) {
            int vx = x[i] + gView->applyZoom(i * 40 - 20);
            mySnapIcons[snapType].draw(&batch, vx, myY);
        }
        batch.flush();

        if (gView->getSnapType() != ST_NONE) {
            TextStyle textStyle;
            textStyle.fontSize = gView->getZoomLevel() >= 4 ? 11 : 9;

            std::string snap = Str::val(gView->getSnapQuant());

            for (int i = 0; i < 2; ++i) {
                int vx = x[i] + gView->applyZoom(i * 40 - 20);

                Text::arrange(Text::MC, textStyle, snap.c_str());
                Text::draw(vec2i{vx, myY - 1});
            }
        }
    }

    void drawNotes() {
        const int numCols = gStyle->getNumCols();
        const int signedScale = gView->hasReverseScroll() ? -myScale : myScale;
        const int maxY = gView->getHeight() + 32;
        const bool isPreview = !gMusic->isPaused() && gView->hasChartPreview();
        const double currentRow = gView->getCursorBeat() * ROWS_PER_BEAT;

        auto noteskin = gNoteskin->get();

        Renderer::resetColor();
        Renderer::bindShader(Renderer::SH_TEXTURE);
        Renderer::bindTexture(noteskin->noteTex.handle());

        int targetY = gView->getNotefieldCoords().y;

        auto batch = Renderer::batchT();
        DrawPosHelper drawPos;
        for (auto& note : *gNotes) {
            int y = drawPos.get(note.row, note.time);
            int by = (note.row == note.endrow)
                         ? y
                         : drawPos.get(note.endrow, note.endtime);

            if (isPreview && note.type != NOTE_MINE &&
                note.endrow < currentRow) {
                continue;
            }

            if (std::max(y, by) < -32 || std::min(y, by) > maxY) continue;

            int rowtype = ToRowType(note.row);
            int col = note.col, x = myColX[col];

            // Body and tail for holds.
            if (note.endrow > note.row) {
                int index = note.isRoll * numCols + col;

                auto& body = noteskin->holdBody[index];
                auto& tail = noteskin->holdTail[index];

                int bodyY = noteskin->holdY[index] * signedScale / 256;
                int tailH = tail.height * signedScale / 512;
                int tailEdgeY = by + bodyY;

                auto drawBody = [&](int headY) {
                    if (body.height == 0) {
                        int totalLen = headY - tailEdgeY;
                        int absLen = std::abs(totalLen);
                        if (absLen <= 0) return;
                        int dir = (totalLen > 0) ? 1 : -1;

                        double scaleF = std::abs(signedScale) / 256.0;
                        if (scaleF <= 0.0) return;
                        double tileScreenH = 64.0 * scaleF;
                        if (tileScreenH < 1.0) tileScreenH = 1.0;

                        double pos = 0.0;
                        int prevY = tailEdgeY;

                        while (true) {
                            double rem = absLen - pos;
                            if (rem <= 0.5) break;

                            if (rem >= tileScreenH - 1e-6) {
                                pos += tileScreenH;
                                int nextY = tailEdgeY + static_cast<int>(std::lround(pos * dir));
                                if ((dir > 0 && nextY > headY) || (dir < 0 && nextY < headY)) {
                                    nextY = headY;
                                }
                                body.draw(&batch, x, nextY, prevY);
                                prevY = nextY;
                            } else {
                                int nextY = headY;
                                int chunkScreen = std::abs(nextY - prevY);
                                double frac = (chunkScreen / scaleF) / 64.0;
                                if (frac > 1.0) frac = 1.0;

                                if (frac > 0.0) {
                                    BatchSprite tile = body;
                                    float f = static_cast<float>(frac);
                                    tile.uvs[0] = body.uvs[4] + (body.uvs[0] - body.uvs[4]) * f;
                                    tile.uvs[1] = body.uvs[5] + (body.uvs[1] - body.uvs[5]) * f;
                                    tile.uvs[2] = body.uvs[6] + (body.uvs[2] - body.uvs[6]) * f;
                                    tile.uvs[3] = body.uvs[7] + (body.uvs[3] - body.uvs[7]) * f;
                                    tile.draw(&batch, x, nextY, prevY);
                                }
                                break;
                            }
                        }
                    } else {
                        body.draw(&batch, x, headY, by + bodyY);
                    }
                };

                // Only show the part of the tail past the targets, and don't
                // show the arrow.
                if (isPreview && currentRow >= note.row &&
                    currentRow <= note.endrow) {
                    drawBody(targetY + bodyY);
                    tail.draw(&batch, x, by - tailH, by + tailH);
                    continue;
                } else {
                    drawBody(y + bodyY);
                    tail.draw(&batch, x, by - tailH, by + tailH);
                }
            }

            // Note sprite.
            switch (note.type) {
                case NOTE_STEP_OR_HOLD:
                case NOTE_ROLL:
                case NOTE_LIFT:
                case NOTE_FAKE: {
                    int index =
                        (note.player * numCols + note.col) * NUM_ROW_TYPES +
                        rowtype;
                    noteskin->note[index].draw(&batch, x, y);
                    break;
                }
                case NOTE_MINE: {
                    int index = note.player * numCols + note.col;
                    noteskin->mine[index].draw(&batch, x, y);
                    break;
                }
            }
        }
        batch.flush();

        // Draw indicator sprites for fake notes and lift notes.
        Renderer::bindTexture(myNoteLabelsTex.handle());
        batch = Renderer::batchT();
        for (auto& note : *gNotes) {
            if (note.type == NOTE_LIFT || note.type == NOTE_FAKE) {
                int y = drawPos.get(note.row, note.time);
                if (y < -32 || y > maxY) continue;
                int col = note.col, x = myColX[col];
                myNoteLabels[note.type == NOTE_FAKE].draw(&batch, x, y);
            }
        }
        batch.flush();

        // Draw selection boxes over the selected notes.
        Renderer::bindTexture(mySelectionTex.handle());
        batch = Renderer::batchT();
        BatchSprite select(mySelectionTex.size().x, mySelectionTex.size().y);
        for (auto& note : *gNotes) {
            if (note.isSelected) {
                int y = drawPos.get(note.row, note.time);
                if (y < -32 || y > maxY) continue;
                select.draw(&batch, myColX[note.col], y);
            }
        }
        batch.flush();
    }

    // ============================================================================================
    // NotefieldImpl :: sections.

    void drawSectionHandle(int x, int y, uint32_t color, bool isTop,
                           bool rightSide = false) {
        const int t = std::max(2, gSystem->applyScaleFactor(2));
        const int l = gSystem->applyScaleFactor(6);
        if (rightSide) {
            if (isTop) {
                Draw::fill({x - l, y, l, t}, color);
                Draw::fill({x - t, y, t, l}, color);
            } else {
                Draw::fill({x - l, y - t, l, t}, color);
                Draw::fill({x - t, y - l, t, l}, color);
            }
        } else {
            if (isTop) {
                Draw::fill({x, y, l, t}, color);
                Draw::fill({x, y, t, l}, color);
            } else {
                Draw::fill({x, y - t, l, t}, color);
                Draw::fill({x, y - l, t, l}, color);
            }
        }
    }

    void drawSectionLabel(const Section& s, int fieldX, int y, int labelH,
                          int fieldW) {
        Draw::fill({fieldX, y, fieldW, labelH}, Color32a(s.color, 40));
        bool shiftHeld = (gSystem->getKeyFlags() & Keyflag::SHIFT) != 0;
        SecBtns b;
        SectionButtonRects(s, fieldX, fieldW, y, labelH, shiftHeld, &b);

        int pad = gSystem->applyScaleFactor(6);
        int titleX = fieldX + pad;
        int rightLimit = fieldX + fieldW - pad;
        for (int i = 0; i < b.n; ++i) {
            if (b.onLeft[i]) {
                titleX = std::max(titleX, b.r[i].x + b.r[i].w + pad / 2);
            } else {
                rightLimit = std::min(rightLimit, b.r[i].x - pad);
            }
        }
        int titleW = std::max(4, rightLimit - titleX);

        // The preview copy isn't stored yet, so it takes its base's name.
        std::string title =
            gSectionMan->getDisplayName(s.id == -1 ? s.groupId : s.id);
        TextStyle ts;
        ts.textColor = Colors::white;
        ts.textFlags = Text::ELLIPSES;
        Text::arrange(Text::ML, ts, titleW, title.c_str());
        Text::draw(recti{titleX, y, titleW, labelH});

        vec2i mpos = gSystem->getMousePos();
        for (int i = 0; i < b.n; ++i) {
            bool isDelete = (b.action[i] == 6);
            bool active = !isDelete &&
                          ((b.action[i] == 0 && s.isBase) ||
                           (b.action[i] == 0 && s.mods.mirrorH) ||
                           (b.action[i] == 1 && s.mods.mirrorV) ||
                           (b.action[i] == 2 && s.mods.shiftSteps != 0) ||
                           (b.action[i] == 3 && s.mods.cropStart > 0) ||
                           (b.action[i] == 4 && s.mods.cropLength >= 0) ||
                           (b.action[i] == 5));
            bool draggingShift =
                (b.action[i] == 2 && myShiftDragSectionId == s.id);
            bool hovered = IsInside(b.r[i], mpos.x, mpos.y) || draggingShift;

            if (isDelete) {
                if (hovered) {
                    Draw::fill(b.r[i], RGBAtoColor32(220, 60, 60, 120));
                    Draw::outline(b.r[i], RGBAtoColor32(255, 130, 130, 200));
                    gSystem->setCursor(Cursor::HAND);
                }
                int crossSz = gSystem->applyScaleFactor(8);
                int cx = b.r[i].x + (b.r[i].w - crossSz) / 2;
                int cy = b.r[i].y + (b.r[i].h - crossSz) / 2;
                uint32_t col = hovered ? RGBAtoColor32(255, 160, 160, 255)
                                       : Color32a(Colors::white, 190);
                Draw::sprite(GuiDraw::getIcons().cross,
                             {cx, cy, crossSz, crossSz}, col);
                continue;
            }

            TextStyle gs;
            gs.textFlags = Text::MARKUP;
            if (!active && !draggingShift) {
                gs.textColor =
                    hovered ? Colors::white : Color32a(Colors::white, 45);
                gs.shadowColor = Colors::blank;
            } else {
                Draw::fill(b.r[i], Color32a(Colors::white, 40));
                gs.textColor = Colors::white;
            }
            if (hovered) {
                Draw::fill(b.r[i], Color32a(Colors::white, 30));
                Draw::outline(b.r[i], Color32a(Colors::white, 30));
                gSystem->setCursor(draggingShift ? Cursor::SIZE_NS
                                                 : Cursor::HAND);
            }

            // Glyph -2 is the plain "T" of a text label.
            std::string icon =
                b.glyph[i] == -2 ? "T" : SectionGlyphTag(b.glyph[i]);
            Text::arrange(Text::MC, gs, icon.c_str());
            Text::draw(vec2i{b.r[i].x + b.r[i].w / 2, b.r[i].y + b.r[i].h / 2});

            if (draggingShift) {
                int shown = -s.mods.shiftSteps;
                std::string label = (shown > 0 ? "+" : "") + std::to_string(shown);
                TextStyle vs;
                vs.textColor = Colors::white;
                vs.fontSize = 11;
                Text::arrange(Text::BC, vs, label.c_str());
                vec2i sz = Text::getSize();
                int bx = b.r[i].x + b.r[i].w / 2 - (sz.x + 8) / 2;
                int by = b.r[i].y - sz.y - 6;
                if (by < 0) by = b.r[i].y + b.r[i].h + 2;
                Draw::fill({bx, by, sz.x + 8, sz.y + 4}, Color32(0, 210));
                Draw::outline({bx, by, sz.x + 8, sz.y + 4},
                              Color32a(Colors::white, 160));
                Text::draw(vec2i{bx + (sz.x + 8) / 2, by + sz.y + 2});
            }
        }
    }

    void drawPreviewSection(const Section& s) {
        auto nf = gView->getNotefieldCoords();
        const recti viewRect = gView->getRect();
        const int viewTop = viewRect.y;
        const int viewBottom = viewTop + gView->getHeight();
        int fieldX = 0, fieldW = 0, labelH = 0;
        GetSectionLayoutBounds(fieldX, fieldW, labelH);
        const int borderW = gSystem->applyScaleFactor(2);

        auto ar = SectionActiveRange(s);
        int yStart = gView->rowToY(ar.first);
        int yEnd = gView->rowToY(ar.first + ar.second);
        int yMin = std::min(yStart, yEnd);
        int yMax = std::max(yStart, yEnd);
        int yTop = std::max(yMin, viewTop);
        int yBot = std::min(yMax, viewBottom);
        if (yTop >= yBot) return;

        uint32_t border = Colors::white;
        Draw::fill({fieldX, yTop, fieldW, yBot - yTop}, Color32a(s.color, 26));

        bool startIsTop = (yStart <= yEnd);
        if (yStart >= viewTop && yStart < viewBottom) {
            int lineY = startIsTop ? yStart : (yStart - borderW);
            Draw::fill({fieldX, lineY, fieldW, borderW}, border);
        }
        if (yEnd >= viewTop && yEnd < viewBottom) {
            int lineY = startIsTop ? (yEnd - borderW) : yEnd;
            Draw::fill({fieldX, lineY, fieldW, borderW}, border);
        }

        int handleX = nf.xl - gSystem->applyScaleFactor(8);
        int handleXR = nf.xr + gSystem->applyScaleFactor(8);
        if (yStart >= viewTop && yStart < viewBottom) {
            drawSectionHandle(handleX, yStart, border, startIsTop, false);
            drawSectionHandle(handleXR, yStart, border, startIsTop, true);
        }
        if (yEnd >= viewTop && yEnd < viewBottom) {
            drawSectionHandle(handleX, yEnd, border, !startIsTop, false);
            drawSectionHandle(handleXR, yEnd, border, !startIsTop, true);
        }
    }

    void drawPreviewNotes() {
        if (!gSectionMan || !gSectionMan->isPreviewing()) return;
        const NoteList& notes = gSectionMan->getPreviewNotes();
        if (notes.empty()) return;

        auto noteskin = gNoteskin->get();
        if (!noteskin) return;

        const int numCols = gStyle->getNumCols();
        const int signedScale = gView->hasReverseScroll() ? -myScale : myScale;
        const int maxY = gView->getHeight() + 32;
        const uint8_t previewAlpha = 140;

        Renderer::resetColor();
        Renderer::bindShader(Renderer::SH_TEXTURE);
        Renderer::bindTexture(noteskin->noteTex.handle());

        auto batch = Renderer::batchTC();
        DrawPosHelper drawPos;
        TempoTimeTracker tracker(gTempo->getTimingData());
        bool timeBased = gView->isTimeBased();

        for (const Note& note : notes) {
            int col = static_cast<int>(note.col);
            if (col < 0 || col >= numCols) continue;

            double noteTime = timeBased ? tracker.advance(note.row) : 0.0;
            int y = drawPos.get(note.row, noteTime);
            int by = y;
            if (note.endrow > note.row) {
                double endTime =
                    timeBased ? tracker.lookAhead(note.endrow) : 0.0;
                by = drawPos.get(note.endrow, endTime);
            }

            if (std::max(y, by) < -32 || std::min(y, by) > maxY) continue;

            int rowtype = ToRowType(note.row);
            int x = myColX[col];

            if (note.endrow > note.row) {
                int index = (note.type == NOTE_ROLL) * numCols + col;
                auto& body = noteskin->holdBody[index];
                auto& tail = noteskin->holdTail[index];

                int bodyY = noteskin->holdY[index] * signedScale / 256;
                int tailH = tail.height * signedScale / 512;

                DrawHoldBody(&batch, body, x, y + bodyY, by + bodyY,
                             previewAlpha);
                tail.draw(&batch, x, by - tailH, by + tailH, previewAlpha);
            }

            switch (note.type) {
                case NOTE_STEP_OR_HOLD:
                case NOTE_ROLL:
                case NOTE_LIFT:
                case NOTE_FAKE: {
                    int index =
                        (static_cast<int>(note.player) * numCols + col) *
                            NUM_ROW_TYPES +
                        rowtype;
                    noteskin->note[index].draw(&batch, x, y, previewAlpha);
                    break;
                }
                case NOTE_MINE: {
                    int index = static_cast<int>(note.player) * numCols + col;
                    noteskin->mine[index].draw(&batch, x, y, previewAlpha);
                    break;
                }
            }
        }
        batch.flush();
    }

    void drawSections() {
        if (!gSectionMan || gChart->isClosed()) return;
        const auto& secs = gSectionMan->getSections();
        if (secs.empty()) return;

        auto nf = gView->getNotefieldCoords();
        const recti viewRect = gView->getRect();
        const int viewTop = viewRect.y;
        const int viewBottom = viewTop + gView->getHeight();

        int fieldX = 0, fieldW = 0, labelH = 0;
        GetSectionLayoutBounds(fieldX, fieldW, labelH);
        const int borderW = gSystem->applyScaleFactor(2);
        const int handleX = nf.xl - gSystem->applyScaleFactor(8);
        const int handleXR = nf.xr + gSystem->applyScaleFactor(8);

        std::vector<const Section*> sorted;
        for (const Section& s : secs) sorted.push_back(&s);
        std::sort(sorted.begin(), sorted.end(),
                  [](const Section* a, const Section* b) {
                      return a->order < b->order;
                  });

        int hoverSecId = 0;
        bool hoverStart = false;
        vec2i mpos = gSystem->getMousePos();
        bool hoverAny =
            getSectionCropEdgeAt(mpos.x, mpos.y, &hoverSecId, &hoverStart);
        if (hoverAny) gSystem->setCursor(Cursor::SIZE_NS);

        for (const Section* s : sorted) {
            auto ar = SectionActiveRange(*s);
            int yStart = gView->rowToY(ar.first);
            int yEnd = gView->rowToY(ar.first + ar.second);
            int yMin = std::min(yStart, yEnd);
            int yMax = std::max(yStart, yEnd);
            int yTop = std::max(yMin, viewTop);
            int yBot = std::min(yMax, viewBottom);
            if (yTop >= yBot) continue;

            bool selected = gSectionMan->isSelected(s->id);
            Draw::fill({fieldX, yTop, fieldW, yBot - yTop},
                       Color32a(s->color, selected ? 32 : 10));

            uint32_t border = Color32a(s->color, selected ? 110 : 30);
            uint32_t handleCol = Color32a(s->color, 100);
            bool startIsTop = (yStart <= yEnd);

            if (yStart >= viewTop && yStart < viewBottom) {
                bool hov = hoverAny && hoverSecId == s->id && hoverStart;
                uint32_t hc = hov ? Colors::white : handleCol;
                int lineY = startIsTop ? yStart : (yStart - borderW);
                Draw::fill({fieldX, lineY, fieldW, borderW},
                           hov ? Color32a(Colors::white, 50) : border);
                drawSectionHandle(handleX, yStart, hc, startIsTop, false);
                drawSectionHandle(handleXR, yStart, hc, startIsTop, true);
            }
            if (yEnd >= viewTop && yEnd < viewBottom) {
                bool hov = hoverAny && hoverSecId == s->id && !hoverStart;
                uint32_t hc = hov ? Colors::white : handleCol;
                int lineY = startIsTop ? (yEnd - borderW) : yEnd;
                Draw::fill({fieldX, lineY, fieldW, borderW},
                           hov ? Color32a(Colors::white, 50) : border);
                drawSectionHandle(handleX, yEnd, hc, !startIsTop, false);
                drawSectionHandle(handleXR, yEnd, hc, !startIsTop, true);
            }
        }

    }

    // Drawn after the preview fill, and includes the preview copy so that its
    // title and buttons show up where the click handlers expect them.
    void drawSectionLabels() {
        if (!gSectionMan || gChart->isClosed()) return;

        const recti viewRect = gView->getRect();
        const int viewTop = viewRect.y;
        const int viewBottom = viewTop + gView->getHeight();

        int fieldX = 0, fieldW = 0, labelH = 0;
        GetSectionLayoutBounds(fieldX, fieldW, labelH);

        std::vector<const Section*> sorted;
        GatherSectionsWithPreview(sorted);
        std::sort(sorted.begin(), sorted.end(),
                  [](const Section* a, const Section* b) {
                      return a->order < b->order;
                  });

        int stickyY = viewTop;
        const Section* stickySec =
            FindStickySection(sorted, viewTop, labelH, &stickyY);

        if (stickySec) {
            drawSectionLabel(*stickySec, fieldX, stickyY, labelH, fieldW);
        }
        for (const Section* s : sorted) {
            if (s == stickySec) continue;
            auto ar = SectionActiveRange(*s);
            int yMin = std::min(gView->rowToY(ar.first),
                                gView->rowToY(ar.first + ar.second));
            if (yMin >= viewTop && yMin < viewBottom) {
                drawSectionLabel(*s, fieldX, yMin, labelH, fieldW);
            }
        }
    }

    // ============================================================================================
    // NotefieldImpl :: candles.

    void drawStickyArrow(const recti& box, int foot) {
        const uint32_t color = (foot == 1)
                                   ? RGBAtoColor32(130, 190, 255, 255)
                                   : RGBAtoColor32(255, 190, 110, 255);
        const uint32_t shadow = RGBAtoColor32(0, 0, 0, 255);

        auto& icons = GuiDraw::getIcons();
        const int arrowSz = gSystem->applyScaleFactor(8);
        const int iconX = box.x + box.w + gSystem->applyScaleFactor(4);
        const int iconY = box.y + (box.h - arrowSz) / 2;
        const int o = std::max(1, gSystem->applyScaleFactor(1));

        Draw::sprite(icons.chevronUp, {iconX, iconY - o, arrowSz, arrowSz},
                     shadow);
        Draw::sprite(icons.chevronUp, {iconX, iconY + o, arrowSz, arrowSz},
                     shadow);
        Draw::sprite(icons.chevronUp, {iconX, iconY, arrowSz, arrowSz}, color);
    }

    void drawCandleLabel(const recti& box, int foot, bool hover) {
        const uint32_t fill = (foot == 1) ? RGBAtoColor32(70, 130, 210, 230)
                                          : RGBAtoColor32(220, 130, 50, 230);
        const uint32_t border = (foot == 1) ? RGBAtoColor32(130, 190, 255, 255)
                                            : RGBAtoColor32(255, 190, 110, 255);

        Draw::fill(box, fill);
        if (hover) {
            Draw::fill(box, RGBAtoColor32(255, 255, 255, 60));
        }

        const int bt = gSystem->applyScaleFactor(1);
        Draw::fill({box.x, box.y, box.w, bt}, border);
        Draw::fill({box.x, box.y + box.h - bt, box.w, bt}, border);
        Draw::fill({box.x, box.y, bt, box.h}, border);
        Draw::fill({box.x + box.w - bt, box.y, bt, box.h}, border);

        TextStyle textStyle;
        textStyle.fontSize = 11;
        textStyle.textColor = Colors::white;
        textStyle.shadowColor = RGBAtoColor32(0, 0, 0, 180);
        Text::arrange(Text::MC, textStyle, "C");
        Text::draw(vec2i{(box.x + box.w / 2) - 1, (box.y + box.h / 2) - 1});
    }

    void drawCandles() {
        myCandleHitRects.clear();

        const auto& candles = gChart->getCandles();
        if (candles.empty()) return;

        const auto coords = gView->getReceptorCoords();
        const recti viewRect = gView->getRect();
        const int viewTop = viewRect.y;
        const int viewH = gView->getHeight();
        const int viewBottom = viewTop + viewH;

        const int boxW = gSystem->applyScaleFactor(20);
        const int boxH = gSystem->applyScaleFactor(20);

        const int boxX = coords.xr + gSystem->applyScaleFactor(8);
        const int stickyY = viewTop + boxH / 2;

        auto candleY = [&](const ChartMan::CandleInfo& c) {
            return gView->isTimeBased() ? gView->timeToY(c.time)
                                        : gView->rowToY(c.row);
        };

        const int noteSize = gSystem->applyScaleFactor(gView->applyZoom(52));
        const int borderT = gSystem->applyScaleFactor(2);

        vec2i mpos = gSystem->getMousePos();

        int stickyIdx = -1;
        if (myShowCandleLabels) {
            int stickyBestY = -1000000000;
            for (int i = 0; i < static_cast<int>(candles.size()); ++i) {
                int y = candleY(candles[i]);
                if (y <= stickyY && y > stickyBestY) {
                    stickyBestY = y;
                    stickyIdx = i;
                }
            }

            if (stickyIdx != -1) {
                const auto& c = candles[stickyIdx];
                recti box = {boxX, stickyY - boxH / 2, boxW, boxH};
                bool hover = (mpos.x >= box.x && mpos.x < box.x + box.w &&
                              mpos.y >= box.y && mpos.y < box.y + box.h);
                drawCandleLabel(box, c.foot, hover);
                drawStickyArrow(box, c.foot);
                myCandleHitRects.push_back({c.row, box});
            }
        }

        for (int i = 0; i < static_cast<int>(candles.size()); ++i) {
            if (i == stickyIdx) continue;

            const auto& c = candles[i];
            int y = candleY(c);

            if (y < viewTop - noteSize || y > viewBottom + noteSize) continue;

            const uint32_t color = (c.foot == 1)
                                       ? RGBAtoColor32(80, 160, 255, 180)
                                       : RGBAtoColor32(255, 150, 50, 180);

            if (myShowCandleNotes && y >= viewTop && y <= viewBottom &&
                c.col >= 0 && c.col < SIM_MAX_COLUMNS) {
                int x = myColX[c.col];
                recti hl = {x - noteSize / 2, y - noteSize / 2, noteSize,
                            noteSize};
                Draw::fill({hl.x, hl.y, hl.w, borderT}, color);
                Draw::fill({hl.x, hl.y + hl.h - borderT, hl.w, borderT}, color);
                Draw::fill({hl.x, hl.y, borderT, hl.h}, color);
                Draw::fill({hl.x + hl.w - borderT, hl.y, borderT, hl.h}, color);
            }

            if (myShowCandleLabels && y > stickyY && y >= viewTop &&
                y <= viewBottom) {
                recti box = {boxX, y - boxH / 2, boxW, boxH};
                bool hover = (mpos.x >= box.x && mpos.x < box.x + box.w &&
                              mpos.y >= box.y && mpos.y < box.y + box.h);
                drawCandleLabel(box, c.foot, hover);
                myCandleHitRects.push_back({c.row, box});
            }
        }
    }

    void drawFacingIndicator() {
        const auto& facing = gChart->getFacing();
        if (facing.empty()) return;

        ChartMan::FacingDir dir = ChartMan::FACING_NONE;
        if (gView->isTimeBased()) {
            double t = gView->getCursorTime() + 1e-6;
            auto it = std::upper_bound(
                facing.begin(), facing.end(), t,
                [](double val, const ChartMan::FacingInfo& f) {
                    return val < f.time;
                });
            if (it != facing.begin()) dir = std::prev(it)->dir;
        } else {
            int r = gView->getCursorRow();
            auto it = std::upper_bound(
                facing.begin(), facing.end(), r,
                [](int val, const ChartMan::FacingInfo& f) {
                    return val < f.row;
                });
            if (it != facing.begin()) dir = std::prev(it)->dir;
        }

        const auto coords = gView->getReceptorCoords();
        const int boxW = gSystem->applyScaleFactor(24);
        const int boxH = gSystem->applyScaleFactor(18);
        const int boxX = coords.xl - gView->applyZoom(42) - boxW;
        const int boxY = myY - boxH / 2;

        uint32_t fill = Color32(32, 180);
        uint32_t border = Color32(110, 200);
        if (dir == ChartMan::FACING_LEFT) {
            fill = RGBAtoColor32(70, 130, 210, 215);
            border = RGBAtoColor32(130, 190, 255, 255);
        } else if (dir == ChartMan::FACING_RIGHT) {
            fill = RGBAtoColor32(220, 130, 50, 215);
            border = RGBAtoColor32(255, 190, 110, 255);
        }

        recti box = {boxX, boxY, boxW, boxH};
        Draw::fill(box, fill);
        Draw::outline(box, border);

        auto& icons = GuiDraw::getIcons();
        const int chevSz = gSystem->applyScaleFactor(8);
        const int cy = box.y + (box.h - chevSz) / 2;

        TextStyle ts;
        ts.fontSize = 11;
        ts.textColor = Colors::white;
        ts.shadowColor = RGBAtoColor32(0, 0, 0, 180);

        if (dir == ChartMan::FACING_LEFT) {
            Draw::sprite(icons.chevron,
                         {box.x + gSystem->applyScaleFactor(3), cy, chevSz,
                          chevSz},
                         Colors::white, Draw::FLIP_H);
            Text::arrange(Text::MC, ts, "L");
            Text::draw(vec2i{box.x + box.w - gSystem->applyScaleFactor(7),
                             box.y + box.h / 2});
        } else if (dir == ChartMan::FACING_RIGHT) {
            Text::arrange(Text::MC, ts, "R");
            Text::draw(vec2i{box.x + gSystem->applyScaleFactor(7),
                             box.y + box.h / 2});
            Draw::sprite(icons.chevron,
                         {box.x + box.w - chevSz - gSystem->applyScaleFactor(3),
                          cy, chevSz, chevSz},
                         Colors::white);
        } else {
            Text::arrange(Text::MC, ts, "-");
            Text::draw(vec2i{box.x + box.w / 2, box.y + box.h / 2});
        }
    }

    int getCandleLabelRowAt(int x, int y) override {
        for (const auto& h : myCandleHitRects) {
            if (x >= h.rect.x && x < h.rect.x + h.rect.w && y >= h.rect.y &&
                y < h.rect.y + h.rect.h) {
                return h.row;
            }
        }
        return -1;
    }

    void drawGhostNote(const Note& n) override {
        if (n.col < 0 || static_cast<int>(n.col) >= gStyle->getNumCols()) {
            return;
        }

        auto noteskin = gNoteskin->get();
        int numCols = gStyle->getNumCols();
        int y = gView->rowToY(n.row);

        const int signedScale = gView->hasReverseScroll() ? -myScale : myScale;

        Renderer::setColor(RGBAtoColor32(255, 255, 255, 192));
        Renderer::bindShader(Renderer::SH_TEXTURE);
        Renderer::bindTexture(noteskin->noteTex.handle());

        auto batch = Renderer::batchT();
        if (n.endrow > n.row) {
            int index = (n.type == NOTE_ROLL) * numCols + n.col;

            auto& body = noteskin->holdBody[index];
            auto& tail = noteskin->holdTail[index];

            int byi = gView->rowToY(n.endrow);
            int bodyY = noteskin->holdY[index] * signedScale / 256;
            int tailH = tail.height * signedScale / 512;

            DrawHoldBody(&batch, body, myColX[n.col], y + bodyY, byi + bodyY);
            tail.draw(&batch, myColX[n.col], byi - tailH, byi + tailH);
        }

        int index =
            ((n.player * numCols) + n.col) * NUM_ROW_TYPES + ToRowType(n.row);
        noteskin->note[index].draw(&batch, myColX[n.col], y);

        batch.flush();
    }

    void drawSongPreviewArea() {
        double start = gSimfile->get()->previewStart;
        double end = start + gSimfile->get()->previewLength;
        if (end > start) {
            bool reverse = gView->hasReverseScroll();
            int yStart = gView->timeToY(start);
            int yEnd = gView->timeToY(end);
    
            int yt = std::max(0, reverse ? yEnd : yStart);
            int yb = std::min(gView->getHeight(), reverse ? yStart : yEnd);
    
            // Check if the preview has already scrolled past the view.
            if (yb > yt) {
                Draw::fill({myX, yt, myW, yb - yt},
                           RGBAtoColor32(255, 255, 255, 64));
                if (gView->getScaleLevel() > 2) {
                    TextStyle textStyle;
                    Text::arrange(Text::TL, textStyle, "SONG PREVIEW");
                    Text::draw(vec2i{myX + 2,yt + 2});
                }
            }
        }
    }

    // ============================================================================================
    // NotefieldImpl :: toggle/check functions.

    void toggleShowWaveform() override {
        myShowWaveform = !myShowWaveform;
        gMenubar->update(Menubar::SHOW_WAVEFORM);
    }

    void toggleShowBeatLines() override {
        myShowBeatLines = !myShowBeatLines;
        gMenubar->update(Menubar::BEATLINE_ENABLED);
    }

    void toggleShowBeatLinesSnap() override {
        myShowBeatLinesSnap = !myShowBeatLinesSnap;
        gMenubar->update(Menubar::BEATLINE_SNAP);
    }

    void toggleShowBeatLinesColor() override {
        myShowBeatLinesColor = !myShowBeatLinesColor;
        gMenubar->update(Menubar::BEATLINE_COLOR);
    }

    void toggleShowBeatLinesHover() override {
        myShowBeatLinesHover = !myShowBeatLinesHover;
        gMenubar->update(Menubar::BEATLINE_HOVER);
    }

    void setVisualSyncBeatline(bool value) override {
        myVisualSyncBeatlines = value;
    }

    void toggleShowNotes() override {
        myShowNotes = !myShowNotes;
        gMenubar->update(Menubar::SHOW_NOTES);
    }

    void toggleShowCandleLabels() override {
        myShowCandleLabels = !myShowCandleLabels;
        if (myShowCandleLabels && gChart && gChart->isOpen()) {
            gChart->updateCandles();
        }
        gMenubar->update(Menubar::SHOW_CANDLE_LABELS);
    }

    void toggleShowCandleNotes() override {
        myShowCandleNotes = !myShowCandleNotes;
        if (myShowCandleNotes && gChart && gChart->isOpen()) {
            gChart->updateCandles();
        }
        gMenubar->update(Menubar::SHOW_CANDLE_NOTES);
    }
    void toggleShowFacing() override {
        myShowFacing = !myShowFacing;
        if (myShowFacing && gChart && gChart->isOpen()) {
            gChart->updateCandles();
        }
        gMenubar->update(Menubar::SHOW_FACING);
    }

    void toggleShowSongPreview() override {
        myShowSongPreview = !myShowSongPreview;
    }

    bool hasShowWaveform() override { return myShowWaveform; }
    bool hasShowBeatLines() override { return myShowBeatLines; }
    bool hasShowBeatLinesSnap() override { return myShowBeatLinesSnap; }
    bool hasShowBeatLinesColor() override { return myShowBeatLinesColor; }
    bool hasShowBeatLinesHover() override { return myShowBeatLinesHover; }
    bool hasVisualSyncBeatline() override { return myVisualSyncBeatlines; }
    bool hasShowNotes() override { return myShowNotes; }
    bool hasShowCandleLabels() override { return myShowCandleLabels; }
    bool hasShowCandleNotes() override { return myShowCandleNotes; }
    bool hasShowFacing() override { return myShowFacing; }
    bool hasShowSongPreview() override { return myShowSongPreview; }

    bool needVisualSyncBeatlines() override {
        return myVisualSyncBeatlines ||
               (myShowBeatLines && myShowBeatLinesColor &&
                myShowBeatLinesHover && myShowBeatLinesSnap);
    }
};  // NotefieldImpl

// ================================================================================================
// TweakInfoBox.

void TweakInfoBox::draw(recti r) {
    int mode = gTempo->getTweakMode();
    r.x += r.w / 2;

    const char* name[] = {"none", "offset", "BPM", "stop"};
    Str::fmt str("Tweak %1 :: %2");
    str.arg(name[mode]).arg(gTempo->getTweakValue(), 3, 3);

    const int init_off_h = gSystem->applyScaleFactor(16);
    const int text_row_h = gSystem->applyScaleFactor(14);

    Text::arrange(Text::MC, static_cast<const char*>(str));
    Text::draw(vec2i{r.x, r.y + init_off_h});

    const char* keys[] = {
        "scrollwheel + shift",
        "scrollwheel + alt",
        "escape / RMB",
        "return / LMB",
    };
    const char* desc[] = {
        "adjust (coarse)",
        "adjust (precise)",
        "cancel adjustment",
        "apply adjustment",
    };

    TextStyle textStyle;
    for (int i = 0; i < 4; ++i) {
        textStyle.textColor = RGBAtoColor32(255, 255, 255, 128);
        Text::arrange(Text::TR, textStyle, keys[i]);
        Text::draw(vec2i{r.x - 8, r.y + init_off_h * 2 + i * text_row_h});

        textStyle.textColor = Colors::white;
        Text::arrange(Text::TL, textStyle, desc[i]);
        Text::draw(vec2i{r.x + 8, r.y + init_off_h * 2 + i * text_row_h});
    }
}

// ================================================================================================
// Notefield API.

Notefield* gNotefield = nullptr;

void Notefield::create(XmrNode& settings) {
    gNotefield = new NotefieldImpl;
    static_cast<NotefieldImpl*>(gNotefield)->loadSettings(settings);
}

void Notefield::destroy() {
    delete static_cast<NotefieldImpl*>(gNotefield);
    gNotefield = nullptr;
}

};  // namespace Vortex