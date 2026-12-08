#pragma once

#include "plans/plan.hpp"

namespace thermal {

// A reschedule may only rewrite phases that have not started yet. The mesh,
// materials, step size and every completed phase record must match the plan
// the checkpoint was issued under, so historical heat and peak certificates
// stay valid. Phases at or after `completed` may change duration, sources and
// boundaries, and may be added or removed. Records compare exactly: any edit
// to a sealed record, however small, refuses the amendment. Throws
// std::runtime_error naming the first conflict.
void validate_amendment(const Plan& original, const Plan& revised, std::size_t completed);

}
