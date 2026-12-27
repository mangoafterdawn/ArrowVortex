#include <Managers/SectionMan.h>

#include <Core/ByteStream.h>
#include <Core/Utils.h>
#include <Core/Xmr.h>

#include <Editor/Clipboard.h>
#include <Editor/Common.h>
#include <Editor/Editor.h>
#include <Editor/History.h>
#include <Editor/Selection.h>

#include <Managers/ChartMan.h>
#include <Managers/NoteMan.h>
#include <Managers/SimfileMan.h>
#include <Managers/StyleMan.h>

#include <Simfile/Chart.h>
#include <Simfile/NoteList.h>
#include <Simfile/Simfile.h>

#include <System/File.h>
#include <System/System.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <random>
#include <utility>
#include <functional>

#define SECTION_MAN ((SectionManImpl*)gSectionMan)

namespace Vortex {

const char* const kSectionGlyphNames[NUM_SECTION_GLYPHS] = {
    "crop start",        "crop end",        "shift up", "shift down",
    "mirror horizontal", "mirror vertical", "modified", "base",
    "refresh"};

namespace {

static uint32_t RandomSaturatedColor() {
    static std::mt19937 rng{std::random_device{}()};
    std::uniform_real_distribution<float> hue(0.0f, 6.0f);
    float hp = hue(rng);
    float s = 0.72f;
    float v = 1.0f;
    float c = v * s;
    float x = c * (1.0f - std::fabs(std::fmod(hp, 2.0f) - 1.0f));
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (hp < 1.0f) {
        r = c;
        g = x;
    } else if (hp < 2.0f) {
        r = x;
        g = c;
    } else if (hp < 3.0f) {
        g = c;
        b = x;
    } else if (hp < 4.0f) {
        g = x;
        b = c;
    } else if (hp < 5.0f) {
        r = x;
        b = c;
    } else {
        r = c;
        b = x;
    }
    float m = v - c;
    return ToColor32(r + m, g + m, b + m, 1.0f);
}

static std::string ChartKey(const Chart* chart) {
    if (!chart || !chart->style) return std::string();
    std::string key;
    key += chart->style->id;
    key += "/";
    key += std::to_string(static_cast<int>(chart->difficulty));
    key += "/";
    key += std::to_string(chart->meter);
    key += "/";
    key += chart->artist;
    key += "/";
    key += chart->chartName;
    return key;
}

static bool NotesMatch(const Note& a, const Note& b) {
    return a.row == b.row && a.endrow == b.endrow && a.col == b.col &&
           a.player == b.player && a.type == b.type && a.quant == b.quant;
}

static bool ModsEqual(const SectionMods& a, const SectionMods& b) {
    return a.mirrorH == b.mirrorH && a.mirrorV == b.mirrorV &&
           a.shiftSteps == b.shiftSteps && a.shiftQuant == b.shiftQuant &&
           a.cropStart == b.cropStart && a.cropLength == b.cropLength &&
           a.cropQuant == b.cropQuant;
}

static bool SectionsEqual(const std::vector<Section>& a,
                          const std::vector<Section>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const Section& sa = a[i];
        const Section& sb = b[i];
        if (sa.isBase != sb.isBase || sa.isLabel != sb.isLabel || sa.id != sb.id ||
            sa.groupId != sb.groupId || sa.name != sb.name ||
            sa.customName != sb.customName || sa.copyName != sb.copyName ||
            sa.startRow != sb.startRow || sa.lengthRows != sb.lengthRows ||
            sa.color != sb.color || sa.order != sb.order ||
            sa.hasAlt != sb.hasAlt || !ModsEqual(sa.mods, sb.mods) ||
            sa.pattern.size() != sb.pattern.size() ||
            sa.alt.size() != sb.alt.size()) {
            return false;
        }
        for (size_t j = 0; j < sa.pattern.size(); ++j) {
            if (!NotesMatch(sa.pattern[j], sb.pattern[j])) return false;
        }
        for (size_t j = 0; j < sa.alt.size(); ++j) {
            if (sa.alt[j].isAdd != sb.alt[j].isAdd ||
                !NotesMatch(sa.alt[j].note, sb.alt[j].note)) {
                return false;
            }
        }
    }
    return true;
}

static bool NotesEqual(const NoteList& a, const NoteList& b) {
    if (a.size() != b.size()) return false;
    const Note* pa = a.begin();
    const Note* pb = b.begin();
    for (int i = 0; i < a.size(); ++i) {
        if (!NotesMatch(pa[i], pb[i])) return false;
    }
    return true;
}

static void SyncCopyToBase(Section& copy, int baseLen) {
    baseLen = std::max(1, baseLen);
    copy.lengthRows = baseLen;
    copy.mods.cropStart = std::clamp(copy.mods.cropStart, 0, baseLen - 1);
    if (copy.mods.cropLength >= 0 &&
        copy.mods.cropStart + copy.mods.cropLength >= baseLen) {
        copy.mods.cropLength = -1;
    }
}

static int MirrorCol(int col, bool horizontal, int numCols) {
    if (gStyle && gStyle->get()) {
        const auto& table = horizontal ? gStyle->get()->mirrorTableH
                                       : gStyle->get()->mirrorTableV;
        if (col >= 0 && col < static_cast<int>(table.size())) {
            return table[col];
        }
    }
    return (numCols > 0) ? (numCols - 1 - col) : col;
}

struct ModdedNote {
    Note note;
    int baseIndex;  // Index in base->pattern, or -1 for alt additions.
};

static Note InverseNoteMods(Note n, const SectionMods& mods, int numCols) {
    if (mods.mirrorV) {
        int col = MirrorCol(static_cast<int>(n.col), false, numCols);
        n.col = (col >= 0 && col < numCols) ? col : 0;
    }
    if (mods.mirrorH) {
        int col = MirrorCol(static_cast<int>(n.col), true, numCols);
        n.col = (col >= 0 && col < numCols) ? col : 0;
    }
    int shiftRows =
        -mods.shiftSteps * (ROWS_PER_MEASURE / std::max(1, mods.shiftQuant));
    n.row -= shiftRows;
    n.endrow -= shiftRows;
    return n;
}

static std::vector<ModdedNote> ApplyModsIndexed(const std::vector<Note>& base,
                                                const SectionMods& mods,
                                                int baseLength, int numCols) {
    std::vector<ModdedNote> out;
    out.reserve(base.size());
    for (size_t i = 0; i < base.size(); ++i) {
        out.push_back({base[i], static_cast<int>(i)});
    }

    // 1. Shift (and clamp to [0, baseLength) so out-of-range alt notes stay
    // hidden until shifted back into range).
    int shiftRows =
        -mods.shiftSteps * (ROWS_PER_MEASURE / std::max(1, mods.shiftQuant));
    {
        std::vector<ModdedNote> clamped;
        clamped.reserve(out.size());
        for (ModdedNote mn : out) {
            mn.note.row += shiftRows;
            mn.note.endrow += shiftRows;
            if (mn.note.endrow < 0 || mn.note.row >= baseLength) continue;
            bool wasHold = (mn.note.endrow > mn.note.row);
            if (mn.note.row < 0) mn.note.row = 0;
            if (mn.note.endrow >= baseLength) mn.note.endrow = baseLength - 1;
            if (mn.note.endrow < mn.note.row) mn.note.endrow = mn.note.row;
            if (wasHold && mn.note.endrow == mn.note.row &&
                mn.note.type == NOTE_ROLL) {
                mn.note.type = NOTE_STEP_OR_HOLD;
            }
            clamped.push_back(mn);
        }
        out = std::move(clamped);
    }

    // 2. Mirror horizontally.
    if (mods.mirrorH) {
        for (ModdedNote& mn : out) {
            int col = MirrorCol(static_cast<int>(mn.note.col), true, numCols);
            mn.note.col = (col >= 0 && col < numCols) ? col : 0;
        }
    }

    // 3. Mirror vertically.
    if (mods.mirrorV) {
        for (ModdedNote& mn : out) {
            int col = MirrorCol(static_cast<int>(mn.note.col), false, numCols);
            mn.note.col = (col >= 0 && col < numCols) ? col : 0;
        }
    }

    // 4. Crop.
    int cropStart = std::clamp(mods.cropStart, 0, baseLength);
    int cropEnd = (mods.cropLength >= 0)
                      ? std::min(baseLength, cropStart + mods.cropLength)
                      : baseLength;
    if (cropEnd <= cropStart) return {};

    if (cropStart > 0 || cropEnd < baseLength) {
        std::vector<ModdedNote> cropped;
        cropped.reserve(out.size());
        for (ModdedNote mn : out) {
            if (mn.note.row >= cropEnd || mn.note.endrow < cropStart) continue;
            bool wasHold = (mn.note.endrow > mn.note.row);
            if (mn.note.row < cropStart) mn.note.row = cropStart;
            if (mn.note.endrow > cropEnd - 1) mn.note.endrow = cropEnd - 1;
            if (mn.note.endrow < mn.note.row) mn.note.endrow = mn.note.row;
            if (wasHold && mn.note.endrow == mn.note.row &&
                mn.note.type == NOTE_ROLL) {
                mn.note.type = NOTE_STEP_OR_HOLD;
            }
            cropped.push_back(mn);
        }
        out = std::move(cropped);
    }
    return out;
}

static std::vector<Note> ApplyMods(const std::vector<Note>& base,
                                   const SectionMods& mods, int baseLength,
                                   int numCols) {
    auto indexed = ApplyModsIndexed(base, mods, baseLength, numCols);
    std::vector<Note> out;
    out.reserve(indexed.size());
    for (const ModdedNote& mn : indexed) out.push_back(mn.note);
    return out;
}

static std::vector<Note> ApplySectionPattern(const std::vector<Note>& base,
                                             const std::vector<AltPatch>& alt,
                                             const SectionMods& mods,
                                             int baseLength, int numCols) {
    std::vector<Note> patched = base;
    for (const AltPatch& ap : alt) {
        if (ap.isAdd) continue;
        for (auto it = patched.begin(); it != patched.end(); ++it) {
            if (NotesMatch(*it, ap.note)) {
                patched.erase(it);
                break;
            }
        }
    }
    for (const AltPatch& ap : alt) {
        if (!ap.isAdd) continue;
        // A local note replaces any base note on the same row and column.
        patched.erase(std::remove_if(patched.begin(), patched.end(),
                                     [&](const Note& n) {
                                         return CompareRowCol(n, ap.note) == 0;
                                     }),
                      patched.end());
        patched.push_back(ap.note);
    }
    std::sort(patched.begin(), patched.end(), LessThanRowCol<Note, Note>);
    return ApplyMods(patched, mods, baseLength, numCols);
}

static void MirrorCols(Note& n, bool horizontal, bool vertical, int numCols) {
    if (horizontal) n.col = MirrorCol(static_cast<int>(n.col), true, numCols);
    if (vertical) n.col = MirrorCol(static_cast<int>(n.col), false, numCols);
}

// Updates a copy for a mirror that fully covers its base, itself, or both.
// Local edits are relative to the base, so they mirror with it. The copy's
// toggles flip when only one of the two is mirrored, which keeps the copy
// right when it is covered and unchanged when it is not.
static void MirrorCopy(Section& copy, bool baseCovered, bool copyCovered,
                       bool horizontal, bool vertical, int numCols) {
    if (baseCovered) {
        for (AltPatch& ap : copy.alt) {
            MirrorCols(ap.note, horizontal, vertical, numCols);
        }
    }
    if (baseCovered != copyCovered) {
        copy.mods.mirrorH = copy.mods.mirrorH != horizontal;
        copy.mods.mirrorV = copy.mods.mirrorV != vertical;
    }
}

// Recomputes a copy's local edits for the rows (copy-relative) changed by a
// note edit. `base` must be the base pattern as it is after the edit. Rows that
// were not edited keep their existing patches, so they keep following the base.
static std::vector<AltPatch> ReconcileCopyAlt(
    const std::vector<Note>& base, const std::vector<AltPatch>& oldAlt,
    const SectionMods& mods, const std::set<int>& editedRows,
    const std::vector<Note>& actual, int baseLength, int numCols,
    const std::function<bool(int)>& ownsRow) {
    // If the edit reached this copy, rows holding local edits are compared as
    // well. A locally deleted note leaves nothing to select, and would
    // otherwise come back when the base changes on that row.
    std::set<int> rows = editedRows;
    if (!editedRows.empty()) {
        for (const AltPatch& ap : oldAlt) {
            auto shown = ApplyMods({ap.note}, mods, baseLength, numCols);
            if (!shown.empty() && ownsRow(shown.front().row)) {
                rows.insert(shown.front().row);
            }
        }
    }

    std::vector<AltPatch> newAlt;
    for (const AltPatch& ap : oldAlt) {
        // Patches hidden by shift/crop are kept too.
        auto shown = ApplyMods({ap.note}, mods, baseLength, numCols);
        if (shown.empty() || !rows.count(shown.front().row)) {
            newAlt.push_back(ap);
        }
    }

    std::vector<ModdedNote> expected;
    for (const ModdedNote& mn :
         ApplyModsIndexed(base, mods, baseLength, numCols)) {
        if (rows.count(mn.note.row)) expected.push_back(mn);
    }
    std::sort(expected.begin(), expected.end(),
              [](const ModdedNote& a, const ModdedNote& b) {
                  return LessThanRowCol(a.note, b.note);
              });

    std::vector<Note> edited;
    for (const Note& n : actual) {
        if (rows.count(n.row)) edited.push_back(n);
    }
    std::sort(edited.begin(), edited.end(), LessThanRowCol<Note, Note>);

    auto pushRemoval = [&](const ModdedNote& mn) {
        newAlt.push_back({false, base[mn.baseIndex]});
    };
    auto pushAdd = [&](const Note& n) {
        newAlt.push_back({true, InverseNoteMods(n, mods, numCols)});
    };

    size_t ei = 0, ai = 0;
    while (ei < expected.size() && ai < edited.size()) {
        int cmp = CompareRowCol(expected[ei].note, edited[ai]);
        if (cmp < 0) {
            pushRemoval(expected[ei++]);
        } else if (cmp > 0) {
            pushAdd(edited[ai++]);
        } else {
            if (!NotesMatch(expected[ei].note, edited[ai])) {
                pushRemoval(expected[ei]);
                pushAdd(edited[ai]);
            }
            ++ei;
            ++ai;
        }
    }
    while (ei < expected.size()) pushRemoval(expected[ei++]);
    while (ai < edited.size()) pushAdd(edited[ai++]);
    return newAlt;
}

static void ShiftNotesForInsert(std::vector<Note>& notes, int relStart,
                                int numRows) {
    if (numRows > 0) {
        for (Note& n : notes) {
            if (n.row >= relStart) n.row += numRows;
            if (n.endrow >= relStart) n.endrow += numRows;
        }
    } else if (numRows < 0) {
        int delEnd = relStart - numRows;
        std::vector<Note> out;
        out.reserve(notes.size());
        for (Note n : notes) {
            if (n.row >= delEnd) {
                n.row += numRows;
                n.endrow += numRows;
                out.push_back(n);
            } else if (n.endrow < relStart) {
                out.push_back(n);
            } else if (n.row < relStart && n.endrow >= delEnd) {
                n.endrow += numRows;
                out.push_back(n);
            }
        }
        notes = std::move(out);
    }
}

// ================================================================================================
// Binary serialization (used for undo history and compact sidecar payloads).

static void EncodeSection(WriteStream& out, const Section& s) {
    uint8_t flags = (s.isBase ? 1 : 0) | (s.hasAlt ? 2 : 0) |
                    (s.mods.mirrorH ? 4 : 0) | (s.mods.mirrorV ? 8 : 0) |
                    (s.isLabel ? 16 : 0);
    out.write<uint8_t>(flags);
    out.write<int32_t>(s.id);
    out.write<int32_t>(s.groupId);
    out.writeStr(s.name);
    out.writeStr(s.customName);
    out.writeStr(s.copyName);
    out.write<int32_t>(s.startRow);
    out.write<int32_t>(s.lengthRows);
    out.write<uint32_t>(s.color);
    out.write<int32_t>(s.order);
    out.write<int32_t>(s.mods.shiftSteps);
    out.write<int32_t>(s.mods.shiftQuant);
    out.write<int32_t>(s.mods.cropStart);
    out.write<int32_t>(s.mods.cropLength);
    out.write<int32_t>(s.mods.cropQuant);

    out.writeNum(static_cast<uint32_t>(s.pattern.size()));
    for (const Note& n : s.pattern) EncodeNote(out, n);

    out.writeNum(static_cast<uint32_t>(s.alt.size()));
    for (const AltPatch& ap : s.alt) {
        out.write<uint8_t>(ap.isAdd ? 1 : 0);
        EncodeNote(out, ap.note);
    }
}

static void DecodeSection(ReadStream& in, Section& s) {
    uint8_t flags = in.read<uint8_t>();
    s.isBase = (flags & 1) != 0;
    s.isLabel = (flags & 16) != 0;
    s.hasAlt = (flags & 2) != 0;
    s.mods.mirrorH = (flags & 4) != 0;
    s.mods.mirrorV = (flags & 8) != 0;

    s.id = in.read<int32_t>();
    s.groupId = in.read<int32_t>();
    s.name = in.readStr();
    s.customName = in.readStr();
    s.copyName = in.readStr();
    s.startRow = in.read<int32_t>();
    s.lengthRows = in.read<int32_t>();
    s.color = in.read<uint32_t>();
    s.order = in.read<int32_t>();
    s.mods.shiftSteps = in.read<int32_t>();
    s.mods.shiftQuant = in.read<int32_t>();
    s.mods.cropStart = in.read<int32_t>();
    s.mods.cropLength = in.read<int32_t>();
    s.mods.cropQuant = std::max(1, in.read<int32_t>());

    uint32_t patCount = in.readNum();
    s.pattern.clear();
    if (in.success()) {
        s.pattern.reserve(patCount);
        for (uint32_t i = 0; i < patCount && in.success(); ++i) {
            Note n = {};
            DecodeNote(in, n);
            s.pattern.push_back(n);
        }
    }

    uint32_t altCount = in.readNum();
    s.alt.clear();
    if (in.success()) {
        s.alt.reserve(altCount);
        for (uint32_t i = 0; i < altCount && in.success(); ++i) {
            AltPatch ap;
            ap.isAdd = (in.read<uint8_t>() != 0);
            DecodeNote(in, ap.note);
            s.alt.push_back(ap);
        }
    }
}

static void EncodeSections(WriteStream& out, const std::vector<Section>& secs) {
    out.writeNum(static_cast<uint32_t>(secs.size()));
    for (const Section& s : secs) EncodeSection(out, s);
}

static std::vector<Section> DecodeSections(ReadStream& in) {
    std::vector<Section> secs;
    uint32_t count = in.readNum();
    if (!in.success()) return secs;
    secs.reserve(count);
    for (uint32_t i = 0; i < count && in.success(); ++i) {
        Section s;
        DecodeSection(in, s);
        secs.push_back(std::move(s));
    }
    return secs;
}

// ================================================================================================
// XMR sidecar serialization (.avsections).

static void WriteSectionNode(XmrNode* sn, const Section& s) {
    sn->addAttrib("id", static_cast<long>(s.id));
    sn->addAttrib("isBase", s.isBase);
    sn->addAttrib("isLabel", s.isLabel);
    sn->addAttrib("groupId", static_cast<long>(s.groupId));
    sn->addAttrib("name", s.name.c_str());
    sn->addAttrib("customName", s.customName.c_str());
    sn->addAttrib("copyName", s.copyName.c_str());
    sn->addAttrib("startRow", static_cast<long>(s.startRow));
    sn->addAttrib("lengthRows", static_cast<long>(s.lengthRows));
    sn->addAttrib("order", static_cast<long>(s.order));
    sn->addAttrib("color", static_cast<double>(s.color));
    sn->addAttrib("mirrorH", s.mods.mirrorH);
    sn->addAttrib("mirrorV", s.mods.mirrorV);
    sn->addAttrib("shiftSteps", static_cast<long>(s.mods.shiftSteps));
    sn->addAttrib("shiftQuant", static_cast<long>(s.mods.shiftQuant));
    sn->addAttrib("cropStart", static_cast<long>(s.mods.cropStart));
    sn->addAttrib("cropLength", static_cast<long>(s.mods.cropLength));
    sn->addAttrib("cropQuant", static_cast<long>(s.mods.cropQuant));
    sn->addAttrib("altSpace", static_cast<long>(1));
    sn->addAttrib("hasAlt", s.hasAlt);

    if (!s.pattern.empty()) {
        NoteList patList;
        for (const Note& n : s.pattern) patList.append(n);
        WriteStream ws;
        patList.encode(ws, false);
        std::string b64;
        Base64Encode(b64, ws.data(), ws.size());
        sn->addAttrib("notesData", b64.c_str());
    }
    if (!s.alt.empty()) {
        WriteStream ws;
        ws.writeNum(static_cast<uint32_t>(s.alt.size()));
        for (const AltPatch& ap : s.alt) {
            ws.write<uint8_t>(ap.isAdd ? 1 : 0);
            EncodeNote(ws, ap.note);
        }
        std::string b64;
        Base64Encode(b64, ws.data(), ws.size());
        sn->addAttrib("altData", b64.c_str());
    }
}

static void ReadSectionNode(XmrNode* sn, Section& s, int numCols = 0) {
    s.id = static_cast<int>(sn->get("id", 0));
    s.isBase = sn->get("isBase", false);
    s.isLabel = sn->get("isLabel", false);
    s.groupId = static_cast<int>(sn->get("groupId", 0));
    s.name = sn->get("name", "");
    s.customName = sn->get("customName", "");
    s.copyName = sn->get("copyName", "");
    s.startRow = static_cast<int>(sn->get("startRow", 0));
    s.lengthRows = static_cast<int>(sn->get("lengthRows", 0));
    s.order = static_cast<int>(sn->get("order", 0));
    s.color = static_cast<uint32_t>(sn->get("color", 0.0));
    s.mods.mirrorH = sn->get("mirrorH", false);
    s.mods.mirrorV = sn->get("mirrorV", false);
    s.mods.shiftSteps = static_cast<int>(sn->get("shiftSteps", 0));
    s.mods.shiftQuant = std::max(1, static_cast<int>(sn->get("shiftQuant", 16)));
    s.mods.cropStart = static_cast<int>(sn->get("cropStart", 0));
    s.mods.cropLength = static_cast<int>(sn->get("cropLength", -1));
    s.mods.cropQuant = std::max(1, static_cast<int>(sn->get("cropQuant", 16)));
    int altSpace = static_cast<int>(sn->get("altSpace", 0));
    s.hasAlt = sn->get("hasAlt", false);

    if (const char* notesData = sn->get("notesData")) {
        std::vector<uint8_t> buf;
        Base64Decode(buf, notesData);
        if (!buf.empty()) {
            ReadStream rs(buf.data(), static_cast<int>(buf.size()));
            NoteList patList;
            patList.decode(rs, 0);
            if (rs.success()) {
                s.pattern.assign(patList.begin(), patList.end());
            }
        }
    } else {
        // Backward compatibility with legacy per-note child nodes.
        for (XmrNode* nn = sn->child("note"); nn; nn = nn->next("note")) {
            Note pn = {};
            pn.row = static_cast<int>(nn->get("row", 0));
            pn.endrow = static_cast<int>(nn->get("endrow", 0));
            pn.col = static_cast<uint32_t>(nn->get("col", 0));
            pn.player = static_cast<uint32_t>(nn->get("player", 0));
            pn.type = static_cast<uint32_t>(nn->get("type", 0));
            pn.quant = static_cast<uint32_t>(nn->get("quant", 4));
            s.pattern.push_back(pn);
        }
    }

    if (const char* altData = sn->get("altData")) {
        std::vector<uint8_t> buf;
        Base64Decode(buf, altData);
        if (!buf.empty()) {
            ReadStream rs(buf.data(), static_cast<int>(buf.size()));
            uint32_t count = rs.readNum();
            if (rs.success()) {
                s.alt.reserve(count);
                for (uint32_t i = 0; i < count && rs.success(); ++i) {
                    AltPatch ap;
                    ap.isAdd = (rs.read<uint8_t>() != 0);
                    DecodeNote(rs, ap.note);
                    s.alt.push_back(ap);
                }
            }
        }
    } else {
        // Backward compatibility with legacy per-alt child nodes.
        for (XmrNode* an = sn->child("alt"); an; an = an->next("alt")) {
            AltPatch ap;
            ap.isAdd = an->get("isAdd", true);
            ap.note.row = static_cast<int>(an->get("row", 0));
            ap.note.endrow = static_cast<int>(an->get("endrow", 0));
            ap.note.col = static_cast<uint32_t>(an->get("col", 0));
            ap.note.player = static_cast<uint32_t>(an->get("player", 0));
            ap.note.type = static_cast<uint32_t>(an->get("type", 0));
            ap.note.quant = static_cast<uint32_t>(an->get("quant", 4));
            s.alt.push_back(ap);
        }
    }

    // Migrate legacy post-modifier alt notes into base-relative space.
    if (altSpace == 0 && !s.alt.empty() && numCols > 0) {
        for (AltPatch& ap : s.alt) {
            ap.note = InverseNoteMods(ap.note, s.mods, numCols);
        }
    }
}

};  // anonymous namespace

