#pragma once

/**
@file
@brief Persistent configuration of the Xbox shell.

The shell keeps its own small `shell.toml` in the profile root instead of adding fields to `app::Settings`. The
desktop settings code is one of the busiest areas upstream, and keeping the shell out of it keeps the fork easy to
rebase.
*/

#include <filesystem>
#include <vector>

namespace platform::uwp::shell {

/// @brief Which user interface the app shows on the console.
enum class UIMode {
    Shell,   // the gamepad-first shell
    Desktop, // the original desktop ImGui interface, kept as an advanced mode
};

/// @brief Texture scaling filter used for the emulated Saturn framebuffer on Xbox.
enum class ScalingFilter {
    Sharp,    // Ymir default: integer nearest upscale + linear final blit (or sharp-bilinear in CRT shader)
    Nearest,  // Pure nearest-neighbor (raw sharp pixels, zero blur)
    Bilinear, // Classic smooth bilinear interpolation
};

/// @brief Lightweight single-pass CRT shader preset for the emulated Saturn display.
enum class CrtFilterMode {
    Off,       // Standard blit shader (no CRT post-processing)
    Scanlines, // Crisp 240p horizontal scanlines only, flat screen
    Subtle,    // Light scanlines + gentle aperture grille + subtle vignette, flat screen
    Classic,   // 90s consumer CRT TV: subtle curvature, beam-bloom scanlines, slot mask, vignette
    Arcade,    // PVM / arcade monitor: punchy scanlines, aperture grille, slight curvature
};

/// @brief Phosphor shadow-mask pattern used when the CRT shader is active.
enum class CrtMaskType {
    Off,
    ApertureGrille,
    SlotMask,
};

/// @brief Settings of the shell, persisted in `<profile>/shell.toml`.
struct ShellConfig {
    /// @brief The interface to show.
    UIMode mode = UIMode::Shell;

    /// @brief Fraction of the screen kept free on each side for TV overscan.
    float safeArea = 0.05f;

    /// @brief Whether the background music plays on the shell screens.
    bool musicEnabled = true;

    /// @brief Background music volume, in [0, 1].
    float musicVolume = 0.5f;

    /// @brief Whether the background music tracks play in random order. Defaults to sequential playback.
    bool musicShuffle = false;

    /// @brief The folders the game library is scanned from, added by the user with the folder picker.
    std::vector<std::filesystem::path> libraryFolders;

    /// @brief Whether the faint CRT scanlines are drawn over the shell.
    bool scanlines = true;

    /// @brief Whether the initial Welcome / Setup Wizard has been completed.
    bool wizardCompleted = false;

    /// @brief Scaling filter for the emulated Saturn picture (`Sharp`, `Nearest`, `Bilinear`).
    ScalingFilter scalingFilter = ScalingFilter::Sharp;

    /// @brief Active CRT shader preset (`Off` disables the CRT pass completely).
    CrtFilterMode crtMode = CrtFilterMode::Off;

    /// @brief CRT scanline darkness / beam contrast in [0, 1].
    float crtScanlineStrength = 0.50f;

    /// @brief CRT barrel curvature amount in [0, 1] (`0` = flat).
    float crtCurvature = 0.0f;

    /// @brief Phosphor mask pattern (`Off`, `ApertureGrille`, `SlotMask`).
    CrtMaskType crtMaskType = CrtMaskType::Off;

    /// @brief Phosphor mask intensity in [0, 1].
    float crtMaskStrength = 0.35f;

    /// @brief CRT corner vignette intensity in [0, 1].
    float crtVignette = 0.30f;

    /// @brief Selects a CRT preset and populates tuned defaults for its knobs (keeping custom values when turning Off).
    void ApplyCrtPreset(CrtFilterMode preset);

    /// @brief Loads the configuration. Missing or invalid files and fields fall back to the defaults.
    /// @param[in] path the path to `shell.toml`
    /// @return `true` if the file existed and was parsed, `false` if the defaults were used
    bool Load(const std::filesystem::path &path);

    /// @brief Saves the configuration.
    /// @param[in] path the path to `shell.toml`
    /// @return `true` on success, `false` if the file could not be written
    bool Save(const std::filesystem::path &path) const;
};

} // namespace platform::uwp::shell
