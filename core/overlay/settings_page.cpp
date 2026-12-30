#include "overlay/menu.hpp"

#include <utility>

namespace mhf::overlay {

std::shared_ptr<const ControlsPage> settings_page(std::string title, std::string game, const std::vector<MenuItem> &rows) {
    using Row = ControlsPage::Row;
    auto page = std::make_shared<ControlsPage>();
    page->title = std::move(title);
    page->game = std::move(game);
    page->actions = false;
    for (const MenuItem &item : rows) {
        Row row;
        row.label = item.label;
        row.detail = item.detail;
        row.id = item.id;
        row.value = item.value;
        row.enabled = item.enabled;
        switch (item.kind) {
        case MenuItem::Kind::Heading: row.kind = item.id != 0 ? Row::Kind::Fold : Row::Kind::Heading; break;
        case MenuItem::Kind::Toggle: row.control = Row::Control::Switch; break;
        case MenuItem::Kind::Choice:
            row.control = Row::Control::Segments;
            row.options = item.options;
            break;
        case MenuItem::Kind::Slider:
            row.control = Row::Control::Slider;
            row.min = item.min;
            row.max = item.max;
            row.step = item.step;
            row.unit = item.unit;
            row.decimals = item.decimals;
            break;
        case MenuItem::Kind::Button:
            row.control = Row::Control::Button;
            row.options = {item.text};
            row.danger = item.danger;
            break;
        case MenuItem::Kind::Info: // small and dim, as the line under a label
            row.detail = item.label;
            row.label.clear();
            break;
        default: continue; // the rows a settings page does not have
        }
        page->rows.push_back(std::move(row));
    }
    return page;
}

} // namespace mhf::overlay
