#include "shell_config.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <fstream>
#include <string>
#include <system_error>

namespace platform::uwp::shell {

namespace {

    constexpr std::string_view kModeShell = "Shell";
    constexpr std::string_view kModeDesktop = "Desktop";

    std::string_view ScalingFilterToString(ScalingFilter filter) {
        switch (filter) {
        case ScalingFilter::Sharp: return "Sharp";
        case ScalingFilter::Nearest: return "Nearest";
        case ScalingFilter::Bilinear: return "Bilinear";
        }
        return "Sharp";
    }

    ScalingFilter ScalingFilterFromString(std::string_view value) {
        if (value == "Nearest") {
            return ScalingFilter::Nearest;
        }
        if (value == "Bilinear") {
            return ScalingFilter::Bilinear;
        }
        return ScalingFilter::Sharp;
    }

    std::string_view CrtModeToString(CrtFilterMode mode) {
        switch (mode) {
        case CrtFilterMode::Off: return "Off";
        case CrtFilterMode::Scanlines: return "Scanlines";
        case CrtFilterMode::Subtle: return "Subtle";
        case CrtFilterMode::Classic: return "Classic";
        case CrtFilterMode::Arcade: return "Arcade";
        }
        return "Off";
    }

    CrtFilterMode CrtModeFromString(std::string_view value) {
        if (value == "Scanlines") {
            return CrtFilterMode::Scanlines;
        }
        if (value == "Subtle") {
            return CrtFilterMode::Subtle;
        }
        if (value == "Classic") {
            return CrtFilterMode::Classic;
        }
        if (value == "Arcade") {
            return CrtFilterMode::Arcade;
        }
        return CrtFilterMode::Off;
    }

    std::string_view CrtMaskToString(CrtMaskType mask) {
        switch (mask) {
        case CrtMaskType::Off: return "Off";
        case CrtMaskType::ApertureGrille: return "ApertureGrille";
        case CrtMaskType::SlotMask: return "SlotMask";
        }
        return "Off";
    }

