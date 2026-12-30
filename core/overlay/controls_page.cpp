#include "overlay/controls_page.hpp"

#include "overlay/menu.hpp"
#include "overlay/painter.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace mhf::overlay {
namespace {

// A slider's number: 25 with two decimals is "0.25".
std::string number_text(int value, int decimals) {
    std::string digits = std::to_string(value < 0 ? -static_cast<long long>(value) : value);
    const auto after = static_cast<std::size_t>(std::max(decimals, 0));
    if (after > 0) {
        if (digits.size() <= after) digits.insert(0, after + 1 - digits.size(), '0');
        digits.insert(digits.size() - after, ".");
    }
    return (value < 0 ? "-" : "") + digits;
}

constexpr float kUnit = 0.375f; // logical units in a pixel of the launcher's page, 1280 across
constexpr Color kSand{1.0f, 0.925f, 0.824f};  // --line and the tints: rgba(255, 236, 210, a)
constexpr Color kInk2{0.851f, 0.812f, 0.761f}; // --ink-2
constexpr Color kWarn{0.949f, 0.757f, 0.306f};
constexpr float kLine = 0.09f, kLine2 = 0.2f;

using Row = ControlsPage::Row;
using Spot = MenuLayout::Spot;

// Everything in it is in the launcher's pixels, from the panel's top left corner.
struct Page {
    Painter &d;
    const MenuView &v;
    const ControlsPage &page;
    MenuLayout &out;
    float left, top; // logical
    bool draw;
    bool fixed = true; // not in the part that scrolls
    int row_spots = 0;

    // ---- drawing
    void box(float x, float y, float w, float h, float radius, Color c, float alpha) {
        if (draw) d.rrect(left + x * kUnit, top + y * kUnit, w * kUnit, h * kUnit, radius * kUnit, c, alpha);
    }
    void border(float x, float y, float w, float h, float radius, Color c, float alpha, float width = 1.0f, bool dashed = false) {
        if (draw) d.rrect(left + x * kUnit, top + y * kUnit, w * kUnit, h * kUnit, radius * kUnit, c, alpha, width * kUnit, nullptr, dashed ? 3.0f * kUnit : 0.0f);
    }
    void line(float x, float y, float w) {
        if (draw) d.rrect(left + x * kUnit, top + y * kUnit, w * kUnit, std::max(kUnit, 0.3f), 0.0f, kSand, kLine);
    }
    [[nodiscard]] float wide(const std::string &s, float size, Face face, float tracking = 0.0f) const { return d.measure(s, size * kUnit, face, tracking * kUnit) / kUnit; }
    // `y` is the top of its line, `size` x 1.366 tall as Manrope's lines are.
    void text(float x, float y, const std::string &s, float size, Face face, Color c, float alpha = 1.0f, float tracking = 0.0f) {
        if (draw) d.text(left + x * kUnit, top + (y + size * 1.066f) * kUnit, s, size * kUnit, c, alpha, face, tracking * kUnit);
    }
    static float line_height(float size) { return size * 1.366f; }
    void middle(float x, float y, float w, float h, const std::string &s, float size, Face face, Color c, float alpha = 1.0f) {
        text(x + (w - wide(s, size, face)) * 0.5f, y + (h - line_height(size)) * 0.5f, s, size, face, c, alpha);
    }
    [[nodiscard]] std::string fit(std::string s, float size, Face face, float max) const {
        if (wide(s, size, face) <= max) return s;
        const std::string dots = "\xE2\x80\xA6";
        while (!s.empty() && wide(s + dots, size, face) > max) {
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
            if (!s.empty()) s.pop_back();
        }
        return s + dots;
    }
    [[nodiscard]] std::vector<std::string> wrap(const std::string &s, float size, Face face, float max) const {
        std::vector<std::string> lines;
        std::string line;
        for (std::size_t i = 0; i < s.size();) {
            const std::size_t end = std::min(s.find(' ', i), s.size());
            const std::string word = s.substr(i, end - i);
            const std::string longer = line.empty() ? word : line + " " + word;
            if (line.empty() || wide(longer, size, face) <= max) {
                line = longer;
            } else {
                lines.push_back(std::exchange(line, word));
            }
            i = end + 1;
        }
        if (!line.empty()) lines.push_back(line);
        return lines;
    }

