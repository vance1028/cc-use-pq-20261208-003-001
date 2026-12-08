#pragma once

#include "audit/ledger.hpp"

namespace thermal {

struct ReplayState {
    std::size_t next_phase{};
    std::vector<double> field;
    std::vector<PhaseSummary> history;
};

ReplayState start(const Plan& plan);
void replay_until(const Plan& plan, const Mesh& mesh, ReplayState& state, std::size_t stop_after);
std::size_t find_stop(const Plan& plan, const std::string& phase);

// Verify a rescheduled plan against the phases this state has already
// completed. After it returns, continue the run with replay_until on the
// revised plan; the state and its history stay valid because sealed phases,
// geometry, materials and the step are identical between the two plans.
void amend_plan(const Plan& original, const Plan& revised, const ReplayState& state);

}
