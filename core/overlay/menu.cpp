#include "overlay/menu.hpp"

#include "overlay/icon.hpp"
#include "overlay/painter.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace mhf::overlay {

// ---------------------------------------------------------------- navigation

bool Menu::selectable(const MenuItem &item) {
    if (!item.enabled || item.kind == MenuItem::Kind::Info || item.kind == MenuItem::Kind::Heading) return false;
    return (item.kind != MenuItem::Kind::Banner && item.kind != MenuItem::Kind::Person) || !item.actions.empty();
}

int Menu::first_action(const MenuItem &item) {
    return (item.kind == MenuItem::Kind::Banner || item.kind == MenuItem::Kind::Person) && !item.actions.empty() ? 0 : -1;
}

std::vector<MenuItem> &Menu::items() { return view_.tabs[static_cast<std::size_t>(view_.tab)].items; }

int Menu::first_selectable() const {
    const auto &rows = view_.items();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (selectable(rows[i])) return static_cast<int>(i);
    }
    return 0;
}

void Menu::set(MenuView view) {
    std::string keep_tab;
    int keep_id = -1, keep_action = -1;
    bool had_row = false;
    if (view_.tab >= 0 && view_.tab < static_cast<int>(view_.tabs.size())) {
        keep_tab = view_.tabs[static_cast<std::size_t>(view_.tab)].name;
        const auto &rows = view_.items();
        if (view_.selected >= 0 && view_.selected < static_cast<int>(rows.size())) {
            keep_id = rows[static_cast<std::size_t>(view_.selected)].id;
            keep_action = view_.action;
            had_row = true;
        }
    }
    const bool focus = view_.tabs_focused, pointer = view_.pointer, follow = view_.follow;
    const int key = keypad_row() >= 0 ? view_.key : 0;
    const float scroll = view_.scroll;
    const int page_id = view_.page_id, page_value = view_.page_value;
    const std::string list = view_.page() != nullptr ? view_.page()->list() : std::string();
    std::vector<int> open = std::move(view_.open);
    view_ = std::move(view);
    view_.open = std::move(open);
    view_.page_id = page_id;
    view_.page_value = page_value;
    view_.version = ++version_;
    view_.pointer = pointer;
    view_.key = key;
    view_.follow = follow;
    view_.action = -1;
    if (view_.tabs.empty()) {
        view_.tab = 0;
        view_.selected = 0;
        view_.tabs_focused = false;
        return;
    }
    int tab = 0;
    for (std::size_t i = 0; i < view_.tabs.size(); ++i) {
        if (!keep_tab.empty() && view_.tabs[i].name == keep_tab) tab = static_cast<int>(i);
    }
    if (!keep_tab.empty() && view_.tabs[static_cast<std::size_t>(tab)].name == keep_tab) view_.scroll = scroll; // the same section
    view_.tab = tab;
    view_.tabs_focused = focus && view_.tabs.size() > 1;
    if (view_.page() != nullptr) {
        if (view_.page()->list() != list) view_.scroll = 0.0f;
        if (!view_.pointer && !view_.tabs_focused) {
            if (view_.page_id != 0) find_spot();
            else enter_page(); // the menu opens with its first control in focus
        }
        return;
    }
    int found = -1;
    const auto &rows = view_.items();
    for (std::size_t i = 0; i < rows.size() && found < 0; ++i) {
        if (had_row && rows[i].id == keep_id && selectable(rows[i])) found = static_cast<int>(i);
    }
    for (std::size_t i = 0; i < rows.size() && found < 0 && had_row && view_.next_row != 0; ++i) {
        if (rows[i].id == view_.next_row && selectable(rows[i])) found = static_cast<int>(i);
    }
    view_.selected = found >= 0 ? found : first_selectable();
    if (const int k = keypad_row(); k >= 0) {
        view_.selected = k; // the keyboard holds the focus
        view_.key = std::clamp(view_.key, 0, static_cast<int>(rows[static_cast<std::size_t>(k)].keys.size()) - 1);
    }
    if (!rows.empty()) {
        const MenuItem &row = rows[static_cast<std::size_t>(view_.selected)];
        view_.action = found >= 0 && keep_action < static_cast<int>(row.actions.size()) && (keep_action >= 0 || first_action(row) < 0)
                           ? keep_action
                           : first_action(row);
    }
}

void Menu::set_pointer(bool on) {
    if (view_.pointer == on && view_.follow == !on) return;
    view_.pointer = on;
    view_.follow = !on; // keys bring the selection into view; the mouse leaves the rows where the wheel put them
    view_.version = ++version_;
}

void Menu::move(int direction) {
    const auto &rows = view_.items();
    const int count = static_cast<int>(rows.size());
    for (int step = 1; step <= count; ++step) {
        const int i = ((view_.selected + direction * step) % count + count) % count;
        if (selectable(rows[static_cast<std::size_t>(i)])) {
            view_.selected = i;
            view_.action = first_action(rows[static_cast<std::size_t>(i)]);
            view_.version = ++version_;
            return;
        }
    }
}

void Menu::change_tab(int direction) {
    const int count = static_cast<int>(view_.tabs.size());
    if (count < 2) return;
    view_.tab = ((view_.tab + direction) % count + count) % count;
    view_.scroll = 0.0f;
    view_.selected = first_selectable();
    const auto &rows = view_.items();
    view_.action = rows.empty() ? -1 : first_action(rows[static_cast<std::size_t>(view_.selected)]);
    view_.version = ++version_;
    if (!view_.tabs_focused && !view_.pointer) enter_page();
}

void Menu::focus_tabs() {
    if (view_.tabs.size() < 2 && view_.tabs_focused) return;
    view_.tabs_focused = true;
    view_.version = ++version_;
}

int Menu::keypad_row() const {
    const auto &rows = view_.items();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].kind == MenuItem::Kind::Text && !rows[i].keys.empty()) return static_cast<int>(i);
    }
    return -1;
}

namespace {

// Where key `k` is on an on-screen keyboard of `count` keys, `columns` a row: its row, and its centre across 0..1.
void key_place(int k, int count, int columns, int &row, float &centre) {
    row = k / columns;
    const int first = row * columns, in_row = std::min(columns, count - first);
    centre = (static_cast<float>(k - first) + 0.5f) / static_cast<float>(in_row);
}

} // namespace

void Menu::hover_key(int key) {
    const int k = keypad_row();
    if (k < 0 || key < 0 || key >= static_cast<int>(view_.items()[static_cast<std::size_t>(k)].keys.size()) || key == view_.key) return;
    view_.key = key;
    view_.version = ++version_;
}

Menu::Event Menu::click_key(int key) {
    const int k = keypad_row();
    if (k < 0 || key < 0 || key >= static_cast<int>(view_.items()[static_cast<std::size_t>(k)].keys.size())) return {};
    hover_key(key);
    return {Event::Kind::Key, view_.items()[static_cast<std::size_t>(k)].id, key};
}