    // ---- what can be pressed
    [[nodiscard]] bool at(int id, int value) const { return !v.tabs_focused && v.page_id == id && v.page_value == value && id != 0; }
    [[nodiscard]] bool hover(int id, int value = 0) const { return v.pointer && at(id, value); }
    void spot(float x, float y, float w, float h, float radius, int id, int value, bool change, std::string tip = {}, float inset = 0.0f) {
        Spot s;
        s.rect = {left + x * kUnit, top + y * kUnit, w * kUnit, h * kUnit};
        s.id = id;
        s.value = value;
        s.change = change;
        s.fixed = fixed;
        s.tip = std::move(tip);
        out.spots.push_back(std::move(s));
        if (!v.pointer && at(id, value)) { // the focus: the launcher's :focus-visible
            const float o = 3.0f - inset;
            border(x - o - 2.0f, y - o - 2.0f, w + 2.0f * o + 4.0f, h + 2.0f * o + 4.0f, radius + o + 2.0f, kAccent, 1.0f, 2.0f);
        }
    }
    // The launcher's chevron, 20 x 20: down while what it opens is closed, then up and amber.
    void chevron(float x, float y, bool open) {
        if (!draw) return;
        const Color c = open ? kAccent : kDim;
        const float side = y + (open ? 12.5f : 7.5f), tip = y + (open ? 7.5f : 12.5f);
        d.stroke(left + (x + 5) * kUnit, top + side * kUnit, left + (x + 10) * kUnit, top + tip * kUnit, 1.7f * kUnit, c, 1.0f);
        d.stroke(left + (x + 10) * kUnit, top + tip * kUnit, left + (x + 15) * kUnit, top + side * kUnit, 1.7f * kUnit, c, 1.0f);
    }
    void button(float x, float y, float w, float h, float radius, const std::string &label, float size, int id, bool on = false, Color ink = kText) {
        box(x, y, w, h, radius, on ? kAccent : kSand, on ? 0.12f : hover(id) ? 0.09f : 0.04f);
        border(x, y, w, h, radius, on ? kAccent : kSand, on ? 1.0f : hover(id) ? kLine2 : kLine);
        middle(x, y, w, h, label, size, Face::semibold, on ? kAccent : ink);
        if (!on) spot(x, y, w, h, radius, id, 0, false);
    }
    void toggle(float x, float y, bool on, int id, bool enabled = true) {
        const float a = enabled ? 1.0f : 0.4f;
        box(x, y, 56, 32, 16, on ? kAccent : kSand, on ? a : 0.12f * a);
        box(x + (on ? 28.0f : 4.0f), y + 4, 24, 24, 12, kText, a);
        if (enabled) spot(x, y, 56, 32, 16, id, on ? 0 : 1, true);
    }
    // A size at which every option fits its share of `w`.
    [[nodiscard]] float option_size(const std::vector<std::string> &options, float w) const {
        const float each = (w - 10.0f) / static_cast<float>(std::max<std::size_t>(options.size(), 1)) - 10.0f;
        float size = 14.0f;
        for (const std::string &o : options) {
            while (size > 10.0f && wide(o, size, Face::bold) > each) size -= 0.5f;
        }
        return size;
    }
    void segments(float x, float y, float w, const std::vector<std::string> &options, int value, int id, bool enabled = true) {
        const float size = option_size(options, w), a = enabled ? 1.0f : 0.4f;
        box(x, y, w, 50, 14, kBlack, 0.35f);
        border(x, y, w, 50, 14, kSand, kLine);
        const float each = (w - 10.0f) / static_cast<float>(std::max<std::size_t>(options.size(), 1));
        for (std::size_t i = 0; i < options.size(); ++i) {
            const float at_x = x + 5.0f + each * static_cast<float>(i);
            const bool on = static_cast<int>(i) == value;
            if (on) box(at_x, y + 5, each, 40, 10, kAccent, a);
            middle(at_x, y + 5, each, 40, options[i], size, Face::bold, on ? kInk : hover(id, static_cast<int>(i)) ? kInk2 : kDim, a);
            if (enabled) spot(at_x, y + 5, each, 40, 10, id, static_cast<int>(i), true);
        }
    }