// ================================================================================================
// SectionManImpl.

struct SectionManImpl : public SectionMan {
    std::map<std::string, std::vector<Section>> myChartSections;
    std::vector<Section> myEmptySections;
    std::vector<Section>* myActiveSections = &myEmptySections;
    const Chart* myActiveChart = nullptr;
    std::string myActiveKey;
    uint64_t myVersion = 1;
    bool myInSectionOp = false;
    std::set<int> myMirrorCovered;  // Only filled during a mirror.
    bool myMirrorH = false;
    bool myMirrorV = false;
    std::set<int> mySelection;
    int myPrimary = -1;
    bool myMoveOverwrites = false;
    Section myClipSection;
    std::string myClipKey, myClipText;
    int myClipCounter = 0;
    History::EditId myApplySectionsId = 0;
    History::EditId myApplyMetadataId = 0;
    History::EditId myApplyInsertRowsId = 0;

    // Preview state.
    bool myPreviewActive = false;
    int myPreviewBaseId = -1;
    int myPreviewStartRow = 0;
    Section myPreviewCopy;
    NoteList myPreviewNotes;
    bool myHasPreviewCopy = false;

    // Modify transaction state.
    bool myModifyActive = false;
    std::vector<Section> myModifyBeforeSections;
    NoteList myModifyBeforeNotes;