Menu::Event Menu::press(Key key) {
    set_pointer(false);
    if (key == Key::Back) return {Event::Kind::Back, 0, 0};
    if (view_.tabs.empty()) return {};
    if (const int k = keypad_row(); k >= 0) { // the on-screen keyboard: the arrows move across its keys
        const MenuItem &item = view_.items()[static_cast<std::size_t>(k)];
        const int count = static_cast<int>(item.keys.size()), columns = std::max(item.key_columns, 1);
        const int last_row = (count - 1) / columns;
        int row = 0, at = view_.key;
        float centre = 0.0f;
        key_place(view_.key, count, columns, row, centre);
        switch (key) {
        case Key::Accept: return {Event::Kind::Key, item.id, view_.key};
        case Key::Left: at = std::max(view_.key - 1, row * columns); break;
        case Key::Right: at = std::min(view_.key + 1, std::min(count, (row + 1) * columns) - 1); break;
        case Key::Up:
        case Key::Down: {
            const int to = key == Key::Up ? (row == 0 ? last_row : row - 1) : (row == last_row ? 0 : row + 1);
            const int in_row = std::min(columns, count - to * columns);
            at = to * columns + std::clamp(static_cast<int>(centre * static_cast<float>(in_row)), 0, in_row - 1);
            break;
        }
        default: break;
        }
        if (at != view_.key) {
            view_.key = at;
            view_.version = ++version_;
        }
        return {};
    }
    if (key == Key::PrevTab || key == Key::NextTab) {
        change_tab(key == Key::PrevTab ? -1 : 1);
        return {};
    }
    if (view_.tabs_focused) { // the sidebar: Up/Down pick the section, Right (or Accept) goes into it
        if (key == Key::Up || key == Key::Down) change_tab(key == Key::Up ? -1 : 1);
        if (key == Key::Right || key == Key::Accept) {
            view_.tabs_focused = false;
            view_.version = ++version_;
            enter_page();
        }
        return {};
    }
    if (view_.page() != nullptr) return press_page(key);
    auto &rows = items();
    if (rows.empty()) {
        if (key == Key::Left) focus_tabs();
        return {};
    }
    if (key == Key::Up || key == Key::Down) {
        move(key == Key::Up ? -1 : 1);
        return {};
    }
    if (view_.selected < 0 || view_.selected >= static_cast<int>(rows.size())) return {};
    MenuItem &item = rows[static_cast<std::size_t>(view_.selected)];
    if (!selectable(item)) return {};
    const auto changed = [&](int value) { return set_value(item, value); };
    const auto activated = [&](int action) { return Event{Event::Kind::Activated, item.id, 0, action}; };
    const int actions = static_cast<int>(item.actions.size());
    switch (item.kind) {
    case MenuItem::Kind::Button:
    case MenuItem::Kind::Binding:
        if (key == Key::Accept) return activated(-1);
        if (key == Key::Left) focus_tabs();
        return {};
    case MenuItem::Kind::Toggle:
        if (key == Key::Accept) return changed(item.value != 0 ? 0 : 1);
        if (key == Key::Left) focus_tabs();
        return {};
    case MenuItem::Kind::Slider:
        if (key == Key::Left || key == Key::Right) {
            return changed(std::clamp(item.value + (key == Key::Left ? -1 : 1) * std::max(item.step, 1), item.min, item.max));
        }
        return {};
    case MenuItem::Kind::Choice: {
        const int n = static_cast<int>(item.options.size());
        if (n == 0) return {};
        if (key == Key::Accept) return changed((item.value + 1) % n);
        if (key == Key::Right) return changed(std::min(item.value + 1, n - 1));
        if (key == Key::Left) {
            if (item.value <= 0) focus_tabs(); // past the first option: out to the sidebar
            else return changed(item.value - 1);
        }
        return {};
    }
    case MenuItem::Kind::Banner:
    case MenuItem::Kind::Person:
    case MenuItem::Kind::Text: {
        const int lowest = item.kind == MenuItem::Kind::Text ? -1 : 0; // a field is focused before its actions
        if (key == Key::Accept) return activated(view_.action);
        if (key == Key::Left) {
            if (view_.action <= lowest) {
                focus_tabs();
            } else {
                --view_.action;
                view_.version = ++version_;
            }
        } else if (key == Key::Right && view_.action + 1 < actions) {
            ++view_.action;
            view_.version = ++version_;
        }
        return {};
    }
    default: return {};
    }
}

// ---------------------------------------------------------------- the mouse

MenuLayout::Hit MenuLayout::hit(float x, float y) const {
    Hit h;
    if (keypad.contains(x, y)) { // an open on-screen keyboard lies over the rows
        h.kind = Hit::Kind::Keypad;
        h.index = keypad_row;
        for (std::size_t k = 0; k < keys.size(); ++k) {
            if (keys[k].contains(x, y)) {
                h.kind = Hit::Kind::Key;
                h.sub = static_cast<int>(k);
            }
        }
        return h;
    }
    if (close.contains(x, y)) {
        h.kind = Hit::Kind::Close;
        return h;
    }
    if (resume.contains(x, y)) {
        h.kind = Hit::Kind::Resume;
        return h;
    }
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        if (tabs[i].contains(x, y)) {
            h.kind = Hit::Kind::Tab;
            h.index = static_cast<int>(i);
            return h;
        }
    }
    const bool inside = content.contains(x, y);
    for (std::size_t i = 0; i < spots.size(); ++i) {
        const Spot &s = spots[i];
        if (!s.rect.contains(x, y) || (!s.fixed && !inside)) continue;
        h.kind = Hit::Kind::Spot;
        h.index = static_cast<int>(i);
        h.on_bar = s.slider;
        h.along = std::clamp((x - s.rect.x) / s.rect.w, 0.0f, 1.0f);
        return h;
    }
    if (!inside) return h; // above or below the rows: the header, the hints
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (!rows[i].contains(x, y)) continue;
        h.index = static_cast<int>(i);
        if (i < actions.size()) {
            for (std::size_t a = 0; a < actions[i].size(); ++a) {
                if (actions[i][a].contains(x, y)) {
                    h.kind = Hit::Kind::Action;
                    h.sub = static_cast<int>(a);
                    return h;
                }
            }
        }
        if (i < options.size()) {
            for (std::size_t o = 0; o < options[i].size(); ++o) {
                if (options[i][o].contains(x, y)) {
                    h.kind = Hit::Kind::Option;
                    h.sub = static_cast<int>(o);
                    return h;
                }
            }
        }
        h.kind = Hit::Kind::Row;
        h.along = std::clamp((x - rows[i].x) / rows[i].w, 0.0f, 1.0f);
        if (i < bars.size() && bars[i].w > 0 && x >= bars[i].x - 4.0f && x < bars[i].x + bars[i].w + 4.0f) {
            h.on_bar = true;
            h.along = std::clamp((x - bars[i].x) / bars[i].w, 0.0f, 1.0f);
        }
        return h;
    }
    return h;
}

Menu::Event Menu::set_value(MenuItem &item, int value) {
    if (value == item.value) return {};
    item.value = value;
    view_.version = ++version_;
    return {Event::Kind::Changed, item.id, value};
}

void Menu::hover_row(int row, int action) {
    if (view_.tabs.empty() || row < 0 || row >= static_cast<int>(view_.items().size())) return;
    const MenuItem &item = view_.items()[static_cast<std::size_t>(row)];
    if (!selectable(item)) return;
    if (action < -1 || action >= static_cast<int>(item.actions.size())) action = -1;
    if (action < 0) action = first_action(item);
    if (view_.selected != row || view_.action != action || view_.tabs_focused) {
        view_.selected = row;
        view_.action = action;
        view_.tabs_focused = false;
        view_.version = ++version_;
    }
}

void Menu::click_tab(int tab) {
    if (tab < 0 || tab >= static_cast<int>(view_.tabs.size())) return;
    if (tab == view_.tab && !view_.tabs_focused) return;
    if (tab != view_.tab) view_.scroll = 0.0f;
    view_.tab = tab;
    view_.selected = first_selectable();
    const auto &rows = view_.items();
    view_.action = rows.empty() ? -1 : first_action(rows[static_cast<std::size_t>(view_.selected)]);
    view_.tabs_focused = false;
    view_.version = ++version_;
}

// ---------------------------------------------------------------- a page

void Menu::focus_spot(const MenuLayout::Spot &spot) {
    spot_at_ = spot.rect;
    if (view_.page_id == spot.id && view_.page_value == spot.value && !view_.tabs_focused) return;
    view_.page_id = spot.id;
    view_.page_value = spot.value;
    view_.tabs_focused = false;
    view_.version = ++version_;
}

void Menu::find_spot() {
    if (renderer_ == nullptr) return;
    const MenuLayout layout = renderer_->layout(view_);
    const MenuLayout::Spot *best = nullptr;
    float distance = 0.0f;
    for (const auto &s : layout.spots) {
        if (s.id == view_.page_id && s.value == view_.page_value) {
            spot_at_ = s.rect;
            return;
        }
        const float dx = s.rect.x + s.rect.w * 0.5f - (spot_at_.x + spot_at_.w * 0.5f), dy = s.rect.y + s.rect.h * 0.5f - (spot_at_.y + spot_at_.h * 0.5f);
        const float d = dx * dx + dy * dy * 4.0f;
        if (best == nullptr || d < distance) {
            best = &s;
            distance = d;
        }
    }
    if (best == nullptr) return;
    view_.page_id = best->id;
    view_.page_value = best->value;
    spot_at_ = best->rect;
}

void Menu::enter_page() {
    if (renderer_ == nullptr || view_.page() == nullptr) return;
    const MenuLayout layout = renderer_->layout(view_);
    const auto &spots = layout.spots;
    if (std::any_of(spots.begin(), spots.end(), [&](const auto &s) { return s.id == view_.page_id && s.value == view_.page_value; })) return;
    const auto first = std::find_if(spots.begin(), spots.end(), [](const auto &s) { return !s.fixed; });
    if (first != spots.end()) focus_spot(*first);
    else if (!spots.empty()) focus_spot(spots.front());
}

Menu::Event Menu::slide(const MenuLayout::Spot &spot, int value) {
    const int step = std::max(spot.step, 1);
    value = std::clamp(spot.min + (value - spot.min + step / 2) / step * step, spot.min, spot.max);
    if (value == spot.at) return {};
    view_.version = ++version_;
    return {Event::Kind::Changed, spot.id, value};
}

