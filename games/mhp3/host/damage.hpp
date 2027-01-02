// SPDX-License-Identifier: GPL-3.0-or-later
// Shared host for the original Portable 3rd and HD Ver.
// Source references and the limits of the observations are in docs/20-mhp3-module.md.
#pragma once
#include "mhf/psp/runtime.hpp"
#include "mhp3_region_data.hpp"
#include "damage_display/options.hpp"
#include "poison.hpp"
#include "calculation.hpp"
#include "online.hpp"
#include "enhancements.hpp"
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <utility>

namespace mhf::mhp3::damage {
namespace map = psp::generated::mhp3_region_data;
namespace display = psp::damage_display;
using display::Camera;
using display::Clock;
using display::Grade;
using display::ScreenPoint;
using display::Memory;
using display::Point;
using display::Roll;
using display::Sprite;
using display::Tuning;
using display::Zone;
using Address = std::uint32_t;
using Context = psp::Context;

inline bool valid(const Memory &m, Address at, unsigned length) {
    const Address lo = 0x08800000u, hi = Memory::kPhysicalBase + m.size();
    return at >= lo && at < hi && !(at & 3u) && length <= hi - at && m.contains(at, length);
}

inline bool quest(psp::Runtime &rt) {
    const auto *active = rt.active_overlay_at(*map::mh_damage_observe);
    return active && active->name && std::string_view(active->name) == "mhp3_ovl_game_task";
}

inline std::optional<Camera> camera(const Memory &m, float aspect) {
    const Address view = *map::mh_damage_view;
    // The normal PSP camera has a projection matrix two matrices after its view.
    if (auto c = Camera::read(m, view, view + 0x80u)) return c;
    // A translated build may update the projection separately. Use the PSP field
    // of view and current aspect only when the view itself is valid.
    if (!valid(m, view, 64)) return {};
    Camera c;
    for (unsigned i = 0; i < 16; ++i) {
        c.view[i] = display::real(m, view + 4u * i);
        if (!std::isfinite(c.view[i])) return {};
    }
    if (std::abs(c.view[15] - 1.f) > .01f) return {};
    const float width = std::isfinite(aspect) && aspect >= 1.f ? aspect : 480.f / 272.f;
    c.projection[5] = 2.14447f;
    c.projection[0] = c.projection[5] / width;
    c.projection[11] = -1.f;
    return c;
}

inline bool hunter_record(const Memory &m, Address actor) {
    // +0x60 is the slot assigned to this actor. The first four slots
    // belong to hunters. Confirm both actor type and the live roster entry.
    if (!valid(m, actor, 0x280u) || m.load32(actor + 0x64u) != 0 || !map::mh_player_manager) return false;
    const unsigned slot = m.load16(actor + 0x60u);
    const Address roster = m.load32(*map::mh_player_manager);
    if (slot >= 4 || !valid(m, roster, 24) || m.load32(roster+8+4*slot) != actor) return false;
    const auto methods = m.load32(actor);
    // Validate the shape of the dispatch table, never an HD executable address.
    if (!valid(m, methods, 0xacu)) return false;
    const auto fn = m.load32(methods + 0xa8u);
    return valid(m, fn, 4u) && fn < *map::mh_damage_dispatch_limit &&
           display::point_at(m,actor,0x80u).has_value();
}

inline bool listed_monster(const Memory &m, Address actor) {
    if (!m.contains(*map::mh_damage_monsters, 20u * 4u)) return false;
    for (unsigned slot = 0; slot < 20; ++slot)
        if (m.load32(*map::mh_damage_monsters + 4u*slot) == actor) return true;
    return false;
}

// The PSP True Damage display accepts kinds 1 through 64. Preserve other
// recognized species only if this exact target is in the live monster table.
inline bool target_kind(const Memory &m, Address actor) {
    if (!valid(m, actor, 0x28cu)) return false;
    const auto kind = m.load8(actor + 0x62u);
    return (kind >= 1 && kind <= 64) || (kind < 75 && listed_monster(m,actor));
}

inline bool registered_monster(const Memory &m, Address actor, unsigned hp) {
    if (!valid(m, actor, 0x28cu) || !hp || hp > 32767u || m.load8(actor+0x62u) >= 75u) return false;
    const auto maximum = m.load16(actor+0x288u);
    if (maximum < hp || maximum > 32767u || (m.load32(actor+4u) & 4u)) return false;
    return listed_monster(m, actor);
}

struct Contact {
    Address actor{}, counter{};
    const Context *thread{};
    Address stack{};
    Clock born{};
    unsigned previous{}, hp{};
    bool mine{};
    Grade grade;
    std::optional<Point> melee_origin{};
    probe::Result impact{};
    bool projectile{};
};

// Prefer the unlifted contact snapshot. The two lifted actor snapshots are
// retained for melee hits which cannot be placed from the contact argument.
struct Hit : display::Hit {
    std::optional<Point> melee_origin{};
    probe::Result impact{};
    bool projected{}, projectile{};
    static constexpr float reach = 48.f; // ten percent of the original PSP width
    using Pixel = std::optional<ScreenPoint>;

