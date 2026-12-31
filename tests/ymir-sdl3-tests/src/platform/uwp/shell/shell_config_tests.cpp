#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <platform/uwp/shell/shell_config.hpp>

#include <filesystem>
#include <fstream>

using Catch::Approx;
using namespace platform::uwp::shell;

namespace {

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        path = std::filesystem::temp_directory_path() / "ymir-shell-config-test";
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

} // namespace

TEST_CASE("ShellConfig ApplyCrtPreset configures every preset and preserves values for Off", "[shell][config]") {
    ShellConfig cfg{};

    cfg.ApplyCrtPreset(CrtFilterMode::Scanlines);
    CHECK(cfg.crtMode == CrtFilterMode::Scanlines);
    CHECK(cfg.crtScanlineStrength == Approx(0.50f));
    CHECK(cfg.crtCurvature == Approx(0.0f));
    CHECK(cfg.crtMaskType == CrtMaskType::Off);

    cfg.ApplyCrtPreset(CrtFilterMode::Subtle);
    CHECK(cfg.crtMode == CrtFilterMode::Subtle);
    CHECK(cfg.crtMaskType == CrtMaskType::ApertureGrille);
    CHECK(cfg.crtMaskStrength == Approx(0.25f));

    cfg.ApplyCrtPreset(CrtFilterMode::Classic);
    CHECK(cfg.crtMode == CrtFilterMode::Classic);
    CHECK(cfg.crtCurvature == Approx(0.50f));
    CHECK(cfg.crtMaskType == CrtMaskType::SlotMask);
    CHECK(cfg.crtVignette == Approx(0.45f));

    cfg.ApplyCrtPreset(CrtFilterMode::Arcade);
    CHECK(cfg.crtMode == CrtFilterMode::Arcade);
    CHECK(cfg.crtScanlineStrength == Approx(0.70f));
    CHECK(cfg.crtMaskType == CrtMaskType::ApertureGrille);

    // Turning Off preserves the custom slider values
    cfg.ApplyCrtPreset(CrtFilterMode::Off);
    CHECK(cfg.crtMode == CrtFilterMode::Off);
    CHECK(cfg.crtScanlineStrength == Approx(0.70f));
}

TEST_CASE("ShellConfig Save and Load round-trip all fields", "[shell][config]") {
    TempDir tmp;
    const auto file = tmp.path / "shell.toml";

    ShellConfig saved{};
    saved.mode = UIMode::Desktop;
    saved.safeArea = 0.08f;
    saved.musicEnabled = false;
    saved.musicVolume = 0.75f;
    saved.musicShuffle = true;
    saved.scanlines = false;
    saved.wizardCompleted = true;
    saved.libraryFolders = {std::filesystem::path{"E:\\Games\\Saturn"}, std::filesystem::path{"D:\\ISOs"}};
    saved.scalingFilter = ScalingFilter::Nearest;
    saved.ApplyCrtPreset(CrtFilterMode::Classic);
    saved.crtVignette = 0.60f;

    REQUIRE(saved.Save(file));

    ShellConfig loaded{};
    REQUIRE(loaded.Load(file));
    CHECK(loaded.mode == UIMode::Desktop);
    CHECK(loaded.safeArea == Approx(0.08f));
    CHECK_FALSE(loaded.musicEnabled);
    CHECK(loaded.musicVolume == Approx(0.75f));
    CHECK(loaded.musicShuffle);
    CHECK_FALSE(loaded.scanlines);
    CHECK(loaded.wizardCompleted);
    REQUIRE(loaded.libraryFolders.size() == 2);
    CHECK(loaded.libraryFolders[0] == std::filesystem::path{"E:\\Games\\Saturn"});
    CHECK(loaded.libraryFolders[1] == std::filesystem::path{"D:\\ISOs"});
    CHECK(loaded.scalingFilter == ScalingFilter::Nearest);
    CHECK(loaded.crtMode == CrtFilterMode::Classic);
    CHECK(loaded.crtMaskType == CrtMaskType::SlotMask);
    CHECK(loaded.crtVignette == Approx(0.60f));
}

TEST_CASE("ShellConfig Load clamps out-of-range values, infers wizardCompleted, and handles errors", "[shell][config]") {
    TempDir tmp;

    // Missing file returns false with defaults
    ShellConfig cfg{};
    CHECK_FALSE(cfg.Load(tmp.path / "does-not-exist.toml"));
    CHECK(cfg.mode == UIMode::Shell);

    // Malformed TOML returns false with defaults
    const auto bad = tmp.path / "bad.toml";
    {
        std::ofstream out{bad};
        out << "[Shell\nMode = !!!";
    }
    CHECK_FALSE(cfg.Load(bad));

    // Legacy file with library folders but no WizardCompleted flag infers wizardCompleted = true,
    // and out-of-range numeric values are clamped.
    const auto legacy = tmp.path / "legacy.toml";
    {
        std::ofstream out{legacy};
        out << "[Shell]\nSafeArea = 0.99\n"
            << "[Music]\nVolume = -2.0\n"
            << "[Video]\nScalingFilter = \"Bilinear\"\nCrtMode = \"Arcade\"\n"
            << "CrtScanlineStrength = 5.0\nCrtCurvature = -1.0\n"
            << "CrtMaskType = \"SlotMask\"\nCrtMaskStrength = 2.0\nCrtVignette = -0.5\n"
            << "[Library]\nFolders = [\"\", \"E:/Saturn\"]\n";
    }
    REQUIRE(cfg.Load(legacy));
    CHECK(cfg.wizardCompleted);
    CHECK(cfg.safeArea == Approx(0.25f));
    CHECK(cfg.musicVolume == Approx(0.0f));
    CHECK(cfg.scalingFilter == ScalingFilter::Bilinear);
    CHECK(cfg.crtMode == CrtFilterMode::Arcade);
    CHECK(cfg.crtScanlineStrength == Approx(1.0f));
    CHECK(cfg.crtCurvature == Approx(0.0f));
    CHECK(cfg.crtMaskType == CrtMaskType::SlotMask);
    CHECK(cfg.crtMaskStrength == Approx(1.0f));
    CHECK(cfg.crtVignette == Approx(0.0f));
    REQUIRE(cfg.libraryFolders.size() == 1);
    CHECK(cfg.libraryFolders[0] == std::filesystem::path{"E:/Saturn"});
}
