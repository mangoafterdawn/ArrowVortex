#include <Managers/ChartMan.h>

#include <Core/StringUtils.h>

#include <Simfile/Tempo.h>

#include <Editor/Common.h>
#include <Editor/Editor.h>
#include <Editor/History.h>
#include <Editor/RatingEstimator.h>

#include <Managers/NoteMan.h>
#include <Managers/SimfileMan.h>
#include <Managers/StyleMan.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Vortex {

#define CHART_MAN ((ChartManImpl*)gChart)

namespace {

static constexpr double PI = 3.14159265358979323846;
static constexpr double SECOND_EPSILON = 0.0005;
static constexpr int MAX_PARITY_COLS = 10;
static constexpr double CANDLE_DEBOUNCE_SECONDS = 0.12;
static constexpr int MONO_THRESHOLD = 6;

enum class PFoot : uint8_t {
    NONE = 0,
    LEFT_HEEL = 1,
    LEFT_TOE = 2,
    RIGHT_HEEL = 3,
    RIGHT_TOE = 4,
};

static constexpr PFoot PFEET[4] = {PFoot::LEFT_HEEL, PFoot::LEFT_TOE,
                                   PFoot::RIGHT_HEEL, PFoot::RIGHT_TOE};
static constexpr PFoot OTHER_PART[5] = {PFoot::NONE, PFoot::LEFT_TOE,
                                        PFoot::LEFT_HEEL, PFoot::RIGHT_TOE,
                                        PFoot::RIGHT_HEEL};

// Parity cost weights.
static constexpr double W_DOUBLESTEP = 750.0;
static constexpr double W_BRACKETJACK = 60.0;
static constexpr double W_JACK = 40.0;
static constexpr double W_JUMP = 0.0;
static constexpr double W_SLOW_BRACKET = 300.0;
static constexpr double W_TWISTED_FOOT = 100000.0;
static constexpr double W_BRACKETTAP = 400.0;
static constexpr double W_XO_BR = 200.0;
static constexpr double W_HOLDSWITCH = 55.0;
static constexpr double W_MINE = 10000.0;
static constexpr double W_FOOTSWITCH = 325.0;
static constexpr double W_MISSED_FOOTSWITCH = 500.0;
static constexpr double W_FACING = 3.0;
static constexpr double W_DISTANCE = 6.0;
static constexpr double W_SPIN = 3000.0;
static constexpr double W_SIDESWITCH = 130.0;
static constexpr double W_CROWDED_BRACKET = 0.0;
static constexpr double W_START_XO = 10000.0;

struct PPos {
    double x = 0, y = 0;
};

struct StagePoint {
    double x, y, rotation;
};

struct StageLayout {
    std::string name;
    std::vector<StagePoint> layout;
    int columnCount = 0;
    uint16_t sideMask = 0;
    std::array<std::array<double, MAX_PARITY_COLS>, MAX_PARITY_COLS>
        distTable{};

    StageLayout(std::string n, std::vector<StagePoint> l,
                const std::vector<int>& side)
        : name(std::move(n)),
          layout(std::move(l)),
          columnCount(static_cast<int>(layout.size())) {
        for (int s : side) {
            if (s >= 0 && s < MAX_PARITY_COLS) {
                sideMask |= static_cast<uint16_t>(1u << s);
            }
        }
        for (int i = 0; i < columnCount && i < MAX_PARITY_COLS; ++i) {
            for (int j = 0; j < columnCount && j < MAX_PARITY_COLS; ++j) {
                distTable[i][j] = std::sqrt(getDistanceSq(i, j));
            }
        }
    }

    double getDistanceSq(int leftIndex, int rightIndex) const {
        const auto& p1 = layout[leftIndex];
        const auto& p2 = layout[rightIndex];
        double dx = p1.x - p2.x;
        double dy = p1.y - p2.y;
        return dy * dy + dx * dx;
    }

    static double getDistanceSqPoints(PPos p1, PPos p2) {
        double dx = p1.x - p2.x;
        double dy = p1.y - p2.y;
        return dy * dy + dx * dx;
    }

    PPos averagePoint(int leftIndex, int rightIndex) const {
        if (leftIndex == -1 && rightIndex == -1) return {0, 0};
        if (leftIndex == -1) {
            return {layout[rightIndex].x, layout[rightIndex].y};
        }
        if (rightIndex == -1) {
            return {layout[leftIndex].x, layout[leftIndex].y};
        }
        return {(layout[leftIndex].x + layout[rightIndex].x) / 2.0,
                (layout[leftIndex].y + layout[rightIndex].y) / 2.0};
    }

    bool bracketCheck(int c1, int c2) const {
        return getDistanceSq(c1, c2) <= 2.0;
    }

    static double getPlayerAngle(PPos left, PPos right) {
        return std::atan2(-(right.y - left.y), right.x - left.x);
    }
};

static const StageLayout& getStageLayout(const std::string& styleId) {
    static const std::map<std::string, StageLayout> layouts = {
        {"dance-single",
         StageLayout("dance-single",
                     {{-1, 0, 0},
                      {0, -1, (PI / 2) * 3},
                      {0, 1, PI / 2},
                      {1, 0, PI}},
                     {0, 3})},
        {"dance-double",
         StageLayout("dance-double",
                     {{-2.5, 0, 0},
                      {-1.5, -1, (PI / 2) * 3},
                      {-1.5, 1, PI / 2},
                      {-0.5, 0, PI},
                      {0.5, 0, 0},
                      {1.5, -1, (PI / 2) * 3},
                      {1.5, 1, PI / 2},
                      {2.5, 0, PI}},
                     {0, 3, 4, 7})},
        {"pump-single",
         StageLayout("pump-single",
                     {{-1, -1, -PI / 4},
                      {-1, 1, PI / 4},
                      {0, 0, PI / 2},
                      {1, 1, (PI / 4) * 3},
                      {1, -1, (-PI / 4) * 3}},
                     {0, 1, 3, 4})},
        {"pump-double",
         StageLayout("pump-double",
                     {{-2.5, -1, -PI / 4},
                      {-2.5, 1, PI / 4},
                      {-1.5, 0, PI / 2},
                      {-0.5, 1, (PI / 4) * 3},
                      {-0.5, -1, (-PI / 4) * 3},
                      {0.5, -1, -PI / 4},
                      {0.5, 1, PI / 4},
                      {1.5, 0, PI / 2},
                      {2.5, 1, (PI / 4) * 3},
                      {2.5, -1, (-PI / 4) * 3}},
                     {0, 1, 8, 9})},
    };
    auto it = layouts.find(styleId);
    return (it != layouts.end()) ? it->second : layouts.at("dance-single");
}

struct RawNote {
    int row = 0;
    int endrow = 0;
    int col = 0;
    double time = 0.0;
    uint8_t flags = 0;  // bit 0: mine, bit 1: fake, bit 2: warped
};

static std::vector<RawNote> snapshotNotes(const NotesMan* notesMan) {
    std::vector<RawNote> out;
    if (!notesMan || notesMan->empty()) return out;
    const ExpandedNote* begin = notesMan->begin();
    const ExpandedNote* end = notesMan->end();
    out.reserve(static_cast<size_t>(end - begin));
    for (const ExpandedNote* it = begin; it != end; ++it) {
        if (it->isWarped) continue;
        uint8_t flags = 0;
        if (it->type == NOTE_MINE || it->isMine) flags |= 1u;
        if (it->type == NOTE_FAKE || it->isFake) flags |= 2u;
        out.push_back({it->row, it->endrow, it->col, it->time, flags});
    }
    return out;
}

using ActionVec = std::array<uint8_t, MAX_PARITY_COLS>;

struct ParityRow {
    uint16_t hasNoteOrHold = 0;
    uint16_t hasHold = 0;
    uint16_t holdTail = 0;
    uint16_t hasMine = 0;
    uint16_t hasFakeMine = 0;
    std::array<double, MAX_PARITY_COLS> holdBeat{};
    double second = -1.0;
    double beat = -1.0;
    int row = -1;
};

struct ParityState {
    ActionVec action{};
    ActionVec combinedColumns{};
    uint8_t movedMask = 0;
    uint8_t holdMask = 0;
    uint8_t frontFoot = 0;
    std::array<int8_t, 5> footColumns{-1, -1, -1, -1, -1};
    double second = 0.0;
    double beat = 0.0;