    // ---- the actions
    struct Chip {
        float w = 0, text_w = 0, mode_w = 0, x_w = 0;
    };
    [[nodiscard]] Chip measure(const ControlsPage::Bind &b) const {
        Chip c;
        if (b.id == 0) {
            c.w = wide(b.text, 13, Face::semibold) + 20.0f;
            return c;
        }
        c.mode_w = b.mode.empty() ? 0.0f : wide(b.mode, 11, Face::bold) + 6.0f;
        c.text_w = wide(b.text, 13, Face::bold) + c.mode_w + 18.0f;
        c.x_w = wide("\xC3\x97", 13, Face::bold) + 17.0f;
        c.w = c.text_w + c.x_w + 2.0f;
        return c;
    }
    // A cell's bindings in lines, as they fit; its height.
    float cell(const ControlsPage::Cell &cell, float x, float y, float w, bool show) {
        if (cell.toggle != 0) {
            if (show) toggle(x, y, cell.on, cell.toggle);
            return 32.0f;
        }
        float at_x = 0.0f, at_y = 0.0f;
        const auto place = [&](float cw) {
            if (at_x > 0.0f && at_x + cw > w) {
                at_x = 0.0f;
                at_y += 36.0f;
            }
            const std::pair<float, float> where{x + at_x, y + at_y};
            at_x += cw + 6.0f;
            return where;
        };
        for (const ControlsPage::Bind &b : cell.binds) {
            const Chip c = measure(b);
            const auto [cx, cy] = place(c.w);
            if (!show) continue;
            const float ty = cy + (30.0f - line_height(13)) * 0.5f;
            if (b.id == 0) {
                border(cx, cy, c.w, 30, 8, kSand, kLine2, 1.0f, true);
                text(cx + 10, ty, b.text, 13, Face::semibold, kDim);
                continue;
            }
            const Color color = b.both ? kWarn : b.inherited ? kInk2 : kText;
            box(cx, cy, c.w, 30, 8, kBlack, 0.35f);
            if (hover(b.id)) box(cx + 1, cy + 1, c.text_w, 28, 7, kAccent, 0.15f);
            if (hover(b.remove)) box(cx + 1 + c.text_w, cy + 1, c.x_w, 28, 7, kAccent, 0.15f);
            border(cx, cy, c.w, 30, 8, b.both ? kWarn : kSand, b.both ? 0.55f : kLine2, 1.0f, b.inherited);
            text(cx + 10, ty, b.text, 13, Face::bold, color);
            if (!b.mode.empty()) text(cx + 10 + c.text_w - 18.0f - c.mode_w + 6.0f, cy + (30.0f - line_height(11)) * 0.5f, b.mode, 11, Face::bold, kAccent);
            if (draw) d.rrect(left + (cx + 1 + c.text_w) * kUnit, top + (cy + 1) * kUnit, std::max(kUnit, 0.3f), 28 * kUnit, 0, kSand, kLine);
            text(cx + 1 + c.text_w + 9.0f, ty, "\xC3\x97", 13, Face::bold, kDim);
            spot(cx + 1, cy + 1, c.text_w, 28, 7, b.id, 0, false, b.tip, 5.0f);
            spot(cx + 1 + c.text_w, cy + 1, c.x_w, 28, 7, b.remove, 0, false, b.tip, 5.0f);
        }
        if (cell.add != 0) {
            const bool asking = !cell.asking.empty();
            const float cw = asking ? wide(cell.asking, 13, Face::semibold) + 22.0f : 30.0f;
            const auto [cx, cy] = place(cw);
            if (show) {
                const bool lit = asking || hover(cell.add);
                if (asking) box(cx, cy, cw, 30, 8, kAccent, 0.12f);
                border(cx, cy, cw, 30, 8, lit ? kAccent : kSand, lit ? 1.0f : kLine2, 1.0f, !asking);
                middle(cx, cy, cw, 30, asking ? cell.asking : "+", 13, Face::semibold, lit ? kAccent : kDim);
                spot(cx, cy, cw, 30, 8, cell.add, 0, false);
            }
        }
        return cell.binds.empty() && cell.add == 0 ? 0.0f : at_y + 30.0f;
    }

