// Function coverage is available only when the module table provides its
// instrumentation. Native .sf3 modules intentionally have no such counters.
#pragma once
#include "saturn/sh2.h"

inline bool sh2_coverage_available(const SH2Module* const* modules, int count) {
    if (!modules || count <= 0) return false;
    bool any = false;
    for (int i = 0; i < count; ++i) {
        const SH2Module* m = modules[i];
        if (!m) return false;
        if (!m->nfuncs) continue;
        if (!m->name || !*m->name || !m->funcs || !m->sizes || !m->ran) return false;
        any = true;
    }
    return any;
}
