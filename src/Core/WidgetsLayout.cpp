#include <Core/WidgetsLayout.h>
#include <Core/Utils.h>
#include <Core/VectorUtils.h>
#include <Core/Draw.h>
#include <Core/GuiDraw.h>

#include <System/System.h>

#include <math.h>

namespace Vortex {

// ================================================================================================
// RowLayout.

struct RowLayout::Col {
    uint32_t width : 30;
    uint32_t adjust : 1;
    uint32_t expand : 1;
};

struct RowLayout::Row {
    Row() = default;

    uint32_t expand : 1 = 0;
    int      section = -1;

    std::vector<RowLayout::Col> cols;
    std::vector<GuiWidget*> widgets;
};

RowLayout::~RowLayout() {
    for (auto widget : widget_list_) {
        delete widget;
    }
}

RowLayout::RowLayout(GuiContext* gui, int spacing)
    : GuiWidget(gui), row_spacing_(spacing) {
    Row row;
    row.cols.emplace_back(0, 1, 0);
    row_list_.emplace_back(row);
}

void RowLayout::onUpdateSize() {
    int y = 0;

    width_ = 0;
    height_ = 0;

    for (auto& row : row_list_) {
        if (!isRowVisible(row)) continue;
        auto widget = row.widgets.begin();
        int numWidgets = row.widgets.size();
        int numCols = row.cols.size();
        auto cols = row.cols.begin();

        for (int c = 0; c < numCols; ++c) {
            if (cols[c].adjust) {
                cols[c].width = 0;
            }
        }

        int h = 0, x = 0, c = 0;
        for (int i = 0; i < numWidgets; ++i, ++c, ++widget) {
            if (c == numCols) {
                y += h;
                height_ = y;
                y += row_spacing_;
                x = 0, c = 0, h = 0;
            }

            if (*widget) {
                (*widget)->updateSize();
                vec2i size = (*widget)->getSize();
                h = std::max(h, size.y);
                if (cols[c].adjust) {
                    cols[c].width =
                        std::max(cols[c].width, static_cast<uint32_t>(size.x));
                }
            }

            x += cols[c].width;
            width_ = std::max(width_, x);
            x += row_spacing_;
        }

        y += h;
        height_ = y;
        y += row_spacing_;
    }
}

void RowLayout::onArrange(recti r) {
    int y = r.y;

    int extraW = std::max(0, r.w - width_);

    for (auto& row : row_list_) {
        if (!isRowVisible(row)) continue;
        bool expanded = false;

        auto widget = row.widgets.begin();
        int numWidgets = row.widgets.size();
        int numCols = row.cols.size();
        auto cols = row.cols.begin();

        int h = 0, x = r.x;
        for (int i = 0, c = 0; i < numWidgets; ++i, ++c, ++widget) {
            if (c == numCols) {
                y += h + row_spacing_;
                x = r.x, c = 0, h = 0;
                expanded = false;
            }

            int colW = cols[c].width;
            if (cols[c].expand && !expanded) {
                colW += extraW;
                expanded = true;
            }

            if (*widget) {
                vec2i size = (*widget)->getSize();
                (*widget)->arrange({x, y, colW, size.y});
                h = std::max(h, size.y);
            }

            x += cols[c].width + row_spacing_;
        }

        y += h + row_spacing_;
    }
}

void RowLayout::onTick() {
    FOR_VECTOR_REVERSE(row_list_, i) {
        auto& row = row_list_[i];
        if (!isRowVisible(row)) continue;
        FOR_VECTOR_REVERSE(row.widgets, j) {
            auto* w = row.widgets[j];
            if (w) w->tick();
        }
    }
}

void RowLayout::onDraw() {
    for (auto& row : row_list_) {
        if (!isRowVisible(row)) continue;
        for (auto* w : row.widgets) {
            if (w) w->draw();
        }
    }
}

void RowLayout::add(GuiWidget* widget) {
    widget_list_.emplace_back(widget);
    row_list_.back().widgets.emplace_back(widget);
}

void RowLayout::addBlank() { row_list_.back().widgets.emplace_back(nullptr); }

RowLayout& RowLayout::row(bool expand) {
    if (row_list_.back().widgets.empty()) row_list_.pop_back();

    Row new_row = {};
    new_row.expand = expand;
    new_row.section = current_section_;
    row_list_.emplace_back(new_row);

    return *this;
}

RowLayout& RowLayout::col(bool expand) { return col(INT_MAX, expand); }

RowLayout& RowLayout::col(int w, bool expand) {
    Col& col = row_list_.back().cols.emplace_back(
        (w == INT_MAX) ? 0 : gSystem->applyScaleFactor(w), w == INT_MAX,
        expand == true);
    return *this;
}

std::vector<GuiWidget*>::const_iterator RowLayout::begin() {
    return widget_list_.begin();
}

std::vector<GuiWidget*>::const_iterator RowLayout::end() {
    return widget_list_.end();
}

bool RowLayout::isRowVisible(const Row& row) const {
    if (row.section < 0) return true;
    if (row.section >= static_cast<int>(section_collapsed_.size())) return true;
    return !section_collapsed_[row.section];
}

int RowLayout::beginSection() {
    int id = static_cast<int>(section_collapsed_.size());
    section_collapsed_.push_back(false);
    current_section_ = id;
    return id;
}

void RowLayout::endSection() {
    current_section_ = -1;
}

void RowLayout::setSectionCollapsed(int id, bool collapsed) {
    if (id < 0 || id >= static_cast<int>(section_collapsed_.size())) return;
    section_collapsed_[id] = collapsed;

    if (!collapsed) return;
    for (auto& row : row_list_) {
        if (row.section != id) continue;
        for (auto* w : row.widgets) {
            if (!w) continue;
            if (w->isCapturingMouse()) w->stopCapturingMouse();
            if (w->isCapturingText())  w->stopCapturingText();
            if (w->isCapturingFocus()) w->stopCapturingFocus();
        }
    }
}

bool RowLayout::isSectionCollapsed(int id) const {
    if (id < 0 || id >= static_cast<int>(section_collapsed_.size())) return false;
    return section_collapsed_[id];
}

WgCollapsibleHeader::WgCollapsibleHeader(GuiContext* gui) : GuiWidget(gui) {
    setSize(gSystem->applyScaleFactor(418), gSystem->applyScaleFactor(26));
    setTooltip("Click to collapse");
}

void WgCollapsibleHeader::setTarget(RowLayout* layout, int section) {
    layout_  = layout;
    section_ = section;
}

void WgCollapsibleHeader::setCollapsed(bool collapsed) {
    collapsed_ = collapsed;
    setTooltip(collapsed_ ? "Click to expand" : "Click to collapse");
    if (layout_ && section_ >= 0) {
        layout_->setSectionCollapsed(section_, collapsed_);
    }
}

void WgCollapsibleHeader::onMousePress(MousePress& evt) {
    if (!isEnabled()) return;
    if (evt.button == Mouse::LMB && !evt.handled && isMouseOver()) {
        setCollapsed(!collapsed_);
        evt.handled = true;
    }
}

WgCollapsibleHeader::~WgCollapsibleHeader() {
    delete actionButton_;
}

void WgCollapsibleHeader::setActionButton(WgButton* button) {
    actionButton_ = button;
    if (actionButton_) actionButton_->setEnabled(isEnabled());
}

void WgCollapsibleHeader::onUpdateSize() {
    if (actionButton_) actionButton_->updateSize();
}

void WgCollapsibleHeader::onArrange(recti r) {
    GuiWidget::onArrange(r);
    if (actionButton_) {
        int sepH  = gSystem->applyScaleFactor(1) * 2;
        int btnSz = gSystem->applyScaleFactor(20);
        int padX  = gSystem->applyScaleFactor(6);
        int x = r.x + r.w - padX - btnSz;
        int y = r.y + sepH + (r.h - sepH - btnSz) / 2;
        actionButton_->arrange({x, y, btnSz, btnSz});
    }
}

void WgCollapsibleHeader::onTick() {
    if (!isEnabled()) {
        if (actionButton_) actionButton_->setEnabled(false);
        return;
    }
    if (actionButton_) {
        actionButton_->setEnabled(true);
        actionButton_->tick();
        if (actionButton_->isMouseOver() || actionButton_->isCapturingMouse()) {
            return;  // let the button handle clicks/tooltips, don't toggle header
        }
    }
    GuiWidget::onTick();
}

void WgCollapsibleHeader::onDraw() {
    // Separator line across the top.
    int lineH = gSystem->applyScaleFactor(1);
    Draw::fill({rect_.x, rect_.y, rect_.w, lineH}, Color32(13));
    Draw::fill({rect_.x, rect_.y + lineH, rect_.w, lineH}, Color32(77));

    recti textArea = {rect_.x, rect_.y + lineH * 2, rect_.w, rect_.h - lineH * 2};

    // Label text.
    TextStyle style;
    style.textFlags = Text::MARKUP;
    style.textColor = GuiDraw::getMisc().colDisabled;
    Text::arrange(Text::MC, style, textArea.w, text_.c_str());
    Text::draw(textArea);

    // Expand/collapse icon.
    auto& icons = GuiDraw::getIcons();
    auto& icon  = collapsed_ ? icons.chevron : icons.chevronDown;
    int arrowSz  = gSystem->applyScaleFactor(8);
    int padX     = gSystem->applyScaleFactor(6);
    int iconX    = rect_.x + padX;
    int iconY    = textArea.y + (textArea.h - arrowSz) / 2;
    uint32_t col = Color32(isMouseOver() ? 220 : 140);
    Draw::sprite(icon, {iconX, iconY, arrowSz, arrowSz}, col);
    if (actionButton_) actionButton_->draw();
}


};  // namespace Vortex