    int leftHeel() const { return footColumns[1]; }
    int leftToe() const { return footColumns[2]; }
    int rightHeel() const { return footColumns[3]; }
    int rightToe() const { return footColumns[4]; }
};

struct StateKey {
    uint64_t lo = 0;
    uint64_t hi = 0;

    bool operator==(const StateKey& o) const { return lo == o.lo && hi == o.hi; }
};

struct StateKeyHash {
    size_t operator()(const StateKey& k) const noexcept {
        uint64_t h = k.lo ^ (k.hi * 0x9e3779b97f4a7c15ULL + 0x9e3779b97f4a7c15ULL);
        h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
        h = (h ^ (h >> 27)) * 0x94d049bb133111ebULL;
        return static_cast<size_t>(h ^ (h >> 31));
    }
};

static StateKey packState(const ParityState& s, int colCount) {
    uint64_t lo = 0;
    for (int i = 0; i < colCount; ++i) {
        lo |= static_cast<uint64_t>(s.action[i] & 7u) << (i * 3);
        lo |= static_cast<uint64_t>(s.combinedColumns[i] & 7u) << (30 + i * 3);
    }
    uint64_t hi = 0;
    hi |= static_cast<uint64_t>((s.movedMask >> 1) & 0xFu);
    hi |= static_cast<uint64_t>((s.holdMask >> 1) & 0xFu) << 4;
    for (int f = 1; f <= 4; ++f) {
        hi |= static_cast<uint64_t>((s.footColumns[f] + 1) & 0xFu)
              << (8 + (f - 1) * 4);
    }
    hi |= static_cast<uint64_t>(s.frontFoot & 0x7u) << 24;
    return {lo, hi};
}

struct SavedNode {
    ParityState state;
    uint32_t prev = UINT32_MAX;
};

struct DPNodeRef {
    uint32_t nodeIdx = 0;
    double dpCost = std::numeric_limits<double>::infinity();
};

struct PlacementData {
    PPos previousLeftPos, previousRightPos, leftPos, rightPos;
    bool movedLeft = false, movedRight = false;
    bool leftBracket = false, rightBracket = false;
    bool previousJumped = false, jumped = false;
    bool leftJack = false, rightJack = false;
    bool leftDoubleStep = false, rightDoubleStep = false;
    const ParityState* initialState = nullptr;
    const ParityState* resultState = nullptr;
};

static bool doFeetOverlap(int oldHeel, int oldToe, int newHeel, int newToe) {
    if (oldHeel != -1 && (oldHeel == newHeel || oldHeel == newToe)) return true;
    if (oldToe != -1 && (oldToe == newHeel || oldToe == newToe)) return true;
    return false;
}

static PlacementData getPlacementData(const StageLayout& layout,
                                      const ParityState& initial,
                                      const ParityState& result,
                                      const ParityRow* lastRow,
                                      const ParityRow& row) {
    PlacementData d;
    d.initialState = &initial;
    d.resultState = &result;

    uint8_t prevNonHeldMask = 0;
    uint8_t nonHeldMask = 0;
    const uint16_t lastHold = lastRow ? lastRow->hasHold : 0;
    for (int i = 0; i < layout.columnCount; ++i) {
        uint16_t bit = static_cast<uint16_t>(1u << i);
        if (lastRow && !(lastHold & bit) && initial.action[i] != 0) {
            prevNonHeldMask |= static_cast<uint8_t>(1u << initial.action[i]);
        }
        if (!(row.hasHold & bit) && result.action[i] != 0) {
            nonHeldMask |= static_cast<uint8_t>(1u << result.action[i]);
        }
    }

    constexpr uint8_t L_BITS = (1u << 1) | (1u << 2);
    constexpr uint8_t R_BITS = (1u << 3) | (1u << 4);
    bool prevMovedLeft = (prevNonHeldMask & L_BITS) != 0;
    bool prevMovedRight = (prevNonHeldMask & R_BITS) != 0;
    d.movedLeft = (nonHeldMask & L_BITS) != 0;
    d.movedRight = (nonHeldMask & R_BITS) != 0;
    d.leftBracket = (nonHeldMask & L_BITS) == L_BITS;
    d.rightBracket = (nonHeldMask & R_BITS) == R_BITS;
    d.previousJumped = (prevNonHeldMask & ((1u << 1) | (1u << 3))) ==
                       ((1u << 1) | (1u << 3));
    d.jumped =
        (nonHeldMask & ((1u << 1) | (1u << 3))) == ((1u << 1) | (1u << 3));

    d.leftJack = !d.jumped &&
                 doFeetOverlap(initial.leftHeel(), initial.leftToe(),
                               result.leftHeel(), result.leftToe()) &&
                 prevMovedLeft && d.movedLeft;
    d.rightJack = !d.jumped &&
                  doFeetOverlap(initial.rightHeel(), initial.rightToe(),
                                result.rightHeel(), result.rightToe()) &&
                  prevMovedRight && d.movedRight;

    d.leftDoubleStep = prevMovedLeft && d.movedLeft && !d.jumped &&
                       !d.leftJack && !d.previousJumped;
    d.rightDoubleStep = prevMovedRight && d.movedRight && !d.jumped &&
                        !d.rightJack && !d.previousJumped;

    d.previousLeftPos =
        layout.averagePoint(initial.leftHeel(), initial.leftToe());
    d.previousRightPos =
        layout.averagePoint(initial.rightHeel(), initial.rightToe());
    d.leftPos = layout.averagePoint(result.leftHeel(), result.leftToe());
    d.rightPos = layout.averagePoint(result.rightHeel(), result.rightToe());
    return d;
}

static bool doesLeftFootOverlapRight(const ParityState& rs) {
    if (rs.rightHeel() == -1) return false;
    if (rs.rightHeel() == rs.leftHeel() || rs.rightHeel() == rs.leftToe()) {
        return true;
    }
    if (rs.rightToe() == -1) return false;
    return rs.rightToe() == rs.leftHeel() || rs.rightToe() == rs.leftToe();
}

static bool doesRightFootOverlapLeft(const ParityState& rs) {
    if (rs.leftHeel() == -1) return false;
    if (rs.leftHeel() == rs.rightHeel() || rs.leftHeel() == rs.rightToe()) {
        return true;
    }
    if (rs.leftToe() == -1) return false;
    return rs.leftToe() == rs.rightHeel() || rs.leftToe() == rs.rightToe();
}

static double getActionCost(const StageLayout& layout,
                            const ParityState& initial,
                            const ParityState& result,
                            const std::vector<ParityRow>& rows, int rowIndex) {
    const ParityRow* lastRow = (rowIndex > 0) ? &rows[rowIndex - 1] : nullptr;
    const ParityRow& row = rows[rowIndex];
    double elapsedTime =
        (rowIndex == 0) ? 0.1 : (result.second - initial.second);
    if (elapsedTime < 1e-6) elapsedTime = 1e-6;

    PlacementData data =
        getPlacementData(layout, initial, result, lastRow, row);
    double total = 0.0;
    const bool anyMineOnRow = (row.hasMine | row.hasFakeMine) != 0;

    // MINE.
    if (row.hasMine != 0) {
        for (int i = 0; i < layout.columnCount; ++i) {
            if (result.combinedColumns[i] != 0 &&
                (row.hasMine & (1u << i))) {
                total += W_MINE;
                break;
            }
        }
    }

    // HOLDSWITCH.
    uint16_t holds = row.hasHold;
    while (holds) {
        int col = std::countr_zero(holds);
        holds &= static_cast<uint16_t>(holds - 1);
        if (row.holdBeat[col] < initial.beat) continue;
        uint8_t initFoot = initial.combinedColumns[col];
        uint8_t resFoot = result.combinedColumns[col];
        if (initFoot != resFoot &&
            initFoot != static_cast<uint8_t>(OTHER_PART[resFoot])) {
            int fc = result.footColumns[initFoot];
            total += W_HOLDSWITCH *
                     ((fc == -1) ? 1.0 : layout.distTable[col][fc]);
        }
    }

    // BRACKETTAP.
    auto checkBracketTap = [&](int heelFoot, int toeFoot) {
        if (result.footColumns[heelFoot] != -1 &&
            result.footColumns[toeFoot] != -1) {
            uint8_t pairMask =
                static_cast<uint8_t>((1u << heelFoot) | (1u << toeFoot));
            double jackPenalty =
                (initial.movedMask & pairMask) ? (1.0 / elapsedTime) : 1.0;
            bool hHeld = (result.holdMask & (1u << heelFoot)) != 0;
            bool tHeld = (result.holdMask & (1u << toeFoot)) != 0;
            if (hHeld != tHeld) total += W_BRACKETTAP * jackPenalty;
        }
    };
    checkBracketTap(1, 2);
    checkBracketTap(3, 4);

    // START_XO.
    if (rowIndex == 0 && data.rightPos.x < data.leftPos.x) {
        total += W_START_XO;
    }

    // BRACKETJACK.
    if (!data.jumped && ((data.leftJack && data.leftBracket) ||
                         (data.rightJack && data.rightBracket))) {
        total += W_BRACKETJACK;
    }

    // XO_BR.
    if (data.rightPos.x < data.leftPos.x) {
        if (data.leftBracket) total += W_XO_BR;
        if (data.rightBracket) total += W_XO_BR;
    }

    // DOUBLESTEP.
    if (data.leftDoubleStep || data.rightDoubleStep) {
        bool allow = false;
        if (row.hasHold != 0 ||
            (lastRow && (lastRow->hasHold & ~lastRow->holdTail) != 0)) {
            allow = true;
        }
        if (!allow && anyMineOnRow) {
            auto hitsMine = [&](int heelFoot, int toeFoot) {
                uint16_t allMines = static_cast<uint16_t>(row.hasMine |
                                                          row.hasFakeMine);
                int c1 = initial.footColumns[heelFoot];
                int c2 = initial.footColumns[toeFoot];
                return (c1 >= 0 && c1 < layout.columnCount &&
                        (allMines & (1u << c1))) ||
                       (c2 >= 0 && c2 < layout.columnCount &&
                        (allMines & (1u << c2)));
            };
            if (data.leftDoubleStep && hitsMine(1, 2)) allow = true;
            if (data.rightDoubleStep && hitsMine(3, 4)) allow = true;
        }
        if (!allow) {
            total += W_DOUBLESTEP / std::clamp(elapsedTime * 4.0, 0.3, 1.0);
        }
    }

    // JUMP.
    if (W_JUMP != 0.0 && data.jumped) total += W_JUMP / elapsedTime;

    // SLOW_BRACKET.
    if (elapsedTime > 0.15 && (data.leftBracket || data.rightBracket) &&
        !data.jumped) {
        total += std::min(0.5, elapsedTime - 0.15) * W_SLOW_BRACKET;
    }

    // TWISTED_FOOT.
    auto backwards = [&](int heelFoot, int toeFoot) {
        int h = result.footColumns[heelFoot];
        int t = result.footColumns[toeFoot];
        return (h != -1 && t != -1 && layout.layout[t].y < layout.layout[h].y);
    };
    if (backwards(3, 4) || backwards(1, 2)) total += W_TWISTED_FOOT;

    // FACING.
    {
        double dx = data.rightPos.x - data.leftPos.x;
        double dy = data.rightPos.y - data.leftPos.y;
        double dist = std::sqrt(dx * dx + dy * dy);
        dx = (dist > 1e-9) ? (dx / dist) : 0.0;
        if (dx < 0.0) {
            total += std::pow(-dx, 7.2) * 200.0 * W_FACING;
        }
    }

    // SPIN.
    {
        double prevAngle =
            StageLayout::getPlayerAngle(data.previousLeftPos,
                                        data.previousRightPos);
        double angle = StageLayout::getPlayerAngle(data.leftPos, data.rightPos);
        if (std::abs(angle) >= PI / 2 && std::abs(prevAngle) >= PI / 2) {
            if (angle < 0) angle += 2 * PI;
            if (prevAngle < 0) prevAngle += 2 * PI;
            if (angle != prevAngle &&
                ((prevAngle <= PI && angle >= PI) ||
                 (prevAngle >= PI && angle <= PI)) &&
                initial.frontFoot != result.frontFoot) {
                total += W_SPIN;
            }
        }
    }

    // FOOTSWITCH.
    if (elapsedTime >= 0.2 && elapsedTime < 0.4 && !data.jumped &&
        !anyMineOnRow) {
        for (int f = 1; f <= 4; ++f) {
            if (!(result.movedMask & (1u << f))) continue;
            int col = result.footColumns[f];
            if (col < 0 || col >= layout.columnCount) continue;
            uint8_t initCol = initial.combinedColumns[col];
            if (initCol == 0 || initCol == f ||
                initCol == static_cast<uint8_t>(OTHER_PART[f])) {
                continue;
            }
            total += ((elapsedTime - 0.2) / elapsedTime) * W_FOOTSWITCH;
        }
    }

    // SIDESWITCH.
    if (!data.jumped) {
        uint16_t sides = layout.sideMask;
        while (sides) {
            int col = std::countr_zero(sides);
            sides &= static_cast<uint16_t>(sides - 1);
            uint8_t resAct = result.action[col];
            uint8_t initCol = initial.combinedColumns[col];
            if (resAct == 0 || initCol == 0) continue;
            if (initCol == resAct ||
                initCol == static_cast<uint8_t>(OTHER_PART[resAct])) {
                continue;
            }
            total += W_SIDESWITCH;
        }
    }

    // MISSED_FOOTSWITCH.
    if ((data.leftJack || data.rightJack) && anyMineOnRow) {
        total += W_MISSED_FOOTSWITCH;
    }

    // JACK.
    if (elapsedTime < 0.125 && (data.leftJack || data.rightJack) &&
        !data.previousJumped) {
        total += (1.0 / elapsedTime - 1.0 / 0.125) * W_JACK;
    }

    // DISTANCE.
    constexpr int FEET[2] = {1, 3};
    for (int foot : FEET) {
        if (!(result.movedMask & (1u << foot))) continue;
        PPos initPos =
            (foot == 1) ? data.previousLeftPos : data.previousRightPos;
        PPos resPos = (foot == 1) ? data.leftPos : data.rightPos;
        bool bracketing = (foot == 1) ? data.leftBracket : data.rightBracket;
        if (bracketing) {
            int other = static_cast<int>(OTHER_PART[foot]);
            int initHeel = initial.footColumns[foot];
            int initToe = initial.footColumns[other];
            int resHeel = result.footColumns[foot];
            int resToe = result.footColumns[other];
            if (resToe == -1) resToe = resHeel;
            if (initHeel != -1 && (initHeel == resHeel || initHeel == resToe)) {
                continue;
            }
            if (initToe != -1 && (initToe == resHeel || initToe == resToe)) {
                continue;
            }
        }
        double et = elapsedTime;
        if (data.previousJumped && !data.jumped && et < 0.25) {
            et = std::pow(et, 1.5);
        }
        total += (std::sqrt(StageLayout::getDistanceSqPoints(initPos, resPos)) *
                  W_DISTANCE) /
                 et;
    }

    // CROWDED_BRACKET.
    if (W_CROWDED_BRACKET != 0.0) {
        if (data.leftBracket && doesLeftFootOverlapRight(result)) {
            total += W_CROWDED_BRACKET / elapsedTime;
        }
        if (data.rightBracket && doesRightFootOverlapLeft(result)) {
            total += W_CROWDED_BRACKET / elapsedTime;
        }
    }

    return total;
}

static void generateActions(const StageLayout& layout, const ParityRow& row,
                            ActionVec& columns, int column,
                            std::vector<ActionVec>& out, uint8_t usedFeetMask) {
    if (column >= layout.columnCount) {
        int lh = -1, lt = -1, rh = -1, rt = -1;
        for (int i = 0; i < layout.columnCount; ++i) {
            uint8_t v = columns[i];
            if (v == 0) continue;
            if (v == 1) {
                lh = i;
            } else if (v == 2) {
                lt = i;
            } else if (v == 3) {
                rh = i;
            } else if (v == 4) {
                rt = i;
            }
        }
        if ((lh == -1 && lt != -1) || (rh == -1 && rt != -1)) return;
        if (lh != -1 && lt != -1 && !layout.bracketCheck(lh, lt)) return;
        if (rh != -1 && rt != -1 && !layout.bracketCheck(rh, rt)) return;
        out.push_back(columns);
        return;
    }
    if (row.hasNoteOrHold & (1u << column)) {
        for (PFoot f : PFEET) {
            uint8_t fi = static_cast<uint8_t>(f);
            uint8_t bit = static_cast<uint8_t>(1u << fi);
            if (usedFeetMask & bit) continue;
            columns[column] = fi;
            generateActions(layout, row, columns, column + 1, out,
                            static_cast<uint8_t>(usedFeetMask | bit));
        }
        columns[column] = 0;
    } else {
        columns[column] = 0;
        generateActions(layout, row, columns, column + 1, out, usedFeetMask);
    }
}

static ParityState initResultState(const StageLayout& layout,
                                   const ParityState& initial,
                                   const ParityRow& row,
                                   const ActionVec& action) {
    ParityState res;
    res.second = row.second;
    res.beat = row.beat;
    res.action = action;
    res.frontFoot = initial.frontFoot;

    for (int i = 0; i < layout.columnCount; ++i) {
        uint8_t a = action[i];
        if (a == 0) continue;
        uint16_t bit = static_cast<uint16_t>(1u << i);
        res.footColumns[a] = static_cast<int8_t>(i);
        res.combinedColumns[i] = a;
        if (!(row.hasHold & bit) || initial.combinedColumns[i] != a) {
            res.movedMask |= static_cast<uint8_t>(1u << a);
        }
        if (row.hasHold & bit) {
            res.holdMask |= static_cast<uint8_t>(1u << a);
        }
    }
    if (res.footColumns[1] == -1) {
        res.footColumns[1] = initial.footColumns[1];
        res.footColumns[2] = initial.footColumns[2];
        int c1 = res.footColumns[1], c2 = res.footColumns[2];
        if (c1 >= 0 && c1 < layout.columnCount &&
            res.combinedColumns[c1] == 0) {
            res.combinedColumns[c1] = static_cast<uint8_t>(PFoot::LEFT_HEEL);
        }
        if (c2 >= 0 && c2 < layout.columnCount &&
            res.combinedColumns[c2] == 0) {
            res.combinedColumns[c2] = static_cast<uint8_t>(PFoot::LEFT_TOE);
        }
    }
    if (res.footColumns[3] == -1) {
        res.footColumns[3] = initial.footColumns[3];
        res.footColumns[4] = initial.footColumns[4];
        int c3 = res.footColumns[3], c4 = res.footColumns[4];
        if (c3 >= 0 && c3 < layout.columnCount &&
            res.combinedColumns[c3] == 0) {
            res.combinedColumns[c3] = static_cast<uint8_t>(PFoot::RIGHT_HEEL);
        }
        if (c4 >= 0 && c4 < layout.columnCount &&
            res.combinedColumns[c4] == 0) {
            res.combinedColumns[c4] = static_cast<uint8_t>(PFoot::RIGHT_TOE);
        }
    }

    PPos lp = layout.averagePoint(res.leftHeel(), res.leftToe());
    PPos rp = layout.averagePoint(res.rightHeel(), res.rightToe());
    if (lp.y > rp.y) {
        res.frontFoot = static_cast<uint8_t>(PFoot::LEFT_HEEL);
    } else if (rp.y > lp.y) {
        res.frontFoot = static_cast<uint8_t>(PFoot::RIGHT_HEEL);
    } else {
        res.frontFoot = initial.frontFoot;
    }
    return res;
}

static std::vector<ParityRow> buildParityRows(
    const StageLayout& layout, const std::vector<RawNote>& rawNotes) {
    std::vector<ParityRow> rows;
    int columnCount = layout.columnCount;
    if (columnCount <= 0 || columnCount > MAX_PARITY_COLS) return rows;

    struct ActiveHold {
        bool valid = false;
        double beat = 0.0;
        double holdLen = 0.0;
        double second = 0.0;
    };
    std::array<ActiveHold, MAX_PARITY_COLS> activeHolds{};
    uint16_t mines = 0, fakeMines = 0;
    uint16_t nextMines = 0, nextFakeMines = 0;
    uint16_t notes = 0;

    bool hasLast = false;
    double lastSecond = -1.0;
    double lastBeat = -1.0;

    auto pushRow = [&]() {
        ParityRow row;
        row.hasNoteOrHold = notes;
        row.hasMine = nextMines;
        row.hasFakeMine = nextFakeMines;
        row.holdBeat.fill(-1.0);
        row.second = lastSecond;
        row.beat = lastBeat;
        row.row = static_cast<int>(std::round(lastBeat * ROWS_PER_BEAT));
        for (int c = 0; c < columnCount; ++c) {
            if (!activeHolds[c].valid) continue;
            uint16_t bit = static_cast<uint16_t>(1u << c);
            if (!(std::abs(activeHolds[c].second - lastSecond) <
                  SECOND_EPSILON) &&
                activeHolds[c].second <= lastSecond) {
                row.hasHold |= bit;
                row.holdBeat[c] = activeHolds[c].beat;
            }
            if (std::abs(activeHolds[c].beat + activeHolds[c].holdLen -
                         lastBeat) <= 0.0005) {
                row.holdTail |= bit;
            }
        }
        rows.push_back(row);
    };

    for (const RawNote& note : rawNotes) {
        int col = note.col;
        if (col < 0 || col >= columnCount) continue;
        uint16_t bit = static_cast<uint16_t>(1u << col);
        bool isMine = (note.flags & 1u) != 0;
        bool isFake = (note.flags & 2u) != 0;

        if (isMine) {
            if (hasLast && std::abs(note.time - lastSecond) < SECOND_EPSILON) {
                if (isFake) {
                    nextFakeMines |= bit;
                } else {
                    nextMines |= bit;
                }
            } else {
                if (isFake) {
                    fakeMines |= bit;
                } else {
                    mines |= bit;
                }
            }
            continue;
        }
        if (isFake) continue;

        if (!hasLast || std::abs(note.time - lastSecond) >= SECOND_EPSILON) {
            if (hasLast) pushRow();
            lastSecond = note.time;
            lastBeat = static_cast<double>(note.row) / ROWS_PER_BEAT;
            hasLast = true;
            notes = 0;
            nextMines = mines;
            nextFakeMines = fakeMines;
            mines = 0;
            fakeMines = 0;
            for (int c = 0; c < columnCount; ++c) {
                if (activeHolds[c].valid &&
                    lastBeat > activeHolds[c].beat + activeHolds[c].holdLen +
                                   0.0005) {
                    activeHolds[c].valid = false;
                }
            }
        }
        notes |= bit;
        if (note.endrow > note.row) {
            activeHolds[col].valid = true;
            activeHolds[col].beat =
                static_cast<double>(note.row) / ROWS_PER_BEAT;
            activeHolds[col].holdLen =
                static_cast<double>(note.endrow - note.row) / ROWS_PER_BEAT;
            activeHolds[col].second = note.time;
        }
    }
    if (hasLast && notes != 0) pushRow();
    return rows;
}

struct AnalysisResult {
    std::vector<ChartMan::CandleInfo> candles;
    std::vector<ChartMan::FacingInfo> facing;
    ChartMan::FacingStats facingStats;
};

static AnalysisResult analyzeCandles(
    const StageLayout& layout, const std::vector<ParityRow>& rows,
    std::stop_token stopToken) {
    AnalysisResult out;
    int N = static_cast<int>(rows.size());
    if (N < 2 || layout.columnCount <= 0 ||
        layout.columnCount > MAX_PARITY_COLS) {
        return out;
    }

    ParityState initialState;
    std::vector<DPNodeRef> prevLayer;
    std::vector<DPNodeRef> curLayer;
    std::vector<SavedNode> allNodes;
    std::unordered_map<StateKey, uint32_t, StateKeyHash> layerMap;
    std::vector<ActionVec> perms;
    ActionVec scratchCols{};

    prevLayer.reserve(256);
    curLayer.reserve(256);
    layerMap.reserve(256);
    perms.reserve(128);
    allNodes.reserve(static_cast<size_t>(N) * 16);

    for (int r = 0; r < N; ++r) {
        if (stopToken.stop_requested()) return {};

        perms.clear();
        scratchCols.fill(0);
        generateActions(layout, rows[r], scratchCols, 0, perms, 0);
        if (perms.empty()) return out;

        curLayer.clear();
        layerMap.clear();

        if (r == 0) {
            for (const ActionVec& perm : perms) {
                ParityState childState =
                    initResultState(layout, initialState, rows[r], perm);
                StateKey key = packState(childState, layout.columnCount);
                double total =
                    getActionCost(layout, initialState, childState, rows, 0);
                auto [it, inserted] = layerMap.emplace(
                    key, static_cast<uint32_t>(curLayer.size()));
                if (inserted) {
                    uint32_t nodeIdx = static_cast<uint32_t>(allNodes.size());
                    allNodes.push_back({childState, UINT32_MAX});
                    curLayer.push_back({nodeIdx, total});
                } else if (total < curLayer[it->second].dpCost) {
                    curLayer[it->second].dpCost = total;
                    allNodes[curLayer[it->second].nodeIdx].prev = UINT32_MAX;
                }
            }
        } else {
            for (size_t pi = 0; pi < prevLayer.size(); ++pi) {
                if ((pi & 63u) == 0 && stopToken.stop_requested()) return {};
                const DPNodeRef& pRef = prevLayer[pi];
                if (!std::isfinite(pRef.dpCost)) continue;
                const ParityState parentState = allNodes[pRef.nodeIdx].state;
                for (const ActionVec& perm : perms) {
                    ParityState childState =
                        initResultState(layout, parentState, rows[r], perm);
                    StateKey key = packState(childState, layout.columnCount);
                    double total =
                        pRef.dpCost +
                        getActionCost(layout, parentState, childState, rows, r);
                    auto [it, inserted] = layerMap.emplace(
                        key, static_cast<uint32_t>(curLayer.size()));
                    if (inserted) {
                        uint32_t nodeIdx =
                            static_cast<uint32_t>(allNodes.size());
                        allNodes.push_back({childState, pRef.nodeIdx});
                        curLayer.push_back({nodeIdx, total});
                    } else if (total < curLayer[it->second].dpCost) {
                        curLayer[it->second].dpCost = total;
                        allNodes[curLayer[it->second].nodeIdx].prev =
                            pRef.nodeIdx;
                    }
                }
            }
        }

        if (curLayer.empty()) return out;
        prevLayer.swap(curLayer);
    }

    if (stopToken.stop_requested()) return {};

    // Find best node in the last row.
    uint32_t bestIdx = prevLayer[0].nodeIdx;
    double bestCost = prevLayer[0].dpCost;
    for (size_t i = 1; i < prevLayer.size(); ++i) {
        if (prevLayer[i].dpCost < bestCost) {
            bestCost = prevLayer[i].dpCost;
            bestIdx = prevLayer[i].nodeIdx;
        }
    }

    // Backtrack best path.
    std::vector<uint32_t> bestPath(N);
    uint32_t cur = bestIdx;
    for (int i = N - 1; i >= 0; --i) {
        bestPath[i] = cur;
        cur = allNodes[cur].prev;
    }

    // Extract candles.
    for (int i = 0; i < N - 1; ++i) {
        const ParityState& initState = allNodes[bestPath[i]].state;
        const ParityState& curState = allNodes[bestPath[i + 1]].state;
        const ParityRow& initRow = rows[i];
        const ParityRow& curRow = rows[i + 1];
        PlacementData data =
            getPlacementData(layout, initState, curState, &initRow, curRow);

        if (data.movedLeft &&
            std::abs(data.previousLeftPos.y - data.leftPos.y) > 1.3) {
            int col = curState.footColumns[1];
            if (col == -1) col = curState.footColumns[2];
            out.candles.push_back({curRow.row, col, 1, curRow.second});
        }
        if (data.movedRight &&
            std::abs(data.previousRightPos.y - data.rightPos.y) > 1.3) {
            int col = curState.footColumns[3];
            if (col == -1) col = curState.footColumns[4];
            out.candles.push_back({curRow.row, col, 2, curRow.second});
        }
    }

    // Extract player facing direction and RSSP-style mono breakdown.
    out.facing.reserve(N);
    out.facingStats.totalRows = N;
    ChartMan::FacingDir runDir = ChartMan::FACING_NONE;
    int runLen = 0;
    auto flushMonoRun = [&]() {
        if (runLen >= MONO_THRESHOLD) {
            if (runDir == ChartMan::FACING_LEFT) {
                out.facingStats.monoLeftCount += runLen;
            } else if (runDir == ChartMan::FACING_RIGHT) {
                out.facingStats.monoRightCount += runLen;
            }
        }
    };

    for (int i = 0; i < N; ++i) {
        const ParityState& s = allNodes[bestPath[i]].state;
        PPos lp = layout.averagePoint(s.leftHeel(), s.leftToe());
        PPos rp = layout.averagePoint(s.rightHeel(), s.rightToe());
        ChartMan::FacingDir dir = ChartMan::FACING_NONE;
        if (rp.y - lp.y > 1e-6) {
            dir = ChartMan::FACING_LEFT;
            ++out.facingStats.leftCount;
        } else if (lp.y - rp.y > 1e-6) {
            dir = ChartMan::FACING_RIGHT;
            ++out.facingStats.rightCount;
        } else {
            ++out.facingStats.neutralCount;
        }
        out.facing.push_back({rows[i].row, rows[i].second, dir});

        if (dir != ChartMan::FACING_NONE && dir == runDir) {
            ++runLen;
        } else {
            flushMonoRun();
            runDir = dir;
            runLen = (dir != ChartMan::FACING_NONE) ? 1 : 0;
        }
    }
    flushMonoRun();
    out.facingStats.monoCount =
        out.facingStats.monoLeftCount + out.facingStats.monoRightCount;

    return out;
}

}  // anonymous namespace

