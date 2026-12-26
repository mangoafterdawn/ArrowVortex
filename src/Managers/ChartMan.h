#pragma once

#include <Simfile/Chart.h>

#include <cstdint>
#include <vector>

namespace Vortex {

/// Manages the active chart.
struct ChartMan {
    static void create();
    static void destroy();

    /// Called when the active chart changes.
    virtual void update(Chart* chart) = 0;

    /// Called once per frame to drive deferred/background chart analysis.
    virtual void tick() = 0;

    /// Returns true if a chart is open for editing, false otherwise.
    virtual bool isOpen() const = 0;

    /// Returns false if a chart is open for editing, true otherwise.
    virtual bool isClosed() const = 0;

    /// Sets the step artist of the current chart.
    virtual void setStepArtist(std::string stepArtist) = 0;

    /// Sets the chart name of the current chart.
    virtual void setChartName(std::string chartName) = 0;

    /// Sets the credit of the current chart.
    virtual void setChartDescription(std::string description) = 0;

    /// Sets the difficulty of the current chart.
    virtual void setDifficulty(Difficulty dt) = 0;

    /// Sets the block rating of the current chart.
    virtual void setMeter(int meter) = 0;

    /// Returns the step artist of the current chart.
    virtual std::string getStepArtist() const = 0;

    /// Returns the chart name of the current chart.
    virtual std::string getChartName() const = 0;

    /// Returns the credit of the current chart.
    virtual std::string getChartDescription() const = 0;

    /// Returns the difficulty type of the current chart (e.g. Challenge).
    virtual Difficulty getDifficulty() const = 0;

    /// Returns the block rating of the current chart.
    virtual int getMeter() const = 0;

    /// Returns a description of the difficulty and meter (e.g. "Challenge 12").
    virtual std::string getDescription() const = 0;

    struct CandleInfo {
        int row = -1;
        int col = -1;
        int foot = 0;
        double time = 0.0;
    };

    /// Schedules asynchronous parity/candle analysis for the active chart.
    virtual void updateCandles() = 0;

    /// Returns the list of candles detected in the active chart.
    virtual const std::vector<CandleInfo>& getCandles() const = 0;

    /// Incremented whenever the candle results change (including clears).
    virtual uint64_t getCandlesVersion() const = 0;

    enum FacingDir {
        FACING_NONE = 0,
        FACING_LEFT = 1,
        FACING_RIGHT = 2,
    };

    struct FacingInfo {
        int row = -1;
        double time = 0.0;
        FacingDir dir = FACING_NONE;
    };

    struct FacingStats {
        int totalRows = 0;
        int leftCount = 0;
        int rightCount = 0;
        int neutralCount = 0;
        int monoCount = 0;
        int monoLeftCount = 0;
        int monoRightCount = 0;
    };

    /// Returns per-row player facing direction from parity analysis.
    virtual const std::vector<FacingInfo>& getFacing() const = 0;

    /// Returns chart-wide facing and mono breakdown statistics.
    virtual const FacingStats& getFacingStats() const = 0;

    /// Represents a single item in a stream breakdown.
    struct BreakdownItem {
        int row, endrow;
        std::string text;
    };

    /// Returns a text representation of the 16th stream breakdown of the
    /// current chart.
    virtual std::vector<BreakdownItem> getStreamBreakdown(
        int* totalMeasures, int* total16thMeasures, bool compressed) const = 0;

    /// Returns an estimate block rating based on analyzing the current chart.
    virtual double getEstimatedMeter() const = 0;

    /// Returns the chart data of the active chart.
    virtual const Chart* get() const = 0;
};

extern ChartMan* gChart;

};  // namespace Vortex