    float action(const Row &row, float x, float y, float w, bool first, bool show) {
        const auto columns = static_cast<float>(row.cells.size());
        const float share = page.columns.size() > 2 ? 1.3f : 1.6f, room = w - 36.0f - 14.0f * columns;
        const float name_w = std::max(150.0f, room / (1.0f + share * columns)), cell_w = (room - name_w) / std::max(columns, 1.0f);
        const std::vector<std::string> name = wrap(row.label, 14, Face::bold, name_w);
        float name_h = line_height(14) * static_cast<float>(name.size());
        if (!row.detail.empty() || !row.link.empty()) name_h += line_height(12);
        float inner = name_h;
        for (const auto &c : row.cells) inner = std::max(inner, cell(c, 0, 0, cell_w, false));
        const float h = inner + 16.0f + (first ? 0.0f : 1.0f);
        if (!show) return h;
        const std::size_t before = out.spots.size();
        if (v.pointer) { // the row under the pointer
            const bool was = std::exchange(draw, false);
            for (std::size_t i = 0; i < row.cells.size(); ++i) cell(row.cells[i], x, y, cell_w, true);
            draw = was;
            const bool here = std::any_of(out.spots.begin() + static_cast<std::ptrdiff_t>(before), out.spots.end(), [&](const Spot &s) { return at(s.id, s.value); });
            out.spots.resize(before);
            if (here) box(x, y, w, h, 0, kSand, 0.025f);
        }
        if (!first) line(x, y, w);
        const float mid = y + h - 8.0f - inner * 0.5f;
        float ty = mid - name_h * 0.5f;
        for (const std::string &l : name) {
            text(x + 18, ty, l, 14, Face::bold, kText);
            ty += line_height(14);
        }
        const std::string detail = fit(row.detail, 12, Face::regular, name_w);
        text(x + 18, ty, detail, 12, Face::regular, kDim);
        if (!row.link.empty()) link(x + 18 + (detail.empty() ? 0.0f : wide(detail, 12, Face::regular) + 8.0f), ty, row.link, 12, row.link_id);
        for (std::size_t i = 0; i < row.cells.size(); ++i) {
            const float cx = x + 18 + name_w + 14 + (cell_w + 14) * static_cast<float>(i);
            cell(row.cells[i], cx, mid - cell(row.cells[i], 0, 0, cell_w, false) * 0.5f, cell_w, true);
        }
        return h;
    }

    float link(float x, float y, const std::string &label, float size, int id) {
        const float w = wide(label, size, Face::bold);
        text(x, y, label, size, Face::bold, kAccent);
        if (draw) d.rrect(left + x * kUnit, top + (y + size * 1.066f + 3.0f) * kUnit, w * kUnit, std::max(kUnit, 0.3f), 0, kAccent, 1.0f);
        spot(x, y, w, line_height(size), 3, id, 0, false);
        return w;
    }