Menu::Event Menu::press_page(Key key) {
    if (renderer_ == nullptr) {
        if (key == Key::Left) focus_tabs();
        return {};
    }
    const MenuLayout layout = renderer_->layout(view_);
    view_.scroll = layout.scroll;
    const auto &spots = layout.spots;
    const auto now = std::find_if(spots.begin(), spots.end(), [&](const auto &s) { return s.id == view_.page_id && s.value == view_.page_value; });
    if (now == spots.end()) {
        enter_page();
        return {};
    }
    if (key == Key::Accept) {
        if (now->slider) return {};
        spot_at_ = now->rect;
        if (now->fold) {
            toggle_fold(now->id);
            return {};
        }
        return {now->change ? Event::Kind::Changed : Event::Kind::Activated, now->id, now->change ? now->value : 0};
    }
    if (now->slider && (key == Key::Left || key == Key::Right)) return slide(*now, now->at + (key == Key::Left ? -1 : 1) * std::max(now->step, 1));
    // The nearest one that way, those straight ahead before those aside. Up and Down never pass a line for being aside: a
    // switch at the end of its line is far from a choice's first option, and still comes next.
    const bool across = key == Key::Left || key == Key::Right;
    const float way = key == Key::Left || key == Key::Up ? -1.0f : 1.0f;
    const auto from = [&](const MenuLayout::Rect &r, bool x) { return x ? std::pair{r.x, r.x + r.w} : std::pair{r.y, r.y + r.h}; };
    const auto [a0, a1] = from(now->rect, across);
    const auto [b0, b1] = from(now->rect, !across);
    const MenuLayout::Spot *best = nullptr;
    float distance = 0.0f;
    for (const auto &s : spots) {
        const auto [c0, c1] = from(s.rect, across);
        const auto [d0, d1] = from(s.rect, !across);
        const float ahead = ((c0 + c1) - (a0 + a1)) * 0.5f * way;
        if (&s == &*now || ahead < 1.0f) continue;
        const float gap = std::max(way > 0 ? c0 - a1 : a0 - c1, 0.0f), aside = std::max({d0 - b1, b0 - d1, 0.0f});
        if (across && aside > 0.0f) continue; // only along the line
        if (!across && gap <= 0.0f) continue; // the same line
        const float d = gap + std::min(aside * 3.0f, now->rect.h * 0.7f) + std::fabs((d0 + d1) - (b0 + b1)) * 0.01f;
        if (best == nullptr || d < distance) {
            best = &s;
            distance = d;
        }
    }
    if (best != nullptr) focus_spot(*best);
    else if (key == Key::Left) focus_tabs();
    return {};
}

void Menu::hover_spot(int spot, const MenuLayout &layout) {
    if (spot >= 0 && spot < static_cast<int>(layout.spots.size())) {
        focus_spot(layout.spots[static_cast<std::size_t>(spot)]);
    } else if (view_.page_id != 0) {
        view_.page_id = view_.page_value = 0;
        view_.version = ++version_;
    }
}

Menu::Event Menu::click_spot(const MenuLayout::Hit &hit, const MenuLayout &layout) {
    if (hit.kind != MenuLayout::Hit::Kind::Spot || hit.index < 0 || hit.index >= static_cast<int>(layout.spots.size())) return {};
    const MenuLayout::Spot &s = layout.spots[static_cast<std::size_t>(hit.index)];
    focus_spot(s);
    if (s.slider) {
        dragged_ = s.id;
        return drag_spot(s.rect.x + hit.along * s.rect.w, layout);
    }
    if (s.fold) {
        toggle_fold(s.id);
        return {};
    }
    return {s.change ? Event::Kind::Changed : Event::Kind::Activated, s.id, s.change ? s.value : 0};
}

void Menu::toggle_fold(int id) {
    if (const auto at = std::find(view_.open.begin(), view_.open.end(), id); at != view_.open.end()) view_.open.erase(at);
    else view_.open.push_back(id);
    view_.version = ++version_;
}

Menu::Event Menu::drag_spot(float x, const MenuLayout &layout) {
    for (const auto &s : layout.spots) {
        if (dragged_ == 0 || s.id != dragged_ || !s.slider) continue;
        const float t = std::clamp((x - s.rect.x) / std::max(s.rect.w, 1.0f), 0.0f, 1.0f);
        return slide(s, s.min + static_cast<int>(std::lround(t * static_cast<float>(s.max - s.min))));
    }
    return {};
}

Menu::Event Menu::click_row(int row, float along, bool on_bar) {
    if (view_.tabs.empty() || row < 0 || row >= static_cast<int>(items().size())) return {};
    hover_row(row);
    MenuItem &item = items()[static_cast<std::size_t>(row)];
    if (!selectable(item)) return {};
    switch (item.kind) {
    case MenuItem::Kind::Button:
    case MenuItem::Kind::Binding: return {Event::Kind::Activated, item.id, 0, -1};
    case MenuItem::Kind::Text: return {Event::Kind::Activated, item.id, 0, -1}; // the field: start typing
    case MenuItem::Kind::Toggle: return set_value(item, item.value != 0 ? 0 : 1);
    case MenuItem::Kind::Slider:
        if (on_bar) return drag_slider(row, along);
        return {};
    default: return {};
    }
}

Menu::Event Menu::click_option(int row, int option) {
    if (view_.tabs.empty() || row < 0 || row >= static_cast<int>(items().size())) return {};
    hover_row(row);
    MenuItem &item = items()[static_cast<std::size_t>(row)];
    if (!selectable(item) || item.kind != MenuItem::Kind::Choice) return {};
    if (option < 0 || option >= static_cast<int>(item.options.size())) return {};
    return set_value(item, option);
}

Menu::Event Menu::click_action(int row, int action) {
    if (view_.tabs.empty() || row < 0 || row >= static_cast<int>(items().size())) return {};
    const MenuItem &item = items()[static_cast<std::size_t>(row)];
    if (!selectable(item) || action < 0 || action >= static_cast<int>(item.actions.size())) return {};
    hover_row(row, action);
    return {Event::Kind::Activated, item.id, 0, action};
}

Menu::Event Menu::drag_slider(int row, float along) {
    if (view_.tabs.empty() || row < 0 || row >= static_cast<int>(items().size())) return {};
    MenuItem &item = items()[static_cast<std::size_t>(row)];
    if (item.kind != MenuItem::Kind::Slider || !item.enabled) return {};
    const int step = std::max(item.step, 1);
    const float raw = static_cast<float>(item.min) + std::clamp(along, 0.0f, 1.0f) * static_cast<float>(item.max - item.min);
    const int snapped = item.min + static_cast<int>(std::lround((raw - static_cast<float>(item.min)) / static_cast<float>(step))) * step;
    return set_value(item, std::clamp(snapped, item.min, item.max));
}

Menu::Event Menu::scroll(int direction, int row, const MenuLayout &layout) {
    if (view_.tabs.empty() || direction == 0) return {};
    if (row >= 0 && row < static_cast<int>(items().size())) {
        MenuItem &item = items()[static_cast<std::size_t>(row)];
        if (item.kind == MenuItem::Kind::Slider && item.enabled) {
            return set_value(item, std::clamp(item.value + direction * std::max(item.step, 1), item.min, item.max));
        }
    }
    constexpr float kWheelStep = 28.0f; // about a row a notch
    const float to = std::clamp(layout.scroll - static_cast<float>(direction) * kWheelStep, 0.0f, layout.max_scroll);
    if (to != view_.scroll || view_.follow) {
        view_.scroll = to;
        view_.follow = false;
        view_.version = ++version_;
    }
    return {};
}

bool Menu::drag_rows(float distance, const MenuLayout &layout) {
    const float to = std::clamp(layout.scroll - distance, 0.0f, layout.max_scroll);
    const bool moved = to != layout.scroll;
    if (moved || view_.follow) {
        view_.scroll = to;
        view_.follow = false;
        view_.version = ++version_;
    }
    return moved;
}

// ---------------------------------------------------------------- drawing

namespace {

std::string upper(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

constexpr Color kPanel{0.055f, 0.052f, 0.053f};   // the launcher's dark, over the game
constexpr Color kWarm{0.969f, 0.847f, 0.651f};   // text on an amber tint
constexpr Color kSoft{0.851f, 0.812f, 0.761f};   // labels that are not focused
constexpr Color kGreen{0.435f, 0.820f, 0.545f};
constexpr Color kBlue{0.561f, 0.722f, 0.910f};

} // namespace

struct MenuRenderer::Impl : Painter {
    explicit Impl(const std::filesystem::path &font_directory) : Painter(font_directory) { use_launcher_faces(); }

    // Logical units of the 480x272 canvas (the mockup at 1280 px wide, times 0.375).
    static constexpr float kW = 480.0f, kH = 272.0f;
    static constexpr float kPad = 10.0f, kGap = 7.0f, kRadius = 6.5f;
    static constexpr float kSideW = 88.0f;
    static constexpr float kNavTop = 33.0f, kNavH = 17.0f, kNavGap = 2.0f;
    static constexpr float kLabel = 5.8f, kDetail = 4.8f, kSmall = 4.4f;
    static constexpr float kRowGap = 3.5f, kCard = 4.5f;

    struct Panels {
        MenuLayout::Rect side, main, content;
    };

    static Panels panels(const MenuView &v) {
        Panels p;
        p.side = {kPad, kPad, kSideW, kH - 2.0f * kPad};
        p.main = {kPad + kSideW + kGap, kPad, kW - kPad * 2.0f - kSideW - kGap, kH - 2.0f * kPad};
        const float bottom = p.main.y + p.main.h - (!v.pointer && !v.hint.empty() ? 16.0f : 9.0f);
        p.content = {p.main.x + 14.0f, p.main.y + 37.0f, p.main.w - 28.0f, bottom - (p.main.y + 37.0f)};
        return p;
    }