    Pixel project(const Camera &camera, float half, Clock now) {
        // Choose the source on the first camera frame. Once visible, keep
        // the world point through camera motion, even if it moves out of view.
        Pixel contact;
        if (impact.point) {
            contact = camera.screen(*impact.point, half);
            if (!contact && !projected) impact = {probe::Result::outside};
            projected = true;
            if (impact.point) return contact;
        }
        if (!projectile && (!melee_origin || !point))
            return impact.point ? contact : display::Hit::project(camera, half, now);
        // Do not pull a missed projectile anchor back toward a distant shooter.
        const Pixel hunter = !projectile && melee_origin ? camera.screen(*melee_origin,half) : Pixel{};
        const Pixel root = point ? camera.screen(*point,half,false) : Pixel{};
        const bool visible = root && std::abs((*root)[0] - 240.f) <= half &&
                             std::abs((*root)[1] - 136.f) <= 136.f;
        Pixel anchor = impact.point ? contact : (visible ? root : std::nullopt);
        if (!impact.point && hunter) {
            if (root) {
                // Keep the direction even as the body crosses the screen edge.
                const float dx = (*root)[0] - (*hunter)[0], dy = (*root)[1] - (*hunter)[1];
                const float distance = std::hypot(dx, dy);
                if (distance > reach && std::isfinite(distance)) {
                    const float ratio = reach / distance;
                    anchor = ScreenPoint{(*hunter)[0] + dx * ratio, (*hunter)[1] + dy * ratio};
                } else if (!visible && distance <= reach) {
                    anchor = root;
                }
            }
            // A point behind the camera cannot supply a reliable direction.
            if (!anchor) {
                anchor = ScreenPoint{(*hunter)[0], (*hunter)[1] - 20.f};
            }
            // The renderer accounts for glyphs, marks, separation and motion.
            (*anchor)[0] = std::clamp((*anchor)[0], 240.f - half, 240.f + half);
            (*anchor)[1] = std::clamp((*anchor)[1], 0.f, 272.f);
        }
        return anchor;
    }
};
using Display = display::DisplayFor<Hit>;

struct Counts {
    unsigned entered{}, contacts{}, notifications{}, paired{}, hp{}, counter{}, direct{}, stale{}, other_area{};
    unsigned mine{}, filtered{}, accepted{}, missing_points{}, prepared{}, no_camera{};
    unsigned zones{}, weak{}, positive{}, negative{};
    unsigned source_agrees{}, local_slot{}, registered{}, interrupted{}, invalid_part{}, rejected_kind{};
    unsigned scaled{}, skipped{}, verified{}, remote{}, remote_mine{}, remote_hidden{}, calculated_changes{};
    unsigned poison_calls{}, poison_guest{}, poison_rejected{};
    unsigned off_mine{}, off_other{}, on_mine{}, on_other{}, changes{};
};

class Hud : public Display {
    Contact pending_{};
    int area_{-1};
    bool published_{};
    Counts stats_;
    Calculation frame_;
    HunterResult result_;
    bool calculated_{};
    display::StatusObserver poison_;
    probe::Entry entry_{};
    bool area(const Memory &m, Address actor) {
        const int current = m.load8(*map::mh_damage_area);
        if (current != area_) {
            if (area_ != -1) clear();
            area_ = current;
        }
        if (current != m.load8(actor + 0xd6u)) {
            ++stats_.other_area;
            return false;
        }
        return true;
    }
public:
    using StatusHit = Hit;
    static constexpr auto monster_list = map::mh_damage_monsters.value_or(0);
    static constexpr auto poison_site = map::mh_damage_poison_tick.value_or(0);
    static constexpr unsigned body_offset = 0x80u;
    // ULJM05800: poison age starts at one. On Royal Ludroth, losses
    // crossed 1->2, 61->62, ... and 1801->0. This predicate only gates
    // measured HP loss. It never schedules damage or chooses the amount.
    static bool poison_boundary(const display::StatusSample &old, const display::StatusSample &cur) {
        constexpr unsigned period = 60, max_step = 8;
        if (!old.threshold || old.threshold >= 32768 || !cur.threshold || cur.threshold >= 32768)
            return false;
        if (!cur.counter) {
            // The last subtraction can clear the counter and raise the
            // threshold in the same update. Exclude a new application or reset.
            return old.active && old.counter > period && old.counter % period == 1 &&
                   cur.threshold >= old.threshold && !cur.buildup;
        }
        if (!cur.active || old.threshold != cur.threshold || cur.counter <= old.counter ||
            cur.counter - old.counter > max_step) return false;
        if (!old.counter)
            return cur.counter >= 2 && !cur.buildup; // skipped the application frame
        if (!old.active) return false;
        // Allow a missed frame but never replay accumulated damage after a gap.
        return (old.counter + period - 2) / period != (cur.counter + period - 2) / period;
    }
    static display::StatusSample read_status(const Memory &m, Address actor) {
        if (!valid(m,actor,0x28cu) || !map::mh_damage_area || (m.load32(actor+4u)&4u)) return {};
        const auto species=m.load8(actor+0x62u), area=m.load8(actor+0xd6u);
        if (species>=75u || m.load8(*map::mh_damage_area)!=area) return {};
        const auto hp=m.load16(actor+0x246u), max=m.load16(actor+0x288u);
        if (!max || max>32767 || hp>max) return {};
        // +0x254 counts down between buildup reductions, then freezes while
        // poisoned. +0x256 is the elapsed status counter, independent of FPS.
        // Only the measured path needs a valid buildup threshold. A guest
        // can receive the active flag and age independently of that field.
        const auto elapsed=m.load16(actor+0x256u), threshold=m.load16(actor+0x252u);
        return {actor,species,area,max,hp,m.load16(actor+0x23cu),threshold,
                m.load16(actor+0x254u),elapsed,elapsed>0u && elapsed<32768u};
    }
    bool remote_poison(const Memory &m,Address actor) const {
        return calculated_ && poison_site && remote_monster(m,actor) && !m.load8(actor+0x39d);
    }
    void poison_tick(const Memory &m,const Context &ctx,Clock now) {
        if (!enabled || !calculated_) return;
        ++stats_.poison_calls;
        const Address actor = ctx.gpr[16], profile = ctx.gpr[17];
        if (!remote_poison(m,actor)) return;
        ++stats_.poison_guest;
        // The store has just run. Verify its operands against the live status
        // and the monster's halfword-aligned record before the age advances.
        const auto s = read_status(m,actor);
        const unsigned value = ctx.gpr[2], period = ctx.gpr[4];
        if (!s.active || !s.hp || !listed_monster(m,actor) || !valid(m,actor,0xc71) ||
            !(m.load8(actor+0xc70)&2u) || profile < 0x08800000u || (profile&1u) ||
            profile > Memory::kPhysicalBase+m.size()-16 || !m.contains(profile,16) ||
            !value || value > 32767 || value != m.load16(actor+0xc4e) || value != m.load16(profile+12) ||
            period < 2 || period > 32767 || period != m.load16(profile+14) ||
            ctx.gpr[5] != 1 || ctx.gpr[6] != s.counter || s.counter % period != 1 ||
            !m.load16(profile+6) || m.load16(profile+6) >= 32767 || s.counter > m.load16(profile+6)+1u) {
            ++stats_.poison_rejected;
            return;
        }
        poison_.scheduled(*this,m,now,s,m.load8(actor+0xc50),value);
    }
    void poll_status(const Memory &m,Clock now) { poison_.poll(*this,m,now); }
    void sample(const Memory &m, const Context &ctx, Clock now, unsigned slot) {
        if (!enabled) return;
        if (!slot) { result_ = {}; entry_.enter(m,ctx,now); }
        if (slot < damage_sites.size()) frame_.observe(ctx,now,slot,damage_sites[slot]);
    }
    void clear() {
        entry_ = {};
        poison_.clear();
        frame_ = {};
        result_ = {};
        Display::clear();
        pending_ = {};
        area_ = -1;
    }
    void adjust(int Tuning::*member, int value) {
        if (member == &Tuning::only_mine && value != tuning.only_mine) {
            ++stats_.changes;
        }
        entry_ = {};
        pending_ = {};
        poison_.clear();
        frame_ = {};
        result_ = {};
        Display::adjust(member, value);
    }
    void calculate(bool on) {
        if (!HunterResult::continuation || on == calculated_) return;
        clear();
        calculated_ = on;
        ++stats_.calculated_changes;
    }
    auto options() {
        auto rows = display::options_for(*this);
        if (HunterResult::continuation)
            rows.push_back({"damageCalculated", "Use the game's damage calculation",
                "Show per-hit damage, including hunter hits on monsters that another player's game runs.",
                false, calculated_ ? 1 : 0, 0, 1, 1, "damageNumbers", [this](int v) { calculate(v != 0); }});
        return rows;
    }
    void overlay_changed(psp::Runtime &rt) {
        if (!quest(rt)) { clear(); poison_.end_quest(); }
    }
private:
    Contact contact(const Memory &m, const Context &ctx, Clock now, bool combat, Address actor,
                    unsigned part, const Calculation &frame, const probe::Entry &entry) {
        if (!enabled) return {};
        ++stats_.entered;
        Grade grade{};
        if (part >= 8) { ++stats_.invalid_part; return {}; }
        if (!valid(m, actor, 0x28cu) || !area(m, actor)) return {};
        const unsigned hp = m.load16(actor + 0x246u);
        if (!hp || hp > 32767) return {};
        const Address addr = actor + 0x1ecu + part * 2u;
        bool agrees = false, hunter_shape = false;
        const bool monster = registered_monster(m,actor,hp);
        if (monster) ++stats_.registered;
        if (combat && actor == ctx.gpr[19]) {
            ++stats_.contacts;
            const Address owner = ctx.gpr[20], box = ctx.gpr[18];
            agrees = owner && valid(m,box,0x18u) && m.load32(box+0x14u)==owner;
            hunter_shape = hunter_record(m,owner);
            if (agrees) ++stats_.source_agrees;
            if (hunter_shape) ++stats_.local_slot;
        }
        const bool matched = combat && actor == ctx.gpr[19];
        const bool hunter_contact = matched && monster && hunter_shape && agrees;
        const int weapon = hunter_shape ? m.load8(ctx.gpr[20]+0x62u) : -1;
        const bool projectile = hunter_contact && frame.bowgun_path(weapon,melee_sites);
        ShotReading shot;
        int zone = -1;
        if (projectile) {
            shot = frame.shot(ctx,now,part,melee_sites,shot_sites);
            zone = shot.percent;
            grade.zone = zone < 0 ? Zone::unknown : zone >= 45 ? Zone::weak : Zone::normal;
            grade.roll = shot.sign > 0 ? Roll::positive : shot.sign < 0 ? Roll::negative : Roll::unknown;
        } else if (melee_sites.ready()) {
            // Unknown physical inputs remain neutral. Criticals are independent.
            if (hunter_contact)
                zone = frame.melee_zone(ctx,now,part,melee_sites);
            grade.zone = zone < 0 ? Zone::unknown : zone >= 45 ? Zone::weak : Zone::normal;
        }
        // Use the same game-owned local slot as gathering and sharpness.
        // A shared weapon, first attacker or unconfirmed actor cannot prove ownership.
        const bool mine = hunter_contact && !listed_monster(m,ctx.gpr[20]) &&
                          mhf::mhp3::local_player(m,0x280u) == ctx.gpr[20];
        // Only read an action from the verified local hammer user.
        const bool local_hammer = mine && !projectile && weapon == 2 && zone >= 0 &&
                                  valid(m,ctx.gpr[20],0x18eu);
        const int group = local_hammer ? m.load8(ctx.gpr[20]+0x18cu) : -1;
        const int action = local_hammer ? m.load8(ctx.gpr[20]+0x18du) : -1;
        const bool penalty = hunter_contact && !projectile &&
            frame.hammer_penalty(ctx,now,part,weapon,melee_sites,shot_sites,group,action);
        if (!projectile && melee_sites.affinity_ready()) {
            const int sign = hunter_contact ? frame.affinity_sign(ctx,now,part,melee_sites) : 0;
            grade.roll = sign > 0 ? Roll::positive : (sign < 0 || penalty) ? Roll::negative : Roll::unknown;
        }
        Contact hit{actor, addr, &ctx, ctx.gpr[29], now, m.load16(addr), hp, mine,
                    combat && monster ? grade : Grade{}};
        hit.projectile = projectile;
        const bool melee = hunter_contact && !projectile && zone >= 0;
        if ((melee || projectile) && (!tuning.only_mine || mine)) {
            hit.impact = entry.resolve(m,ctx,now,damage_sites[0].b,damage_sites[0].before,
                                       *map::mh_damage_return_pc,projectile);
        }
        if (melee) {
            auto origin = display::point_at(m, ctx.gpr[20], 0x80u);
            if (origin && *origin != Point{}) {
                (*origin)[1] += static_cast<float>(Tuning::lift);
                hit.melee_origin = origin;
            }
        }
        return hit;
    }

public:
    void begin(const Memory &m, const Context &ctx, Clock now, bool combat) {
        result_ = {};
        pending_ = contact(m,ctx,now,combat,ctx.gpr[4],ctx.gpr[5] & 255u,
                           std::exchange(frame_,{}),std::exchange(entry_,{}));
    }