struct ChartManImpl : public ChartMan {
    // ============================================================================================
    // ChartManImpl :: member data.

    Chart* myChart;

    std::vector<CandleInfo> myCandles;
    std::vector<FacingInfo> myFacing;
    FacingStats myFacingStats;
    uint64_t myCandlesVersion = 0;

    // Background parity/candle analysis state.
    std::jthread myCandleThread;
    std::atomic_bool myJobDone{false};
    bool myJobRunning = false;
    bool myCandlesDirty = false;
    bool myImmediateRecompute = false;
    double myDebounceTimer = 0.0;
    uint64_t myJobGeneration = 0;
    uint64_t myJobResultGen = 0;
    AnalysisResult myJobResult;

    History::EditId myApplyStepArtistId;
    History::EditId myApplyChartNameId;
    History::EditId myApplyChartDescriptionId;
    History::EditId myApplyMeterId;
    History::EditId myApplyDifficultyId;

    // ============================================================================================
    // ChartManImpl :: constructor and destructor.

    ~ChartManImpl() {
        myCandleThread.request_stop();
        if (myCandleThread.joinable()) myCandleThread.join();
    }

    ChartManImpl() {
        myChart = nullptr;

        myApplyStepArtistId = gHistory->addCallback(ApplyStepArtist);
        myApplyChartNameId = gHistory->addCallback(ApplyChartName);
        myApplyChartDescriptionId = gHistory->addCallback(ApplyChartDescription);
        myApplyMeterId = gHistory->addCallback(ApplyMeter);
        myApplyDifficultyId = gHistory->addCallback(ApplyDifficulty);
    }