    float row_height(const MenuItem &item, float w) const {
        const bool detail = !item.detail.empty();
        switch (item.kind) {
        case MenuItem::Kind::Heading: return item.label.empty() ? 9.0f : 19.0f; // a line, then the title
        case MenuItem::Kind::Info: return static_cast<float>(std::max<std::size_t>(1, wrap(item.label, 5.2f, w - 22.0f).size())) * 7.2f + 8.0f;
        case MenuItem::Kind::Choice:
            if (!item.option_details.empty()) return item.label.empty() ? 30.0f : 40.0f;
            return item.options.empty() ? 31.0f : chips(item, 0.0f, 0.0f, w).back().y + 17.0f;
        case MenuItem::Kind::Banner: return 30.0f;
        case MenuItem::Kind::Person: return 24.0f;
        case MenuItem::Kind::Text: return 28.0f;
        default: return detail ? 26.0f : 20.0f;
        }
    }

    // A Choice's chips under its label, for a row at (x, y) `w` wide: more lines of them when they do not fit in one.
    std::vector<MenuLayout::Rect> chips(const MenuItem &item, float x, float y, float w) const {
        std::vector<MenuLayout::Rect> out;
        float at = x + 8.0f, line = y + 14.0f;
        for (const std::string &o : item.options) {
            const float cw = std::max(16.0f, measure(o, 5.2f, true) + 9.0f);
            if (at + cw > x + w - 6.0f && at > x + 8.0f) {
                at = x + 8.0f;
                line += 15.5f;
            }
            out.push_back({at, line, cw, 13.0f});
            at += cw + 2.2f;
        }
        return out;
    }

    // Buttons laid right to left from `right`, at (y, h): the rects in the order given.
    std::vector<MenuLayout::Rect> buttons(const std::vector<std::string> &labels, float right, float y, float h) const {
        std::vector<MenuLayout::Rect> out(labels.size());
        float x = right;
        for (std::size_t i = labels.size(); i-- > 0;) {
            const float w = std::max(22.0f, measure(labels[i], 5.2f, true) + 13.0f);
            x -= w;
            out[i] = {x, y, w, h};
            x -= 3.5f;
        }
        return out;
    }

    struct Placed {
        MenuLayout layout;
        std::vector<float> row_y;   // every row's top, scrolled
        std::vector<bool> shown;
        Panels panels;
        float scroll = 0.0f, total = 0.0f;
    };

    // The page fills the panel, but for the key hints.
    void place_page(const MenuView &v, const ControlsPage &page, MenuLayout &layout, bool draw) {
        const auto main = panels(v).main;
        place_controls_page(*this, v, page, main.x, main.y, main.w, main.h - (!v.pointer && !v.hint.empty() ? 12.0f : 0.0f), layout, draw);
    }

    Placed place(const MenuView &v) {
        Placed p;
        p.panels = panels(v);
        const auto &side = p.panels.side;
        for (std::size_t i = 0; i < v.tabs.size(); ++i) {
            p.layout.tabs.push_back({side.x + 5.0f, side.y + kNavTop + static_cast<float>(i) * (kNavH + kNavGap), side.w - 10.0f, kNavH});
        }
        p.layout.resume = {side.x + 5.0f, side.y + side.h - 30.0f, side.w - 10.0f, 17.0f};
        p.layout.close = {p.panels.main.x + p.panels.main.w - 23.0f, p.panels.main.y + 6.0f, 17.0f, 17.0f};
        if (const ControlsPage *page = v.page()) {
            place_page(v, *page, p.layout, false);
            return p;
        }

        const auto &rows = v.items();
        const auto &c = p.panels.content;
        std::vector<float> offsets(rows.size() + 1, 0.0f);
        for (std::size_t i = 0; i < rows.size(); ++i) offsets[i + 1] = offsets[i] + row_height(rows[i], c.w) + kRowGap;
        p.total = offsets.back();
        const float max_scroll = std::max(0.0f, p.total - kRowGap - c.h);
        p.scroll = v.scroll;
        if (v.follow && v.selected >= 0 && v.selected < static_cast<int>(rows.size())) { // keys: the selection stays in view
            const auto s = static_cast<std::size_t>(v.selected);
            const float top = s > 0 && rows[s - 1].kind == MenuItem::Kind::Heading ? offsets[s - 1] : offsets[s];
            const float bottom = offsets[s + 1] - kRowGap;
            if (bottom > p.scroll + c.h) p.scroll = bottom - c.h;
            if (top < p.scroll) p.scroll = top;
        }
        p.scroll = std::clamp(p.scroll, 0.0f, max_scroll);
        p.layout.content = c;
        p.layout.scroll = p.scroll;
        p.layout.max_scroll = max_scroll;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const MenuItem &item = rows[i];
            const float h = row_height(item, c.w);
            const float y = c.y + offsets[i] - p.scroll;
            const bool visible = y + h > c.y && y < c.y + c.h; // drawn, clipped to the content, even when partly out
            p.row_y.push_back(y);
            p.shown.push_back(visible);
            const bool pickable = visible && Menu::selectable(item);
            p.layout.rows.push_back(pickable ? MenuLayout::Rect{c.x, y, c.w, h} : MenuLayout::Rect{});
            MenuLayout::Rect bar;
            std::vector<MenuLayout::Rect> options, actions;
            if (pickable) {
                switch (item.kind) {
                case MenuItem::Kind::Slider: {
                    const float bx = c.x + c.w * 0.42f;
                    bar = {bx, y + h * 0.5f - 3.0f, c.x + c.w - 30.0f - bx, 6.0f};
                    break;
                }
                case MenuItem::Kind::Choice:
                    if (!item.option_details.empty()) {
                        const float top = item.label.empty() ? y : y + 11.0f;
                        const float n = static_cast<float>(item.options.size());
                        const float w = (c.w - (n - 1.0f) * 4.0f) / std::max(n, 1.0f);
                        for (std::size_t o = 0; o < item.options.size(); ++o) options.push_back({c.x + static_cast<float>(o) * (w + 4.0f), top, w, h - (top - y)});
                    } else {
                        options = chips(item, c.x, y, c.w);
                    }
                    break;
                case MenuItem::Kind::Banner: actions = buttons(item.actions, c.x + c.w - 8.0f, y + 7.0f, 16.0f); break;
                case MenuItem::Kind::Person: actions = buttons(item.actions, c.x + c.w - 6.0f, y + 4.0f, 16.0f); break;
                case MenuItem::Kind::Text: actions = buttons(item.actions, c.x + c.w, y + 9.0f, 17.0f); break;
                default: break;
                }
            }
            p.layout.bars.push_back(bar);
            p.layout.options.push_back(std::move(options));
            p.layout.actions.push_back(std::move(actions));
            if (item.kind == MenuItem::Kind::Text && !item.keys.empty() && p.layout.keypad_row < 0) place_keypad(p, i, item);
        }
        return p;
    }

    // The on-screen keyboard: a small panel under the field (over it when there is no room below), its keys in rows.
    static constexpr float kKeyW = 14.0f, kKeyH = 13.0f, kKeyGap = 2.5f, kKeypadPad = 6.0f;

    void place_keypad(Placed &p, std::size_t i, const MenuItem &item) const {
        const int count = static_cast<int>(item.keys.size()), columns = std::max(item.key_columns, 1);
        const int rows = (count + columns - 1) / columns;
        const float inner_w = static_cast<float>(columns) * kKeyW + static_cast<float>(columns - 1) * kKeyGap;
        const float w = inner_w + 2.0f * kKeypadPad;
        const float h = static_cast<float>(rows) * kKeyH + static_cast<float>(rows - 1) * kKeyGap + 2.0f * kKeypadPad;
        const auto &main = p.panels.main;
        const float field_top = p.row_y[i] + 9.0f, field_bottom = field_top + 17.0f;
        float y = field_bottom + 3.0f;
        if (y + h > main.y + main.h - 4.0f) y = std::max(main.y + 4.0f, field_top - 3.0f - h);
        const float x = p.panels.content.x;
        p.layout.keypad = {x, y, w, h};
        p.layout.keypad_row = static_cast<int>(i);
        for (int k = 0; k < count; ++k) {
            const int row = k / columns, first = row * columns, in_row = std::min(columns, count - first);
            const float kw = (inner_w - static_cast<float>(in_row - 1) * kKeyGap) / static_cast<float>(in_row);
            p.layout.keys.push_back({x + kKeypadPad + static_cast<float>(k - first) * (kw + kKeyGap),
                                     y + kKeypadPad + static_cast<float>(row) * (kKeyH + kKeyGap), kw, kKeyH});
        }
    }