    // ============================================================================================
    // SectionManImpl :: constructor.

    SectionManImpl() {
        myApplySectionsId = gHistory->addCallback(ApplySections);
        myApplyMetadataId = gHistory->addCallback(ApplyMetadata);
        myApplyInsertRowsId = gHistory->addCallback(ApplyInsertRows);
    }

    // ============================================================================================
    // SectionManImpl :: lifecycle & persistence.

    void myRebuildActive() {
        const Chart* chart = gChart ? gChart->get() : nullptr;
        myActiveChart = chart;
        if (!chart) {
            myActiveSections = &myEmptySections;
            myActiveKey.clear();
            return;
        }
        std::string key = ChartKey(chart);
        if (key != myActiveKey) {
            myActiveKey = key;
            auto it = myChartSections.find(key);
            if (it == myChartSections.end()) {
                it = myChartSections.emplace(key, std::vector<Section>{}).first;
            }
            myActiveSections = &it->second;
        }
    }

    void onChanges(int changes) override {
        if (changes & (VCM_FILE_CHANGED | VCM_CHART_CHANGED)) {
            if (myPreviewActive) previewCancel();
            if (myModifyActive) endSectionModify(false);
            setSelection({}, -1);
            myRebuildActive();
            ++myVersion;
        } else if (changes & VCM_CHART_PROPERTIES_CHANGED) {
            const Chart* chart = gChart ? gChart->get() : nullptr;
            if (chart && chart == myActiveChart) {
                std::string newKey = ChartKey(chart);
                if (!newKey.empty() && newKey != myActiveKey) {
                    auto oldIt = myChartSections.find(myActiveKey);
                    if (oldIt != myChartSections.end()) {
                        auto secs = std::move(oldIt->second);
                        myChartSections.erase(oldIt);
                        myChartSections[newKey] = std::move(secs);
                    }
                    myActiveKey = newKey;
                    myActiveSections = &myChartSections[newKey];
                    ++myVersion;
                }
            }
        }
    }