    // ============================================================================================
    // ChartManImpl :: update functions.

    void update(Chart* chart) override {
        myChart = chart;
        ++myJobGeneration;
        if (myJobRunning) myCandleThread.request_stop();
        myCandles.clear();
        myFacing.clear();
        myFacingStats = FacingStats{};
        ++myCandlesVersion;
        myCandlesDirty = false;
        myImmediateRecompute = (chart != nullptr);
    }

    void updateCandles() override {
        if (!myChart || !gNotes || gNotes->empty()) {
            ++myJobGeneration;
            if (myJobRunning) myCandleThread.request_stop();
            if (!myCandles.empty() || !myFacing.empty() ||
                myFacingStats.totalRows != 0) {
                myCandles.clear();
                myFacing.clear();
                myFacingStats = FacingStats{};
                ++myCandlesVersion;
            }
            myCandlesDirty = false;
            return;
        }
        myCandlesDirty = true;
        if (myImmediateRecompute) {
            myDebounceTimer = 0.0;
            myImmediateRecompute = false;
        } else {
            myDebounceTimer = CANDLE_DEBOUNCE_SECONDS;
        }
    }

    void tick() override {
        // Harvest finished background job without blocking.
        if (myJobRunning && myJobDone.load(std::memory_order_acquire)) {
            if (myCandleThread.joinable()) myCandleThread.join();
            myJobRunning = false;
            if (myJobResultGen == myJobGeneration) {
                myCandles = std::move(myJobResult.candles);
                myFacing = std::move(myJobResult.facing);
                myFacingStats = myJobResult.facingStats;
                ++myCandlesVersion;
            }
            myJobResult = AnalysisResult{};
        }

        if (!myCandlesDirty) return;
        if (!myChart || !gNotes || gNotes->empty()) {
            myCandlesDirty = false;
            return;
        }

        if (myDebounceTimer > 0.0) {
            myDebounceTimer -= deltaTime.count();
            if (myDebounceTimer > 0.0) return;
        }

        // If an older job is still running, cooperatively cancel it and retry
        // next frame (never block the main thread).
        if (myJobRunning) {
            myCandleThread.request_stop();
            return;
        }

        const Style* style = gStyle ? gStyle->get() : nullptr;
        if (!style) {
            myCandlesDirty = false;
            return;
        }

        StageLayout layoutCopy = getStageLayout(style->id);
        std::vector<RawNote> rawNotes = snapshotNotes(gNotes);
        uint64_t gen = ++myJobGeneration;
        myJobResultGen = 0;
        myCandlesDirty = false;
        myJobRunning = true;
        myJobDone.store(false, std::memory_order_relaxed);

        myCandleThread = std::jthread(
            [this, gen, layout = std::move(layoutCopy),
             notes = std::move(rawNotes)](std::stop_token stopToken) {
                auto rows = buildParityRows(layout, notes);
                auto result = analyzeCandles(layout, rows, stopToken);
                if (!stopToken.stop_requested()) {
                    myJobResult = std::move(result);
                    myJobResultGen = gen;
                }
                myJobDone.store(true, std::memory_order_release);
            });
    }

