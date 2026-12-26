#include <Dialogs/ChartProperties.h>

#include <Core/Draw.h>
#include <Core/StringUtils.h>
#include <Core/Utils.h>
#include <Core/Xmr.h>

#include <Editor/Common.h>
#include <Editor/Editor.h>
#include <Editor/Notefield.h>
#include <Editor/Selection.h>
#include <Editor/View.h>

#include <Managers/ChartMan.h>
#include <Managers/MetadataMan.h>
#include <Managers/SimfileMan.h>
#include <Managers/StyleMan.h>
#include <Managers/TempoMan.h>

#include <System/System.h>
#include <cmath>

namespace Vortex {

enum Result {
    RESULT_DELETE = 1,
    RESULT_ACCEPT,
    RESULT_CANCEL,
};

enum NoteItemType {
    NIT_STEPS = 0,
    NIT_JUMPS,
    NIT_MINES,
    NIT_HOLDS,
    NIT_ROLLS,
    NIT_WARPS,
};

static const char* noteItemLabels[] = {"steps", "jumps", "mines",
                                       "holds", "rolls", "warps"};

DialogChartProperties::~DialogChartProperties() {
    storeSettings();
}

DialogChartProperties::DialogChartProperties() {
    setTitle("CHART PROPERTIES");

    myCreateChartProperties();
    myCreateNoteInfo();
    myCreateCandleInfo();
    myCreateFacingInfo();
    myCreateGraph();
    myCreateBreakdown();

    onChanges(VCM_ALL_CHANGES);
}

void DialogChartProperties::saveSettings(XmrNode& options) const {
    for (size_t i = 0; i < mySectionHeaders.size(); ++i) {
        std::string key = "section" + std::to_string(i);
        options.addAttrib(key.c_str(), mySectionHeaders[i]->isCollapsed());
    }
    options.addAttrib("showCandleGraph", myShowCandleGraph);
    options.addAttrib("splitCandleGraph", mySplitCandleGraph);
}

void DialogChartProperties::loadSettings(const XmrNode& options) {
    for (size_t i = 0; i < mySectionHeaders.size(); ++i) {
        std::string key = "section" + std::to_string(i);
        mySectionHeaders[i]->setCollapsed(options.get(key.c_str(), false));
    }
    myShowCandleGraph = options.get("showCandleGraph", true);
    mySplitCandleGraph = options.get("splitCandleGraph", false);
    myUpdateGraph();
}

void DialogChartProperties::onChanges(int changes) {
    if (changes & (VCM_CHART_PROPERTIES_CHANGED | VCM_CHART_CHANGED)) {
        myStyleList->clearItems();
        if (gChart->isOpen()) {
            for (auto w : myLayout) w->setEnabled(true);
            myStyleList->setEnabled(false);
            mySplitCandleCheck->setEnabled(myShowCandleGraph);

            myRating = gChart->getMeter();
            myStepArtist = gChart->getStepArtist();
            myChartName = gChart->getChartName();
            myChartDescription = gChart->getChartDescription();
            myDifficulty = gChart->getDifficulty();
            myStyleList->addItem(gStyle->get()->name.c_str());
        } else {
            for (auto w : myLayout) w->setEnabled(false);

            myRating = 0;
            myStepArtist.clear();
            myChartName.clear();
            myChartDescription.clear();
            myDifficulty = -1;
            myStyleList->clearItems();
        }
    }

    if (changes & (VCM_CHART_CHANGED | VCM_NOTES_CHANGED | VCM_TEMPO_CHANGED |
                   VCM_FILE_CHANGED)) {
        if (gChart->isOpen()) gChart->updateCandles();
    }

    if (changes & (VCM_NOTES_CHANGED | VCM_TEMPO_CHANGED | VCM_CHART_CHANGED)) {
        myUpdateGraph();
        myUpdateNoteInfo();
        myUpdateBreakdown();
    }

    if (changes & (VCM_TEMPO_CHANGED | VCM_END_ROW_CHANGED | VCM_CHART_CHANGED)) {
        myUpdateGraph();
        myUpdateNoteInfo();
    }
}

// ================================================================================================
// Chart properties.

void DialogChartProperties::myCreateChartProperties() {
    AddCollapsibleSection(
        myLayout, mySectionHeaders, "Chart information", 340, [&] {
            myLayout.row().col(76).col(260);

            myStyleList = myLayout.add<WgDroplist>("Chart type");
            myStyleList->value.bind(&myStyle);
            myStyleList->setEnabled(false);
            myStyleList->setTooltip("Game style of the chart");

            myLayout.row().col(76).col(148).col(80).col(24);

            auto diff = myLayout.add<WgDroplist>("Difficulty");
            diff->value.bind(&myDifficulty);
            diff->onChange.bind(this, &DialogChartProperties::mySetDifficulty);
            for (int i = 0; i < NUM_DIFFICULTIES; ++i) {
                diff->addItem(GetDifficultyName(static_cast<Difficulty>(i)));
            }
            diff->setTooltip("Difficulty type of the chart");

            WgSpinner* meter = myLayout.add<WgSpinner>();
            meter->value.bind(&myRating);
            meter->setRange(1.0, 100000.0);
            meter->onChange.bind(this, &DialogChartProperties::mySetRating);
            meter->setTooltip("Difficulty rating/meter of the chart");

            WgButton* calc = myLayout.add<WgButton>();
            calc->text.set("{g:calculate}");
            calc->onPress.bind(this, &DialogChartProperties::myCalcRating);
            calc->setTooltip("Estimate the chart difficulty by analyzing the notes");

            // Step artist
            myLayout.row().col(76).col(260);
            WgLineEdit* artist = myLayout.add<WgLineEdit>("Step artist");
            artist->text.bind(&myStepArtist);
            artist->onChange.bind(this,  &DialogChartProperties::mySetStepArtist);
            artist->setTooltip("Author of the chart\n(.ssc writes to #CREDIT, .sm writes to #NOTES)");

            // Chart description
            myLayout.row().col(76).col(260);
            WgLineEdit* chartDesc = myLayout.add<WgLineEdit>("Chart Desc.");
            chartDesc->text.bind(&myChartDescription);
            chartDesc->onChange.bind(this, &DialogChartProperties::mySetChartDescription);
            chartDesc->setTooltip("Chart description\n#DESCRIPTION, .ssc only");

            // Chart name
            myLayout.row().col(76).col(260);
            WgLineEdit* chartName = myLayout.add<WgLineEdit>("Chart name");
            chartName->text.bind(&myChartName);
            chartName->onChange.bind(this, &DialogChartProperties::mySetChartName);
            chartName->setTooltip("Name for the chart\n#CHARTNAME, .ssc only");
        });
}

void DialogChartProperties::mySetStepArtist() {
    gChart->setStepArtist(myStepArtist);
}

void DialogChartProperties::mySetChartName() {
    gChart->setChartName(myChartName);
}

void DialogChartProperties::mySetChartDescription() {
    gChart->setChartDescription(myChartDescription);
}

void DialogChartProperties::mySetDifficulty() {
    gChart->setDifficulty(static_cast<Difficulty>(myDifficulty));
}

void DialogChartProperties::mySetRating() { gChart->setMeter(myRating); }

void DialogChartProperties::myCalcRating() {
    int rating = static_cast<int>(gChart->getEstimatedMeter() * 10 + 0.5);
    if (rating == 190) {
        HudInfo("{g:calculate} Estimated rating: 19 or higher");
    } else {
        int intPart = rating / 10, decPart = rating % 10;
        const char* prefix = (decPart <= 3)   ? "easy"
                             : (decPart <= 6) ? "mid"
                                              : "hard";
        HudInfo("{g:calculate} Estimated rating: %i.%i (%s %i)", intPart,
                decPart, prefix, intPart);
    }
}

// ================================================================================================
// Note information.

static void StringifyNoteInfo(std::string& out, const char* name, int count) {
    if (count > 0) {
        if (out.length()) out = out + ", ";
        out = out + Str::fmt("%1 %2").arg(count).arg(name).str;
        if (count > 1) out = out + "s";
    }
}
double DialogChartProperties::GraphWidget::peakNps() { return peak; }
void DialogChartProperties::myCreateNoteInfo() {
    auto* hdr = AddCollapsibleSection(
        myLayout, mySectionHeaders, "Note information", 340, [&] {
            const char* tooltips[] = {
                "Select all steps",      "Select all jump notes",
                "Select all mines",      "Select all hold notes",
                "Select all roll notes", "Select all warped notes",
            };

            myLayout.row().col(53).col(53).col(53).col(53).col(53).col(53);
            for (int i = 0; i < 6; ++i) {
                WgButton* b = myLayout.add<WgButton>(noteItemLabels[i]);
                b->onPress.bind(this, &DialogChartProperties::mySelectNotes, i);
                b->setTooltip(tooltips[i]);
                myNoteInfo[i] = b;
            }

            myLayout.row().col(162).col(162);
            myNoteDensity = myLayout.add<WgLabel>();
            myStreamMeasureCount = myLayout.add<WgLabel>();
            myPeakDensity = myLayout.add<WgLabel>();
            my16thMeasureCount = myLayout.add<WgLabel>();
            
        });

    WgButton* copy = new WgButton(getGui());
    copy->text.set("{g:copy}");
    copy->setTooltip("Copy note information to clipboard");
    copy->onPress.bind(this, &DialogChartProperties::myCopyNoteInfo);
    hdr->setActionButton(copy);
}

// ================================================================================================
// Candle information.

void DialogChartProperties::myCreateCandleInfo() {
    AddCollapsibleSection(
        myLayout, mySectionHeaders, "Candle information", 340, [&] {
            static const char* candleLabels[] = {"Left foot", "Right foot"};
            static const char* candleTooltips[] = {
                "Left-foot candles (up/down with left foot)",
                "Right-foot candles (up/down with right foot)",
            };

            myLayout.row().col(80).col(80).col(80).col(80);
            for (int i = 0; i < 2; ++i) {
                WgButton* b = myLayout.add<WgButton>(candleLabels[i]);
                b->setTooltip(candleTooltips[i]);
                myCandleInfo[i] = b;
            }

            myLayout.row().col(162).col(162);
            myCandleTotal = myLayout.add<WgLabel>();
            myCandleDensity = myLayout.add<WgLabel>();
        });
}

DialogChartProperties::FacingBarWidget::FacingBarWidget(GuiContext* gui)
    : GuiWidget(gui) {
    width_ = 340;
    height_ = gSystem->applyScaleFactor(12);
}

void DialogChartProperties::FacingBarWidget::setCounts(int left, int neutral,
                                                       int right) {
    myLeft = left;
    myNeutral = neutral;
    myRight = right;
}

void DialogChartProperties::FacingBarWidget::onDraw() {
    Draw::fill(rect_, Color32(20, 20, 20, 255));
    Draw::outline(rect_, Color32(70, 70, 70, 255));

    recti inner = Shrink(rect_, 1);
    int total = myLeft + myNeutral + myRight;
    if (total <= 0 || inner.w <= 0 || inner.h <= 0) return;

    int wL = static_cast<int>(
        std::round(static_cast<double>(myLeft) / total * inner.w));
    int wR = static_cast<int>(
        std::round(static_cast<double>(myRight) / total * inner.w));
    if (wL + wR > inner.w) {
        int excess = (wL + wR) - inner.w;
        wL = std::max(0, wL - excess / 2);
        wR = std::max(0, inner.w - wL);
    }
    int wN = std::max(0, inner.w - wL - wR);

    if (wL > 0) {
        Draw::fill({inner.x, inner.y, wL, inner.h},
                   RGBAtoColor32(70, 130, 210, 230));
    }
    if (wN > 0) {
        Draw::fill({inner.x + wL, inner.y, wN, inner.h}, Color32(55, 55, 55));
    }
    if (wR > 0) {
        Draw::fill({inner.x + wL + wN, inner.y, wR, inner.h},
                   RGBAtoColor32(220, 130, 50, 230));
    }
}

void DialogChartProperties::myCreateFacingInfo() {
    auto* hdr = AddCollapsibleSection(
        myLayout, mySectionHeaders, "Facing information", 340, [&] {
            myLayout.row().col(340);
            myFacingBar = new FacingBarWidget(getGui());
            myLayout.add(myFacingBar);
            
            myLayout.row().col(168).col(168);
            myFacingLeftLabel = myLayout.add<WgLabel>();
            myFacingRightLabel = myLayout.add<WgLabel>();
            myLayout.row().col(340);
            myMonoTotalLabel = myLayout.add<WgLabel>();
        });

    WgButton* copy = new WgButton(getGui());
    copy->text.set("{g:copy}");
    copy->setTooltip("Copy facing breakdown to clipboard");
    copy->onPress.bind(this, &DialogChartProperties::myCopyFacingInfo);
    hdr->setActionButton(copy);
}

void DialogChartProperties::myCopyFacingInfo() {
    if (gChart->isClosed()) {
        HudInfo("%s", "There is no facing info to copy...");
        return;
    }
    const auto& fs = gChart->getFacingStats();
    int total = std::max(1, fs.totalRows);
    double pctL = 100.0 * fs.leftCount / total;
    double pctR = 100.0 * fs.rightCount / total;
    double pctMono = 100.0 * fs.monoCount / total;

    std::string out =
        Str::fmt("Left: %1 (%2%), Right: %3 (%4%), "
                 "Mono: %5 (%6%, Left:%7 / Right:%8)")
            .arg(fs.leftCount)
            .arg(pctL, 1, 1)
            .arg(fs.rightCount)
            .arg(pctR, 1, 1)
            .arg(fs.monoCount)
            .arg(pctMono, 1, 1)
            .arg(fs.monoLeftCount)
            .arg(fs.monoRightCount)
            .str;
    gSystem->setClipboardText(out.c_str());
    HudInfo("%s%s", "Facing breakdown copied to clipboard: ", out.c_str());
}

void DialogChartProperties::myUpdateNoteInfo() {
    int count[6] = {0, 0, 0, 0, 0, 0};
    count[0] = gNotes->getNumSteps();
    count[1] = gNotes->getNumJumps();
    count[2] = gNotes->getNumMines();
    count[3] = gNotes->getNumHolds();
    count[4] = gNotes->getNumRolls();
    count[5] = gNotes->getNumWarps();
    for (int i = 0; i < 6; ++i) {
        myNoteInfo[i]->setEnabled(count[i] > 0);
        myNoteInfo[i]->text.set(Str::val(count[i]));
    }

    double density = 0.0;
    if (gNotes->begin() < gNotes->end()) {
        density =
            static_cast<double>(gNotes->getNumJudge()) /
            std::max(1.0, (gNotes->end() - 1)->time - gNotes->begin()->time);
    }

    myNoteDensity->text.set(
        Str::fmt("Avg density: %1 NPS").arg(density, 1, 1).str);
    myPeakDensity->text.set(
        Str::fmt("Peak density: %1 NPS").arg(myGraph->peakNps(), 1, 1).str);

    int candlesL = 0, candlesR = 0;
    for (const auto& c : gChart->getCandles()) {
        if (c.foot == 1)
            candlesL++;
        else if (c.foot == 2)
            candlesR++;
    }
    int totalCandles = candlesL + candlesR;

    myCandleInfo[0]->text.set(Str::val(candlesL));
    myCandleInfo[1]->text.set(Str::val(candlesR));
    myCandleInfo[0]->setEnabled(candlesL > 0);
    myCandleInfo[1]->setEnabled(candlesR > 0);

    int totalNotes = gNotes->getNumJudge();
    double densityPct =
        totalNotes > 0 ? (double)totalCandles / totalNotes * 100.0 : 0.0;
    double per16 =
        totalNotes > 0 ? (double)totalCandles / totalNotes * 16.0 : 0.0;

    myCandleTotal->text.set(
        Str::fmt("Candles: %1 (%2%)")
            .arg(totalCandles)
            .arg(densityPct, 1, 1)
            .str);
    myCandleDensity->text.set(
        Str::fmt("Density: %1 / measure").arg(per16, 1, 2).str);
    myLastCandlesVersion = gChart->getCandlesVersion();

    const auto& fs = gChart->getFacingStats();
    myFacingBar->setCounts(fs.leftCount, fs.neutralCount, fs.rightCount);
    double leftPct =
        (fs.totalRows > 0) ? (100.0 * fs.leftCount / fs.totalRows) : 0.0;
    double rightPct =
        (fs.totalRows > 0) ? (100.0 * fs.rightCount / fs.totalRows) : 0.0;
    double monoPct =
        (fs.totalRows > 0) ? (100.0 * fs.monoCount / fs.totalRows) : 0.0;

    myFacingLeftLabel->text.set(
        Str::fmt("Left: %1 (%2%)")
            .arg(fs.leftCount)
            .arg(leftPct, 1, 1)
            .str);
    myFacingRightLabel->text.set(
        Str::fmt("Right: %1 (%2%)")
            .arg(fs.rightCount)
            .arg(rightPct, 1, 1)
            .str);
    myMonoTotalLabel->text.set(
        Str::fmt("Mono: %1 (%2%) Left / Right: %3 / %4")
            .arg(fs.monoCount).arg(monoPct, 1, 1)
            .arg(fs.monoLeftCount).arg(fs.monoRightCount)
            .str);

    myLastCandlesVersion = gChart->getCandlesVersion();
}

void DialogChartProperties::onTick() {
    if (gChart->isOpen()) {
        uint64_t ver = gChart->getCandlesVersion();
        if (ver != myLastCandlesVersion) {
            myLastCandlesVersion = ver;
            myUpdateNoteInfo();
            myUpdateGraph();
        }
    }
    EditorDialog::onTick();
}

void DialogChartProperties::myCopyNoteInfo() {
    std::string out;
    if (gChart->isOpen()) {
        StringifyNoteInfo(out, "step", gNotes->getNumSteps());
        StringifyNoteInfo(out, "jump", gNotes->getNumJumps());
        StringifyNoteInfo(out, "mine", gNotes->getNumMines());
        StringifyNoteInfo(out, "hold", gNotes->getNumHolds());
        StringifyNoteInfo(out, "roll", gNotes->getNumRolls());
        StringifyNoteInfo(out, "warp", gNotes->getNumWarps());
    }
    if (out.empty()) {
        HudInfo("%s", "There is no note info to copy...");
    } else {
        gSystem->setClipboardText(out.c_str());
        HudInfo("%s%s", "Note info copied to clipboard: ", out.c_str());
    }
}

void DialogChartProperties::mySelectNotes(int type) {
    NotesMan::Filter f = NotesMan::SELECT_STEPS;
    switch (type) {
        case NIT_STEPS:
            f = NotesMan::SELECT_STEPS;
            break;
        case NIT_JUMPS:
            f = NotesMan::SELECT_JUMPS;
            break;
        case NIT_MINES:
            f = NotesMan::SELECT_MINES;
            break;
        case NIT_HOLDS:
            f = NotesMan::SELECT_HOLDS;
            break;
        case NIT_ROLLS:
            f = NotesMan::SELECT_ROLLS;
            break;
        case NIT_WARPS:
            f = NotesMan::SELECT_WARPS;
            break;
    };
    gSelection->selectNotes(f);
}

// ================================================================================================
// NPS Graph.

DialogChartProperties::GraphWidget::~GraphWidget() = default;

DialogChartProperties::GraphWidget::GraphWidget(GuiContext* gui)
    : GuiWidget(gui) {
    width_ = 340;
    height_ = 100;
}


void DialogChartProperties::GraphWidget::setShowCandles(bool show) {
    myShowCandles = show;
}

void DialogChartProperties::GraphWidget::setSplitCandlesLR(bool split) {
    mySplitLR = split;
}

void DialogChartProperties::GraphWidget::buildCandlePolygon(
    const std::vector<double>& densities, double maxPeak, int scaleWidth,
    PolyMesh& out) {
    out.clear();
    int numBins = static_cast<int>(densities.size());
    if (numBins <= 0 || maxPeak <= 0.0 || scaleWidth <= 0) return;

    auto densityToY = [&](double d) {
        int h = std::min(
            height_,
            static_cast<int>(std::round((d / maxPeak) * height_)));
        return height_ - h;
    };

    std::vector<vec2i> pts;
    pts.reserve(numBins + 2);
    pts.push_back({0, (densities.front() > 0.0) ? densityToY(densities.front())
                                                : height_});
    for (int b = 0; b < numBins; ++b) {
        int cx = static_cast<int>(
            std::round(((b + 0.5) / static_cast<double>(numBins)) * scaleWidth));
        pts.push_back({cx, densityToY(densities[b])});
    }
    pts.push_back(
        {scaleWidth,
         (densities.back() > 0.0) ? densityToY(densities.back()) : height_});

    int edgeHalf = std::max(1, gSystem->applyScaleFactor(1));
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        int x0 = pts[i].x;
        int y0 = pts[i].y;
        int x1 = pts[i + 1].x;
        int y1 = pts[i + 1].y;
        if (y0 >= height_ && y1 >= height_) continue;

        uint32_t fb = static_cast<uint32_t>(out.fillPos.size() / 2);
        out.fillPos.insert(out.fillPos.end(),
                           {x0, y0, x1, y1, x1, height_, x0, height_});
        out.fillIndices.insert(
            out.fillIndices.end(),
            {fb + 0, fb + 1, fb + 2, fb + 0, fb + 2, fb + 3});

        int yt0 = std::max(0, y0 - edgeHalf);
        int yt1 = std::max(0, y1 - edgeHalf);
        int yb0 = std::min(height_, y0 + edgeHalf);
        int yb1 = std::min(height_, y1 + edgeHalf);
        uint32_t eb = static_cast<uint32_t>(out.edgePos.size() / 2);
        out.edgePos.insert(out.edgePos.end(),
                           {x0, yt0, x1, yt1, x1, yb1, x0, yb0});
        out.edgeIndices.insert(
            out.edgeIndices.end(),
            {eb + 0, eb + 1, eb + 2, eb + 0, eb + 2, eb + 3});
    }
}