    CrtMaskType CrtMaskFromString(std::string_view value) {
        if (value == "ApertureGrille") {
            return CrtMaskType::ApertureGrille;
        }
        if (value == "SlotMask") {
            return CrtMaskType::SlotMask;
        }
        return CrtMaskType::Off;
    }

} // namespace

void ShellConfig::ApplyCrtPreset(CrtFilterMode preset) {
    crtMode = preset;
    switch (preset) {
    case CrtFilterMode::Off: break;
    case CrtFilterMode::Scanlines:
        crtScanlineStrength = 0.50f;
        crtCurvature = 0.0f;
        crtMaskType = CrtMaskType::Off;
        crtMaskStrength = 0.0f;
        crtVignette = 0.0f;
        break;
    case CrtFilterMode::Subtle:
        crtScanlineStrength = 0.40f;
        crtCurvature = 0.0f;
        crtMaskType = CrtMaskType::ApertureGrille;
        crtMaskStrength = 0.25f;
        crtVignette = 0.25f;
        break;
    case CrtFilterMode::Classic:
        crtScanlineStrength = 0.55f;
        crtCurvature = 0.50f;
        crtMaskType = CrtMaskType::SlotMask;
        crtMaskStrength = 0.35f;
        crtVignette = 0.45f;
        break;
    case CrtFilterMode::Arcade:
        crtScanlineStrength = 0.70f;
        crtCurvature = 0.20f;
        crtMaskType = CrtMaskType::ApertureGrille;
        crtMaskStrength = 0.45f;
        crtVignette = 0.30f;
        break;
    }
}

bool ShellConfig::Load(const std::filesystem::path &path) {
    *this = ShellConfig{};

    std::error_code error{};
    if (!std::filesystem::is_regular_file(path, error)) {
        return false;
    }

    auto parseResult = toml::parse_file(path.native());
    if (parseResult.failed()) {
        return false;
    }
    auto &data = parseResult.table();

    if (auto opt = data["Shell"]["Mode"].value<std::string>()) {
        mode = *opt == kModeDesktop ? UIMode::Desktop : UIMode::Shell;
    }
    if (auto opt = data["Shell"]["SafeArea"].value<double>()) {
        safeArea = std::clamp(static_cast<float>(*opt), 0.0f, 0.25f);
    }
    if (auto opt = data["Music"]["Enabled"].value<bool>()) {
        musicEnabled = *opt;
    }
    if (auto opt = data["Music"]["Volume"].value<double>()) {
        musicVolume = std::clamp(static_cast<float>(*opt), 0.0f, 1.0f);
    }
    if (auto opt = data["Music"]["ShuffleTracks"].value<bool>()) {
        musicShuffle = *opt;
    }
    if (auto opt = data["Shell"]["Scanlines"].value<bool>()) {
        scanlines = *opt;
    }
    if (auto opt = data["Shell"]["WizardCompleted"].value<bool>()) {
        wizardCompleted = *opt;
    }
    if (const toml::array *folders = data["Library"]["Folders"].as_array()) {
        for (const toml::node &node : *folders) {
            if (auto folder = node.value<std::string>(); folder && !folder->empty()) {
                libraryFolders.emplace_back(std::u8string{folder->begin(), folder->end()});
            }
        }
    }
    if (!data["Shell"]["WizardCompleted"].is_boolean() && !libraryFolders.empty()) {
        wizardCompleted = true;
    }
    if (auto opt = data["Video"]["ScalingFilter"].value<std::string>()) {
        scalingFilter = ScalingFilterFromString(*opt);
    }
    if (auto opt = data["Video"]["CrtMode"].value<std::string>()) {
        ApplyCrtPreset(CrtModeFromString(*opt));
    }
    if (auto opt = data["Video"]["CrtScanlineStrength"].value<double>()) {
        crtScanlineStrength = std::clamp(static_cast<float>(*opt), 0.0f, 1.0f);
    }
    if (auto opt = data["Video"]["CrtCurvature"].value<double>()) {
        crtCurvature = std::clamp(static_cast<float>(*opt), 0.0f, 1.0f);
    }
    if (auto opt = data["Video"]["CrtMaskType"].value<std::string>()) {
        crtMaskType = CrtMaskFromString(*opt);
    }
    if (auto opt = data["Video"]["CrtMaskStrength"].value<double>()) {
        crtMaskStrength = std::clamp(static_cast<float>(*opt), 0.0f, 1.0f);
    }
    if (auto opt = data["Video"]["CrtVignette"].value<double>()) {
        crtVignette = std::clamp(static_cast<float>(*opt), 0.0f, 1.0f);
    }
    return true;
}

bool ShellConfig::Save(const std::filesystem::path &path) const {
    toml::table shellTbl{
        {"Mode", std::string{mode == UIMode::Desktop ? kModeDesktop : kModeShell}},
        {"SafeArea", static_cast<double>(safeArea)},
        {"Scanlines", scanlines},
        {"WizardCompleted", wizardCompleted},
    };
    toml::table musicTbl{
        {"Enabled", musicEnabled},
        {"Volume", static_cast<double>(musicVolume)},
        {"ShuffleTracks", musicShuffle},
    };
    toml::table videoTbl{
        {"ScalingFilter", std::string{ScalingFilterToString(scalingFilter)}},
        {"CrtMode", std::string{CrtModeToString(crtMode)}},
        {"CrtScanlineStrength", static_cast<double>(crtScanlineStrength)},
        {"CrtCurvature", static_cast<double>(crtCurvature)},
        {"CrtMaskType", std::string{CrtMaskToString(crtMaskType)}},
        {"CrtMaskStrength", static_cast<double>(crtMaskStrength)},
        {"CrtVignette", static_cast<double>(crtVignette)},
    };
    toml::array folders;
    for (const std::filesystem::path &folder : libraryFolders) {
        const std::u8string text = folder.u8string();
        folders.push_back(std::string{text.begin(), text.end()});
    }
    toml::table libraryTbl{{"Folders", std::move(folders)}};
    toml::table tbl{
        {"Shell", std::move(shellTbl)},
        {"Music", std::move(musicTbl)},
        {"Video", std::move(videoTbl)},
        {"Library", std::move(libraryTbl)},
    };

    std::ofstream out{path, std::ios::binary | std::ios::trunc};
    if (!out) {
        return false;
    }
    out << tbl;
    return static_cast<bool>(out);
}

} // namespace platform::uwp::shell