    const std::vector<CandleInfo>& getCandles() const override {
        return myCandles;
    }

    uint64_t getCandlesVersion() const override { return myCandlesVersion; }

    const std::vector<FacingInfo>& getFacing() const override {
        return myFacing;
    }

    const FacingStats& getFacingStats() const override {
        return myFacingStats;
    }

    // ============================================================================================
    // ChartManImpl :: step artist editing.

    void myQueueStepArtist(std::string artist) {
        WriteStream stream;
        stream.writeStr(myChart->artist);
        stream.writeStr(artist);
        gHistory->addEntry(myApplyStepArtistId, stream.data(), stream.size(),
                           myChart);
    }

    static std::string ApplyStepArtist(ReadStream& in, History::Bindings bound,
                                       bool undo, bool redo) {
        std::string msg;
        std::string before = in.readStr();
        std::string after = in.readStr();
        if (in.success()) {
            const std::string& newVal = undo ? before : after;

            msg = bound.chart->description();
            msg = msg + " :: ";
            msg = msg + (undo ? "reverted" : "changed");
            msg = msg + " step artist to ";
            msg = msg + newVal;

            gSimfile->openChart(bound.chart);
            bound.chart->artist = newVal;
            gEditor->reportChanges(VCM_CHART_PROPERTIES_CHANGED);
        }
        return msg;
    }

