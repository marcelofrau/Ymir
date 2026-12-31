#include <catch2/catch_test_macros.hpp>

#include <platform/uwp/protocol_parse.hpp>

using platform::uwp::protocol::IsValidLaunchUri;
using platform::uwp::protocol::ParseProtocolCommandLine;

TEST_CASE("ParseProtocolCommandLine extracts quoted and unquoted disc paths", "[uwp][protocol]") {
    CHECK(ParseProtocolCommandLine(R"(ymir.exe "E:\Games\Saturn\Panzer Dragoon Saga (USA) (Disc 1).chd")") ==
          R"(E:\Games\Saturn\Panzer Dragoon Saga (USA) (Disc 1).chd)");
    CHECK(ParseProtocolCommandLine(R"(Ymir-SDL3.EXE "D:\Saturn\NiGHTS into Dreams.cue")") ==
          R"(D:\Saturn\NiGHTS into Dreams.cue)");
    CHECK(ParseProtocolCommandLine(R"(ymir-sdl3 "E:\Saturn\Daytona USA.chd")") ==
          R"(E:\Saturn\Daytona USA.chd)");
    CHECK(ParseProtocolCommandLine(R"(ymir E:\Saturn\SegaRally.chd)") == R"(E:\Saturn\SegaRally.chd)");
    CHECK(ParseProtocolCommandLine(R"("E:\Games\Virtua Fighter 2.chd")") == R"(E:\Games\Virtua Fighter 2.chd)");
    CHECK(ParseProtocolCommandLine(R"(E:\Games\Nights\Disc 1.chd)") == R"(E:\Games\Nights\Disc 1.chd)");
}

TEST_CASE("ParseProtocolCommandLine handles explicit flags, profile options, and --", "[uwp][protocol]") {
    CHECK(ParseProtocolCommandLine(R"(ymir.exe -d "E:\Games\Radiant Silvergun.chd")") ==
          R"(E:\Games\Radiant Silvergun.chd)");
    CHECK(ParseProtocolCommandLine(R"(ymir.exe --disc "E:\Games\Guardian Heroes.cue")") ==
          R"(E:\Games\Guardian Heroes.cue)");
    CHECK(ParseProtocolCommandLine(R"(ymir.exe --disc="E:\Games\Shining Force III.chd")") ==
          R"(E:\Games\Shining Force III.chd)");
    CHECK(ParseProtocolCommandLine(R"(ymir.exe --disc=E:\Games\SF3.chd)") == R"(E:\Games\SF3.chd)");
    CHECK(ParseProtocolCommandLine(R"(ymir.exe -e "E:\Games\Homebrew.elf")") == R"(E:\Games\Homebrew.elf)");
    CHECK(ParseProtocolCommandLine(R"(ymir.exe --exec=E:\Games\Demo.elf)") == R"(E:\Games\Demo.elf)");
    CHECK(ParseProtocolCommandLine(R"(ymir.exe -p "D:\Profiles\Xbox" -f "E:\Games\Dragon Force.chd")") ==
          R"(E:\Games\Dragon Force.chd)");
    CHECK(ParseProtocolCommandLine(R"(ymir.exe --profile D:\P -- -odd-name.chd)") == "-odd-name.chd");
}

TEST_CASE("ParseProtocolCommandLine rejects empty, flags-only, and NUL inputs", "[uwp][protocol]") {
    CHECK(ParseProtocolCommandLine("").empty());
    CHECK(ParseProtocolCommandLine("   ").empty());
    CHECK(ParseProtocolCommandLine("ymir.exe").empty());
    CHECK(ParseProtocolCommandLine("ymir.exe -d").empty());
    CHECK(ParseProtocolCommandLine("ymir.exe --fullscreen -p D:\\Profile").empty());
    const std::string withNul = std::string{"ymir.exe \"E:\\a.chd\""} + '\0' + "x";
    CHECK(ParseProtocolCommandLine(withNul).empty());
}

TEST_CASE("IsValidLaunchUri validates RFC 3986 schemes and rejects control characters", "[uwp][protocol]") {
    CHECK(IsValidLaunchUri("retropass:"));
    CHECK(IsValidLaunchUri("launchpass://return?status=ok"));
    CHECK(IsValidLaunchUri("es-de.v2+xbox:resume"));
    CHECK_FALSE(IsValidLaunchUri(""));
    CHECK_FALSE(IsValidLaunchUri(":missing-scheme"));
    CHECK_FALSE(IsValidLaunchUri("no-colon"));
    CHECK_FALSE(IsValidLaunchUri("1digit:bad"));
    CHECK_FALSE(IsValidLaunchUri("bad_underscore:nope"));
    CHECK_FALSE(IsValidLaunchUri("retropass:has space"));
    CHECK_FALSE(IsValidLaunchUri("retropass:\nnewline"));
    CHECK_FALSE(IsValidLaunchUri(std::string{"retropass:"} + char(0x7F)));
}
