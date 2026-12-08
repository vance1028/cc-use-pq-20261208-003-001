#include "plans/amend.hpp"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace thermal {
namespace {

bool same_grid(const Grid& a, const Grid& b) {
    return a.nx == b.nx && a.ny == b.ny && a.width == b.width && a.height == b.height &&
           a.depth == b.depth;
}

bool same_zone(const Zone& a, const Zone& b) {
    return a.name == b.name && a.x0 == b.x0 && a.x1 == b.x1 && a.y0 == b.y0 && a.y1 == b.y1 &&
           a.kx == b.kx && a.ky == b.ky && a.capacity == b.capacity && a.initial == b.initial &&
           a.limit == b.limit;
}

bool same_patch(const Patch& a, const Patch& b) {
    return a.name == b.name && a.side == b.side && a.begin == b.begin && a.end == b.end;
}

bool same_boundary(const Boundary& a, const Boundary& b) {
    return a.kind == b.kind && a.value == b.value && a.coefficient == b.coefficient;
}

bool same_phase(const Phase& a, const Phase& b) {
    return a.name == b.name && a.duration == b.duration && a.sources == b.sources &&
           a.boundaries.size() == b.boundaries.size() &&
           std::equal(a.boundaries.begin(), a.boundaries.end(), b.boundaries.begin(), same_boundary);
}

template<typename Record>
bool same_set(const std::vector<Record>& a, const std::vector<Record>& b,
              bool (*same)(const Record&, const Record&)) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), same);
}

}

void validate_amendment(const Plan& original, const Plan& revised, std::size_t completed) {
    if (completed > original.phases.size()) {
        throw std::runtime_error("amendment cursor is outside the original calendar");
    }
    if (!same_grid(original.grid, revised.grid)) {
        throw std::runtime_error("amendment changes the mesh geometry");
    }
    if (original.step != revised.step) {
        throw std::runtime_error("amendment changes the time step");
    }
    if (!same_set(original.zones, revised.zones, &same_zone)) {
        throw std::runtime_error("amendment changes zone materials");
    }
    if (!same_set(original.patches, revised.patches, &same_patch)) {
        throw std::runtime_error("amendment changes boundary patches");
    }
    if (revised.phases.size() < completed) {
        throw std::runtime_error("amendment drops completed phase " +
                                 original.phases[revised.phases.size()].name);
    }
    for (std::size_t p = 0; p < completed; ++p) {
        if (!same_phase(original.phases[p], revised.phases[p])) {
            throw std::runtime_error("amendment rewrites completed phase " +
                                     original.phases[p].name);
        }
    }
}

}