    // ============================================================================================
    // ChartManImpl :: chart name editing.

    void myQueueChartName(std::string chartName) {
        WriteStream stream;
        stream.writeStr(myChart->chartName);
        stream.writeStr(chartName);
        gHistory->addEntry(myApplyChartNameId, stream.data(), stream.size(),
                           myChart);
    }

    static std::string ApplyChartName(ReadStream& in, History::Bindings bound,
                                      bool undo, bool redo) {
        std::string msg;
        std::string before = in.readStr();
        std::string after = in.readStr();
        if (in.success()) {
            const std::string& newVal = undo ? before : after;

            msg = bound.chart->description();
            msg = msg + " :: ";
            msg = msg + (undo ? "reverted" : "changed");
            msg = msg + " chart name to ";
            msg = msg + newVal;

            gSimfile->openChart(bound.chart);
            bound.chart->chartName = newVal;
            gEditor->reportChanges(VCM_CHART_PROPERTIES_CHANGED);
        }
        return msg;
    }

    // ============================================================================================
    // ChartManImpl :: chart description editing.

    void myQueueChartDescription(std::string description) {
        WriteStream stream;
        stream.writeStr(myChart->chartDescription);
        stream.writeStr(description);
        gHistory->addEntry(myApplyChartDescriptionId, stream.data(),
                           stream.size(), myChart);
    }

