// Fill To The Flag 0.1.0
//
// What it does:
//   Pit stops in a race top your fuel up for the rest of the race. At each stop the addon works out how
//   much fuel you need to reach the flag, based on how much you have actually been using per lap, adds a
//   safety margin, and adds the difference to your tank (never more than the tank holds, and never takes
//   fuel out). Your starting fuel is whatever you chose in the game's own setup screen.
//
// How it works:
//   * Every time you cross the line it measures how much fuel the last lap used (laps with a pit stop
//     are skipped). It averages the last three clean laps.
//   * Until it has a clean lap (a stop on lap 1 or 2), it uses the "Fuel use before it has data" setting.
//   * At a stop: needed = (laps left + margin) x kg per lap; added = needed - what is in the tank.
//   * Laps left = race laps - laps you have completed. That counts the lap you are in as a whole lap,
//     so it adds a little extra on top of the margin.
//
// Limits (the log shows each decision under [fuel-fill]):
//   * The pit stop takes no longer: the fuel changes instantly while you are in the box.
//   * Only your car. AI cars are not touched.
//   * Needs the race length in laps: from the game's UDP telemetry (turn the game's UDP telemetry output
//     on) or, failing that, from the session the core reports. In a timed race it does nothing.
//   * Races and sprints only: a pit stop in practice or qualifying is ignored.
//   * Untested in game. The fuel is written through the live car field fuel_tank.fuel_mass.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <swofty/mixin.hpp>
#include <swofty/events.hpp>
#include <swofty/telemetry.hpp>
#include <swofty/systems/cars.hpp>
#include <swofty/systems/sessions.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tel = swofty::telemetry;