    void online_value(const Memory &m, const Context &ctx, Clock now) {
        if (!enabled || !calculated_) return;
        result_.read(m,ctx,now,frame_);
        if (result_.amount) ++stats_.scaled;
    }

    std::optional<Hit> online_exit(const Memory &m, const Context &ctx, Clock now) {
        if (!enabled || !calculated_) return {};
        const auto result = std::exchange(result_, {});
        // The owner still needs the calculation frame in the regular path.
        // A skipped hit consumes it even when one of the checks below fails.
        if (!valid(m,ctx.gpr[29],8) || m.load32(ctx.gpr[29]+4) != 1) return {};
        ++stats_.skipped;
        auto frame = std::exchange(frame_, {});
        const auto entry = std::exchange(entry_, {});
        const unsigned value = result.damage(m,ctx,now,entry);
        if (value) ++stats_.verified;
        const Address actor = ctx.gpr[19], hunter = ctx.gpr[20], part_record = ctx.gpr[21];
        if (!value || !frame.matches(ctx,now) || !hunter_record(m,hunter) || listed_monster(m,hunter) ||
            !registered_monster(m,actor,m.load16(actor+0x246u)) || part_record < 0x08800000u ||
            part_record > Memory::kPhysicalBase + m.size()-9 || !m.contains(part_record,9)) return {};

        // This path exits before the normal final conversion and part load.
        // Their original inputs are still live. Use them only for grading.
        const unsigned part = m.load8(part_record+8);
        if (part >= 8) return {};
        frame.observe(ctx,now,melee_sites.final_value,damage_sites[melee_sites.final_value]);
        frame.sample[melee_sites.part] = {true,static_cast<int>(part)};
        const Contact hit = contact(m,ctx,now,true,actor,part,frame,entry);
        if (!hit.actor) return {};
        ++stats_.remote;
        if (hit.mine) ++stats_.remote_mine;
        else if (tuning.only_mine) ++stats_.remote_hidden;
        // A prediction on this client does not prove an HP loss for poison accounting.
        return show(m,hit,now,actor,static_cast<int>(std::min(value,hit.hp)));
    }

