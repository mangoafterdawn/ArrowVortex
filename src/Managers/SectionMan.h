#pragma once

#include <Simfile/Common.h>
#include <Simfile/NoteList.h>
#include <Simfile/Notes.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace Vortex {

enum SectionGlyph {
    SEC_GLYPH_CROP_START = 0,
    SEC_GLYPH_CROP_END,
    SEC_GLYPH_SHIFT_UP,
    SEC_GLYPH_SHIFT_DOWN,
    SEC_GLYPH_MIRROR_H,
    SEC_GLYPH_MIRROR_V,
    SEC_GLYPH_MODIFIED,
    SEC_GLYPH_BASE,
    SEC_GLYPH_REFRESH,
    NUM_SECTION_GLYPHS
};

extern const char* const kSectionGlyphNames[NUM_SECTION_GLYPHS];

inline std::string SectionGlyphTag(int index) {
    return std::string("{g:") + kSectionGlyphNames[index] + "}";
}

struct SectionMods {
    bool mirrorH = false;
    bool mirrorV = false;
    int shiftSteps = 0;
    int shiftQuant = 16;
    int cropStart = 0;
    int cropLength = -1;  // -1 = full
    int cropQuant = 16;
};

struct AltPatch {
    bool isAdd = true;
    Note note = {};
};

struct Section {
    bool isBase = false;
    /// A text label. Stored like a base so it stands alone, but it has no
    /// pattern or copies and never owns notes.
    bool isLabel = false;
    int id = 0;
    int groupId = 0;
    std::string name;
    std::string customName;
    std::string copyName;
    int startRow = 0;
    int lengthRows = 0;
    uint32_t color = 0;
    int order = 0;
    std::vector<Note> pattern;
    SectionMods mods;
    std::vector<AltPatch> alt;
    bool hasAlt = false;
};

inline std::pair<int, int> SectionActiveRange(const Section& s) {
    if (s.isBase) return {s.startRow, s.lengthRows};
    int cs = std::max(0, s.mods.cropStart);
    int cl = (s.mods.cropLength >= 0) ? s.mods.cropLength
                                      : std::max(0, s.lengthRows - cs);
    return {s.startRow + cs, cl};
}

struct GroupSummary {
    int baseId = 0;
    std::string name;
    int baseRow = 0;
    int baseLength = 0;
    uint32_t color = 0;
    std::vector<int> copyIds;
};

struct SectionMan {
    static void create();
    static void destroy();

    virtual void onChanges(int changes) = 0;
    virtual bool load(const fs::path& path) = 0;
    virtual bool save(const fs::path& path) = 0;
    virtual void clear() = 0;

    virtual uint64_t getVersion() const = 0;
    virtual const std::vector<Section>& getSections() const = 0;
    virtual const Section* findSection(int id) const = 0;
    virtual const Section* findSectionAtRow(int row) const = 0;
    virtual std::vector<GroupSummary> getGroups() const = 0;

    virtual int createBase(int startRow, int endRow,
                           const std::string& name) = 0;
    virtual int createLabel(int startRow, int endRow,
                            const std::string& name) = 0;
    virtual int placeCopy(int baseId, int startRow) = 0;
    virtual void deleteSection(int id) = 0;
    virtual void regenerate() = 0;
    virtual void insertRows(int startRow, int numRows, bool curChartOnly) = 0;
    virtual bool handleUserNoteEdit(
        const NoteEditResult& result,
        const std::string& description = std::string(),
        const NoteList* requested = nullptr) = 0;

    /// Set around a mirror edit, with the notes as they were before it, so
    /// that fully covered sections can be updated to match.
    virtual void beginMirror(const NoteList& originals, bool horizontal,
                             bool vertical) = 0;
    virtual void endMirror() = 0;

    // Selection, shared by the notefield and the dialog.
    virtual const std::set<int>& getSelection() const = 0;
    virtual int getPrimarySelection() const = 0;  // -1 if nothing.
    virtual bool isSelected(int id) const = 0;
    virtual void setSelection(const std::set<int>& ids, int primary) = 0;
    void select(int id) { setSelection({id}, id); }
    virtual void deleteSections(const std::set<int>& ids) = 0;
    /// Flips the mirror toggle of every copy in `ids`.
    virtual void toggleMirror(const std::set<int>& ids, bool vertical) = 0;

    // Moving a copy. Wrap in beginSectionModify/endSectionModify.
    virtual void moveCopySilent(int sectionId, int newStartRow) = 0;
    /// True if the move in progress has removed notes that weren't its own.
    virtual bool moveOverwritesNotes() const = 0;

    // Section clipboard. Both return false if they didn't apply.
    virtual bool copySelectedSection() = 0;
    virtual bool pasteSection(int row) = 0;

    // Preview.
    virtual void previewPlaceCopy(int baseId, int startRow) = 0;
    virtual void previewUpdateCopy(int startRow, const SectionMods& mods) = 0;
    virtual void previewConfirm() = 0;
    virtual void previewCancel() = 0;
    virtual bool isPreviewing() const = 0;
    virtual const Section* getPreviewCopy() const = 0;
    virtual const NoteList& getPreviewNotes() const = 0;

    // Live edit.
    virtual void modifyCopy(int sectionId, const SectionMods& mods) = 0;
    virtual void beginSectionModify(int sectionId) = 0;
    virtual void applyCopyModsSilent(int sectionId,
                                     const SectionMods& mods) = 0;
    virtual void applyBaseLengthSilent(int baseId, int newLengthRows) = 0;
    virtual void endSectionModify(bool commit) = 0;
    virtual void setCopyCropQuant(int sectionId, int quant) = 0;

    // Rename / color.
    virtual void renameSection(int sectionId, const std::string& name) = 0;
    virtual void setSectionColor(int sectionId, uint32_t color) = 0;
    virtual void syncBaseCropToCopies(int baseId) = 0;

    /// Resolved display name. Copies fall back to their base's name.
    virtual std::string getDisplayName(int sectionId) const = 0;

    /// Reverts all alternate (local) patches on a copy section.
    virtual void revertAllAlts(int sectionId) = 0;

    /// Reverts alt patches whose note position matches one of the given
    /// notes (in chart coordinates).
    virtual void revertAltsForNotes(int sectionId,
                                    const std::vector<Note>& notes) = 0;

    /// Changes a base section's start/length, keeping note absolute positions
    /// stable and shifting its copies so their notes don't move.
    virtual void applyBaseRangeSilent(int baseId, int newStartRow,
                                      int newLengthRows) = 0;
    virtual bool transformNoteForCopy(int sectionId, const Note& src,
                                      Note* out) = 0;
    virtual bool selectionHasAlts(const NoteList& selected) const = 0;
};

extern SectionMan* gSectionMan;

};  // namespace Vortex