    static std::string ApplyChartDescription(ReadStream& in,
                                             History::Bindings bound, bool undo,
                                             bool redo) {
        std::string msg;
        std::string before = in.readStr();
        std::string after = in.readStr();
        if (in.success()) {
            const std::string& newVal = undo ? before : after;

            msg = bound.chart->description();
            msg = msg + " :: ";
            msg = msg + (undo ? "reverted" : "changed");
            msg = msg + " description to ";
            msg = msg + newVal;

            gSimfile->openChart(bound.chart);
            bound.chart->chartDescription = newVal;
            gEditor->reportChanges(VCM_CHART_PROPERTIES_CHANGED);
        }
        return msg;
    }

    // ============================================================================================
    // ChartManImpl :: meter editing.

    void myQueueMeter(int meter) {
        WriteStream stream;
        stream.write<int>(myChart->meter);
        stream.write<int>(meter);
        gHistory->addEntry(myApplyMeterId, stream.data(), stream.size(),
                           myChart);
    }

    static std::string ApplyMeter(ReadStream& in, History::Bindings bound,
                                  bool undo, bool redo) {
        std::string msg;
        int before = in.read<int>();
        int after = in.read<int>();
        if (in.success()) {
            int newVal = undo ? before : after;

            msg = bound.chart->description();
            msg = msg + " :: ";
            msg = msg + (undo ? "reverted" : "changed");
            msg = msg + " meter to ";
            Str::appendVal(msg, newVal);

            gSimfile->openChart(bound.chart);
            bound.chart->meter = newVal;
            gEditor->reportChanges(VCM_CHART_PROPERTIES_CHANGED);
        }
        return msg;
    }

    // ============================================================================================
    // ChartManImpl :: difficulty editing.

    void myQueueDifficulty(Difficulty difficulty) {
        WriteStream stream;
        stream.write<int>(myChart->difficulty);
        stream.write<int>(difficulty);
        gHistory->addEntry(myApplyDifficultyId, stream.data(), stream.size(),
                           myChart);
    }

    static std::string ApplyDifficulty(ReadStream& in, History::Bindings bound,
                                       bool undo, bool redo) {
        std::string msg;
        int before = in.read<int>();
        int after = in.read<int>();
        if (in.success()) {
            Difficulty newDiff = static_cast<Difficulty>(undo ? before : after);

            msg = bound.chart->description();
            msg = msg + " :: ";
            msg = msg + (undo ? "reverted" : "changed");
            msg = msg + " difficulty to ";
            msg = msg + GetDifficultyName(newDiff);

            gSimfile->openChart(bound.chart);
            bound.chart->difficulty = newDiff;
            gSimfile->sortCharts();
            gEditor->reportChanges(VCM_CHART_PROPERTIES_CHANGED);
        }
        return msg;
    }

    // ============================================================================================
    // ChartManImpl :: set functions.

    void setDifficulty(Difficulty difficulty) override {
        if (myChart && myChart->difficulty != difficulty) {
            myQueueDifficulty(difficulty);
        }
    }

    void setStepArtist(std::string artist) override {
        if (myChart && myChart->artist != artist) {
            myQueueStepArtist(artist);
        }
    }

    void setChartName(std::string chartName) override {
        if (myChart && myChart->chartName != chartName) {
            myQueueChartName(chartName);
        }
    }

    void setChartDescription(std::string description) override {
        if (myChart && myChart->chartDescription != description) {
            myQueueChartDescription(description);
        }
    }

    void setMeter(int meter) override {
        if (myChart && myChart->meter != meter) {
            myQueueMeter(meter);
        }
    }

    // ============================================================================================
    // ChartManImpl :: get functions.

    bool isOpen() const override { return (myChart != nullptr); }

    bool isClosed() const override { return (myChart == nullptr); }

    std::string getStepArtist() const override {
        return myChart ? myChart->artist : std::string();
    }

    std::string getChartName() const override {
        return myChart ? myChart->chartName : std::string();
    }

    std::string getChartDescription() const override {
        return myChart ? myChart->chartDescription : std::string();
    }

    Difficulty getDifficulty() const override {
        return myChart ? myChart->difficulty : DIFF_BEGINNER;
    }

    int getMeter() const override { return myChart ? myChart->meter : 1; }

    std::string getDescription() const override {
        return myChart ? myChart->description() : std::string();
    }

    const Chart* get() const override { return myChart; }

    // ============================================================================================
    // ChartManImpl :: stream breakdown.

    enum StreamType { STREAM_BREAK, STREAM_16TH, STREAM_24TH, STREAM_32ND };

    struct StreamItem {
        int row, endrow;
        StreamType type;
    };