void DialogChartProperties::GraphWidget::drawPolyMesh(const PolyMesh& mesh,
                                                      uint32_t fillCol,
                                                      uint32_t edgeCol) const {
    auto draw = [&](const std::vector<int>& localPos,
                    const std::vector<uint32_t>& indices, uint32_t col) {
        if (indices.empty()) return;
        std::vector<int> pos = localPos;
        for (size_t i = 0; i + 1 < pos.size(); i += 2) {
            pos[i] += rect_.x;
            pos[i + 1] += rect_.y;
        }
        Renderer::setColor(col);
        Renderer::unbindTexture();
        Renderer::bindShader(Renderer::SH_COLOR);
        Renderer::drawTris(static_cast<int>(indices.size() / 3), indices.data(),
                           pos.data());
    };
    draw(mesh.fillPos, mesh.fillIndices, fillCol);
    draw(mesh.edgePos, mesh.edgeIndices, edgeCol);
}

void DialogChartProperties::GraphWidget::updateGraph() {
    fill_commands.clear();
    myCandleMeshCombined.clear();
    myCandleMeshLeft.clear();
    myCandleMeshRight.clear();
    peak = 0.0;
    candlePeak = 0.0;
    endMeasure = 0;
    endTime = 0.0;

    auto measure_time = [&](int measure) {
        return gTempo->rowToTime(measure * ROWS_PER_MEASURE);
    };
    auto delta_measure_time = [&](int measure, int offset) {
        return measure_time(measure + offset) - measure_time(measure);
    };

    if (gNotes->empty()) return;

    endMeasure = (gSimfile->getEndRow() - 1) / ROWS_PER_MEASURE + 1;
    endTime = gTempo->rowToTime(gSimfile->getEndRow());
    scale = endMeasure / gSystem->applyScaleFactor(width_);
    if (scale < 1) scale = 1;
    int buckets = endMeasure;
    data.assign(buckets, 0);
    for (auto& note : *gNotes) {
        int measure = note.row / ROWS_PER_MEASURE;
        if (note.isMine || note.isWarped || note.isFake) continue;
        if (measure >= 0 && measure < buckets) data[measure]++;
    }

    int slices = 1;
    for (int i = 0; i < buckets; i += slices) {
        slices = 1;
        int notes = data[i];
        while (measure_time(i + slices) - measure_time(i) < 1.0f &&
               i + slices < buckets) {
            notes += data[i + slices];
            slices++;
        }
        double dt = measure_time(i + slices) - measure_time(i);
        if (dt > 0.0) {
            peak = std::max(peak, static_cast<double>(notes) / dt);
        }
    }

    if (peak <= 0.0 || endTime <= 0.0) return;

    int scale_width = gSystem->applyScaleFactor(width_);
    slices = 1;
    for (int i = 0; i < buckets; i += slices) {
        slices = 1;
        int x = static_cast<int>(measure_time(i) / endTime * scale_width);
        int notes = data[i];
        while (delta_measure_time(i, slices + 1) <= endTime / scale_width &&
               delta_measure_time(i, slices + 1) <= 30.f &&
               i + slices < buckets) {
            notes += data[i + slices];
            slices++;
        }
        if (notes <= 0) continue;
        int h = std::min(
            height_,
            static_cast<int>(std::round(notes / delta_measure_time(i, slices) /
                                        peak * height_)));
        int w = static_cast<int>(measure_time(i + slices) / endTime *
                                 scale_width) -
                x;
        int y = height_ - h;
        if (w <= 0 || h <= 0) continue;
        fill_commands.push_back({x, y, w, h});
    }

    if (!myShowCandles || gChart->isClosed()) return;

    int binPx = std::max(4, gSystem->applyScaleFactor(6));
    int numBins = std::clamp(scale_width / binPx, 24, 120);
    std::vector<int> notesPerBin(numBins, 0);
    std::vector<int> candlesL(numBins, 0);
    std::vector<int> candlesR(numBins, 0);

    for (const auto& note : *gNotes) {
        if (note.isMine || note.isWarped || note.isFake) continue;
        int b = std::clamp(
            static_cast<int>(note.time / endTime * numBins), 0, numBins - 1);
        notesPerBin[b]++;
    }
    for (const auto& c : gChart->getCandles()) {
        int b = std::clamp(static_cast<int>(c.time / endTime * numBins), 0,
                           numBins - 1);
        if (c.foot == 1) {
            candlesL[b]++;
        } else if (c.foot == 2) {
            candlesR[b]++;
        }
    }

    std::vector<double> densTotal(numBins, 0.0);
    std::vector<double> densL(numBins, 0.0);
    std::vector<double> densR(numBins, 0.0);
    double maxDensity = 0.0;

    for (int b = 0; b < numBins; ++b) {
        double denom = static_cast<double>(std::max(notesPerBin[b], 16));
        densTotal[b] = (candlesL[b] + candlesR[b]) * 16.0 / denom;
        densL[b] = candlesL[b] * 16.0 / denom;
        densR[b] = candlesR[b] * 16.0 / denom;
        maxDensity = std::max(maxDensity, densTotal[b]);
    }

    candlePeak = std::max(8.0, maxDensity);
    if (mySplitLR) {
        buildCandlePolygon(densL, candlePeak, scale_width, myCandleMeshLeft);
        buildCandlePolygon(densR, candlePeak, scale_width, myCandleMeshRight);
    } else {
        buildCandlePolygon(densTotal, candlePeak, scale_width,
                           myCandleMeshCombined);
    }
}

