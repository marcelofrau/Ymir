#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <platform/uwp/shell/audio_decoders.hpp>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using Catch::Approx;
using platform::uwp::shell::IsSupportedMusicExtension;
using platform::uwp::shell::OpenAudioDecoder;

namespace {

std::string MakePcm16Wav(uint16_t channels, uint32_t sampleRate, const std::vector<int16_t> &samples) {
    const uint32_t dataSize = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
    const uint32_t riffSize = 36 + dataSize;
    const uint16_t bitsPerSample = 16;
    const uint16_t blockAlign = static_cast<uint16_t>(channels * (bitsPerSample / 8));
    const uint32_t byteRate = sampleRate * blockAlign;

    std::string out;
    auto pushU16 = [&](uint16_t v) {
        out.push_back(static_cast<char>(v & 0xFF));
        out.push_back(static_cast<char>((v >> 8) & 0xFF));
    };
    auto pushU32 = [&](uint32_t v) {
        out.push_back(static_cast<char>(v & 0xFF));
        out.push_back(static_cast<char>((v >> 8) & 0xFF));
        out.push_back(static_cast<char>((v >> 16) & 0xFF));
        out.push_back(static_cast<char>((v >> 24) & 0xFF));
    };

    out += "RIFF";
    pushU32(riffSize);
    out += "WAVE";
    out += "fmt ";
    pushU32(16);
    pushU16(1); // PCM
    pushU16(channels);
    pushU32(sampleRate);
    pushU32(byteRate);
    pushU16(blockAlign);
    pushU16(bitsPerSample);
    out += "data";
    pushU32(dataSize);
    for (int16_t s : samples) {
        pushU16(static_cast<uint16_t>(s));
    }
    return out;
}

} // namespace

TEST_CASE("IsSupportedMusicExtension recognizes music extensions case-insensitively", "[shell][audio]") {
    CHECK(IsSupportedMusicExtension(".ogg"));
    CHECK(IsSupportedMusicExtension(".OGG"));
    CHECK(IsSupportedMusicExtension(".mp3"));
    CHECK(IsSupportedMusicExtension(".FLAC"));
    CHECK(IsSupportedMusicExtension(".Wav"));
    CHECK_FALSE(IsSupportedMusicExtension(".chd"));
    CHECK_FALSE(IsSupportedMusicExtension("ogg"));
    CHECK_FALSE(IsSupportedMusicExtension(""));
}

TEST_CASE("OpenAudioDecoder decodes stereo, mono, and multi-channel WAV tracks to stereo float", "[shell][audio]") {
    // Stereo WAV
    auto stereoData = std::make_shared<std::string>(MakePcm16Wav(2, 48000, {16384, -16384, 32767, 0}));
    auto stereo = OpenAudioDecoder(stereoData, ".WAV");
    REQUIRE(stereo != nullptr);
    CHECK(stereo->SampleRate() == 48000);
    float buf[8] = {};
    CHECK(stereo->Read(buf, 4) == 2);
    CHECK(buf[0] == Approx(0.5f).margin(0.001));
    CHECK(buf[1] == Approx(-0.5f).margin(0.001));
    CHECK(buf[2] == Approx(1.0f).margin(0.001));
    CHECK(buf[3] == Approx(0.0f).margin(0.001));
    CHECK(stereo->Read(buf, 2) == 0);

    // Mono WAV duplicated to both channels
    auto monoData = std::make_shared<std::string>(MakePcm16Wav(1, 22050, {16384, -8192}));
    auto mono = OpenAudioDecoder(monoData, ".wav");
    REQUIRE(mono != nullptr);
    CHECK(mono->SampleRate() == 22050);
    CHECK(mono->Read(buf, 2) == 2);
    CHECK(buf[0] == Approx(0.5f).margin(0.001));
    CHECK(buf[1] == Approx(0.5f).margin(0.001));
    CHECK(buf[2] == Approx(-0.25f).margin(0.001));
    CHECK(buf[3] == Approx(-0.25f).margin(0.001));

    // 3-channel WAV keeps first two channels
    auto triData = std::make_shared<std::string>(MakePcm16Wav(3, 44100, {8192, -16384, 32767}));
    auto tri = OpenAudioDecoder(triData, ".wav");
    REQUIRE(tri != nullptr);
    CHECK(tri->Read(buf, 2) == 1);
    CHECK(buf[0] == Approx(0.25f).margin(0.001));
    CHECK(buf[1] == Approx(-0.5f).margin(0.001));
}

TEST_CASE("OpenAudioDecoder rejects null, empty, unsupported, and corrupt inputs cleanly", "[shell][audio]") {
    CHECK(OpenAudioDecoder(nullptr, ".wav") == nullptr);
    auto empty = std::make_shared<std::string>();
    CHECK(OpenAudioDecoder(empty, ".wav") == nullptr);
    auto garbage = std::make_shared<std::string>("not valid audio bytes at all");
    CHECK(OpenAudioDecoder(garbage, ".wav") == nullptr);
    CHECK(OpenAudioDecoder(garbage, ".ogg") == nullptr);
    CHECK(OpenAudioDecoder(garbage, ".flac") == nullptr);
    CHECK(OpenAudioDecoder(garbage, ".mp3") == nullptr);
    CHECK(OpenAudioDecoder(garbage, ".txt") == nullptr);
}