    static std::vector<BreakdownItem> ToBreakdown(
        const std::vector<StreamItem>& items, bool compressed) {
        std::vector<BreakdownItem> out;
        BreakdownItem item = {-1, -1};
        if (compressed) {
            StreamType compressed_type = STREAM_BREAK;
            double m_16s = 0;
            double m_24s = 0;
            double m_32s = 0;
            for (auto it : items) {
                int measures = (it.endrow - it.row) / ROWS_PER_MEASURE;
                compressed_type = std::max(it.type, compressed_type);
                switch (it.type) {
                    case STREAM_16TH:
                        m_16s += measures;
                        break;
                    case STREAM_24TH:
                        m_24s += measures;
                        break;
                    case STREAM_32ND:
                        m_32s += measures;
                        break;
                    default:
                        break;
                }
            }
            if (compressed_type == STREAM_BREAK) return out;

            if (m_24s > m_32s && compressed_type > STREAM_24TH) {
                compressed_type = STREAM_24TH;
            }
            if (m_16s > m_32s && m_16s > m_24s &&
                compressed_type > STREAM_16TH) {
                compressed_type = STREAM_16TH;
            }

            double multiplier = 1.0;
            if (compressed_type == STREAM_24TH) {
                multiplier = 1.5;
            } else if (compressed_type == STREAM_32ND) {
                multiplier = 2.0;
            }

            int compressed_run = 0;
            int compressed_break = 0;
            int end_row = 0;
            for (auto it = items.begin(); it < items.end();
                 std::advance(it, 1)) {
                if ((it == items.begin() || std::next(it) == items.end()) &&
                    it->type == STREAM_BREAK) {
                    continue;
                }

                if (item.row == -1) item.row = it->row;

                int measures = static_cast<int>((it->endrow - it->row) /
                                                ROWS_PER_MEASURE * multiplier);

                if (compressed_type <= it->type && compressed_break == 0) {
                    compressed_run += measures;
                    end_row = it->endrow;
                } else if (compressed_type > it->type && compressed_run == 0) {
                    compressed_break += measures;
                } else if (compressed_type <= it->type &&
                           compressed_break != 0) {
                    compressed_run = measures;
                    item.endrow = it->row;
                    if (compressed_break <= 4) {
                        item.text = "-";
                    } else if (compressed_break < 32) {
                        item.text = "/";
                    } else {
                        item.text = "|";
                    }
                    if (!out.empty()) out.emplace_back(item);
                    item.row = it->row;
                    end_row = it->endrow;
                    compressed_break = 0;
                } else if (compressed_type > it->type && compressed_run != 0) {
                    item.endrow = end_row;
                    item.text = std::to_string(compressed_run);
                    compressed_break = measures;
                    out.emplace_back(item);
                    item.row = it->row;
                    compressed_run = 0;
                }
            }
            if (compressed_run > 0) {
                item.text = std::to_string(compressed_run);
                item.endrow = end_row;
                out.emplace_back(item);
            }
        } else {
            for (auto it = items.begin(); it < items.end();
                 std::advance(it, 1)) {
                if ((it == items.begin() || std::next(it) == items.end()) &&
                    it->type == STREAM_BREAK) {
                    continue;
                }

                int measures = (it->endrow - it->row) / ROWS_PER_MEASURE;

                if (measures <= 1 && it != items.begin() &&
                    std::next(it) != items.end() &&
                    it->type < std::prev(it)->type &&
                    it->type < std::next(it)->type) {
                    continue;
                }

                switch (it->type) {
                    case STREAM_BREAK:
                        item.text = "(" + std::to_string(measures) + ")";
                        break;
                    case STREAM_16TH:
                        item.text = std::to_string(measures);
                        break;
                    case STREAM_24TH:
                        item.text = "/" + std::to_string(measures) + "/";
                        break;
                    case STREAM_32ND:
                        item.text = "*" + std::to_string(measures) + "*";
                        break;
                }
                item.row = it->row;
                item.endrow = it->endrow;
                out.emplace_back(item);
            }
        }
        return out;
    }

    std::vector<BreakdownItem> getStreamBreakdown(
        int* totalMeasures, int* total16thMeasures,
        bool compressed) const override {
        int dummy;
        if (!totalMeasures) totalMeasures = &dummy;
        if (!total16thMeasures) total16thMeasures = &dummy;

        *totalMeasures = 0;
        double total_16ths = 0;
        std::vector<BreakdownItem> out;
        if (gNotes->empty()) return out;

        auto first = gNotes->begin();
        auto last = std::prev(gNotes->end());
        while (first != last && first->isMine) ++first;
        while (last != first && last->isMine) --last;
        if (last == first) return out;

        auto last_measure = [&](int row) {
            return std::max(0, (row / ROWS_PER_MEASURE - 1) * ROWS_PER_MEASURE);
        };
        auto start_of_measure = [&](int row) {
            return (row / ROWS_PER_MEASURE) * ROWS_PER_MEASURE;
        };
        auto next_measure = [&](int row) {
            return (row / ROWS_PER_MEASURE + 1) * ROWS_PER_MEASURE;
        };

        std::vector<StreamItem> items;
        StreamType last_measure_type = STREAM_BREAK;
        StreamType sequence_type = STREAM_BREAK;
        int sequence_begin = 0;
        int note_measure = 0;
        int notes_in_measure = 0;
        for (const ExpandedNote *n = first, *next; n <= gNotes->end();
             n = next) {
            next = std::next(n);
            while ((next->isMine || next->isFake || next->row == n->row) &&
                   next <= last) {
                ++next;
            }

            int row = (n > last)
                          ? next_measure(last->endrow + ROWS_PER_MEASURE)
                          : n->row;

            if (note_measure != start_of_measure(row)) {
                if (notes_in_measure >= 32) {
                    last_measure_type = STREAM_32ND;
                } else if (notes_in_measure >= 24) {
                    last_measure_type = STREAM_24TH;
                } else if (notes_in_measure >= 16) {
                    last_measure_type = STREAM_16TH;
                } else {
                    last_measure_type = STREAM_BREAK;
                }
                notes_in_measure = 1;
            } else {
                notes_in_measure++;
            }

            if (next_measure(note_measure) < start_of_measure(row) &&
                sequence_type != STREAM_BREAK) {
                int new_measure = (last_measure_type == STREAM_BREAK)
                                      ? start_of_measure(note_measure)
                                      : next_measure(note_measure);
                items.emplace_back(sequence_begin, new_measure, sequence_type);
                sequence_type = STREAM_BREAK;
                sequence_begin = new_measure;
            }

            if (last_measure_type != sequence_type ||
                (n > last && sequence_begin != last_measure(row))) {
                items.emplace_back(sequence_begin, last_measure(row),
                                   sequence_type);
                sequence_type = last_measure_type;
                sequence_begin = last_measure(row);
            }

            note_measure = start_of_measure(row);
        }

        for (auto& i : items) {
            if (i.type != STREAM_BREAK) {
                int measures =
                    (i.endrow - i.row + ROWS_PER_BEAT) / ROWS_PER_MEASURE;
                *totalMeasures += measures;
                switch (i.type) {
                    case STREAM_16TH:
                        total_16ths += measures;
                        break;
                    case STREAM_24TH:
                        total_16ths += measures * 1.5;
                        break;
                    case STREAM_32ND:
                        total_16ths += measures * 2;
                        break;
                    default:
                        break;
                }
            }
        }

        *total16thMeasures = static_cast<int>(total_16ths);
        return ToBreakdown(items, compressed);
    }

    // ============================================================================================
    // ChartManImpl :: meter estimation.

    double getEstimatedMeter() const override {
        RatingEstimator hm("assets/rating estimate data.txt");
        return hm.estimateRating();
    }
};  // ChartManImpl

// ================================================================================================
// Chart :: create and destroy.

ChartMan* gChart = nullptr;

void ChartMan::create() { gChart = new ChartManImpl; }

void ChartMan::destroy() {
    delete CHART_MAN;
    gChart = nullptr;
}

};  // namespace Vortex