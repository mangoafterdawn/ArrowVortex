#pragma once

#include <Core/GuiContext.h>
#include <vector>

namespace Vortex {

class RowLayout : public GuiWidget {
   public:
    virtual ~RowLayout();

    RowLayout(GuiContext* gui, int spacing);

    void onUpdateSize();
    void onArrange(recti r);
    void onTick();
    void onDraw();

    void add(GuiWidget* w);
    void addBlank();

    RowLayout& row(bool expand = false);
    RowLayout& col(bool expand = false);
    RowLayout& col(int w, bool expand = false);

    int  beginSection();
    void endSection();
    void setSectionCollapsed(int id, bool collapsed);
    bool isSectionCollapsed(int id) const;

    std::vector<GuiWidget*>::const_iterator begin();
    std::vector<GuiWidget*>::const_iterator end();

    template <typename T>
    T* add() {
        T* w = new T(gui_);
        add(w);
        return w;
    }

    template <typename T>
    T* add(const std::string& label) {
        add<WgLabel>()->text.set(label);
        return add<T>();
    }

    template <typename T>
    T* addH(int height) {
        T* w = new T(gui_);
        w->setHeight(height);
        add(w);
        return w;
    }

   protected:
    struct Row;
    struct Col;

    std::vector<Row> row_list_;
    std::vector<GuiWidget*> widget_list_;
    int row_spacing_;
    bool isRowVisible(const Row& row) const;

    std::vector<bool> section_collapsed_;
    int current_section_ = -1;
};

class WgCollapsibleHeader : public GuiWidget {
   public:
    explicit WgCollapsibleHeader(GuiContext* gui);
    ~WgCollapsibleHeader() override;

    void onUpdateSize() override;
    void onArrange(recti r) override;
    void onDraw() override;
    void onTick() override;
    void onMousePress(MousePress& evt) override;

    void setText(const std::string& text) { text_ = text; }
    void setTarget(RowLayout* layout, int section);
    void setCollapsed(bool collapsed);
    bool isCollapsed() const { return collapsed_; }
    void setActionButton(WgButton* button);

   private:
    std::string text_;
    RowLayout*  layout_  = nullptr;
    int         section_ = -1;
    bool        collapsed_ = false;
    WgButton*   actionButton_ = nullptr;
};

template <typename F>
inline WgCollapsibleHeader* AddCollapsibleSection(
    RowLayout& layout,
    std::vector<WgCollapsibleHeader*>& store,
    const std::string& title,
    int width,
    F&& body) {
    layout.row().col(width);
    auto* header = layout.add<WgCollapsibleHeader>();
    header->setText(title);
    int id = layout.beginSection();
    header->setTarget(&layout, id);
    body();
    layout.endSection();
    store.push_back(header);
    return header;
}

};  // namespace Vortex
