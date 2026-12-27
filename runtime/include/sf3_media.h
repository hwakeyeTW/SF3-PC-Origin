// Fixed, supported local-media identities. Explicit legacy CUE remains available.
#pragma once
#include <string>
#include <string_view>

namespace sf3_media {
struct Title {
    int scenario;
    const char *id, *product, *version, *title, *ip;
    const wchar_t* label;
};
inline constexpr Title titles[] = {
    {1, "sc1jp", "GS-9175", "V1.006", "Shining Force III Scenario 1 (Japan) GS-9175 V1.006",
     "GS-9175   V1.006", L"第一部　王都的巨神　日版 V1.006"},
    {2, "sc2jp", "GS-9188", "V1.003", "Shining Force III Scenario 2 (Japan) GS-9188 V1.003",
     "GS-9188   V1.003", L"第二部　被盯上的神子　日版 V1.003"},
    {3, "sc3jp", "GS-9203", "V1.001", "Shining Force III Scenario 3 (Japan) GS-9203 V1.001",
     "GS-9203   V1.001", L"第三部　冰壁的邪神宮　日版 V1.001"},
    {4, "scpjp", "6106979", "V1.000", "Shining Force III Premium Disc (Japan) 6106979 V1.000",
     "6106979   V1.000", L"特典光碟　Premium Disc　日版 V1.000"},
};
inline const Title* by_scenario(int scenario) {
    for (const auto& t : titles) if (scenario == t.scenario) return &t;
    return nullptr;
}
inline const Title* by_product(std::string_view product, std::string_view version) {
    for (const auto& t : titles) if (product == t.product && version == t.version) return &t;
    return nullptr;
}
inline bool matches(const Title& t, int scenario, std::string_view id, std::string_view product,
                    std::string_view version, std::string_view title) {
    return t.scenario == scenario && id == t.id && product == t.product && version == t.version &&
           title == t.title;
}
} // namespace sf3_media

// Validation includes the expected title (if supplied), media map, original IP
// and the sibling program's identity and SHA-256. No program is executed.
const sf3_media::Title* cdrom_validate_media(const std::string& media, const std::string& game,
                                            int expected_scenario = 0);
const sf3_media::Title* cdrom_validate_recompile(const std::string& live, const std::string& stage,
                                                int expected_scenario);
