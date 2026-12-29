#pragma once

#include <Dialogs/Dialog.h>

#include <cstdint>
#include <vector>

namespace Vortex {

class DialogChartProperties : public EditorDialog {
   public:
    ~DialogChartProperties();
    DialogChartProperties();

    void onChanges(int changes) override;
    void onTick() override;

   private:
    void myCreateChartProperties();
    void mySetStepArtist();
    void mySetChartName();
    void mySetChartDescription();
    void mySetDifficulty();
    void mySetRating();
    void myCalcRating();

    void myCreateNoteInfo();
    void myUpdateNoteInfo();
    void myCopyNoteInfo();
    void mySelectNotes(int type);

    void myCreateCandleInfo();
    void myCreateFacingInfo();
    void myCopyFacingInfo();

    void myCreateGraph();
    void myUpdateGraph();

    void myCreateBreakdown();
    void myUpdateBreakdown();
    void myCopyBreakdown();

    class GraphWidget;
    GraphWidget* myGraph;

    class FacingBarWidget;
    FacingBarWidget* myFacingBar;

    class BreakdownWidget;
    BreakdownWidget* myBreakdown;

    WgButton* myNoteInfo[6];
    WgButton* myCandleInfo[2];
    WgLabel* myNoteDensity;
    WgLabel* myPeakDensity;
    WgLabel* myStreamMeasureCount;
    WgLabel* my16thMeasureCount;
    WgLabel* myCandleDensity;
    WgLabel* myCandleTotal;
    WgLabel* myFacingLeftLabel;
    WgLabel* myFacingRightLabel;
    WgLabel* myMonoTotalLabel;
    WgLabel* myMonoSplitLabel;
    WgCheckbox* mySplitCandleCheck;
    WgDroplist* myStyleList;
    std::string myStepArtist;
    std::string myChartName;
    std::string myChartDescription;
    bool myCompressedBreakdown = false;
    bool myShowCandleGraph = true;
    bool mySplitCandleGraph = false;
    int myAntialiasing = 3;  // None, 2x, 4x, 8x.

    int myRating = 1, myDifficulty = 0, myStyle = 0;

    std::vector<WgCollapsibleHeader*> mySectionHeaders;
    uint64_t myLastCandlesVersion = 0;

   protected:
    void loadSettings(const XmrNode& options) override;
    void saveSettings(XmrNode& options) const override;
};

class DialogChartProperties::BreakdownWidget : public GuiWidget {
   public:
    ~BreakdownWidget() override;
    explicit BreakdownWidget(GuiContext* gui);

    void updateBreakdown(WgLabel* measureCount, WgLabel* measureCount16,
                         bool compressed);
    void selectStream(vec2i rows);

    void onUpdateSize() override;
    void onArrange(recti r) override;
    void onTick() override;
    void onDraw() override;

   private:
    std::vector<WgButton*> myButtons;
};

class DialogChartProperties::FacingBarWidget : public GuiWidget {
   public:
    explicit FacingBarWidget(GuiContext* gui);
    void setCounts(int left, int neutral, int right);
    void onDraw() override;

   private:
    int myLeft = 0;
    int myNeutral = 0;
    int myRight = 0;
};

class DialogChartProperties::GraphWidget : public GuiWidget {
   public:
    ~GraphWidget() override;
    explicit GraphWidget(GuiContext* gui);

    void setShowCandles(bool show);
    void setSplitCandlesLR(bool split);
    void setSamples(int samples) { mySamples = samples; }
    void updateGraph();
    void onDraw() override;
    void onTick() override;
    void onMousePress(MousePress& evt) override;
    void onMouseRelease(MouseRelease& evt) override;
    void drawNpsArea();
    double peakNps();

   private:
    struct PolyMesh {
        std::vector<int> fillPos;
        std::vector<uint32_t> fillIndices;
        std::vector<int> edgePos;
        std::vector<uint32_t> edgeIndices;
        std::vector<int> line;  // x, y points along the top of the area.

        void clear() {
            fillPos.clear();
            fillIndices.clear();
            edgePos.clear();
            edgeIndices.clear();
            line.clear();
        }
    };

    void buildCandlePolygon(const std::vector<double>& densities, double peak,
                            int scaleWidth, PolyMesh& out);
    void drawPolyMesh(const PolyMesh& mesh, uint32_t fillCol,
                      uint32_t edgeCol) const;

    bool myShowCandles = true;
    bool mySplitLR = false;
    std::vector<int> data;
    static constexpr int MAX_SAMPLES = 8;
    int mySamples = MAX_SAMPLES;  // Slices per pixel column; 1 is off.
    std::vector<float> columns;            // NPS area height per slice.
    PolyMesh myCandleMeshCombined;
    PolyMesh myCandleMeshLeft;
    PolyMesh myCandleMeshRight;
    double peak = 0.0;
    double candlePeak = 0.0;
    int scale = 1;
    int endMeasure = 0;
    double endTime = 0.0;
};

};  // namespace Vortex