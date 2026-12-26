#include <Editor/Notefield.h>

#include <math.h>
#include <stdint.h>
#include <format>

#include <Core/Draw.h>
#include <Core/Gui.h>
#include <Core/Reference.h>
#include <vector>
#include <Core/Utils.h>
#include <Core/StringUtils.h>
#include <Core/QuadBatch.h>
#include <Core/Xmr.h>
#include <Core/ImageLoader.h>
#include <Core/Text.h>

#include <System/System.h>
#include <System/File.h>

#include <Simfile/TimingData.h>
#include <Simfile/SegmentGroup.h>

#include <Managers/MetadataMan.h>
#include <Managers/NoteskinMan.h>
#include <Managers/StyleMan.h>
#include <Managers/TempoMan.h>
#include <Managers/SimfileMan.h>

#include <Editor/Music.h>
#include <Editor/Selection.h>
#include <Editor/Editing.h>
#include <Editor/Common.h>
#include <Editor/NotefieldPreview.h>
#include <Editor/TextOverlay.h>
#include <Editor/View.h>
#include <Editor/Editor.h>
#include <Editor/Menubar.h>
#include <Editor/Action.h>
#include <Editor/Waveform.h>
#include <Editor/TempoBoxes.h>
#include <string>

namespace Vortex {

namespace {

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

    // ================================================================================================
    // NotefieldImpl :: drawing routines.