    void keypad(const Placed &p, const MenuItem &item, const MenuView &v) {
        const auto &pad = p.layout.keypad;
        rrect(pad.x - 0.5f, pad.y + 1.5f, pad.w + 1.0f, pad.h + 1.0f, 6.0f, kBlack, 0.35f); // a soft shadow
        rrect(pad.x, pad.y, pad.w, pad.h, 6.0f, kPanel, 0.98f);
        rrect(pad.x, pad.y, pad.w, pad.h, 6.0f, kAccent, 0.45f, 0.6f);
        for (std::size_t k = 0; k < p.layout.keys.size() && k < item.keys.size(); ++k) {
            const auto &r = p.layout.keys[k];
            const bool focused = static_cast<int>(k) == v.key;
            const bool last = item.keys.size() > 1 && k + 1 == item.keys.size(); // the last key confirms
            if (last) rrect(r.x, r.y, r.w, r.h, 3.5f, kAccent, focused ? 1.0f : 0.85f);
            else rrect(r.x, r.y, r.w, r.h, 3.5f, kWhite, focused ? 0.2f : 0.07f);
            centered(r, item.keys[k], 5.6f, last ? kInk : kText, 1.0f, true);
            if (focused && !v.pointer) ring(r, 3.5f);
        }
    }

    void ring(const MenuLayout::Rect &r, float radius) { rrect(r.x - 1.2f, r.y - 1.2f, r.w + 2.4f, r.h + 2.4f, radius + 1.0f, kAccent, 0.95f, 0.8f); }

    void centered(const MenuLayout::Rect &r, const std::string &s, float size, Color c, float alpha, bool bold) {
        text(r.x + (r.w - measure(s, size, bold)) * 0.5f, r.y + r.h * 0.5f + size * 0.36f, s, size, c, alpha, bold);
    }

    void action_buttons(const std::vector<MenuLayout::Rect> &rects, const MenuItem &item, int focused, float alpha) {
        for (std::size_t a = 0; a < rects.size() && a < item.actions.size(); ++a) {
            const auto &r = rects[a];
            const bool primary = static_cast<int>(a) == item.primary_action;
            if (primary) rrect(r.x, r.y, r.w, r.h, 4.0f, kAccent, alpha);
            else rrect(r.x, r.y, r.w, r.h, 4.0f, kWhite, 0.16f * alpha, 0.6f);
            centered(r, item.actions[a], 5.2f, primary ? kInk : kText, alpha, true);
            if (static_cast<int>(a) == focused) ring(r, 4.0f);
        }
    }

    void row(const Placed &p, std::size_t i, const MenuItem &item, bool selected, const MenuView &v) {
        const auto &c = p.panels.content;
        const float x = c.x, w = c.w, y = p.row_y[i], h = row_height(item, w);
        const float alpha = item.enabled ? 1.0f : 0.4f;
        const bool keys = !v.pointer && !v.tabs_focused;
        const bool focus = selected && keys;       // the focus ring
        const bool hover = selected && v.pointer;  // the pointer is over it
        const MenuLayout::Rect card{x, y, w, h};
        switch (item.kind) {
        case MenuItem::Kind::Heading: // a hairline between parts (not above the first row), then the title if any
            if (i > 0) rect(x, y + 3.5f, w, 0.5f, kWhite, 0.14f);
            if (!item.label.empty()) text(x + 2.0f, y + 15.5f, upper(item.label), kSmall, kAccent, 0.95f, true, 0.6f);
            return;
        case MenuItem::Kind::Info: {
            rrect(x, y, w, h, kCard, kWhite, 0.04f);
            rrect(x + 7.0f, y + 6.2f, 4.2f, 4.2f, 2.1f, kBlue, 0.9f);
            float base = y + 9.4f;
            for (const std::string &line : wrap(item.label, 5.2f, w - 22.0f)) {
                text(x + 15.0f, base, line, 5.2f, kSoft, 0.95f);
                base += 7.2f;
            }
            return;
        }
        case MenuItem::Kind::Person: { // a friend: the initial, a dot when online, the name, where they are, the buttons
            const auto &acts = p.layout.actions[i];
            const float right = acts.empty() ? x + w - 8.0f : acts.front().x - 5.0f;
            const bool online = item.value != 0;
            rrect(x, y, w, h, kCard, kWhite, hover ? 0.075f : 0.04f);
            if (focus && v.action < 0) ring(card, kCard);
            const MenuLayout::Rect avatar{x + 6.0f, y + 4.0f, 16.0f, 16.0f};
            rrect(avatar.x, avatar.y, avatar.w, avatar.h, 4.5f, kAccent, online ? 0.9f : 0.3f);
            const std::string initial = item.label.empty() ? std::string("?") : upper(item.label.substr(0, 1));
            centered(avatar, initial, 7.0f, kInk, 1.0f, true);
            if (online) {
                rrect(avatar.x + avatar.w - 4.0f, avatar.y + avatar.h - 4.0f, 5.5f, 5.5f, 2.75f, kPanel, 1.0f);
                rrect(avatar.x + avatar.w - 3.0f, avatar.y + avatar.h - 3.0f, 3.5f, 3.5f, 1.75f, kGreen, 1.0f);
            }
            const float tx = avatar.x + avatar.w + 6.0f, tw = right - tx;
            text(tx, y + 10.0f, fit(item.label, kLabel, tw), kLabel, kText, alpha, true);
            text(tx, y + 18.5f, fit(item.detail, kDetail, tw), kDetail, online ? kGreen : kDim, 0.95f);
            action_buttons(acts, item, focus ? v.action : -1, alpha);
            return;
        }
        case MenuItem::Kind::Banner: {
            rrect(x, y, w, h, kCard, kAccent, 0.09f);
            rrect(x, y, w, h, kCard, kAccent, 0.3f, 0.5f);
            text(x + 8.0f, y + 10.0f, upper(item.label), kSmall, kWarm, 0.95f, true, 0.6f);
            text(x + 8.0f, y + 24.0f, item.text, 12.5f, kText, alpha, true, 0.8f);
            action_buttons(p.layout.actions[i], item, focus ? v.action : -1, alpha);
            return;
        }
        case MenuItem::Kind::Text: {
            text(x + 1.0f, y + 6.0f, item.label, 5.0f, kSoft, alpha, true);
            const auto &acts = p.layout.actions[i];
            const float right = acts.empty() ? x + w : acts.front().x - 3.5f;
            const MenuLayout::Rect field{x, y + 9.0f, right - x, 17.0f};
            const bool typing = item.value != 0;
            rrect(field.x, field.y, field.w, field.h, 4.0f, kBlack, 0.25f * alpha);
            rrect(field.x, field.y, field.w, field.h, 4.0f, typing ? kAccent : kWhite, typing ? 0.9f : 0.16f, typing ? 0.7f : 0.6f);
            const float base = field.y + 11.0f;
            if (item.text.empty() && !typing) {
                text(field.x + 6.0f, base, fit(item.placeholder, 5.4f, field.w - 12.0f), 5.4f, kDim, 0.9f);
            } else {
                const float tw = text(field.x + 6.0f, base, fit(item.text, 5.6f, field.w - 14.0f), 5.6f, kText, alpha, false, 0.4f);
                if (typing) rect(field.x + 6.5f + tw, field.y + 4.0f, 0.6f, 9.0f, kAccent, 1.0f); // the caret
            }
            if (focus && v.action < 0) ring(field, 4.0f);
            action_buttons(acts, item, focus ? v.action : -1, alpha);
            return;
        }
        case MenuItem::Kind::Choice:
            if (!item.option_details.empty()) {
                if (!item.label.empty()) text(x + 1.0f, y + 7.0f, item.label, 5.0f, kSoft, alpha, true);
                const auto &cards = p.layout.options[i];
                for (std::size_t o = 0; o < cards.size(); ++o) {
                    const auto &r = cards[o];
                    const bool on = static_cast<int>(o) == item.value;
                    rrect(r.x, r.y, r.w, r.h, 5.0f, on ? kAccent : kWhite, on ? 0.08f : 0.03f);
                    rrect(r.x, r.y, r.w, r.h, 5.0f, on ? kAccent : kWhite, on ? 0.95f : 0.1f, on ? 0.75f : 0.6f);
                    text(r.x + 7.0f, r.y + 11.0f, item.options[o], 6.0f, kText, alpha, true);
                    if (o < item.option_details.size()) {
                        float base = r.y + 18.5f;
                        for (const std::string &line : wrap(item.option_details[o], 4.8f, r.w - 14.0f)) {
                            text(r.x + 7.0f, base, line, 4.8f, kSoft, 0.9f);
                            base += 6.4f;
                        }
                    }
                    if (focus && on) ring(r, 5.0f);
                }
                return;
            }
            break;
        default: break;
        }

        // A card: the label on the left, the control on the right (Choice: the chips under the label).
        rrect(x, y, w, h, kCard, kWhite, hover ? 0.075f : 0.04f);
        if (focus && item.kind != MenuItem::Kind::Choice) ring(card, kCard);
        const Color label_color = item.danger ? kDanger : kText;
        const bool detail = !item.detail.empty() && item.kind != MenuItem::Kind::Choice;
        const float base = item.kind == MenuItem::Kind::Choice ? y + 9.5f : detail ? y + 10.5f : y + h * 0.5f + 2.1f;
        const float right = x + w - 8.0f;
        float control = 0.0f;
        switch (item.kind) {
        case MenuItem::Kind::Slider: {
            const auto &bar = p.layout.bars[i];
            const std::string number = std::to_string(item.value) + (item.max == 100 ? "%" : "");
            text(right - measure(number, 5.4f), y + h * 0.5f + 1.9f, number, 5.4f, kSoft, alpha);
            const float t = std::clamp(static_cast<float>(item.value - item.min) / static_cast<float>(std::max(item.max - item.min, 1)), 0.0f, 1.0f);
            const float by = bar.y + 2.2f;
            rrect(bar.x, by, bar.w, 1.6f, 0.8f, kWhite, 0.18f * alpha);
            if (t > 0.0f) rrect(bar.x, by, bar.w * t, 1.6f, 0.8f, kAccent, alpha);
            rrect(bar.x + bar.w * t - 3.0f, by - 2.2f, 6.0f, 6.0f, 3.0f, kWhite, alpha); // the thumb
            control = right - bar.x + 6.0f;
            break;
        }
        case MenuItem::Kind::Toggle: {
            const bool on = item.value != 0;
            const float pw = 16.5f, ph = 9.8f, px = right - pw, py = y + (h - ph) * 0.5f;
            rrect(px, py, pw, ph, ph * 0.5f, on ? kAccent : kWhite, on ? alpha : 0.18f * alpha);
            rrect(on ? px + pw - ph + 1.1f : px + 1.1f, py + 1.1f, ph - 2.2f, ph - 2.2f, (ph - 2.2f) * 0.5f, kWhite, alpha);
            control = pw + 8.0f;
            break;
        }
        case MenuItem::Kind::Binding: {
            const bool waiting = item.value != 0;
            const std::string shown = waiting ? "Press a key or button..." : (item.text.empty() ? "Not set" : item.text);
            const float cw = std::max(30.0f, measure(shown, 5.2f, true) + 10.0f), ch = 13.0f;
            const float cx = right - cw, cy = y + (h - ch) * 0.5f;
            rrect(cx, cy, cw, ch, 3.5f, waiting ? kAccent : kBlack, waiting ? 0.15f : 0.2f);
            rrect(cx, cy, cw, ch, 3.5f, waiting ? kAccent : kWhite, waiting ? 0.9f : 0.14f, 0.6f);
            centered({cx, cy, cw, ch}, shown, 5.2f, waiting ? kWarm : (item.text.empty() ? kDim : kText), alpha, true);
            control = cw + 8.0f;
            break;
        }
        case MenuItem::Kind::Button:
            if (!item.danger) text(right - 3.0f, y + h * 0.5f + 2.6f, "\xE2\x80\xBA", 8.0f, hover || focus ? kAccent : kDim, 1.0f, true);
            control = 10.0f;
            break;
        case MenuItem::Kind::Choice: {
            const auto &chips = p.layout.options[i];
            for (std::size_t o = 0; o < chips.size(); ++o) {
                const auto &r = chips[o];
                const bool on = static_cast<int>(o) == item.value;
                if (on) rrect(r.x, r.y, r.w, r.h, 3.5f, kAccent, alpha);
                else rrect(r.x, r.y, r.w, r.h, 3.5f, kWhite, 0.16f * alpha, 0.6f);
                centered(r, item.options[o], 5.2f, on ? kInk : kText, alpha, true);
                if (focus && on) ring(r, 3.5f);
            }
            break;
        }
        default: break;
        }
        const float lw = text(x + 8.0f, base, fit(item.label, kLabel, w - 16.0f - control), kLabel, label_color, alpha, true);
        if (item.kind == MenuItem::Kind::Choice && !item.detail.empty()) {
            text(x + 8.0f + lw + 5.0f, base, fit(item.detail, kDetail, w - 26.0f - lw), kDetail, kDim, 0.95f);
        } else if (detail) {
            text(x + 8.0f, y + 19.0f, fit(item.detail, kDetail, w - 16.0f - control), kDetail, kDim, 0.95f);
        }
    }

