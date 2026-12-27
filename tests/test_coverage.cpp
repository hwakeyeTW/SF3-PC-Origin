#include "saturn/coverage.h"
#include <cstdio>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    const SH2FuncEntry funcs[] = {{0x06004000, nullptr}, {0x06004004, nullptr}};
    const uint16_t sizes[] = {5, 6};
    uint8_t ran[] = {0, 1};
    SH2Module valid{};
    valid.name = "TEST";
    valid.funcs = funcs;
    valid.nfuncs = 2;
    valid.sizes = sizes;
    valid.ran = ran;
    SH2Module empty{};
    SH2Module broken;
    const SH2Module* modules[] = {&valid, &empty};
    CHECK(sh2_coverage_available(modules, 2));
    CHECK(!sh2_coverage_available(nullptr, 2));
    CHECK(!sh2_coverage_available(modules, 0));
    CHECK(!sh2_coverage_available(modules, -1));
    modules[1] = nullptr;
    CHECK(!sh2_coverage_available(modules, 2));
    modules[1] = &broken;
    broken = valid; broken.name = nullptr;
    CHECK(!sh2_coverage_available(modules, 2));
    broken = valid; broken.name = "";
    CHECK(!sh2_coverage_available(modules, 2));
    broken = valid; broken.funcs = nullptr;
    CHECK(!sh2_coverage_available(modules, 2));
    broken = valid; broken.sizes = nullptr;
    CHECK(!sh2_coverage_available(modules, 2));
    broken = valid; broken.ran = nullptr;
    CHECK(!sh2_coverage_available(modules, 2));
    modules[0] = modules[1] = &empty;
    CHECK(!sh2_coverage_available(modules, 2));
    broken = valid;
    modules[1] = &broken;
    CHECK(sh2_coverage_available(modules, 2));
    std::puts("coverage capability: 12 checks passed (synthetic module tables only)");
    return 0;
}
