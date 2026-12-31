#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <platform/uwp/shell/cover_cache_helpers.hpp>

using Catch::Approx;
using namespace platform::uwp::shell::cover_helpers;

TEST_CASE("SanitizeFilename replaces forbidden characters and trims trailing dots/spaces", "[shell][cover]") {
    CHECK(SanitizeFilename("NiGHTS: Into Dreams?") == "NiGHTS_ Into Dreams_");
    CHECK(SanitizeFilename("a<b>c/d\\e|f*g\"h") == "a_b_c_d_e_f_g_h");
    CHECK(SanitizeFilename("Title...  ") == "Title");
    CHECK(SanitizeFilename("   ...") == "cover");
    CHECK(SanitizeFilename("") == "cover");
}

TEST_CASE("CleanGameTitle strips tags and smart-cases ALL-CAPS Saturn titles", "[shell][cover]") {
    CHECK(CleanGameTitle("PANZER DRAGOON II ZWEI (USA) (Disc 1) [!]") == "Panzer Dragoon II Zwei");
    CHECK(CleanGameTitle("VIRTUA FIGHTER 2 (USA)") == "Virtua Fighter 2");
    CHECK(CleanGameTitle("DAYTONA USA - CHAMPIONSHIP CIRCUIT EDITION") ==
          "Daytona USA - Championship Circuit Edition");
    CHECK(CleanGameTitle("SONIC_3D_BLAST_(USA) - ") == "Sonic 3D Blast");
    CHECK(CleanGameTitle("NiGHTS into Dreams... (USA)") == "NiGHTS into Dreams...");
}

TEST_CASE("NormalizeForMatch unifies Roman numerals, contractions, and leading/trailing 'The'", "[shell][cover]") {
    std::vector<std::string> tokensA;
    std::vector<std::string> tokensB;
    const std::string a = NormalizeForMatch("The Legend of Virtua Fighter II", tokensA);
    const std::string b = NormalizeForMatch("Legend of Virtua Fighter 2, The", tokensB);
    CHECK(a == "legend of virtua fighter 2");
    CHECK(a == b);
    CHECK(tokensA == tokensB);

    std::vector<std::string> tokensC;
    CHECK(NormalizeForMatch("Dungeons and Dragons III: Saturn's IV VI VII VIII", tokensC) ==
          "dungeons dragons 3 saturns 4 6 7 8");
}

TEST_CASE("ParseFilenameTags and RegionMaskFromHeader detect regions, discs, and specials", "[shell][cover]") {
    std::uint8_t region = 0;
    int disc = 0;
    bool special = false;

    ParseFilenameTags("Panzer Dragoon Saga (USA) (Disc 3).chd", region, disc, special);
    CHECK(region == kRegUSA);
    CHECK(disc == 3);
    CHECK_FALSE(special);

    ParseFilenameTags("Nights (Europe) (Japan) (Demo).cue", region, disc, special);
    CHECK(region == (kRegEurope | kRegJapan));
    CHECK(disc == 0);
    CHECK(special);

    ParseFilenameTags("Game (Asia) (World) (Taikenban) (Unclosed", region, disc, special);
    CHECK(region == (kRegAsia | kRegWorld));
    CHECK(special);

    CHECK(RegionMaskFromHeader("U") == kRegUSA);
    CHECK(RegionMaskFromHeader("B") == kRegUSA);
    CHECK(RegionMaskFromHeader("JE") == (kRegJapan | kRegEurope));
    CHECK(RegionMaskFromHeader("TAK") == kRegAsia);
    CHECK(RegionMaskFromHeader("") == 0);
}

TEST_CASE("ComputeTitleSimilarity scores exact, containment, compact, and unrelated titles", "[shell][cover]") {
    std::vector<std::string> t1, t2;
    const std::string n1 = NormalizeForMatch("Virtua Fighter 2", t1);
    const std::string n2 = NormalizeForMatch("Virtua Fighter II", t2);
    CHECK(ComputeTitleSimilarity(n1, t1, n2, t2) == Approx(100.0));

    // Containment: short title inside subtitled release
    const std::string nShort = NormalizeForMatch("Panzer Dragoon", t1);
    const std::string nSub = NormalizeForMatch("Panzer Dragoon Orta Edition", t2);
    CHECK(ComputeTitleSimilarity(nShort, t1, nSub, t2) >= 72.0);
    CHECK(ComputeTitleSimilarity(nSub, t2, nShort, t1) >= 40.0);

    // Compact match ("BioHazard" vs "Bio Hazard")
    const std::string nCompA = NormalizeForMatch("BioHazard", t1);
    const std::string nCompB = NormalizeForMatch("Bio Hazard", t2);
    CHECK(ComputeTitleSimilarity(nCompA, t1, nCompB, t2) >= 98.0);

    // Substring compact match
    const std::string nSubA = NormalizeForMatch("ShiningForce", t1);
    const std::string nSubB = NormalizeForMatch("ShiningForceIII", t2);
    CHECK(ComputeTitleSimilarity(nSubA, t1, nSubB, t2) >= 70.0);

    // Empty inputs yield 0
    CHECK(ComputeTitleSimilarity("", {}, n1, t1) == Approx(0.0));
}

TEST_CASE("Libretro naming, URL encoding, and generic Wikipedia filter behave as expected", "[shell][cover]") {
    CHECK(ToLibretroName("Dungeons & Dragons: Shadow/Over*Mystara") == "Dungeons _ Dragons_ Shadow_Over_Mystara");
    CHECK(UrlEncode("Virtua Fighter 2 (USA).png") == "Virtua%20Fighter%202%20%28USA%29.png");
    CHECK(UrlEncode("abc-123_4.5~") == "abc-123_4.5~");

    CHECK(IsGenericWikipediaArticle("Sega Saturn"));
    CHECK(IsGenericWikipediaArticle("List of Sega Saturn games"));
    CHECK(IsGenericWikipediaArticle("Category:Sega Saturn"));
    CHECK(IsGenericWikipediaArticle("Daytona (disambiguation)"));
    CHECK_FALSE(IsGenericWikipediaArticle("Panzer Dragoon Saga"));
}