    void draw(const MenuView &v) {
        const Placed p = place(v);
        const auto &side = p.panels.side, &main = p.panels.main;

        // ---- the sidebar: the program and the game, the sections, the way back to the game
        rrect(side.x, side.y, side.w, side.h, kRadius, kPanel, 0.93f);
        rrect(side.x, side.y, side.w, side.h, kRadius, kWhite, 0.07f, 0.5f);
        image(side.x + 7.0f, side.y + 8.0f, 15.0f, kIcon, kIconSize);
        if (!v.title.empty()) text(side.x + 27.0f, side.y + 14.5f, fit(v.title, 5.8f, side.w - 32.0f), 5.8f, kText, 1.0f, true);
        if (!v.subtitle.empty()) text(side.x + 27.0f, side.y + 21.0f, fit(v.subtitle, 4.5f, side.w - 32.0f), 4.5f, kDim, 1.0f);
        for (std::size_t i = 0; i < v.tabs.size(); ++i) {
            const auto &r = p.layout.tabs[i];
            const bool active = static_cast<int>(i) == v.tab;
            if (active) rrect(r.x, r.y, r.w, r.h, 4.0f, kAccent, 0.14f);
            text(r.x + 7.0f, r.y + r.h * 0.5f + 2.1f, v.tabs[i].name, kLabel, active ? kWarm : kSoft, 1.0f, true);
            if (!v.tabs[i].badge.empty()) {
                const bool private_badge = v.tabs[i].badge != "Public";
                const float bw = measure(v.tabs[i].badge, 4.2f, true) + 6.0f;
                const MenuLayout::Rect b{r.x + r.w - bw - 4.0f, r.y + (r.h - 8.0f) * 0.5f, bw, 8.0f};
                rrect(b.x, b.y, b.w, b.h, 4.0f, private_badge ? kAccent : kGreen, 0.2f);
                centered(b, v.tabs[i].badge, 4.2f, private_badge ? kWarm : kGreen, 1.0f, true);
            }
            if (active && v.tabs_focused && !v.pointer) ring(r, 4.0f);
        }
        const auto &resume = p.layout.resume;
        rrect(resume.x, resume.y, resume.w, resume.h, 4.5f, kAccent, 1.0f);
        centered(resume, v.resume, 5.6f, kInk, 1.0f, true);
#if defined(__ANDROID__)
        const std::string esc = "Back also closes this menu";
#else
        const std::string esc = "Esc also closes this menu";
#endif
        text(side.x + (side.w - measure(esc, 4.2f)) * 0.5f, side.y + side.h - 5.5f, esc, 4.2f, kDim, 0.9f);

        // ---- the panel: the section's title, its rows, the key hints
        rrect(main.x, main.y, main.w, main.h, kRadius, kPanel, 0.93f);
        rrect(main.x, main.y, main.w, main.h, kRadius, kWhite, 0.07f, 0.5f);
        if (const ControlsPage *page = v.page()) {
            MenuLayout drawn;
            place_page(v, *page, drawn, true);
        }
        centered(p.layout.close, "\xC3\x97", 10.0f, kDim, 1.0f, false);
        if (v.page() == nullptr && v.tab >= 0 && v.tab < static_cast<int>(v.tabs.size())) {
            const MenuTab &tab = v.tabs[static_cast<std::size_t>(v.tab)];
            text(main.x + 14.0f, main.y + 19.0f, tab.name, 9.5f, kText, 1.0f, true);
            if (!tab.subtitle.empty()) text(main.x + 14.0f, main.y + 27.5f, fit(tab.subtitle, 5.2f, main.w - 46.0f), 5.2f, kDim, 1.0f);
        }
        const auto &rows = v.items();
        clip(p.panels.content.y - 2.0f, p.panels.content.y + p.panels.content.h + 2.0f); // room for the focus ring
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (!p.shown[i]) continue;
            row(p, i, rows[i], static_cast<int>(i) == v.selected, v);
        }
        unclip();
        if (p.layout.keypad_row >= 0) keypad(p, rows[static_cast<std::size_t>(p.layout.keypad_row)], v);
        const auto &c = p.panels.content;
        if (p.total > c.h + 0.5f) { // more rows than room: a thin scroll bar
            const float thumb = std::max(12.0f, c.h * c.h / p.total);
            const float at = p.scroll / std::max(p.total - c.h, 1.0f) * (c.h - thumb);
            rrect(main.x + main.w - 6.0f, c.y + at, 1.4f, thumb, 0.7f, kWhite, 0.3f);
        }
        if (!v.pointer && !v.hint.empty()) {
            const float hw = measure(v.hint, 4.6f, false, 0.3f);
            text(main.x + (main.w - hw) * 0.5f, main.y + main.h - 6.0f, v.hint, 4.6f, kDim, 0.9f, false, 0.3f);
        }
    }
};

MenuRenderer::MenuRenderer(const std::filesystem::path &font_directory) : impl_(std::make_unique<Impl>(font_directory)) {}
MenuRenderer::~MenuRenderer() = default;

MenuLayout MenuRenderer::layout(const MenuView &view) const { return impl_->place(view).layout; }