namespace {

SWOFTY_SETTING(bool, auto_fuel, true);                       // switch the whole addon on or off
SWOFTY_SETTING(std::string_view, margin_laps, "0.5");        // extra laps of fuel kept in the tank
SWOFTY_SETTING(std::string_view, fallback_burn, "1.6");      // kg per lap, until a clean lap is measured

constexpr double kMinAddKg = 0.1;       // smaller top-ups are ignored
constexpr double kCapStepKg = 2.0;      // how much to back off when the tank is full
constexpr int kCapTries = 40;
constexpr double kMinBurnKg = 0.05;     // a lap that used less than this is not a real lap of fuel use

double number(std::string_view text, double fallback)
{
    const std::string s(text);
    char *end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return end == s.c_str() ? fallback : v;
}

// --- the arithmetic, kept apart from the game so it can be tested ---------------------------------

// Mean of the last three measured laps; the fallback until there is one.
double estimate_burn(const std::vector<double> &burns, double fallback, int *laps_used = nullptr)
{
    const size_t n = (std::min)(burns.size(), size_t(3));
    if (laps_used)
        *laps_used = int(n);
    if (n == 0)
        return fallback;
    double sum = 0;
    for (size_t i = burns.size() - n; i < burns.size(); ++i)
        sum += burns[i];
    return sum / double(n);
}

// Fuel to add so the tank holds enough for the laps left plus the margin. Never negative.
double fuel_to_add(double in_tank, double burn_per_lap, double laps_left, double margin)
{
    const double needed = (laps_left + margin) * burn_per_lap;
    return needed > in_tank ? needed - in_tank : 0.0;
}

// --- state for the current race -------------------------------------------------------------------

struct State {
    int crossings = 0;            // times the player has crossed the line this race
    bool have_last = false;
    double last_fuel = 0;         // fuel at the last crossing
    bool stopped_this_lap = false;
    std::vector<double> burns;    // kg used on each clean lap
};
State g;

// --- the calls into the game (cars::live, checked against the real cars.hpp) ----------------------

template <class F>
bool with_player(uint32_t car_index, F fn)
{
    for (swofty::cars::live::Car &car : swofty::cars::live::cars()) {
        if (car.index() == car_index && !car.is_ai()) {
            fn(car);
            return true;
        }
    }
    return false;
}

std::optional<double> read_fuel(swofty::cars::live::Car &car)
{
    const auto v = car.get(swofty::cars::live::Field::fuel_mass);
    if (!v)
        return std::nullopt;
    return double(*v);
}

bool write_fuel(swofty::cars::live::Car &car, double kg)
{
    return car.set(swofty::cars::live::Field::fuel_mass, float(kg)) == swofty::Result::ok;
}

// --- what happens in a race -----------------------------------------------------------------------

// Sprint and race sessions only. If the core cannot say what kind of session it is, assume a race.
bool is_race_type(const swofty::events::Context &ctx)
{
    const auto &s = ctx.session();
    if (!s)
        return true;
    return s->type == swofty::events::SessionType::race || s->type == swofty::events::SessionType::sprint;
}

// The race length in laps. Telemetry has it when the game's UDP telemetry output is on; otherwise the
// session the core reports. `source` says which one was used.
int race_laps(const swofty::events::Context &ctx, const char **source)
{
    tel::SessionState ss{};
    if (tel::available() && tel::session(&ss) == tel::Result::ok && ss.total_laps > 0) {
        *source = "telemetry";
        return int(ss.total_laps);
    }
    const auto &s = ctx.session();
    if (s && s->laps > 0) {
        *source = "session";
        return s->laps;
    }
    *source = "none";
    return 0;
}

void refuel(swofty::cars::live::Car &car, const swofty::events::Context &ctx)
{
    const char *source = "none";
    const int total_laps = race_laps(ctx, &source);
    if (total_laps <= 0) {
        swofty::log("[fuel-fill] stop: no lap count for this session (a timed race, or the game's UDP telemetry output is off); fuel left as it is");
        return;
    }
    const double laps_left = double(total_laps) - double(g.crossings);
    if (laps_left <= 0) {
        swofty::log("[fuel-fill] stop: no laps left, nothing to add");
        return;
    }
    const auto in_tank = read_fuel(car);
    if (!in_tank) {
        swofty::log("[fuel-fill] stop: cannot read the fuel in the tank; fuel left as it is");
        return;
    }

    int used = 0;
    const double burn = estimate_burn(g.burns, number(fallback_burn.get(), 1.6), &used);
    const double margin = number(margin_laps.get(), 0.5);
    const double add = fuel_to_add(*in_tank, burn, laps_left, margin);

    if (add < kMinAddKg) {
        swofty::log("[fuel-fill] stop: %.1f kg in the tank is already enough for %.0f lap(s) at %.2f kg/lap; nothing added",
                    *in_tank, laps_left, burn);
        return;
    }

    // The tank has a capacity: if the target is refused, back off until it is accepted.
    double target = *in_tank + add;
    for (int i = 0; i < kCapTries && target > *in_tank + kMinAddKg; ++i, target -= kCapStepKg) {
        if (write_fuel(car, target)) {
            swofty::log("[fuel-fill] stop: %.0f lap(s) to go (%d-lap race, from %s) at %.2f kg/lap (%s) + %.2f margin: %.1f -> %.1f kg (+%.1f)%s",
                        laps_left, total_laps, source, burn, used ? "measured" : "fallback", margin, *in_tank, target,
                        target - *in_tank, i ? " (tank full)" : "");
            return;
        }
    }
    swofty::log("[fuel-fill] stop: the game refused the new fuel amount; fuel left as it is");
}

void on_pit_stop(uint32_t car_index, const swofty::events::Context &ctx)
{
    if (!auto_fuel.get() || !is_race_type(ctx))
        return;
    with_player(car_index, [&ctx](swofty::cars::live::Car &car) {
        g.stopped_this_lap = true;
        refuel(car, ctx);
    });
}

void on_lap(uint32_t car_index)
{
    static bool warned = false;
    if (!swofty::cars::live::available()) {
        if (!warned)
            swofty::log("[fuel-fill] live car access is not available on this game build; nothing will be refuelled");
        warned = true;
        return;
    }
    with_player(car_index, [](swofty::cars::live::Car &car) {
        ++g.crossings;
        const auto fuel = read_fuel(car);
        if (!fuel)
            return;
        if (g.have_last && !g.stopped_this_lap) {
            const double used = g.last_fuel - *fuel;
            if (used > kMinBurnKg)
                g.burns.push_back(used);
        }
        g.last_fuel = *fuel;
        g.have_last = true;
        g.stopped_this_lap = false;
    });
}

void reset_race()
{
    g = State{};
}

}  // namespace

SWOFTY_ON_LOAD
{
    // The cars are built at every session load and again on Restart Session: start measuring from scratch.
    swofty::events::on<swofty::cars::events::Built>().after(
        [](const swofty::cars::events::Built &, const swofty::events::Context &) { reset_race(); });

    // Measure fuel use at every line crossing.
    swofty::events::on<swofty::sessions::events::Lap>().after(
        [](const swofty::sessions::events::Lap &l, const swofty::events::Context &) { on_lap(l.car.index()); });

    // Top up at each pit stop.
    swofty::events::on<swofty::sessions::events::PitStop>().after(
        [](const swofty::sessions::events::PitStop &p, const swofty::events::Context &ctx) { on_pit_stop(p.car, ctx); });

    swofty::log("[fuel-fill] loaded (0.1.0)");
}

SWOFTY_ADDON()