    void draw() override {
        int cx = CenterX(gView->getRect());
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

        // Draw stuff.
        drawBackground();

        gNotefieldPreview->draw();

        if (myShowBeatLines || myVisualSyncBeatlines) drawBeatLines();
        if (drawWaveform) gWaveform->drawPeaks();
        if (gTempoBoxes->hasShowBoxes()) drawStopsAndWarps();

        drawReceptors();
        drawSnapDiamonds();

        if (gChart->isOpen()) {
            if (myShowNotes) drawNotes();
            if (!gMusic->isPaused()) drawReceptorGlow();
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
        int viewH = gView->getHeight();

        // We keep track of the measure labels to render them afterwards.
        struct MeasureLabel {
            int measure, y;
        };
        std::vector<MeasureLabel> labels;

        // Determine the first row and last row that should show beat lines.
        int drawBeginRow = std::max(0, gView->offsetToRow(myFirstVisibleTor));
        int drawEndRow = std::min(gView->offsetToRow(myLastVisibleTor),
                                  gSimfile->getEndRow()) +
                         1;

        auto& sigs = gTempo->getTimingData().sigs;
        auto it = sigs.begin(), end = sigs.end();

        // Skip over time signatures that are not drawn.
        auto next = it + 1;
        while (next != end && next->row <= drawBeginRow) {
            it = next, ++next;
        }

        // Skip over measures at the start of the time signature that are not
        // drawn.
        int measure = it->measure, row = it->row;
        if (drawBeginRow > row + it->rowsPerMeasure) {
            int skip = (drawBeginRow - it->row - it->rowsPerMeasure) /
                       it->rowsPerMeasure;
            measure += skip;
            row += skip * it->rowsPerMeasure;
        }

        // Start drawing measures and beat lines.
        auto batch = Renderer::batchC();
        uint32_t halfColor = ToColor32({1, 1, 1, 0.5f});
        uint32_t fullColor = myShowBeatLinesColor || myVisualSyncBeatlines
                                 ? ToRowTypeColor(0)
                                 : ToColor32({1, 1, 1, 0.7f});

        double snapStep =
            myShowBeatLinesSnap ||
                    myVisualSyncBeatlines && gView->getSnapType() > ST_4TH
                ? 192.0f / gView->getSnapQuant()
                : ROWS_PER_BEAT;

        DrawPosHelper drawPos;
        while (it != end && row < drawEndRow) {
            int endRow = drawEndRow;
            if (next != end) endRow = std::min(endRow, next->row);
            while (row < endRow) {
                // Measure line and measure label.
                int y = drawPos.advance(row);
                Draw::fill(&batch, {myX, y, myW, 1}, fullColor);
                labels.emplace_back(measure, y);

                // Beat lines.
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

        // Draw Hovered Row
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

        // Draw the measure labels.
        TextStyle textStyle;
        int dist = gView->applyZoom(10) + 2;
        if (!zoomedIn) textStyle.fontSize = 9;
        for (const auto& label : labels) {
            std::string info = Str::val(label.measure);
            Text::arrange(Text::MR, textStyle, info.c_str());
            Text::draw(vec2i{myX - dist, label.y});
        }
    }

    // ================================================================================================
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
        SnapType snapType = gView->getSnapType();

        if (gChart->isOpen()) {
            auto noteskin = gNoteskin->get();

            Renderer::resetColor();
            Renderer::bindShader(Renderer::SH_TEXTURE);
            Renderer::bindTexture(noteskin->recepTex.handle());

            // Calculate the beat pulse value for the receptors.
            double beat = gTempo->timeToBeat(gView->getCursorTime());
            float beatfrac = static_cast<float>(beat - floor(beat));
            uint8_t beatpulse = static_cast<uint8_t>(
                std::clamp(static_cast<int>((2 - beatfrac * 4) * 255), 0, 255));

            // Draw the receptors.
            auto batch = Renderer::batchTC();
            for (int c = 0; c < cols; ++c) {
                noteskin->recepOff[c].draw(&batch, myColX[c], myY,
                                           static_cast<uint8_t>(255));
                noteskin->recepOn[c].draw(&batch, myColX[c], myY, beatpulse);
            }
            batch.flush();
        } else {
            // No receptor to draw, draw a line instead.
            auto c = gView->getReceptorCoords();
            Draw::fill({c.xl, c.y, c.xr - c.xl, 1}, Colors::white);
        }
    }

    void drawReceptorGlow() {
        if (gChart->isClosed()) return;

        auto noteskin = gNoteskin->get();
        auto notes = gNotes->begin();
        const int numCols = gStyle->getNumCols();
        double time = gView->getCursorTime();
        auto prevNotes = gNotes->getNotesBeforeTime(time);

        Renderer::resetColor();
        Renderer::bindShader(Renderer::SH_TEXTURE);
        Renderer::bindTexture(noteskin->glowTex.handle());

        // Draw the receptor glow based on the time elapsed since the previous
        // note.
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

        // Row snap diamonds.
        auto batch = Renderer::batchT();
        for (int i = 0; i < 2; ++i) {
            int vx = x[i] + gView->applyZoom(i * 40 - 20);
            mySnapIcons[snapType].draw(&batch, vx, myY);
        }
        batch.flush();

        // Snap quantization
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

        // Render arrows/holds/mines interleaved, so the z-order is correct.
        bool hasLabels = false;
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

            // Don't show notes off the screen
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
        if (n.col < 0 || static_cast<int>(n.col) >= gStyle->getNumCols())
            return;

        auto noteskin = gNoteskin->get();
        int numCols = gStyle->getNumCols();
        int y = gView->rowToY(n.row);

        const int signedScale = gView->hasReverseScroll() ? -myScale : myScale;

        // Render ghost hold.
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

        // Render ghost step.
        int index =
            ((n.player * numCols) + n.col) * NUM_ROW_TYPES + ToRowType(n.row);
        noteskin->note[index].draw(&batch, myColX[n.col], y);

        batch.flush();
    }

    void drawSongPreviewArea() {
        double start = gSimfile->get()->previewStart;
        double end = start + gSimfile->get()->previewLength;
        if (end > start) {
            int yt = std::max(0, gView->timeToY(start));
            int yb = std::min(gView->getHeight(), gView->timeToY(end));
            Draw::fill({myX, yt, myW, yb - yt},
                       RGBAtoColor32(255, 255, 255, 64));
            if (gView->getScaleLevel() > 2) {
                TextStyle textStyle;
                Text::arrange(Text::TL, textStyle, "SONG PREVIEW");
                Text::draw(vec2i{myX + 2, yt + 2});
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
