#include "tests/support.hpp"

#include "audit/report.hpp"
#include "plans/amend.hpp"
#include "replay/checkpoint.hpp"

namespace {
using namespace fixture;
using namespace thermal;

// Synthetic specimen: heat-up, hold and cooling phases on a two-material tray.
// The crew stops the replay after ramp, before the hold starts, and later
// reschedules the remaining calendar.
Plan specimen() {
    auto p = uniform(2, 1);
    p.grid.width = 2;
    p.step = 500;
    p.identity = 0x1001;
    p.zones = {{"cell", 0, 1, 0, 1, 2, 3, 10, 300, 330},
               {"plate", 1, 2, 0, 1, 6, 8, 30, 295, 320}};
    p.patches = {{"left", Side::west, 0, 1}, {"right", Side::east, 0, 1},
                 {"base", Side::south, 0, 2}, {"roof", Side::north, 0, 2}};
    p.phases = {
        {"ramp", 1200, {150, 0}, {{}, {}, {BoundaryKind::flux, 8, 0}, {}}},
        {"hold", 1500, {60, 0}, {{BoundaryKind::convection, 290, 5}, {}, {}, {}}},
        {"cool", 2000, {0, 0}, {{BoundaryKind::temperature, 288, 0},
            {BoundaryKind::convection, 286, 4}, {}, {BoundaryKind::flux, -3, 0}}}
    };
    validate_plan(p);
    return p;
}

// Legal reschedule of the specimen: longer hold with corrected source and
// boundary, and an earlier, stronger cooling. Nothing before the cursor moves.
Plan rescheduled() {
    auto p = specimen();
    p.identity = 0x1002;
    auto& hold = p.phases[1];
    hold.duration = 2100;
    hold.sources[0] = 45;
    hold.boundaries[0] = {BoundaryKind::convection, 289, 7};
    auto& cool = p.phases[2];
    cool.duration = 1400;
    cool.boundaries[3] = {BoundaryKind::flux, -6, 0};
    validate_plan(p);
    return p;
}

std::string snapshot(const Plan& plan, const ReplayState& state) {
    std::ostringstream out;
    write_checkpoint(out, plan, state);
    return out.str();
}

ReplayState restore(const Plan& plan, const Mesh& mesh, const std::string& data) {
    std::istringstream input(data);
    return read_checkpoint(input, plan, mesh);
}

void expect_same_frame(const PhaseSummary& sealed, const PhaseSummary& current,
                       const std::string& label) {
    check(sealed.begin == current.begin && sealed.end == current.end &&
          sealed.steps == current.steps && sealed.max_iterations == current.max_iterations &&
          sealed.max_residual == current.max_residual, label + ": phase record");
    check(sealed.patch_heat == current.patch_heat, label + ": patch heat");
    check(sealed.zones.size() == current.zones.size(), label + ": zone count");
    for (std::size_t z = 0; z < sealed.zones.size(); ++z) {
        const auto& a = sealed.zones[z];
        const auto& b = current.zones[z];
        check(a.heat.start == b.heat.start && a.heat.end == b.heat.end &&
              a.heat.generated == b.heat.generated && a.heat.boundary == b.heat.boundary &&
              a.heat.exchange == b.heat.exchange, label + ": heat ledger");
        check(a.maximum == b.maximum && a.hottest_cell == b.hottest_cell &&
              a.maximum_at == b.maximum_at && a.first_over == b.first_over &&
              a.cell_ms_over == b.cell_ms_over, label + ": peak and exposure");
    }
}

void legal_reschedule_keeps_history_and_matches_continuous_replay() {
    const auto original = specimen();
    const auto mesh = build_mesh(original);
    auto state = start(original);
    replay_until(original, mesh, state, find_stop(original, "ramp"));
    check(state.next_phase == 1, "stopped before the hold");
    const auto sealed = snapshot(original, state);
    const auto ramp = state.history.front();

    // Resume from the on-disk checkpoint, then amend the remaining calendar.
    auto amended = restore(original, mesh, sealed);
    const auto revised = rescheduled();
    amend_plan(original, revised, amended);
    replay_until(revised, mesh, amended, revised.phases.size());

    // The sealed certificate survives item by item, and the corrected phase
    // still starts at the original boundary moment.
    expect_same_frame(ramp, amended.history[0], "ramp certificate");
    check(amended.history[1].begin == ramp.end, "hold starts at the sealed boundary");

    // The last step before the boundary still belongs to the original phase;
    // the first step after it integrates the corrected loads. Cell volume is
    // exactly 1 m^3 in this fixture.
    near(ramp.zones[0].heat.generated, 150 * 1.2, 1e-12, "ramp heat under original loads");
    near(amended.history[1].zones[0].heat.generated, 45 * 2.1, 1e-12,
         "hold heat under corrected loads");

    // The remainder is bit-identical to an uninterrupted replay of the
    // revised plan, including every published report.
    auto continuous = start(revised);
    replay_until(revised, mesh, continuous, revised.phases.size());
    check(snapshot(revised, amended) == snapshot(revised, continuous),
          "amended continuation equals continuous replay");
    for (auto writer : {write_summary, write_wall_report, write_field}) {
        std::ostringstream from_amendment, from_scratch;
        writer(from_amendment, revised, amended);
        writer(from_scratch, revised, continuous);
        check(from_amendment.str() == from_scratch.str(), "amended report equals continuous report");
    }

    // The original-plan resume entry is untouched by the amendment flow.
    auto legacy = restore(original, mesh, sealed);
    replay_until(original, mesh, legacy, original.phases.size());
    auto direct = start(original);
    replay_until(original, mesh, direct, original.phases.size());
    check(snapshot(original, legacy) == snapshot(original, direct),
          "original-plan resume entry is unchanged");
}

void future_phases_can_be_added_or_removed() {
    const auto original = specimen();
    const auto mesh = build_mesh(original);
    const auto stop = find_stop(original, "ramp");

    auto shortened = specimen();
    shortened.phases.erase(shortened.phases.begin() + 2);
    shortened.phases[1].duration = 2600;
    validate_plan(shortened);

    auto extended = specimen();
    extended.phases.push_back({"rest", 900, {0, 0}, std::vector<Boundary>(4)});
    validate_plan(extended);

    for (const auto* revised : {&shortened, &extended}) {
        auto amended = start(original);
        replay_until(original, mesh, amended, stop);
        const auto ramp = amended.history.front();
        amend_plan(original, *revised, amended);
        replay_until(*revised, mesh, amended, revised->phases.size());
        expect_same_frame(ramp, amended.history[0], "history after calendar edit");
        auto continuous = start(*revised);
        replay_until(*revised, mesh, continuous, revised->phases.size());
        check(snapshot(*revised, amended) == snapshot(*revised, continuous),
              "edited calendar equals continuous replay");
    }
}

void rewriting_completed_work_is_rejected() {
    const auto original = specimen();
    const std::size_t completed = 1;
    const auto expect_rejection = [&](Plan edited, const std::string& diagnostic) {
        validate_plan(edited);
        rejects([&] { validate_amendment(original, edited, completed); }, diagnostic);
    };
    auto sneak = specimen();
    sneak.phases[0].sources[0] += 1;
    expect_rejection(sneak, "rewrites completed phase ramp");
    sneak = specimen();
    sneak.phases[0].duration += 500;
    expect_rejection(sneak, "rewrites completed phase ramp");
    sneak = specimen();
    sneak.phases[0].boundaries[2] = {BoundaryKind::flux, 9, 0};
    expect_rejection(sneak, "rewrites completed phase ramp");
    sneak = specimen();
    sneak.phases[0].name = "ramp_early";
    expect_rejection(sneak, "rewrites completed phase ramp");
    sneak = specimen();
    sneak.zones[0].kx += 1;
    expect_rejection(sneak, "zone materials");
    sneak = specimen();
    sneak.zones[1].limit += 1;
    expect_rejection(sneak, "zone materials");
    sneak = specimen();
    sneak.grid.width += 0.5;
    expect_rejection(sneak, "mesh geometry");
    sneak = specimen();
    sneak.step += 1;
    expect_rejection(sneak, "time step");
    sneak = specimen();
    sneak.patches[0].name = "west_wall";
    expect_rejection(sneak, "boundary patches");
    rejects([&] { validate_amendment(original, original, original.phases.size() + 1); },
            "outside the original calendar");
}

void historical_frontier_moves_with_the_checkpoint() {
    const auto original = specimen();
    auto edited = specimen();
    edited.phases[1].duration += 500;
    validate_plan(edited);
    validate_amendment(original, edited, 1);
    rejects([&] { validate_amendment(original, edited, 2); }, "rewrites completed phase hold");

    auto truncated = specimen();
    truncated.phases = {truncated.phases[0]};
    validate_plan(truncated);
    rejects([&] { validate_amendment(original, truncated, 2); }, "drops completed phase hold");

    auto retimed = specimen();
    retimed.phases[2].duration = 700;
    validate_plan(retimed);
    validate_amendment(original, retimed, 2);
}

void repeated_rescheduling_verifies_continuous_provenance() {
    const auto original = specimen();
    const auto mesh = build_mesh(original);
    auto state = start(original);
    replay_until(original, mesh, state, find_stop(original, "ramp"));

    // First reschedule: extend the hold, then run it to its end.
    const auto second = rescheduled();
    amend_plan(original, second, state);
    replay_until(second, mesh, state, find_stop(second, "hold"));
    const auto sealed_second = snapshot(second, state);
    const auto sealed_ramp = state.history[0];
    const auto sealed_hold = state.history[1];

    // The new checkpoint belongs to the rescheduled plan; presenting the
    // superseded original as the base breaks the chain and is refused.
    rejects([&] { restore(original, mesh, sealed_second); }, "different plan");

    // Second reschedule from the actual base: shorten the cooling.
    auto third = rescheduled();
    third.identity = 0x1003;
    third.phases[2].duration = 900;
    third.phases[2].boundaries[0] = {BoundaryKind::temperature, 287, 0};
    validate_plan(third);
    auto continued = restore(second, mesh, sealed_second);
    amend_plan(second, third, continued);
    replay_until(third, mesh, continued, third.phases.size());

    auto continuous = start(third);
    replay_until(third, mesh, continuous, third.phases.size());
    check(snapshot(third, continued) == snapshot(third, continuous),
          "second reschedule equals continuous replay");
    expect_same_frame(sealed_ramp, continued.history[0], "ramp after second reschedule");
    expect_same_frame(sealed_hold, continued.history[1], "hold after second reschedule");
}

void rejected_amendment_leaves_the_run_continuable() {
    const auto original = specimen();
    const auto mesh = build_mesh(original);
    auto state = start(original);
    replay_until(original, mesh, state, find_stop(original, "ramp"));
    const auto sealed = snapshot(original, state);

    auto sneak = specimen();
    sneak.phases[0].sources[0] += 1;
    validate_plan(sneak);
    rejects([&] { amend_plan(original, sneak, state); }, "rewrites completed phase ramp");
    check(snapshot(original, state) == sealed, "rejected amendment leaves the state intact");
    replay_until(original, mesh, state, original.phases.size());
    auto direct = start(original);
    replay_until(original, mesh, direct, original.phases.size());
    check(snapshot(original, state) == snapshot(original, direct),
          "run continues under the original plan after a rejected amendment");
}

}

int main() {
    return fixture::run([] {
        legal_reschedule_keeps_history_and_matches_continuous_replay();
        future_phases_can_be_added_or_removed();
        rewriting_completed_work_is_rejected();
        historical_frontier_moves_with_the_checkpoint();
        repeated_rescheduling_verifies_continuous_provenance();
        rejected_amendment_leaves_the_run_continuable();
    });
}