    // ---- the simple buttons and the camera: a label on the left, its control on the right
    float setting(const Row &row, float x, float y, float w, bool last, bool show) {
        const float side = page.actions ? 18.0f : 26.0f, pad = page.actions ? 12.0f : 18.0f;
        const float name_size = page.actions ? 14.0f : 16.0f, detail_size = page.actions ? 12.0f : 13.0f;
        const float room = w - 2.0f * side;
        const float a = row.enabled ? 1.0f : 0.5f;
        float control_w = 0.0f, control_h = 0.0f, number_w = 56.0f;
        std::vector<float> cap_w;
        switch (row.control) {
        case Row::Control::Segments:
            control_w = std::max(200.0f, std::min(480.0f, room - 220.0f));
            control_h = 50.0f;
            break;
        case Row::Control::Caps:
            for (const auto &c : row.caps) {
                cap_w.push_back(std::max(92.0f, std::max(wide(caps(c.name), 11, Face::bold, 0.44f), wide(c.key, 14, c.unset ? Face::semibold : Face::bold)) + 26.0f));
                control_w += cap_w.back() + (cap_w.size() > 1 ? 8.0f : 0.0f);
            }
            control_h = 53.0f;
            break;
        case Row::Control::Button:
            control_w = (row.options.empty() ? 0.0f : wide(row.options.front(), 14, Face::semibold)) + 46.0f;
            control_h = 48.0f;
            break;
        case Row::Control::Switch: control_w = 56.0f, control_h = 32.0f; break;
        case Row::Control::Slider:
            number_w = std::max({56.0f, wide(number_text(row.max, row.decimals) + row.unit, 14, Face::bold) + 14.0f,
                                 wide(number_text(row.min, row.decimals) + row.unit, 14, Face::bold) + 14.0f});
            control_w = std::max(160.0f, std::min(420.0f, room - 220.0f)), control_h = 24.0f;
            break;
        case Row::Control::None: break;
        }
        const float name_w = room - (control_w > 0.0f ? control_w + 20.0f : 0.0f);
        const bool below = name_w < 120.0f; // caps too wide for one line go under their label
        const std::vector<std::string> detail = wrap(row.detail, detail_size, Face::regular, below ? room : name_w);
        const float name_h = row.label.empty() ? 0.0f : line_height(name_size) + (detail.empty() ? 0.0f : 4.0f);
        const float label_h = name_h + line_height(detail_size) * static_cast<float>(detail.size());
        const float inner = below ? label_h + 10.0f + control_h : std::max(label_h, control_h);
        const float h = inner + pad * 2.0f + (last ? 0.0f : 1.0f);
        if (!show) return h;
        float ty = below ? y + pad : y + pad + (inner - label_h) * 0.5f;
        text(x + side, ty, row.label, name_size, Face::bold, kText, a);
        ty += name_h;
        for (const std::string &l : detail) {
            text(x + side, ty, l, detail_size, Face::regular, kDim, a);
            ty += line_height(detail_size);
        }
        const float cx = below ? x + side : x + side + room - control_w, cy = below ? y + pad + label_h + 10.0f : y + pad + (inner - control_h) * 0.5f;
        switch (row.control) {
        case Row::Control::Segments: segments(cx, cy, control_w, row.options, row.value, row.id, row.enabled); break;
        case Row::Control::Caps: {
            float at_x = cx;
            for (std::size_t i = 0; i < row.caps.size(); ++i) {
                const auto &c = row.caps[i];
                const bool lit = hover(c.id);
                box(at_x, cy, cap_w[i], 53, 12, c.asking ? kAccent : kSand, c.asking ? 0.12f : lit ? 0.08f : 0.04f);
                border(at_x, cy, cap_w[i], 53, 12, c.asking ? kAccent : kSand, c.asking ? 1.0f : lit ? kLine2 : kLine);
                text(at_x + 13, cy + 8, caps(c.name), 11, Face::bold, kDim, 1.0f, 0.44f);
                text(at_x + 13, cy + 25, c.key, 14, c.unset ? Face::semibold : Face::bold, c.asking ? kAccent : c.unset ? kDim : kText);
                spot(at_x, cy, cap_w[i], 53, 12, c.id, 0, false);
                at_x += cap_w[i] + 8.0f;
            }
            break;
        }
        case Row::Control::Button:
            if (row.options.empty()) break;
            if (row.enabled) {
                button(cx, cy, control_w, 48, 14, row.options.front(), 14, row.id, false, row.danger ? kDanger : kText);
            } else {
                border(cx, cy, control_w, 48, 14, kSand, kLine);
                middle(cx, cy, control_w, 48, row.options.front(), 14, Face::semibold, kDim, a);
            }
            break;
        case Row::Control::Switch: toggle(cx, cy, row.value != 0, row.id, row.enabled); break;
        case Row::Control::Slider: {
            const float bar = control_w - number_w, t = std::clamp(static_cast<float>(row.value - row.min) / static_cast<float>(std::max(row.max - row.min, 1)), 0.0f, 1.0f);
            box(cx, cy + 9, bar, 6, 3, kSand, 0.12f * a);
            const float thumb = cx + (bar - 22.0f) * t;
            box(cx, cy + 9, thumb - cx + 11.0f, 6, 3, kAccent, a);
            box(thumb, cy + 1, 22, 22, 11, kAccent, a);
            box(thumb + 4, cy + 5, 14, 14, 7, kText, a);
            const std::string number = number_text(row.value, row.decimals) + row.unit;
            text(cx + control_w - wide(number, 14, Face::bold), cy + (24.0f - line_height(14)) * 0.5f, number, 14, Face::bold, kText, a);
            if (row.enabled) {
                spot(cx, cy, bar, 24, 12, row.id, 0, true);
                Spot &s = out.spots.back();
                s.slider = true;
                s.at = row.value;
                s.min = row.min;
                s.max = row.max;
                s.step = row.step;
            }
            break;
        }
        case Row::Control::None: break;
        }
        if (!last) line(x + side, y + h - 1.0f, room);
        return h;
    }
    // A title that folds the rows after it: the launcher's .fold.sub.
    float fold(const Row &row, float x, float y, float w, bool open, bool line_over, bool show) {
        const float h = 30.0f + line_height(15);
        if (!show) return h;
        if (line_over) line(x + 26, y, w - 52);
        const bool lit = hover(row.id);
        if (lit) box(x + 8, y + 4, w - 16, h - 7, 12, kSand, 0.04f);
        const Color c = lit || open ? kText : kInk2;
        if (draw) d.text(left + (x + 26) * kUnit, top + (y + 15 + 15.5f * 1.0f) * kUnit, row.label, 15.5f * kUnit, c, 1.0f, Face::title);
        if (!open) text(x + w - 26 - 20 - 14 - wide(row.detail, 13, Face::regular), y + (h - line_height(13)) * 0.5f, row.detail, 13, Face::regular, kDim);
        chevron(x + w - 26 - 20, y + (h - 20) * 0.5f, open);
        spot(x + 8, y + 4, w - 16, h - 7, 12, row.id, 0, false, {}, 5.0f);
        out.spots.back().fold = true;
        return h;
    }
    static std::string caps(std::string s) {
        for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return s;
    }