void DialogChartProperties::GraphWidget::onDraw() {
    if (gNotes->empty() || peak <= 0.0) {
        Draw::fill(rect_, Color32(20, 20, 20, 255));
        return;
    }

    int scale_width = gSystem->applyScaleFactor(width_);
    endTime = gTempo->rowToTime(gSimfile->getEndRow());

    Renderer::resetColor();
    Renderer::bindShader(Renderer::SH_COLOR);

    auto batch = Renderer::batchC();
    Draw::fill(&batch, rect_, Color32(20, 20, 20, 255));
    for (auto r : fill_commands) {
        Draw::fill(&batch, {r.x + rect_.x, r.y + rect_.y, r.w, r.h},
                   Color32(80, 80, 80, 255));
    }
    batch.flush();

    if (myShowCandles) {
        if (mySplitLR) {
            drawPolyMesh(myCandleMeshLeft, RGBAtoColor32(70, 130, 210, 40),
                         RGBAtoColor32(130, 190, 255, 230));
            drawPolyMesh(myCandleMeshRight, RGBAtoColor32(220, 130, 50, 40),
                         RGBAtoColor32(255, 190, 110, 230));
        } else {
            drawPolyMesh(myCandleMeshCombined,
                         RGBAtoColor32(160, 160, 160, 115),
                         RGBAtoColor32(230, 230, 230, 230));
        }
    }

    double time = std::min(endTime, gView->getCursorTime());
    int x = (endTime > 0.0) ? static_cast<int>(time / endTime * scale_width) : 0;
    Draw::fill({rect_.x + x, rect_.y, 1, height_},
               Color32(160, 160, 160, 255));
}