    bool load(const fs::path& path) override {
        myChartSections.clear();
        myActiveKey.clear();
        myActiveChart = nullptr;
        myActiveSections = &myEmptySections;

        XmrDoc doc;
        if (doc.loadFile(path) != XMR_SUCCESS) {
            ++myVersion;
            return false;
        }
        for (XmrNode* cs = doc.child("chartSet"); cs;
             cs = cs->next("chartSet")) {
            std::string key = cs->get("key", "");
            if (key.empty()) continue;

            int numCols = 0;
            if (gSimfile) {
                for (int i = 0; i < gSimfile->getNumCharts(); ++i) {
                    const Chart* c = gSimfile->getChart(i);
                    if (c && c->style && ChartKey(c) == key) {
                        numCols = c->style->numCols;
                        break;
                    }
                }
            }

            std::vector<Section> sections;
            for (XmrNode* sn = cs->child("section"); sn;
                 sn = sn->next("section")) {
                Section s;
                ReadSectionNode(sn, s, numCols);
                sections.push_back(std::move(s));
            }
            for (const Section& b : sections) {
                if (!b.isBase) continue;
                for (Section& c : sections) {
                    if (!c.isBase && c.groupId == b.id) {
                        SyncCopyToBase(c, b.lengthRows);
                    }
                }
            }
            myChartSections[key] = std::move(sections);
        }
        myRebuildActive();
        ++myVersion;
        return true;
    }

    bool save(const fs::path& path) override {
        bool hasAny = false;
        for (const auto& kv : myChartSections) {
            if (!kv.second.empty()) {
                hasAny = true;
                break;
            }
        }
        if (!hasAny) {
            if (fs::exists(path)) {
                std::error_code ec;
                fs::remove(path, ec);
            }
            return true;
        }

        XmrDoc doc;
        for (const auto& kv : myChartSections) {
            if (kv.second.empty()) continue;
            XmrNode* cs = doc.addChild("chartSet");
            cs->addAttrib("key", kv.first.c_str());
            for (const Section& s : kv.second) {
                WriteSectionNode(cs->addChild("section"), s);
            }
        }
        XmrSaveSettings settings;
        return doc.saveFile(pathToUtf8(path).c_str(), settings) == XMR_SUCCESS;
    }

    void clear() override {
        myChartSections.clear();
        myActiveKey.clear();
        myActiveChart = nullptr;
        myActiveSections = &myEmptySections;
        myPreviewActive = false;
        myHasPreviewCopy = false;
        myPreviewNotes.clear();
        myModifyActive = false;
        ++myVersion;
    }

    uint64_t getVersion() const override { return myVersion; }

    // ============================================================================================
    // SectionManImpl :: queries.

    const std::vector<Section>& getSections() const override {
        return *myActiveSections;
    }

    const Section* findSection(int id) const override {
        for (const Section& s : *myActiveSections) {
            if (s.id == id) return &s;
        }
        return nullptr;
    }

    const Section* myOwnerAtRow(int row) const {
        const Section* best = nullptr;
        int bestOrder = -1;
        for (const Section& s : *myActiveSections) {
            if (s.isLabel) continue;
            auto r = SectionActiveRange(s);
            if (row >= r.first && row < r.first + r.second) {
                if (s.order > bestOrder) {
                    best = &s;
                    bestOrder = s.order;
                }
            }
        }
        return best;
    }

    const Section* findSectionAtRow(int row) const override {
        return myOwnerAtRow(row);
    }

    std::string getDisplayName(int sectionId) const override {
        const Section* s = findSection(sectionId);
        if (!s) return std::string();
        if (s->isBase) {
            if (!s->customName.empty()) return s->customName;
            return s->name.empty() ? "Section" : s->name;
        }
        if (!s->copyName.empty()) return s->copyName;
        const Section* base = findSection(s->groupId);
        if (base && base != s) return getDisplayName(base->id);
        return "Copy";
    }

    std::vector<GroupSummary> getGroups() const override {
        std::vector<GroupSummary> out;
        for (const Section& s : *myActiveSections) {
            if (!s.isBase) continue;
            GroupSummary g;
            g.baseId = s.id;
            g.name = getDisplayName(s.id);
            g.baseRow = s.startRow;
            g.baseLength = s.lengthRows;
            g.color = s.color;
            for (const Section& c : *myActiveSections) {
                if (!c.isBase && c.groupId == s.id) g.copyIds.push_back(c.id);
            }
            out.push_back(std::move(g));
        }
        // Listed in the order the bases appear in the chart.
        std::stable_sort(out.begin(), out.end(),
                         [](const GroupSummary& a, const GroupSummary& b) {
                             return a.baseRow < b.baseRow;
                         });
        return out;
    }

    // ============================================================================================
    // SectionManImpl :: history callbacks.

    NoteList mySnapshotNotes() const {
        const Chart* chart = gChart ? gChart->get() : nullptr;
        return chart ? NoteList(chart->notes) : NoteList();
    }

    void myCommitSnapshots(const std::vector<Section>& beforeSecs,
                           const NoteList& beforeNotes,
                           const std::vector<Section>& afterSecs,
                           const NoteList& afterNotes,
                           const std::string& message = "Edited sections") {
        if (!gChart || gChart->isClosed()) return;
        Chart* chart = const_cast<Chart*>(gChart->get());
        WriteStream stream;
        stream.writeStr(message);
        EncodeSections(stream, beforeSecs);
        EncodeSections(stream, afterSecs);
        beforeNotes.encode(stream, false);
        afterNotes.encode(stream, false);
        gHistory->addEntry(myApplySectionsId, stream.data(), stream.size(),
                           chart);
    }

    void myCommitMetadata(const std::vector<Section>& beforeSecs,
                          const std::vector<Section>& afterSecs,
                          const std::string& message) {
        if (!gChart || gChart->isClosed()) return;
        Chart* chart = const_cast<Chart*>(gChart->get());
        WriteStream stream;
        stream.writeStr(message);
        EncodeSections(stream, beforeSecs);
        EncodeSections(stream, afterSecs);
        gHistory->addEntry(myApplyMetadataId, stream.data(), stream.size(),
                           chart);
    }

    static std::string ApplySections(ReadStream& in, History::Bindings bound,
                                     bool undo, bool redo) {
        std::string msg = in.readStr();
        auto beforeSecs = DecodeSections(in);
        auto afterSecs = DecodeSections(in);
        NoteList beforeNotes, afterNotes;
        beforeNotes.decode(in, 0);
        afterNotes.decode(in, 0);

        if (in.success() && bound.chart) {
            std::string key = ChartKey(bound.chart);
            SECTION_MAN->myChartSections[key] =
                std::move(undo ? beforeSecs : afterSecs);
            if (gChart && gChart->get() != bound.chart) {
                gSimfile->openChart(bound.chart);
            }
            SECTION_MAN->myRebuildActive();
            if (SECTION_MAN->myActiveKey == key && gNotes) {
                SECTION_MAN->myInSectionOp = true;
                gNotes->replaceAllNotes(undo ? beforeNotes : afterNotes);
                SECTION_MAN->myInSectionOp = false;
            }
            ++SECTION_MAN->myVersion;
        }
        return msg.empty() ? "Edited sections" : msg;
    }

    static std::string ApplyMetadata(ReadStream& in, History::Bindings bound,
                                     bool undo, bool redo) {
        std::string msg = in.readStr();
        auto beforeSecs = DecodeSections(in);
        auto afterSecs = DecodeSections(in);

        if (in.success() && bound.chart) {
            std::string key = ChartKey(bound.chart);
            SECTION_MAN->myChartSections[key] =
                std::move(undo ? beforeSecs : afterSecs);
            if (gChart && gChart->get() != bound.chart) {
                gSimfile->openChart(bound.chart);
            }
            SECTION_MAN->myRebuildActive();
            ++SECTION_MAN->myVersion;
        }
        return msg;
    }

    static std::string ApplyInsertRows(ReadStream& in, History::Bindings bound,
                                       bool undo, bool redo) {
        uint32_t count = in.readNum();
        for (uint32_t i = 0; i < count && in.success(); ++i) {
            Chart* chart = in.read<Chart*>();
            auto beforeSecs = DecodeSections(in);
            auto afterSecs = DecodeSections(in);
            if (in.success() && chart) {
                SECTION_MAN->myChartSections[ChartKey(chart)] =
                    std::move(undo ? beforeSecs : afterSecs);
            }
        }
        if (in.success()) {
            SECTION_MAN->myRebuildActive();
            ++SECTION_MAN->myVersion;
        }
        return std::string();
    }

    // ============================================================================================
    // SectionManImpl :: regeneration & reconciliation.

    static void myRebuildBasePattern(Section& base, const NoteList& sourceNotes,
                                     const std::vector<Section>& refSections) {
        if (base.isLabel) return;  // Labels have no pattern.
        auto inAnyCopy = [&](int row) {
            for (const Section& s : refSections) {
                if (s.isBase) continue;
                auto r = SectionActiveRange(s);
                if (row >= r.first && row < r.first + r.second) return true;
            }
            return false;
        };

        int rs = base.startRow;
        int re = base.startRow + base.lengthRows;
        std::vector<Note> newPat;

        for (const Note& pn : base.pattern) {
            int absRow = rs + pn.row;
            if (absRow >= rs && absRow < re && inAnyCopy(absRow)) {
                newPat.push_back(pn);
            }
        }
        for (const Note& n : sourceNotes) {
            if (n.row >= rs && n.row < re && !inAnyCopy(n.row) &&
                !inAnyCopy(n.endrow)) {
                Note rel = n;
                rel.row -= rs;
                rel.endrow -= rs;
                newPat.push_back(rel);
            }
        }
        std::sort(newPat.begin(), newPat.end(), LessThanRowCol<Note, Note>);
        base.pattern = std::move(newPat);
    }