    // The list and its frame; the height.
    float list(float x, float y, float w, bool show) {
        const float start = y;
        const bool bar = !page.bar.empty();
        if (bar) {
            const float h = 20.0f + line_height(15) + line_height(12);
            if (show) {
                text(x + 18, y + 10, page.bar, 15, Face::bold, kText);
                text(x + 18, y + 10 + line_height(15), page.bar_detail, 12, Face::regular, kDim);
                if (!page.bar_button.empty()) {
                    const float bw = wide(page.bar_button, 13, Face::semibold) + 30.0f;
                    button(x + w - 18 - bw, y + (h - 36.0f) * 0.5f, bw, 36, 10, page.bar_button, 13, page.bar_id);
                }
                line(x, y + h, w);
            }
            y += h + 1.0f;
        }
        if (!page.copies.empty()) {
            float at_x = x + 18, at_y = y + 10;
            for (std::size_t i = 0; i < page.copies.size(); ++i) {
                const float bw = wide(page.copies[i], 13, Face::semibold) + 30.0f;
                if (at_x + bw > x + w - 18 && at_x > x + 18) {
                    at_x = x + 18;
                    at_y += 42.0f;
                }
                if (show) {
                    const bool lit = hover(page.copy_id, static_cast<int>(i));
                    box(at_x, at_y, bw, 36, 10, kSand, lit ? 0.09f : 0.04f);
                    border(at_x, at_y, bw, 36, 10, kSand, lit ? kLine2 : kLine);
                    middle(at_x, at_y, bw, 36, page.copies[i], 13, Face::semibold, kText);
                    spot(at_x, at_y, bw, 36, 10, page.copy_id, static_cast<int>(i), true);
                }
                at_x += bw + 6.0f;
            }
            y = at_y + 46.0f;
            if (show) line(x, y, w);
            y += 1.0f;
        }
        if (!page.actions) y += 8.0f;
        if (!page.columns.empty()) {
            if (show) {
                const auto n = static_cast<float>(page.columns.size() - 1);
                const float share = n > 1 ? 1.3f : 1.6f, room = w - 36.0f - 14.0f * n;
                const float name_w = std::max(150.0f, room / (1.0f + share * n)), cell_w = (room - name_w) / std::max(n, 1.0f);
                for (std::size_t i = 0; i < page.columns.size(); ++i) {
                    const float cx = i == 0 ? x + 18 : x + 18 + name_w + 14 + (cell_w + 14) * static_cast<float>(i - 1);
                    text(cx, y + 8, page.columns[i], 12, Face::bold, kDim);
                }
            }
            y += 16.0f + line_height(12);
        }
        bool heading = false, folded = false; // what is inside a fold is set in, with a line on its left
        float inside = -1.0f;                 // where the open fold's rows start
        const auto close = [&] {
            if (inside >= 0.0f) {
                if (show) box(x + 26, inside, 2, y - inside, 0, kAccent, 0.35f);
                y += 14.0f;
            }
            inside = -1.0f;
            folded = false;
        };
        for (std::size_t i = 0; i < page.rows.size(); ++i) {
            const Row &row = page.rows[i];
            if (row.kind == Row::Kind::Fold) {
                close();
                const bool open = v.unfolded(row.id);
                y += fold(row, x, y, w, open, i > 0, show);
                folded = !open;
                if (open) inside = y;
                continue;
            }
            if (row.kind == Row::Kind::Heading) close();
            if (folded) continue;
            const float h = row.kind == Row::Kind::Heading ? 19.0f + line_height(12) : row.kind == Row::Kind::Empty ? 36.0f + line_height(16) : 0.0f;
            switch (row.kind) {
            case Row::Kind::Heading:
                if (show && i > 0) line(x, y, w);
                if (show) text(x + (page.actions ? 18.0f : 26.0f), y + 14, row.label, 12, Face::bold, kAccent);
                y += h;
                break;
            case Row::Kind::Empty:
                if (show) text(x + 18, y + 18, row.label, 16, Face::regular, kDim);
                y += h;
                break;
            case Row::Kind::Action: y += action(row, x, y, w, heading, show); break;
            case Row::Kind::Setting: {
                const float in = inside >= 0.0f ? 20.0f : 0.0f;
                y += setting(row, x + in, y, w - in, i + 1 == page.rows.size() || page.rows[i + 1].kind != Row::Kind::Setting, show);
                break;
            }
            case Row::Kind::Fold: break;
            }
            heading = row.kind == Row::Kind::Heading;
        }
        close();
        if (!page.actions) y += 14.0f;
        return y - start;
    }