bool MenuRenderer::render(const MenuView &view, int scale, std::vector<std::uint32_t> &pixels, bool backdrop) {
    return render(view, width(scale), height(scale), pixels, backdrop);
}

namespace {

// The corner's pieces (render_notice, render_badge_notice, render_corner), drawn at the top right corner from `y`.
// Each returns its height.
constexpr float kCornerW = 480.0f; // the canvas' logical width (MenuRenderer::Impl::kW)
float corner_card(Painter &d, const std::string &title, const std::string &detail, float y) {
    const float w = std::min(kCornerW - 40.0f, std::max(d.measure(title, 6.2f, true), d.measure(detail, 5.0f)) + 40.0f);
    const float x = kCornerW - w - 10.0f, h = 30.0f;
    d.rrect(x, y + 1.5f, w, h, 7.0f, kBlack, 0.35f); // a soft shadow
    d.rrect(x, y, w, h, 7.0f, kPanel, 0.94f);
    d.rrect(x, y, w, h, 7.0f, kAccent, 0.7f, 0.6f);
    d.rrect(x + 9.0f, y + 11.0f, 7.0f, 7.0f, 3.5f, kGreen, 1.0f);
    d.text(x + 22.0f, y + 13.0f, d.fit(title, 6.2f, w - 30.0f), 6.2f, kText, 1.0f, true);
    d.text(x + 22.0f, y + 22.5f, d.fit(detail, 5.0f, w - 30.0f), 5.0f, kSoft, 1.0f);
    return h;
}

float corner_badge_card(Painter &d, const std::string &eyebrow, const std::string &title, const std::string &detail,
                        const std::uint32_t *icon, int icon_size, float y) {
    const bool picture = icon != nullptr && icon_size > 0;
    const float pic = 28.0f, h = 40.0f;
    const float text_left = picture ? 8.0f + pic + 8.0f : 22.0f;
    const float text_w = std::max({d.measure(eyebrow, 4.6f), d.measure(title, 6.2f, true), d.measure(detail, 5.0f)});
    const float w = std::min(kCornerW - 40.0f, text_left + text_w + 12.0f);
    const float x = kCornerW - w - 10.0f;
    const float fit_w = w - text_left - 8.0f;
    d.rrect(x, y + 1.5f, w, h, 7.0f, kBlack, 0.35f); // a soft shadow
    d.rrect(x, y, w, h, 7.0f, kPanel, 0.94f);
    d.rrect(x, y, w, h, 7.0f, kAccent, 0.7f, 0.6f);
    if (picture) {
        d.image(x + 8.0f, y + (h - pic) * 0.5f, pic, icon, icon_size);
    } else {
        d.rrect(x + 9.0f, y + 16.5f, 7.0f, 7.0f, 3.5f, kGreen, 1.0f);
    }
    d.text(x + text_left, y + 11.5f, d.fit(eyebrow, 4.6f, fit_w), 4.6f, kWarm, 0.95f);
    d.text(x + text_left, y + 22.5f, d.fit(title, 6.2f, fit_w), 6.2f, kText, 1.0f, true);
    d.text(x + text_left, y + 32.5f, d.fit(detail, 5.0f, fit_w), 5.0f, kSoft, 1.0f);
    return h;
}

// A pill: the picture, the bold text, the name in a softer colour.
float corner_indicator(Painter &d, const MenuRenderer::CornerIndicator &ind, float y) {
    const bool picture = ind.icon != nullptr && ind.icon_size > 0;
    const float h = 20.0f, pic = 14.0f;
    const float left = picture ? 5.0f + pic + 6.0f : 10.0f;
    const float text_w = d.measure(ind.text, 6.0f, true);
    const float name_w = std::min(d.measure(ind.name, 4.8f), 150.0f);
    const float w = left + text_w + (ind.name.empty() ? 0.0f : 6.0f + name_w) + 9.0f;
    const float x = kCornerW - w - 10.0f;
    d.rrect(x, y + 1.2f, w, h, 6.0f, kBlack, 0.3f);
    d.rrect(x, y, w, h, 6.0f, kPanel, 0.94f);
    d.rrect(x, y, w, h, 6.0f, kAccent, 0.55f, 0.6f);
    if (picture) d.image(x + 5.0f, y + (h - pic) * 0.5f, pic, ind.icon, ind.icon_size);
    d.text(x + left, y + 13.2f, ind.text, 6.0f, kText, 1.0f, true);
    if (!ind.name.empty()) d.text(x + left + text_w + 6.0f, y + 12.8f, d.fit(ind.name, 4.8f, name_w), 4.8f, kSoft, 1.0f);
    return h;
}

} // namespace

bool MenuRenderer::render_notice(const std::string &title, const std::string &detail, int width, int height,
                                 std::vector<std::uint32_t> &pixels) {
    Impl &d = *impl_;
    d.begin(pixels, width, height, static_cast<float>(height) / Impl::kH);
    corner_card(d, title, detail, 10.0f);
    d.end();
    return d.font_ok();
}

bool MenuRenderer::render_badge_notice(const std::string &eyebrow, const std::string &title, const std::string &detail,
                                       const std::uint32_t *icon, int icon_size, int width, int height,
                                       std::vector<std::uint32_t> &pixels) {
    Impl &d = *impl_;
    d.begin(pixels, width, height, static_cast<float>(height) / Impl::kH);
    corner_badge_card(d, eyebrow, title, detail, icon, icon_size, 10.0f);
    d.end();
    return d.font_ok();
}

bool MenuRenderer::render_corner(const CornerCard *card, const CornerIndicator *indicator, int width, int height,
                                 std::vector<std::uint32_t> &pixels) {
    Impl &d = *impl_;
    d.begin(pixels, width, height, static_cast<float>(height) / Impl::kH);
    float y = 10.0f;
    if (card) {
        y += (card->badge ? corner_badge_card(d, card->eyebrow, card->title, card->detail, card->icon, card->icon_size, y)
                          : corner_card(d, card->title, card->detail, y)) +
             5.0f;
    }
    if (indicator) corner_indicator(d, *indicator, y);
    d.end();
    return d.font_ok();
}

namespace {

// The song panel's look, in the style of the game's hunting horn books: a dark see-through page in an orange notched
// frame, spaced out white text, and each song's notes as coloured eighth notes joined by arrows. Kept compact: it fits
// between the horn's note staff and the minimap, under the health bar.
constexpr Color kSongFrame{0.80f, 0.50f, 0.22f}, kSongPlaying{0.96f, 0.93f, 0.36f};
constexpr float kSongPad = 4.0f, kSongGap = 3.5f, kSongRow = 7.2f, kSongName = 4.4f, kSongTrack = 0.25f;
constexpr float kSongNote = 6.6f, kSongArrow = 4.2f;
constexpr const char *kEighth = "\xE2\x99\xAA", *kArrowRight = "\xE2\x86\x92"; // U+266A, U+2192

struct SongMetrics {
    float note_w, arrow_w, name_w, w, h;
    [[nodiscard]] float notes_width(std::size_t n) const {
        return n == 0 ? 0.0f : static_cast<float>(n) * note_w + static_cast<float>(n - 1) * arrow_w;
    }
};

SongMetrics song_metrics(const Painter &d, const SongPanel &panel) {
    SongMetrics m{d.measure(kEighth, kSongNote), d.measure(kArrowRight, kSongArrow) + 1.0f, 0.0f, 0.0f, 0.0f};
    float line_w = 0.0f;
    for (const auto &s : panel.songs) {
        m.name_w = std::max(m.name_w, d.measure(s.name, kSongName, false, kSongTrack));
        line_w = std::max(line_w, m.notes_width(s.notes.size()));
    }
    m.w = kSongPad + m.name_w + kSongGap + line_w + kSongPad;
    m.h = 3.0f + static_cast<float>(panel.songs.size()) * kSongRow + 2.0f;
    return m;
}

// The wishlist: a card at the left edge, under the health bar: the games' menus open at the right. What does not fit is
// counted.
void draw_wishlist(Painter &d, const SongPanel::Wishlist &list) {
    constexpr float kW = 142.0f, kPad = 7.0f, kRow = 9.0f, kHead = 16.0f, kSize = 5.4f, kTop = 44.0f;
    constexpr std::size_t kMostRows = 14;
    constexpr Color kDone{0.45f, 0.95f, 0.40f};
    const std::size_t shown = std::min(list.rows.size(), kMostRows);
    std::vector<std::string> notes;
    if (list.rows.size() > shown) notes.push_back("+ " + std::to_string(list.rows.size() - shown) + " more");
    if (!list.note.empty())
        for (auto &line : d.wrap(list.note, 4.8f, kW - 2.0f * kPad)) notes.push_back(std::move(line));
    const float h = kHead + static_cast<float>(shown) * kRow + static_cast<float>(notes.size()) * 7.0f + 5.0f;
    constexpr float x = 6.0f;
    d.rrect(x, kTop, kW, h, 5.0f, kPanelTop, 0.86f, 0.0f, &kPanelBottom);
    const auto done = static_cast<std::size_t>(std::ranges::count_if(list.rows, &SongPanel::Wish::done));
    float title_w = kW - 2.0f * kPad;
    if (!list.rows.empty()) {
        const std::string total = std::to_string(done) + " / " + std::to_string(list.rows.size());
        const float total_w = d.measure(total, kSize);
        d.text(x + kW - kPad - total_w, kTop + 10.5f, total, kSize, kDim);
        title_w -= total_w + 6.0f;
    }
    const std::string title = list.hunter.empty() ? "Wishlist" : "Wishlist: " + list.hunter;
    d.text(x + kPad, kTop + 10.5f, d.fit(title, 6.4f, title_w), 6.4f, kAccent, 1.0f, true);
    float y = kTop + kHead + 5.5f;
    for (std::size_t i = 0; i < shown; ++i, y += kRow) {
        const auto &row = list.rows[i];
        const float count_w = row.count.empty() ? 0.0f : d.measure(row.count, kSize);
        d.rrect(x + kPad, y - 4.4f, 4.6f, 4.6f, 1.3f, row.done ? kDone : kDim, row.done ? 0.9f : 0.8f, row.done ? 0.0f : 0.7f);
        d.text(x + kPad + 8.0f, y, d.fit(row.name, kSize, kW - 2.0f * kPad - 12.0f - count_w), kSize, row.done ? kDim : kText);
        if (count_w > 0.0f) d.text(x + kW - kPad - count_w, y, row.count, kSize, row.done ? kDone : kText);
    }
    for (const auto &line : notes) {
        d.text(x + kPad, y, line, 4.8f, kDim);
        y += 7.0f;
    }
}

} // namespace

