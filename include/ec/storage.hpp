#pragma once

#include "ec/pipeline.hpp"

#include <cstdint>
#include <limits>
#include <utility>

using namespace ec;
using namespace ec::emcu;
using Kind = Storage::Kind;
using Size = std::uint64_t;

class LayoutPlanner
{
    const Program& program;
    const Analysis& analysis;
    Layout layout{};

    // Cursore relativo alla regione in corso: prima i dati, poi un frame
    // alla volta. Gli scope annidati non riusano gli slot nella v1.
    Size cursor = 0;

    void place(const Variable& var, Kind kind);
    void visit(StmtId id);

public:
    LayoutPlanner(const Program& p, const Analysis& a) : program(p), analysis(a) {}
    Layout run();
};