    float weapons(float x, float y, bool show) {
        const float start = y, h = 16.0f + line_height(13);
        for (std::size_t i = 0; i < page.weapons.size(); ++i) {
            const auto &weapon = page.weapons[i];
            if (show) {
                const bool on = static_cast<int>(i) == page.weapon;
                if (on) box(x, y, 184, h, 9, kAccent, 0.15f);
                else if (hover(page.weapon_id, static_cast<int>(i))) box(x, y, 184, h, 9, kSand, 0.05f);
                text(x + 12, y + 8, weapon.name, 13, Face::semibold, on ? kAccent : kInk2);
                if (weapon.changed > 0) {
                    const std::string n = std::to_string(weapon.changed);
                    text(x + 172 - wide(n, 11, Face::regular), y + (h - line_height(11)) * 0.5f, n, 11, Face::regular, kDim);
                }
                spot(x, y, 184, h, 9, page.weapon_id, static_cast<int>(i), true, {}, 5.0f);
            }
            y += h + 2.0f;
        }
        return page.weapons.empty() ? 0.0f : y - 2.0f - start;
    }
};

} // namespace

void place_controls_page(Painter &painter, const MenuView &view, const ControlsPage &page, float x0, float y0, float w0, float h0, MenuLayout &layout, bool draw) {
    Page p{painter, view, page, layout, x0, y0, draw};
    constexpr float kSide = 24.0f;
    const float w = w0 / kUnit - 2.0f * kSide, bottom = h0 / kUnit;
    layout.spots.clear();

    // ---- the title, the search and the layouts, the tabs
    float y = 14.0f;
    if (draw) {
        // Sora's line is 1.26 of its size, its baseline at 0.97.
        painter.text(x0 + kSide * kUnit, y0 + (y + 32.0f * 0.97f) * kUnit, page.title, 32.0f * kUnit, kText, 1.0f, Face::title, -0.64f * kUnit);
        const float title_w = painter.measure(page.title, 32.0f * kUnit, Face::title, -0.64f * kUnit) / kUnit;
        p.text(kSide + title_w + 14.0f, y + 32.0f * 0.97f - 15.0f * 1.066f, p.fit(page.game, 15, Face::regular, w - title_w - 80.0f), 15, Face::regular, kDim);
    }
    y += 52.0f;
    if (!page.devices.empty()) {
        p.segments(kSide, y, 360, page.devices, page.device, page.device_id);
        y += 62.0f;
    }
    if (page.search_id != 0) {
        const bool lit = page.typing;
        p.box(kSide, y, 220, 36, 10, kBlack, 0.35f);
        p.border(kSide, y, 220, 36, 10, lit ? kAccent : kSand, lit ? 1.0f : p.hover(page.search_id) ? kLine2 : kLine, lit ? 2.0f : 1.0f);
        const std::string typed = page.typing ? page.search + "|" : page.search;
        p.text(kSide + 13, y + (36.0f - Page::line_height(13)) * 0.5f, typed.empty() ? "Find an action" : p.fit(typed, 13, Face::semibold, 194), 13, Face::semibold, typed.empty() ? kDim : kText);
        p.spot(kSide, y, 220, 36, 10, page.search_id, 0, false);
        float right = kSide + w;
        for (std::size_t i = page.layouts.size(); i-- > 0;) {
            const auto &choice = page.layouts[i];
            const float bw = p.wide(choice.label, 13, Face::semibold) + 30.0f;
            right -= bw;
            p.button(right, y, bw, 36, 10, choice.label, 13, choice.id, choice.on);
            right -= 10.0f;
        }
        if (!page.top_note.empty()) p.text(right - 4.0f - p.wide(page.top_note, 13, Face::regular), y + (36.0f - Page::line_height(13)) * 0.5f, page.top_note, 13, Face::regular, kDim);
        y += 46.0f;
    }
    if (page.tabs.size() > 1) {
        const float h = 20.0f + Page::line_height(14) + 2.0f;
        p.line(kSide, y + h - 1.0f, w);
        float at_x = kSide;
        for (std::size_t i = 0; i < page.tabs.size(); ++i) {
            const float tw = p.wide(page.tabs[i], 14, Face::bold) + 28.0f;
            const bool on = static_cast<int>(i) == page.tab;
            p.text(at_x + 14, y + 10, page.tabs[i], 14, Face::bold, on ? kText : p.hover(page.tab_id, static_cast<int>(i)) ? kInk2 : kDim);
            if (on) p.box(at_x, y + h - 2.0f, tw, 2, 0, kAccent, 1.0f);
            p.spot(at_x, y, tw, h, 6, page.tab_id, static_cast<int>(i), true, {}, 7.0f);
            at_x += tw + 4.0f;
        }
        y += h + 12.0f;
    }

    // ---- what scrolls: the weapons and the list
    float links = 0.0f;
    for (const auto &l : page.links) links += p.wide(l.label, 13, Face::bold) + 8.0f;
    const std::vector<std::string> lines = p.wrap(page.note, 13, Face::regular, w - 8.0f - links);
    const float note_h = page.actions ? 16.0f + Page::line_height(13) * static_cast<float>(std::max<std::size_t>(lines.size(), 1)) : 12.0f;
    const float room = bottom - y - note_h;
    const bool by_weapon = !page.weapons.empty();
    const float list_x = by_weapon ? kSide + 200.0f : kSide, list_w = by_weapon ? w - 200.0f : w;
    const float radius = page.actions ? 16.0f : 24.0f;
    p.draw = false;
    p.fixed = false;
    const float list_h = p.list(list_x, y, list_w, false);
    const float total = std::max(list_h, p.weapons(kSide, y, false));
    layout.content = {x0, y0 + y * kUnit, w0, room * kUnit};
    layout.max_scroll = std::max(0.0f, total - room) * kUnit;
    float scroll = std::clamp(view.scroll, 0.0f, layout.max_scroll);
    const std::size_t before = layout.spots.size();
    if (view.follow) { // keys: what they are on stays in view, and the list's top with its first row
        p.list(list_x, y, list_w, true);
        p.weapons(kSide, y, true);
        for (std::size_t i = before; i < layout.spots.size(); ++i) {
            const Spot &s = layout.spots[i];
            if (s.id != view.page_id || s.value != view.page_value) continue;
            const float from = s.rect.y - layout.content.y, to = from + s.rect.h, margin = 14.0f;
            if (to + margin > scroll + layout.content.h) scroll = to + margin - layout.content.h;
            if (from - margin < scroll) scroll = from < 40.0f ? 0.0f : from - margin;
        }
        const bool above = std::any_of(layout.spots.begin(), layout.spots.begin() + static_cast<std::ptrdiff_t>(before),
                                       [&](const Spot &s) { return s.id == view.page_id && s.value == view.page_value; });
        scroll = above ? 0.0f : std::clamp(scroll, 0.0f, layout.max_scroll);
        layout.spots.resize(before);
    }
    layout.scroll = scroll;
    p.draw = draw;
    const float shown = y - scroll / kUnit;
    if (draw) painter.clip(layout.content.y - 0.5f, layout.content.y + layout.content.h);
    constexpr Color kGlass{0.094f, 0.086f, 0.078f}; // --glass
    p.box(list_x, shown, list_w, list_h, radius, kGlass, 0.62f);
    p.weapons(kSide, shown, true);
    p.list(list_x, shown, list_w, true);
    p.border(list_x, shown, list_w, list_h, radius, kSand, kLine);
    if (draw) painter.unclip();
    p.fixed = true;
    if (total > room + 1.0f && draw) {
        const float thumb = std::max(32.0f, room * room / total);
        const float at = scroll / std::max(layout.max_scroll, 0.01f) * (room - thumb);
        p.box(w + kSide * 1.5f - 2.0f, y + at, 4, thumb, 2, kSand, 0.3f);
    }

    // ---- the note
    if (!page.actions) return;
    std::vector<std::string> shown_note = lines;
    bool warn = page.warn;
    for (const Spot &s : layout.spots) {
        if (s.id == view.page_id && s.value == view.page_value && !s.tip.empty() && !view.tabs_focused) {
            shown_note = {s.tip};
            warn = false;
        }
    }
    float at_x = kSide + 4, note_y = bottom - note_h + 8.0f;
    for (std::size_t i = 0; i < shown_note.size(); ++i) {
        if (i > 0) note_y += Page::line_height(13);
        p.text(kSide + 4, note_y, shown_note[i], 13, Face::regular, warn ? kWarn : kDim);
        at_x = kSide + 4 + p.wide(shown_note[i], 13, Face::regular) + 8.0f;
    }
    for (const auto &l : page.links) at_x += p.link(at_x, note_y, l.label, 13, l.id) + 8.0f;
}

} // namespace mhf::overlay