std::pair<float, float> MenuRenderer::song_panel_size(const SongPanel &panel) const {
    const SongMetrics m = song_metrics(*impl_, panel);
    return {m.w, m.h};
}

bool MenuRenderer::render_song_panel(const SongPanel &panel, float at_x, float at_y, float align_x, float align_y,
                                     int width, int height, std::vector<std::uint32_t> &pixels, bool placing) {
    Impl &d = *impl_;
    d.begin(pixels, width, height, static_cast<float>(height) / Impl::kH);
    // As wide as the picture, in logical units: 480 at the PSP's shape, more over a widescreen picture.
    const float canvas_w = static_cast<float>(width) * Impl::kH / static_cast<float>(std::max(height, 1));
    if (!panel.songs.empty()) {
        const std::string eighth = kEighth, arrow = kArrowRight;
        const SongMetrics m = song_metrics(d, panel);
        const float note_w = m.note_w, name_w = m.name_w, w = m.w, h = m.h;
        // Text and notes over a dark shadow, so that they read on the bright parts of the game too.
        const auto label = [&d](float x, float baseline, const std::string &s, float size, Color c, float alpha, float track) {
            d.text(x + 0.45f, baseline + 0.45f, s, size, kBlack, 0.8f * alpha, false, track);
            return d.text(x, baseline, s, size, c, alpha, false, track);
        };
        // Placed by its anchor, and kept on the canvas (its frame's studs stick out by a unit).
        const float x = std::clamp(at_x - w * align_x, 1.0f, canvas_w - w - 1.0f);
        const float top = std::clamp(at_y - h * align_y, 1.0f, Impl::kH - h - 1.0f);
        const float notes_x = x + kSongPad + name_w + kSongGap;
        if (placing) { // being moved: a bright outline, and how to move it under (or over) the card
            d.rect(x - 2.5f, top - 2.5f, w + 5.0f, h + 5.0f, kSongPlaying, 0.18f);
            const std::string hint = "Drag it, or use the arrows / D-pad.  Enter / A keeps it, Esc / B cancels.";
            const float hw = d.measure(hint, 4.4f);
            const float hx = std::clamp(x + (w - hw) * 0.5f, 3.0f, canvas_w - hw - 3.0f);
            const float hy = top + h + 12.0f < Impl::kH ? top + h + 10.0f : top - 6.0f;
            d.rrect(hx - 4.0f, hy - 6.5f, hw + 8.0f, 9.0f, 3.0f, kBlack, 0.7f);
            d.text(hx, hy, hint, 4.4f, kText, 1.0f);
        }
        const bool playing = std::any_of(panel.songs.begin(), panel.songs.end(), [](const auto &s) { return s.played > 0; });

        // The page and its frame: a line with notches all along, and a stud at each corner.
        d.rect(x, top, w, h, kBlack, 0.42f);
        for (const float fy : {top, top + h - 1.0f}) d.rect(x, fy, w, 1.0f, kSongFrame, 0.95f);
        for (const float fx : {x, x + w - 1.0f}) d.rect(fx, top, 1.0f, h, kSongFrame, 0.95f);
        for (float nx = x + 4.0f; nx < x + w - 4.0f; nx += 3.0f) {
            d.rect(nx, top + 0.25f, 1.0f, 0.5f, kBlack, 0.7f);
            d.rect(nx, top + h - 0.75f, 1.0f, 0.5f, kBlack, 0.7f);
        }
        for (const float cx : {x - 1.0f, x + w - 2.0f}) {
            for (const float cy : {top - 1.0f, top + h - 2.0f}) {
                d.rect(cx, cy, 3.0f, 3.0f, kSongFrame, 1.0f);
                d.rect(cx + 0.9f, cy + 0.9f, 1.2f, 1.2f, kBlack, 0.8f);
            }
        }
        float y = top + 3.0f + 5.4f;
        for (const auto &s : panel.songs) {
            const bool lit = s.ready || s.played > 0;
            if (s.ready) d.rect(x + 2.0f, y - 5.4f, w - 4.0f, kSongRow - 0.2f, kSongPlaying, 0.22f);
            // Green while its effect is on (also while it is played again: the notes show how far), yellow while being played,
            // white otherwise; the others fade while a song is played, except those that are on.
            const float fade = playing && !lit && !s.active ? 0.6f : 1.0f;
            constexpr Color kActive{0.45f, 0.95f, 0.40f};
            label(x + kSongPad, y, d.fit(s.name, kSongName, name_w), kSongName, s.active ? kActive : lit ? kSongPlaying : kText, fade, kSongTrack);
            float nx = notes_x;
            for (std::size_t i = 0; i < s.notes.size(); ++i) {
                const bool done = s.ready || static_cast<int>(i) < s.played;
                // While a song is played: its notes played so far in full, a mark under the next one, the rest faint.
                const float alpha = !lit ? fade : done ? 1.0f : 0.65f;
                if (i > 0) nx += label(nx + 0.3f, y - 0.6f, arrow, kSongArrow, kText, alpha, 0.0f) + 1.0f;
                const Color c{s.notes[i].r, s.notes[i].g, s.notes[i].b};
                label(nx, y + 0.8f, eighth, kSongNote, c, alpha, 0.0f);
                if (!s.ready && s.played > 0 && static_cast<int>(i) == s.played) d.rect(nx, y + 1.6f, note_w, 0.6f, kText, 0.9f);
                nx += note_w;
            }
            y += kSongRow;
        }
    }
    if (panel.wishlist) draw_wishlist(d, *panel.wishlist);
    const auto &sprites = panel.hint_sprites;
    for (std::size_t i = 0; i < sprites.size(); ++i) {
        const auto &sprite = sprites[i];
        if (sprite.group.draw && sprite.group.count > 0 &&
            static_cast<std::size_t>(sprite.group.count) <= sprites.size() - i) {
            const int drawn = sprite.group.draw(d, sprites, i, width, height, (canvas_w - 480.f) * .5f);
            if (drawn > 0 && drawn <= sprite.group.count) {
                i += static_cast<std::size_t>(drawn - 1);
                continue;
            }
        }
        if (sprite.source_size <= 0 || sprite.source_size > 1024 || !sprite.pixels ||
            sprite.pixels->size() != static_cast<std::size_t>(sprite.source_size) * sprite.source_size) continue;
        d.image(sprite.x + (canvas_w - 480.0f) * 0.5f, sprite.y, sprite.size,
                sprite.pixels->data(), sprite.source_size, sprite.alpha);
    }
    if (!panel.hint.empty()) {
        const float size = 6.0f;
        const float w = std::min(canvas_w - 24.0f, d.measure(panel.hint, size, true) + 18.0f);
        const float x = (canvas_w - w) * 0.5f, y = 204.0f;
        d.rrect(x, y, w, 18.0f, 5.0f, kPanel, 0.86f);
        d.text(x + 9.0f, y + 12.0f, d.fit(panel.hint, size, w - 18.0f), size, kText, 1.0f, true);
    }
    d.end();
    return d.font_ok();
}

bool MenuRenderer::render(const MenuView &view, int width, int height, std::vector<std::uint32_t> &pixels, bool backdrop) {
    Impl &d = *impl_;
    constexpr std::uint32_t kBackdrop = 115u << 24; // 45% black, rounded to 8-bit alpha.
    d.begin(pixels, width, height, static_cast<float>(height) / Impl::kH, backdrop ? kBackdrop : 0u);
    d.draw(view);
    d.end();
    return d.font_ok();
}

} // namespace mhf::overlay