    void mySyncBasePatterns() {
        if (!gChart || gChart->isClosed()) return;
        const Chart* chart = gChart->get();
        if (!chart) return;

        for (Section& s : *myActiveSections) {
            if (s.isBase) {
                myRebuildBasePattern(s, chart->notes, *myActiveSections);
            }
        }
    }

    void myRegenerateAll(
        bool syncBases = true, const NoteList* sourceNotes = nullptr,
        const std::vector<std::pair<int, int>>* extraClearRanges = nullptr) {
        if (!gNotes || !gStyle || !gChart || gChart->isClosed()) return;
        const Chart* chart = gChart->get();
        if (!chart) return;
        int numCols = gStyle->getNumCols();

        if (syncBases) mySyncBasePatterns();

        std::vector<Section*> copies;
        for (Section& s : *myActiveSections) {
            if (!s.isBase) copies.push_back(&s);
        }
        std::sort(copies.begin(), copies.end(),
                  [](Section* a, Section* b) { return a->order < b->order; });

        NoteList finalNotes(sourceNotes ? *sourceNotes : chart->notes);

        if (extraClearRanges && !extraClearRanges->empty()) {
            NoteList toRemove;
            for (const Note& n : finalNotes) {
                for (const auto& r : *extraClearRanges) {
                    if (r.second > 0 && n.endrow >= r.first &&
                        n.row < r.first + r.second) {
                        toRemove.append(n);
                        break;
                    }
                }
            }
            finalNotes.remove(toRemove);

            for (const Section& base : *myActiveSections) {
                if (!base.isBase) continue;
                for (const Note& pn : base.pattern) {
                    int absRow = base.startRow + pn.row;
                    int absEnd = base.startRow + pn.endrow;
                    bool inCleared = false;
                    for (const auto& r : *extraClearRanges) {
                        if (r.second > 0 && absEnd >= r.first &&
                            absRow < r.first + r.second) {
                            inCleared = true;
                            break;
                        }
                    }
                    if (!inCleared) continue;
                    Note n = pn;
                    n.row = absRow;
                    n.endrow = absEnd;
                    finalNotes.append(n);
                }
            }
            std::sort(finalNotes.begin(), finalNotes.end(),
                      LessThanRowCol<Note, Note>);
            NoteList deduped;
            for (const Note& cur : finalNotes) {
                if (deduped.size() > 0) {
                    const Note& prev = deduped.begin()[deduped.size() - 1];
                    if (CompareRowCol(cur, prev) == 0) continue;
                }
                deduped.append(cur);
            }
            finalNotes = std::move(deduped);
        }

        for (Section* s : copies) {
            const Section* base = findSection(s->groupId);
            if (!base || !base->isBase) continue;
            auto r = SectionActiveRange(*s);
            if (r.second <= 0) continue;

            NoteList toRemove;
            for (const Note& n : finalNotes) {
                if (n.endrow >= r.first && n.row < r.first + r.second) {
                    toRemove.append(n);
                }
            }
            finalNotes.remove(toRemove);

            auto gen = ApplySectionPattern(base->pattern, s->alt, s->mods,
                                           base->lengthRows, numCols);
            for (Note n : gen) {
                n.row += s->startRow;
                n.endrow += s->startRow;
                finalNotes.append(n);
            }
        }
        std::sort(finalNotes.begin(), finalNotes.end(),
                  LessThanRowCol<Note, Note>);

        myInSectionOp = true;
        gNotes->replaceAllNotes(finalNotes);
        myInSectionOp = false;

        if (myPreviewActive) {
            myBuildPreviewCopy(myPreviewCopy.mods);
        }
    }

    int myNextId() const {
        int mx = 0;
        for (const Section& s : *myActiveSections) mx = std::max(mx, s.id);
        return mx + 1;
    }

    int myNextOrder() const {
        int mx = 0;
        for (const Section& s : *myActiveSections) mx = std::max(mx, s.order);
        return mx + 1;
    }

    // ============================================================================================
    // SectionManImpl :: section CRUD.