void DialogChartProperties::myCreateGraph() {
    AddCollapsibleSection(myLayout, mySectionHeaders, "NPS graph", 340, [&] {
        myLayout.row().col(340);
        myGraph = new GraphWidget(getGui());
        myLayout.add(myGraph);

        myLayout.row().col(168).col(168);
        WgCheckbox* showCandles = myLayout.add<WgCheckbox>();
        showCandles->text.set("Show candle density");
        showCandles->value.bind(&myShowCandleGraph);
        showCandles->onChange.bind(this, &DialogChartProperties::myUpdateGraph);

        mySplitCandleCheck = myLayout.add<WgCheckbox>();
        mySplitCandleCheck->text.set("Separate L/R");
        mySplitCandleCheck->value.bind(&mySplitCandleGraph);
        mySplitCandleCheck->onChange.bind(
            this, &DialogChartProperties::myUpdateGraph);
    });
}

void DialogChartProperties::myUpdateGraph() {
    mySplitCandleCheck->setEnabled(gChart->isOpen() && myShowCandleGraph);
    myGraph->setShowCandles(myShowCandleGraph);
    myGraph->setSplitCandlesLR(mySplitCandleGraph);
    myGraph->updateGraph();
}

// ================================================================================================
// Stream breakdown.

DialogChartProperties::BreakdownWidget::~BreakdownWidget() {
    for (auto button : myButtons) {
        delete button;
    }
}