    // Observe the native PSP notification at Kurogami2134's ADD_HOOK. Nothing is
    // written to guest registers or memory. By default HP loss takes priority over
    // the per-part counter. Its delta prevents adding up rapid hits on one part.
    std::optional<Hit> number(const Memory &m, const Context &ctx, Clock now) {
        auto start = std::exchange(pending_, {});
        if (!enabled) return {};
        ++stats_.notifications;
        const Address actor = ctx.gpr[4];
        const bool same_area = area_ == m.load8(*map::mh_damage_area);
        if (!target_kind(m,actor)) { ++stats_.rejected_kind; return {}; }
        if (!area(m,actor)) return {};
        // A pending observation cannot migrate to another guest thread, stack or area.
        if (start.actor && (!same_area || start.thread != &ctx || start.actor != actor ||
            start.stack < ctx.gpr[29] || start.stack - ctx.gpr[29] > 256u ||
            now < start.born || now - start.born > 50'000)) {
            ++stats_.interrupted;
            return {};
        }
        const bool paired = start.actor != 0;
        int amount = 0;
        if (paired) {
            ++stats_.paired;
            if (start.mine) ++stats_.mine;
            const int hp = static_cast<std::int16_t>(m.load16(actor + 0x246u));
            const unsigned delta = static_cast<std::uint16_t>(m.load16(start.counter) - start.previous);
            if (calculated_ && delta && delta <= 32767u && ctx.gpr[18] == delta) {
                // The scaled result must agree with the original counter write.
                amount = static_cast<int>(std::min(start.hp,delta));
                ++stats_.counter;
            } else if (hp < static_cast<int>(start.hp)) {
                amount = static_cast<int>(start.hp) - std::max(0,hp);
                ++stats_.hp;
            } else if (hp == static_cast<int>(start.hp) && delta && delta <= 32767u) {
                amount = static_cast<int>(std::min(start.hp,delta));
                ++stats_.counter;
            } else {
                ++stats_.stale;
                return {};
            }
        } else {
            // Standalone PSP notification. Never label it as owned or graded.
            const auto value = ctx.gpr[2];
            if (!value || value > 32767u) return {};
            amount = static_cast<int>(value);
            ++stats_.direct;
        }
        poison_.account(actor,static_cast<unsigned>(amount),now);
        return show(m,start,now,actor,amount);
    }

private:
    std::optional<Hit> show(const Memory &m, const Contact &start, Clock now, Address actor, int amount) {
        const bool paired = start.actor != 0;
        const Grade grade = start.grade;
        if (tuning.only_mine) {
            if (paired && start.mine) ++stats_.on_mine;
            else ++stats_.on_other;
        } else {
            if (paired && start.mine) ++stats_.off_mine;
            else ++stats_.off_other;
        }
        if (tuning.only_mine && !(paired && start.mine)) {
            ++stats_.filtered;
            return {};
        }
        if (grade.zone != Zone::unknown) ++stats_.zones;
        if (grade.zone == Zone::weak) ++stats_.weak;
        if (grade.roll == Roll::positive) ++stats_.positive;
        if (grade.roll == Roll::negative) ++stats_.negative;
        auto anchor = display::point_at(m, actor, 0x80u);
        if (anchor) (*anchor)[1] += static_cast<float>(Tuning::lift);
        else ++stats_.missing_points;
        ++stats_.accepted;
        return Hit{{now, amount, anchor, std::nullopt, grade}, start.melee_origin,
                   start.impact, false, start.projectile};
    }

public:
    void refresh(psp::Frontend &fe, psp::Runtime &rt) {
        const auto now = rt.now_us();
        if (!enabled && !published_) return;
        if (!enabled || fe.game_input_blocked() || !quest(rt) ||
            (area_ >= 0 && area_ != rt.memory().load8(*map::mh_damage_area))) {
            if (published_) fe.set_game_hint({}, {});
            published_ = false;
            clear();
            return;
        }
        if (area_ < 0) area_ = rt.memory().load8(*map::mh_damage_area);
        poll_status(rt.memory(),now);
        if (!due(now)) {
            if (published_ && hits().empty()) { fe.set_game_hint({}, {}); published_ = false; }
            return;
        }
        std::vector<Sprite> sprites;
        const auto view = camera(rt.memory(), fe.game_aspect());
        paint(sprites, view, now, fe.game_aspect(), rt.options().font_directory);
        if (!sprites.empty()) {
            // Submission is earlier than HUD detection, compositing and GL upload.
            ++stats_.prepared;
            if (!view) ++stats_.no_camera;
        }
        published_ = !sprites.empty();
        fe.set_game_hint({}, std::move(sprites));
    }

    // Opt-in local summary. Only totals, no game data or personal identifiers.
    void report() const {
        if (!std::getenv("MHF_P3_COUNTS")) return;
        const auto &s = stats_;
        std::fprintf(stderr, "[p3-check] calculated=%u changes=%u scaled=%u skipped=%u verified=%u remote=%u remote_mine=%u remote_hidden=%u\n",
            unsigned(calculated_),s.calculated_changes,s.scaled,s.skipped,s.verified,s.remote,s.remote_mine,s.remote_hidden);
        const auto &p = poison_.totals();
        std::fprintf(stderr, "[p3-check] poison_calls=%u poison_guest=%u poison_rejected=%u poison_duplicate=%u\n",
            s.poison_calls,s.poison_guest,s.poison_rejected,p.duplicate);
        std::fprintf(stderr, "[p3-check] poison_measured=%u poison_predicted=%u poison_hidden=%u poison_unplaced=%u poison_painted=%u\n",
            p.measured,p.predicted,p.hidden,p.unplaced,poison_painted());
        std::fprintf(stderr, "[p3-check] entries=%u contacts=%u notifications=%u paired=%u hp=%u counter=%u direct=%u stale=%u other_area=%u\n",
            s.entered,s.contacts,s.notifications,s.paired,s.hp,s.counter,s.direct,s.stale,s.other_area);
        std::fprintf(stderr, "[p3-check] registered=%u interrupted=%u invalid_part=%u rejected_kind=%u\n",
            s.registered,s.interrupted,s.invalid_part,s.rejected_kind);
        std::fprintf(stderr, "[p3-check] source_agrees=%u slot=%u mine=%u filtered=%u accepted=%u\n",
            s.source_agrees,s.local_slot,s.mine,s.filtered,s.accepted);
        std::fprintf(stderr, "[p3-check] off_mine=%u off_other=%u on_mine=%u on_hidden=%u filter_changes=%u\n",
            s.off_mine,s.off_other,s.on_mine,s.on_other,s.changes);
        std::fprintf(stderr, "[p3-check] missing_points=%u sprite_updates=%u no_camera_updates=%u\n",
            s.missing_points,s.prepared,s.no_camera);
        std::fprintf(stderr, "[p3-check] graded=%u weak=%u positive=%u negative=%u melee_layout=%u affinity_layout=%u shot_layout=%u\n",
                     s.zones,s.weak,s.positive,s.negative,static_cast<unsigned>(melee_sites.ready()),
                     static_cast<unsigned>(melee_sites.affinity_ready()),static_cast<unsigned>(shot_sites.ready(melee_sites)));
    }
};

template<Hud &hud, std::size_t... I>
void register_observations(psp::Runtime &rt, std::index_sequence<I...>) {
    const auto bind = [&rt]<std::size_t N>() {
        if constexpr (damage_sites[N].b != 0 || damage_sites[N].kind != 0) {
            rt.register_hook("mh_p3_read_" + std::to_string(N), [](psp::Runtime &r, Context &c) {
                if (hud.enabled && quest(r)) hud.sample(r.memory(),c,r.now_us(),static_cast<unsigned>(N));
            });
        }
    };
    (bind.template operator()<I>(), ...);
}

template<Hud &hud>
void register_hooks(psp::Runtime &rt) {
    if (!map::mh_damage_ready.value_or(0)) return;
    register_observations<hud>(rt, std::make_index_sequence<damage_sites.size()>{});
    if constexpr (HunterResult::continuation != 0) {
        if constexpr (Hud::poison_site != 0) {
            rt.register_hook("mh_p3_poison_tick", [](psp::Runtime &r, Context &c) {
                if (hud.enabled && quest(r)) hud.poison_tick(r.memory(),c,r.now_us());
            });
        }
        rt.register_hook("mh_p3_online_value", [](psp::Runtime &r, Context &c) {
            if (!hud.enabled || !quest(r)) return;
            const auto *sub = r.active_overlay_at(HunterResult::continuation);
            if (sub && sub->name && std::string_view(sub->name) == "mhp3_ovl_game_sub")
                hud.online_value(r.memory(),c,r.now_us());
        });
        rt.register_hook("mh_p3_online_exit", [](psp::Runtime &r, Context &c) {
            if (!hud.enabled || !quest(r)) return;
            if (auto hit = hud.online_exit(r.memory(),c,r.now_us())) hud.submit(std::move(*hit));
        });
    }
    rt.register_hook("mh_p3_begin", [](psp::Runtime &r, Context &ctx) {
        if (!hud.enabled || !quest(r)) return;
        const auto pc = ctx.gpr[31];
        const auto *caller = pc >= 8 ? r.active_overlay_at(pc - 8u) : nullptr;
        const bool combat = pc == *map::mh_damage_return_pc && caller && caller->name &&
                            std::string_view(caller->name) == "mhp3_ovl_game_sub";
        hud.begin(r.memory(),ctx,r.now_us(),combat);
    });
    rt.register_hook("mh_p3_number", [](psp::Runtime &r, Context &ctx) {
        if (hud.enabled && quest(r)) {
            if (auto hit = hud.number(r.memory(),ctx,r.now_us())) hud.submit(std::move(*hit));
        }
    });
}
} // namespace mhf::mhp3::damage