    int createBase(int startRow, int endRow, const std::string& name) override {
        if (!gChart || gChart->isClosed() || !gNotes || gNotes->empty()) {
            return 0;
        }
        if (endRow <= startRow) return 0;

        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();

        Section base;
        base.isBase = true;
        base.id = myNextId();
        base.groupId = base.id;
        base.name = name;
        base.startRow = startRow;
        base.lengthRows = endRow - startRow;
        base.order = myNextOrder();
        base.color = RandomSaturatedColor();

        const ExpandedNote* begin = gNotes->begin();
        const ExpandedNote* end = gNotes->end();
        if (begin) {
            for (const ExpandedNote* it = begin; it < end; ++it) {
                if (it->row >= startRow && it->row < endRow) {
                    Note pn = CompressNote(*it);
                    pn.row -= startRow;
                    pn.endrow -= startRow;
                    base.pattern.push_back(pn);
                }
            }
        }
        myActiveSections->push_back(std::move(base));
        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          afterNotes, "Created section");
        ++myVersion;
        return myActiveSections->back().id;
    }

    int createLabel(int startRow, int endRow,
                    const std::string& name) override {
        if (!gChart || gChart->isClosed() || endRow <= startRow) return 0;
        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList notes = mySnapshotNotes();

        Section label;
        label.isBase = true;
        label.isLabel = true;
        label.id = myNextId();
        label.groupId = label.id;
        label.name = name;
        label.startRow = startRow;
        label.lengthRows = endRow - startRow;
        label.order = myNextOrder();
        label.color = RGBAtoColor32(150, 150, 150, 255);
        int id = label.id;
        myActiveSections->push_back(std::move(label));
        myCommitSnapshots(beforeSecs, notes, *myActiveSections, notes,
                          "Created label");
        ++myVersion;
        return id;
    }

    int placeCopy(int baseId, int startRow) override {
        if (!gChart || gChart->isClosed()) return 0;
        const Section* base = findSection(baseId);
        if (!base || !base->isBase || base->isLabel) return 0;

        int endRow = startRow + base->lengthRows;
        for (const Section& s : *myActiveSections) {
            if (s.isBase || s.groupId != baseId) continue;
            auto r = SectionActiveRange(s);
            if (startRow < r.first + r.second && endRow > r.first) {
                HudWarning(
                    "Copy would overlap an existing copy of this group.");
                return 0;
            }
        }

        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();

        Section copy;
        copy.isBase = false;
        copy.id = myNextId();
        copy.groupId = baseId;
        copy.startRow = startRow;
        copy.lengthRows = base->lengthRows;
        copy.order = myNextOrder();
        copy.color = base->color;
        copy.mods.cropLength = -1;
        myActiveSections->push_back(std::move(copy));

        myRegenerateAll();
        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          afterNotes, "Placed section copy");
        ++myVersion;
        return myActiveSections->back().id;
    }

    void deleteSection(int id) override {
        if (!gChart || gChart->isClosed()) return;
        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();
        auto& secs = *myActiveSections;

        auto it = std::find_if(secs.begin(), secs.end(),
                               [&](const Section& s) { return s.id == id; });
        if (it == secs.end()) return;

        bool wasBase = it->isBase;
        if (wasBase) {
            int baseId = it->id;
            secs.erase(std::remove_if(secs.begin(), secs.end(),
                                      [&](const Section& s) {
                                          return s.id == baseId ||
                                                 (!s.isBase &&
                                                  s.groupId == baseId);
                                      }),
                       secs.end());
        } else {
            secs.erase(it);
        }

        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          beforeNotes,
                          wasBase ? "Deleted section group"
                                  : "Deleted section copy");
        ++myVersion;
    }

    void regenerate() override {
        myRegenerateAll();
        ++myVersion;
    }

    void insertRows(int startRow, int numRows, bool curChartOnly) override {
        if (!gSimfile || gSimfile->isClosed() || numRows == 0) return;

        std::vector<const Chart*> targets;
        if (curChartOnly) {
            if (gChart && gChart->get()) targets.push_back(gChart->get());
        } else {
            for (int i = 0; i < gSimfile->getNumCharts(); ++i) {
                const Chart* c = gSimfile->getChart(i);
                if (c) targets.push_back(c);
            }
        }

        struct ChartChange {
            Chart* chart;
            std::vector<Section> beforeSecs;
            std::vector<Section> afterSecs;
        };
        std::vector<ChartChange> changes;

        for (const Chart* c : targets) {
            std::string key = ChartKey(c);
            auto it = myChartSections.find(key);
            if (it == myChartSections.end() || it->second.empty()) continue;

            std::vector<Section> beforeSecs = it->second;
            std::vector<Section>& secs = it->second;
            std::vector<int> removedBases;

            for (auto sit = secs.begin(); sit != secs.end();) {
                Section& s = *sit;
                if (numRows > 0) {
                    if (s.startRow >= startRow) {
                        s.startRow += numRows;
                    } else if (startRow < s.startRow + s.lengthRows) {
                        int relStart = startRow - s.startRow;
                        s.lengthRows += numRows;
                        ShiftNotesForInsert(s.pattern, relStart, numRows);
                        for (AltPatch& ap : s.alt) {
                            if (ap.note.row >= relStart) ap.note.row += numRows;
                            if (ap.note.endrow >= relStart) {
                                ap.note.endrow += numRows;
                            }
                        }
                        if (s.mods.cropStart >= relStart) {
                            s.mods.cropStart += numRows;
                        } else if (s.mods.cropLength >= 0 &&
                                   s.mods.cropStart + s.mods.cropLength >
                                       relStart) {
                            s.mods.cropLength += numRows;
                        }
                    }
                    ++sit;
                } else {
                    int delStart = startRow;
                    int delEnd = startRow - numRows;
                    if (s.startRow >= delEnd) {
                        s.startRow += numRows;
                        ++sit;
                    } else if (s.startRow + s.lengthRows <= delStart) {
                        ++sit;
                    } else {
                        int newStart =
                            (s.startRow >= delStart) ? delStart : s.startRow;
                        int overlapStart = std::max(s.startRow, delStart);
                        int overlapEnd =
                            std::min(s.startRow + s.lengthRows, delEnd);
                        int removedRows = overlapEnd - overlapStart;
                        int newLen = s.lengthRows - removedRows;
                        if (newLen <= 0) {
                            if (s.isBase) removedBases.push_back(s.id);
                            sit = secs.erase(sit);
                        } else {
                            int relStart = overlapStart - s.startRow;
                            int relEnd = overlapEnd - s.startRow;
                            ShiftNotesForInsert(s.pattern, relStart,
                                                -removedRows);
                            std::vector<AltPatch> keptAlt;
                            for (AltPatch ap : s.alt) {
                                if (ap.note.row >= relEnd) {
                                    ap.note.row -= removedRows;
                                    ap.note.endrow -= removedRows;
                                    keptAlt.push_back(ap);
                                } else if (ap.note.endrow < relStart) {
                                    keptAlt.push_back(ap);
                                }
                            }
                            s.alt = std::move(keptAlt);
                            s.hasAlt = !s.alt.empty();
                            s.startRow = newStart;
                            s.lengthRows = newLen;
                            s.mods.cropStart =
                                std::clamp(s.mods.cropStart, 0, newLen - 1);
                            if (s.mods.cropLength >= 0 &&
                                s.mods.cropStart + s.mods.cropLength > newLen) {
                                s.mods.cropLength =
                                    std::max(1, newLen - s.mods.cropStart);
                            }
                            ++sit;
                        }
                    }
                }
            }

            if (!removedBases.empty()) {
                secs.erase(
                    std::remove_if(secs.begin(), secs.end(),
                                   [&](const Section& s) {
                                       return !s.isBase &&
                                              std::find(removedBases.begin(),
                                                        removedBases.end(),
                                                        s.groupId) !=
                                                  removedBases.end();
                                   }),
                    secs.end());
            }

            for (const Section& b : secs) {
                if (!b.isBase) continue;
                for (Section& copy : secs) {
                    if (!copy.isBase && copy.groupId == b.id) {
                        SyncCopyToBase(copy, b.lengthRows);
                    }
                }
            }

            if (!SectionsEqual(beforeSecs, secs)) {
                changes.push_back(
                    {const_cast<Chart*>(c), std::move(beforeSecs), secs});
            }
        }

        if (!changes.empty()) {
            WriteStream stream;
            stream.writeNum(static_cast<uint32_t>(changes.size()));
            for (const ChartChange& ch : changes) {
                stream.write(ch.chart);
                EncodeSections(stream, ch.beforeSecs);
                EncodeSections(stream, ch.afterSecs);
            }
            gHistory->addEntry(myApplyInsertRowsId, stream.data(),
                               stream.size());
            myRebuildActive();
            ++myVersion;
        }
    }

    // ============================================================================================
    // SectionManImpl :: user note editing & reconciliation.

    void myReconcileFromChart(const NoteEditResult& result,
                              const NoteList* requested) {
        if (!gNotes || !gStyle || myActiveSections->empty()) return;
        const Chart* chart = gChart ? gChart->get() : nullptr;
        if (!chart) return;
        int numCols = gStyle->getNumCols();

        // Bases go first: copies are compared against the updated patterns, so
        // that editing a base and its copy at once isn't applied twice.
        for (Section& s : *myActiveSections) {
            if (!s.isBase) continue;
            if (myMirrorCovered.count(s.id)) {
                // Also covers notes hidden under a copy, which the rebuild
                // below keeps from the old pattern.
                for (Note& n : s.pattern) {
                    MirrorCols(n, myMirrorH, myMirrorV, numCols);
                }
                std::sort(s.pattern.begin(), s.pattern.end(),
                          LessThanRowCol<Note, Note>);
            }
            myRebuildBasePattern(s, chart->notes, *myActiveSections);
        }

        for (Section& s : *myActiveSections) {
            if (s.isBase) continue;
            const Section* base = findSection(s.groupId);
            if (!base || !base->isBase) continue;

            auto r = SectionActiveRange(s);
            auto owned = [&](int row) {
                if (row < r.first || row >= r.first + r.second) return false;
                const Section* own = myOwnerAtRow(row);
                return own && own->id == s.id;
            };

            bool baseCovered = myMirrorCovered.count(s.groupId) > 0;
            bool copyCovered = myMirrorCovered.count(s.id) > 0;

            std::set<int> editedRows;
            if (baseCovered || copyCovered) {
                MirrorCopy(s, baseCovered, copyCovered, myMirrorH, myMirrorV,
                           numCols);
                // Compare every row, so the copy ends up matching the chart.
                for (int row = r.first; row < r.first + r.second; ++row) {
                    if (owned(row)) editedRows.insert(row - s.startRow);
                }
            }
            // `requested` also lists notes the edit left as they were (such
            // as a jump that mirrors onto itself), which still count.
            for (const NoteList* list :
                 {&result.add, &result.rem, requested}) {
                if (!list) continue;
                for (const Note& n : *list) {
                    if (owned(n.row)) editedRows.insert(n.row - s.startRow);
                }
            }

            std::vector<Note> actual;
            for (const Note& n : chart->notes) {
                if (!owned(n.row)) continue;
                Note rel = n;
                rel.row -= s.startRow;
                rel.endrow -= s.startRow;
                actual.push_back(rel);
            }

            s.alt = ReconcileCopyAlt(base->pattern, s.alt, s.mods, editedRows,
                                     actual, base->lengthRows, numCols,
                                     [&](int row) {
                                         return owned(s.startRow + row);
                                     });
            s.hasAlt = !s.alt.empty();
        }
    }

    void beginMirror(const NoteList& originals, bool horizontal,
                     bool vertical) override {
        endMirror();
        const Chart* chart = gChart ? gChart->get() : nullptr;
        if (!chart) return;
        myMirrorH = horizontal;
        myMirrorV = vertical;

        auto selected = [&](const Note& n) {
            return std::binary_search(originals.begin(), originals.end(), n,
                                      LessThanRowCol<Note, Note>);
        };
        SelectionRegion region = gSelection->getSelectedRegion();

        // A section is covered when the selected region spans it, or when all
        // of its notes are selected.
        for (const Section& s : *myActiveSections) {
            auto r = SectionActiveRange(s);
            if (r.second <= 0) continue;
            int last = r.first + r.second - 1;
            bool covered = !region.isEmpty() && region.beginRow <= r.first &&
                           region.endRow >= last;
            if (!covered) {
                int numNotes = 0, numSelected = 0;
                for (const Note& n : chart->notes) {
                    if (n.row < r.first || n.row > last) continue;
                    ++numNotes;
                    if (selected(n)) ++numSelected;
                }
                covered = numNotes > 0 && numNotes == numSelected;
            }
            if (covered) myMirrorCovered.insert(s.id);
        }
    }

    void endMirror() override { myMirrorCovered.clear(); }

    // ============================================================================================
    // SectionManImpl :: selection, moving and clipboard.

    const std::set<int>& getSelection() const override { return mySelection; }

    int getPrimarySelection() const override {
        return findSection(myPrimary) ? myPrimary : -1;
    }

    bool isSelected(int id) const override { return mySelection.count(id) > 0; }

    void setSelection(const std::set<int>& ids, int primary) override {
        mySelection.clear();
        for (int id : ids) {
            if (findSection(id)) mySelection.insert(id);
        }
        if (mySelection.count(primary)) {
            myPrimary = primary;
        } else {
            myPrimary = mySelection.empty() ? -1 : *mySelection.begin();
        }
    }

    void deleteSections(const std::set<int>& ids) override {
        if (!gChart || gChart->isClosed()) return;
        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();

        // Deleting a base takes its copies with it.
        auto& secs = *myActiveSections;
        secs.erase(std::remove_if(secs.begin(), secs.end(),
                                  [&](const Section& s) {
                                      return ids.count(s.id) ||
                                             (!s.isBase &&
                                              ids.count(s.groupId));
                                  }),
                   secs.end());
        if (secs.size() == beforeSecs.size()) return;

        setSelection({}, -1);
        myCommitSnapshots(beforeSecs, beforeNotes, secs, beforeNotes,
                          "Deleted sections");
        ++myVersion;
    }

    void toggleMirror(const std::set<int>& ids, bool vertical) override {
        if (!gChart || gChart->isClosed()) return;
        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();

        std::vector<std::pair<int, int>> clearRanges;
        for (Section& s : *myActiveSections) {
            if (s.isBase || !ids.count(s.id)) continue;
            clearRanges.push_back(SectionActiveRange(s));
            bool& flag = vertical ? s.mods.mirrorV : s.mods.mirrorH;
            flag = !flag;
        }
        if (clearRanges.empty()) return;

        myRegenerateAll(true, nullptr, &clearRanges);
        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          afterNotes, "Mirrored sections");
        ++myVersion;
    }

    void moveCopySilent(int sectionId, int newStartRow) override {
        if (!gChart || gChart->isClosed() || !myModifyActive) return;
        std::vector<Section> previous = *myActiveSections;
        *myActiveSections = myModifyBeforeSections;
        Section* s = myFindMutable(sectionId);
        if (!s) return;
        if (s->isLabel) {
            // Only the label moves; the notes stay where they are.
            s->startRow = std::max(0, newStartRow);
            s->order = myNextOrder();
            myMoveOverwrites = false;
            ++myVersion;
            return;
        }
        if (s->isBase) return;

        auto oldRange = SectionActiveRange(*s);
        int startRow = std::max(0, newStartRow);
        if (startRow != s->startRow) {
            int a = oldRange.first + startRow - s->startRow;
            int b = a + oldRange.second;
            if (myOverlapsGroup(s->groupId, a, b, s->id)) {
                // Stay at the last position that was allowed.
                *myActiveSections = std::move(previous);
                return;
            }
            s->startRow = startRow;
            s->order = myNextOrder();  // Moved sections go on top.
        }

        myMoveOverwrites = false;
        auto newRange = SectionActiveRange(*s);
        auto within = [](const Note& n, const std::pair<int, int>& r) {
            return n.endrow >= r.first && n.row < r.first + r.second;
        };
        if (newRange != oldRange) {
            for (const Note& n : myModifyBeforeNotes) {
                if (within(n, newRange) && !within(n, oldRange)) {
                    myMoveOverwrites = true;
                    break;
                }
            }
        }

        std::vector<std::pair<int, int>> clearRanges = {oldRange};
        myRegenerateAll(false, &myModifyBeforeNotes, &clearRanges);
        ++myVersion;
    }

    bool moveOverwritesNotes() const override { return myMoveOverwrites; }

    bool myOverlapsGroup(int baseId, int begin, int end, int ignoreId) const {
        for (const Section& s : *myActiveSections) {
            if (s.isBase || s.groupId != baseId || s.id == ignoreId) continue;
            auto r = SectionActiveRange(s);
            if (begin < r.first + r.second && end > r.first) return true;
        }
        return false;
    }

    bool copySelectedSection() override {
        if (mySelection.size() > 1) {
            HudWarning("Select a single section to copy it.");
            return true;
        }
        const Section* s = findSection(getPrimarySelection());
        if (!s) return false;
        myClipSection = *s;
        myClipKey = myActiveKey;
        // Anything else copied later replaces this text, so paste can tell
        // whether the section is still what's on the clipboard.
        myClipText = "AVSection:" + std::to_string(++myClipCounter);
        gSystem->setClipboardText(myClipText);
        HudNote("Copied section.");
        return true;
    }

    bool pasteSection(int row) override {
        if (myClipText.empty() || gSystem->getClipboardText() != myClipText) {
            return false;
        }
        if (!gChart || gChart->isClosed()) return true;

        const Section& src = myClipSection;
        if (src.isLabel) {
            int id = createLabel(row, row + src.lengthRows, src.name);
            if (Section* label = myFindMutable(id)) {
                label->customName = src.customName;
                label->color = src.color;
                select(id);
            }
            return true;
        }
        int baseId = src.isBase ? src.id : src.groupId;
        const Section* base = findSection(baseId);
        if (myClipKey != myActiveKey || !base || !base->isBase) {
            HudWarning("The copied section's base isn't in this chart.");
            return true;
        }

        Section copy;
        copy.isBase = false;
        copy.id = myNextId();
        copy.groupId = baseId;
        copy.lengthRows = base->lengthRows;
        copy.color = base->color;
        copy.order = myNextOrder();
        if (!src.isBase) {
            copy.mods = src.mods;
            copy.alt = src.alt;
            copy.hasAlt = !copy.alt.empty();
            copy.copyName = src.copyName;
        }
        // The pasted section begins at the cursor, even if it is cropped.
        copy.startRow = std::max(0, row - copy.mods.cropStart);

        auto r = SectionActiveRange(copy);
        if (myOverlapsGroup(baseId, r.first, r.first + r.second, copy.id)) {
            HudWarning("Copy would overlap an existing copy of this group.");
            return true;
        }
        for (const Note& n : gChart->get()->notes) {
            if (n.endrow >= r.first && n.row < r.first + r.second) {
                auto answer = gSystem->showMessageDlg(
                    "Paste section",
                    "Pasting here will overwrite existing notes. Continue?",
                    System::T_YES_NO, System::I_WARNING);
                if (answer != System::R_YES) return true;
                break;
            }
        }

        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();
        int id = copy.id;
        myActiveSections->push_back(std::move(copy));
        myRegenerateAll();
        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          afterNotes, "Pasted section");
        select(id);
        ++myVersion;
        return true;
    }

    bool handleUserNoteEdit(const NoteEditResult& result,
                            const std::string& description,
                            const NoteList* requested) override {
        if (myInSectionOp) return false;
        if (!gChart || gChart->isClosed() || myActiveSections->empty()) {
            return false;
        }
        bool intersects = false;
        auto checkList = [&](const NoteList& list) {
            for (const Note& n : list) {
                for (const Section& s : *myActiveSections) {
                    auto r = SectionActiveRange(s);
                    if (n.endrow >= r.first && n.row < r.first + r.second) {
                        intersects = true;
                        return;
                    }
                }
            }
        };
        checkList(result.add);
        if (!intersects) checkList(result.rem);
        // Mirroring a base can flip copies that hold none of the notes.
        if (!intersects && (myMirrorCovered.empty() ||
                            result.add.size() + result.rem.size() == 0)) {
            return false;
        }

        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();
        NoteEdit silent;
        silent.add = result.add;
        silent.rem = result.rem;

        myInSectionOp = true;
        gNotes->applySilent(silent);
        myReconcileFromChart(result, requested);
        myRegenerateAll(false);
        myInSectionOp = false;

        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          afterNotes,
                          description.empty() ? "Edited sections"
                                              : description);
        ++myVersion;
        return true;
    }

    // ============================================================================================
    // SectionManImpl :: preview.

    bool isPreviewing() const override { return myPreviewActive; }

    const Section* getPreviewCopy() const override {
        return myHasPreviewCopy ? &myPreviewCopy : nullptr;
    }

    const NoteList& getPreviewNotes() const override { return myPreviewNotes; }

    void myBuildPreviewCopy(const SectionMods& mods) {
        myHasPreviewCopy = false;
        myPreviewNotes.clear();
        const Section* base = findSection(myPreviewBaseId);
        if (!base || !base->isBase) return;

        myPreviewCopy = Section{};
        myPreviewCopy.isBase = false;
        myPreviewCopy.id = -1;
        myPreviewCopy.groupId = myPreviewBaseId;
        myPreviewCopy.startRow = myPreviewStartRow;
        myPreviewCopy.lengthRows = base->lengthRows;
        myPreviewCopy.color = base->color;
        myPreviewCopy.mods = mods;
        myPreviewCopy.order = myNextOrder();

        int numCols = gStyle ? gStyle->getNumCols() : 0;
        auto gen = ApplyMods(base->pattern, mods, base->lengthRows, numCols);
        for (Note n : gen) {
            n.row += myPreviewCopy.startRow;
            n.endrow += myPreviewCopy.startRow;
            myPreviewNotes.append(n);
        }
        myHasPreviewCopy = true;
    }

    void previewPlaceCopy(int baseId, int startRow) override {
        if (myPreviewActive) previewCancel();
        if (!gChart || gChart->isClosed()) return;
        const Section* base = findSection(baseId);
        if (!base || !base->isBase || base->isLabel) return;

        int endRow = startRow + base->lengthRows;
        for (const Section& s : *myActiveSections) {
            if (s.isBase || s.groupId != baseId) continue;
            auto r = SectionActiveRange(s);
            if (startRow < r.first + r.second && endRow > r.first) {
                HudWarning(
                    "Copy would overlap an existing copy of this group.");
                return;
            }
        }

        myPreviewBaseId = baseId;
        myPreviewStartRow = startRow;
        myPreviewActive = true;
        SectionMods mods;
        mods.cropLength = -1;
        myBuildPreviewCopy(mods);
        ++myVersion;
    }

    void previewUpdateCopy(int startRow, const SectionMods& mods) override {
        if (!myPreviewActive) return;
        if (startRow >= 0) myPreviewStartRow = startRow;
        myBuildPreviewCopy(mods);
        ++myVersion;
    }

    void previewCancel() override {
        if (!myPreviewActive) return;
        myPreviewActive = false;
        myHasPreviewCopy = false;
        myPreviewNotes.clear();
        ++myVersion;
    }

    void previewConfirm() override {
        if (!myPreviewActive) return;
        if (!myHasPreviewCopy || !gChart || gChart->isClosed()) {
            previewCancel();
            return;
        }
        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();

        Section copy = myPreviewCopy;
        copy.id = myNextId();
        copy.order = myNextOrder();
        myActiveSections->push_back(std::move(copy));

        myPreviewActive = false;
        myHasPreviewCopy = false;
        myPreviewNotes.clear();

        myRegenerateAll();
        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          afterNotes, "Placed section copy");
        ++myVersion;
    }

    // ============================================================================================
    // SectionManImpl :: live edit.

    Section* myFindMutable(int id) {
        for (Section& s : *myActiveSections) {
            if (s.id == id) return &s;
        }
        return nullptr;
    }

    void modifyCopy(int sectionId, const SectionMods& mods) override {
        if (!gChart || gChart->isClosed()) return;
        Section* s = myFindMutable(sectionId);
        if (!s || s->isBase) return;

        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();
        std::vector<std::pair<int, int>> clearRanges = {
            SectionActiveRange(*s)};
        s->mods = mods;
        select(sectionId);

        myRegenerateAll(true, nullptr, &clearRanges);
        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          afterNotes, "Modified section");
        ++myVersion;
    }

    bool transformNoteForCopy(int sectionId, const Note& src,
                              Note* out) override {
        const Section* s = (sectionId == -1 && myPreviewActive)
                               ? &myPreviewCopy
                               : findSection(sectionId);
        if (!s || s->isBase) return false;

        const Section* base = findSection(s->groupId);
        int baseLen = base ? base->lengthRows : s->lengthRows;
        int numCols = gStyle ? gStyle->getNumCols() : 0;

        auto modded = ApplyMods({src}, s->mods, baseLen, numCols);
        if (modded.empty()) return false;

        Note n = modded[0];
        n.row += s->startRow;
        n.endrow += s->startRow;
        if (out) *out = n;
        return true;
    }

    void beginSectionModify(int sectionId) override {
        myModifyActive = true;
        myMoveOverwrites = false;
        select(sectionId);
        myModifyBeforeSections = *myActiveSections;
        myModifyBeforeNotes = mySnapshotNotes();
    }

    void applyCopyModsSilent(int sectionId, const SectionMods& mods) override {
        if (!gChart || gChart->isClosed() || !myModifyActive) return;
        *myActiveSections = myModifyBeforeSections;
        Section* s = myFindMutable(sectionId);
        if (!s || s->isBase) return;

        std::vector<std::pair<int, int>> clearRanges = {
            SectionActiveRange(*s)};
        s->mods = mods;
        myRegenerateAll(false, &myModifyBeforeNotes, &clearRanges);
        ++myVersion;
    }

    void revertAllAlts(int sectionId) override {
        if (!gChart || gChart->isClosed()) return;
        Section* s = myFindMutable(sectionId);
        if (!s || s->isBase || s->alt.empty()) return;

        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();

        s->alt.clear();
        s->hasAlt = false;
        myRegenerateAll();

        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections, afterNotes);
    }

    void revertAltsForNotes(int sectionId,
                            const std::vector<Note>& notes) override {
        if (!gChart || gChart->isClosed() || notes.empty()) return;
        Section* s = myFindMutable(sectionId);
        if (!s || s->isBase || s->alt.empty()) return;

        const Section* base = findSection(s->groupId);
        int baseLen = base ? base->lengthRows : s->lengthRows;
        int numCols = gStyle ? gStyle->getNumCols() : 0;

        const int nAlt = static_cast<int>(s->alt.size());
        std::vector<bool> matched(nAlt, false);

        // Pass 1: match additions/removals whose transformed position matches a
        // selected note (row + col + endrow + player).
        for (int i = 0; i < nAlt; ++i) {
            const AltPatch& ap = s->alt[i];
            auto modded = ApplyMods({ap.note}, s->mods, baseLen, numCols);
            if (modded.empty()) continue;
            Note t = modded[0];
            t.row += s->startRow;
            t.endrow += s->startRow;
        
            for (const Note& n : notes) {
                if (t.row == n.row && t.endrow == n.endrow &&
                    t.col == n.col && t.player == n.player) {
                    matched[i] = true;
                    break;
                }
            }
        }

        // Pass 2: pair a matched addition with its removal counterpart.
        // Use the *pre-modifier* base-relative coordinates so mirror/shift don't
        // confuse the pairing.
        for (int i = 0; i < nAlt; ++i) {
            if (!matched[i] || !s->alt[i].isAdd) continue;
            const Note& added = s->alt[i].note;
            int bestJ = -1;
            for (int j = 0; j < nAlt; ++j) {
                if (matched[j] || s->alt[j].isAdd) continue;
                const Note& removed = s->alt[j].note;
                // Pair only when the removal shares start row + col with the addition
                // (i.e. an in-place hold length change or type change), or shares col
                // with a row shift. Do NOT pair merely by row (different columns).
                bool sameCol = (added.col == removed.col && added.player == removed.player);
                bool sameRow = (added.row == removed.row);
                if (sameCol && sameRow) {
                    bestJ = j; break;
                } else if (sameCol && added.row != removed.row && bestJ < 0) {
                    bestJ = j; // row move: same column is good enough
                }
            }
            if (bestJ >= 0) matched[bestJ] = true;
        }

        std::vector<int> toRemove;
        for (int i = 0; i < nAlt; ++i) {
            if (matched[i]) toRemove.push_back(i);
        }
        if (toRemove.empty()) return;

        std::vector<Section> beforeSecs = *myActiveSections;
        NoteList beforeNotes = mySnapshotNotes();

        std::sort(toRemove.begin(), toRemove.end(), std::greater<int>());
        for (int idx : toRemove) s->alt.erase(s->alt.begin() + idx);
        s->hasAlt = !s->alt.empty();
        myRegenerateAll();

        NoteList afterNotes = mySnapshotNotes();
        myCommitSnapshots(beforeSecs, beforeNotes, *myActiveSections,
                          afterNotes, "Reverted alt changes");
    }

    bool selectionHasAlts(const NoteList& selected) const override {
        if (selected.empty()) return false;
        for (const Section& s : *myActiveSections) {
            if (s.isBase || s.alt.empty()) continue;
            const Section* base = findSection(s.groupId);
            int baseLen = base ? base->lengthRows : s.lengthRows;
            int numCols = gStyle ? gStyle->getNumCols() : 0;

            auto ar = SectionActiveRange(s);
            int minR = ar.first;
            int maxR = ar.first + ar.second;

            for (const Note& n : selected) {
                if (n.row < minR || n.row >= maxR) continue;
                for (const AltPatch& ap : s.alt) {
                    auto modded = ApplyMods({ap.note}, s.mods, baseLen, numCols);
                    if (modded.empty()) continue;
                    Note t = modded[0];
                    t.row += s.startRow;
                    t.endrow += s.startRow;
                    if (t.row == n.row && t.col == n.col &&
                        t.player == n.player) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    void applyBaseRangeSilent(int baseId, int newStartRow,
                              int newLengthRows) override {
        if (!gChart || gChart->isClosed()) return;
        Section* base = myFindMutable(baseId);
        if (!base || !base->isBase) return;
        newStartRow = std::max(0, newStartRow);
        newLengthRows = std::max(1, newLengthRows);

        int delta = newStartRow - base->startRow;
        base->startRow = newStartRow;
        base->lengthRows = newLengthRows;

        if (delta != 0) {
            // Shift copies so their absolute note positions stay stable, and
            // rebase their alt patches accordingly.
            for (auto& s : *myActiveSections) {
                if (s.isBase || s.groupId != baseId) continue;
                s.startRow += delta;
                s.lengthRows = newLengthRows;
                for (auto& ap : s.alt) {
                    ap.note.row -= delta;
                    ap.note.endrow -= delta;
                }
            }
        } else {
            // Length-only change; copies still track base length.
            for (auto& s : *myActiveSections) {
                if (s.isBase || s.groupId != baseId) continue;
                s.lengthRows = newLengthRows;
            }
        }

        myRegenerateAll();
    }

    void applyBaseLengthSilent(int baseId, int newLengthRows) override {
        Section* s = myFindMutable(baseId);
        if (!s || !s->isBase) return;
        applyBaseRangeSilent(baseId, s->startRow, newLengthRows);
    }

    void endSectionModify(bool commit) override {
        if (!myModifyActive) return;
        if (!commit) {
            *myActiveSections = myModifyBeforeSections;
            myInSectionOp = true;
            gNotes->replaceAllNotes(myModifyBeforeNotes);
            myInSectionOp = false;
            ++myVersion;
        } else {
            NoteList afterNotes = mySnapshotNotes();
            if (!NotesEqual(myModifyBeforeNotes, afterNotes) ||
                !SectionsEqual(myModifyBeforeSections, *myActiveSections)) {
                myCommitSnapshots(myModifyBeforeSections, myModifyBeforeNotes,
                                  *myActiveSections, afterNotes,
                                  "Adjusted section");
            }
        }
        myModifyActive = false;
    }

    void setCopyCropQuant(int sectionId, int quant) override {
        quant = std::max(1, quant);
        if (myPreviewActive && sectionId == -1) {
            myPreviewCopy.mods.cropQuant = quant;
            ++myVersion;
            return;
        }
        Section* s = myFindMutable(sectionId);
        if (!s || s->isBase) return;
        s->mods.cropQuant = quant;
        ++myVersion;
    }

    // ============================================================================================
    // SectionManImpl :: rename & color.

    void renameSection(int sectionId, const std::string& name) override {
        Section* s = myFindMutable(sectionId);
        if (!s) return;
        if (s->isBase) {
            if (s->customName == name) return;
            std::vector<Section> beforeSecs = *myActiveSections;
            s->customName = name;
            myCommitMetadata(beforeSecs, *myActiveSections, "Renamed section");
        } else {
            if (s->copyName == name) return;
            std::vector<Section> beforeSecs = *myActiveSections;
            s->copyName = name;
            myCommitMetadata(beforeSecs, *myActiveSections,
                             "Renamed section copy");
        }
        ++myVersion;
    }

    void setSectionColor(int sectionId, uint32_t color) override {
        Section* s = myFindMutable(sectionId);
        if (!s) return;
        int baseId = s->isBase ? s->id : s->groupId;
        Section* base = myFindMutable(baseId);
        if (base) base->color = color;
        for (Section& c : *myActiveSections) {
            if (c.id == baseId || (!c.isBase && c.groupId == baseId)) {
                c.color = color;
            }
        }
        ++myVersion;
    }

    void syncBaseCropToCopies(int baseId) override {
        Section* base = myFindMutable(baseId);
        if (!base || !base->isBase) return;
        for (Section& c : *myActiveSections) {
            if (!c.isBase && c.groupId == baseId) {
                SyncCopyToBase(c, base->lengthRows);
            }
        }
    }
};

// ================================================================================================
// SectionMan API.

SectionMan* gSectionMan = nullptr;

void SectionMan::create() { gSectionMan = new SectionManImpl; }

void SectionMan::destroy() {
    delete static_cast<SectionManImpl*>(gSectionMan);
    gSectionMan = nullptr;
}

};  // namespace Vortex