DialogChartProperties::BreakdownWidget::BreakdownWidget(GuiContext* gui)
    : GuiWidget(gui) {}

void DialogChartProperties::BreakdownWidget::updateBreakdown(
    WgLabel* measureCount, WgLabel* measureCount16, bool compressed) {
    int measures = 0;
    int measures16 = 0;
    auto breakdown =
        gChart->getStreamBreakdown(&measures, &measures16, compressed);
    bool asteriskize = compressed && breakdown.size() > 25;

    int total_run = 0;
    bool add_asterisk = false;
    int run_row = 0;
    int buttons = 0;
    int w = 0;
    for (int i = 0; i < breakdown.size(); ++i) {
        auto& item = breakdown[i];

        if (asteriskize) {
            if (item.text[0] == '/' || item.text[0] == '|') {
                if (buttons >= myButtons.size()) {
                    myButtons.emplace_back(new WgButton(getGui()));
                }
                WgButton* button = myButtons[buttons];
                std::string run_text = std::to_string(total_run);
                if (add_asterisk) run_text += "*";
                Text::arrange(Text::TL, TextStyle(), run_text.c_str());
                int w = std::max(16, Text::getSize().x + 8);
                button->text.set(run_text.c_str());
                button->setSize(w, gSystem->applyScaleFactor(20));
                button->onPress.bind(this, &BreakdownWidget::selectStream,
                                     vec2i{run_row, item.row});
                buttons++;
                if (buttons >= myButtons.size()) {
                    myButtons.emplace_back(new WgButton(getGui()));
                }
                WgButton* button2 = myButtons[buttons];
                Text::arrange(Text::TL, TextStyle(), item.text.c_str());
                w = std::max(16, Text::getSize().x + 8);
                button2->text.set(item.text.c_str());
                button2->setSize(w, gSystem->applyScaleFactor(20));
                button2->onPress.bind(this, &BreakdownWidget::selectStream,
                                      vec2i{item.row, item.endrow});
                total_run = 0;
                add_asterisk = false;
                buttons++;
            } else if (item.text[0] == '-') {
                add_asterisk = true;
            } else {
                if (total_run == 0)
                    run_row = item.row;
                else
                    add_asterisk = true;
                total_run += std::stoi(item.text);
            }
        } else {
            Text::arrange(Text::TL, TextStyle(), item.text.c_str());
            int w = std::max(16, Text::getSize().x + 8);
            if (i >= myButtons.size()) {
                myButtons.emplace_back(new WgButton(getGui()));
            }
            WgButton* button = myButtons[i];
            button->text.set(item.text.c_str());
            button->setSize(w, gSystem->applyScaleFactor(20));
            button->onPress.bind(this, &BreakdownWidget::selectStream,
                                 vec2i{item.row, item.endrow});
        }
    }
    if (asteriskize && !breakdown.empty()) {
        if (buttons >= myButtons.size()) {
            myButtons.emplace_back(new WgButton(getGui()));
        }
        WgButton* button = myButtons[buttons];
        std::string run_text = std::to_string(total_run);
        if (add_asterisk) run_text += "*";
        Text::arrange(Text::TL, TextStyle(), run_text.c_str());
        int w = std::max(16, Text::getSize().x + 8);
        button->text.set(run_text.c_str());
        button->setSize(w, gSystem->applyScaleFactor(20));
        button->onPress.bind(
            this, &BreakdownWidget::selectStream,
            vec2i{run_row, breakdown[breakdown.size() - 1].endrow});
        buttons++;
        while (myButtons.size() > buttons) {
            delete myButtons.back();
            myButtons.pop_back();
        }
    }
    while (myButtons.size() > breakdown.size()) {
        delete myButtons.back();
        myButtons.pop_back();
    }
    double percent_measures = 0.0;
    if (breakdown.size() > 0) {
        percent_measures =
            static_cast<double>(measures) * ROWS_PER_MEASURE /
            (breakdown[breakdown.size() - 1].endrow - breakdown[0].row) * 100.0;
    }
    measureCount->text.set(Str::fmt("Total stream: %1 (%2%)")
                               .arg(measures)
                               .arg(percent_measures, 1, 1)
                               .str);
    measureCount16->text.set(
        Str::fmt("16th note stream: %1").arg(measures16).str);
}

