// Host-test codec implementation unit used only by scripts/uwp/run-tests.ps1
// (in full CMake builds, dr_mp3 lives in ymir-core and dr_flac in libchdr).
#define DR_MP3_IMPLEMENTATION
#include <dr_libs/dr_mp3.h>
#define DR_FLAC_IMPLEMENTATION
#include <dr_libs/dr_flac.h>