void DialogChartProperties::BreakdownWidget::selectStream(vec2i rows) {
    gView->setCursorRow(rows.x);
    gSelection->selectRegion(rows.x, rows.y);
}

void DialogChartProperties::BreakdownWidget::onUpdateSize() {
    int x = 0;
    int w = gSystem->applyScaleFactor(340);
    int y_spacing = gSystem->applyScaleFactor(20);
    int x_spacing = gSystem->applyScaleFactor(2);
    int y = y_spacing;
    for (auto button : myButtons) {
        vec2i size = button->getSize();
        if (x + size.x > w) {
            x = 0, y += y_spacing + x_spacing;
        }
        x += size.x + x_spacing;
    }
    setSize(w, y);
}

void DialogChartProperties::BreakdownWidget::onArrange(recti r) {
    int x = 0, y = 0;
    int y_spacing = gSystem->applyScaleFactor(20);
    int x_spacing = gSystem->applyScaleFactor(2);
    for (auto button : myButtons) {
        vec2i size = button->getSize();
        if (x + size.x > r.w) {
            x = 0, y += y_spacing + x_spacing;
        }
        button->arrange({r.x + x, r.y + y, size.x, size.y});
        x += size.x + x_spacing;
    }
}

void DialogChartProperties::BreakdownWidget::onTick() {
    for (auto button : myButtons) {
        button->tick();
    }
}

void DialogChartProperties::BreakdownWidget::onDraw() {
    for (auto button : myButtons) {
        button->draw();
    }
}

void DialogChartProperties::myCreateBreakdown() {
    auto* hdr = AddCollapsibleSection(
        myLayout, mySectionHeaders, "Stream breakdown", 340, [&] {
            myLayout.row().col(312);
            WgCheckbox* small_breakdowns = myLayout.add<WgCheckbox>();
            small_breakdowns->text.set("Compressed breakdown");
            small_breakdowns->setTooltip(
                "Compressed breakdowns are more parseable but have less "
                "detail.");
            small_breakdowns->value.bind(&myCompressedBreakdown);
            small_breakdowns->onChange.bind(
                this, &DialogChartProperties::myUpdateBreakdown);

            myLayout.row().col(340);
            myBreakdown = new BreakdownWidget(getGui());
            myLayout.add(myBreakdown);
        });

    WgButton* copy = new WgButton(getGui());
    copy->text.set("{g:copy}");
    copy->setTooltip("Copy stream breakdown to clipboard");
    copy->onPress.bind(this, &DialogChartProperties::myCopyBreakdown);
    hdr->setActionButton(copy);
}

void DialogChartProperties::myUpdateBreakdown() {
    myBreakdown->updateBreakdown(myStreamMeasureCount, my16thMeasureCount,
                                 myCompressedBreakdown);
}

void DialogChartProperties::myCopyBreakdown() {
    auto breakdown =
        gChart->getStreamBreakdown(nullptr, nullptr, myCompressedBreakdown);
    if (breakdown.empty()) {
        HudInfo("%s", "There is no breakdown to copy...");
    } else {
        std::string out;
        for (auto& item : breakdown) {
            out = out + item.text;
            if (!myCompressedBreakdown) out = out + " ";
        }
        if (!myCompressedBreakdown) Str::pop_back(out);
        gSystem->setClipboardText(out);
        HudInfo("%s%s", "Stream breakdown copied to clipboard: ", out.c_str());
    }
}

};  // namespace Vortex