// What the editor in the page and the plugin's module tell each other: they share no memory. Both are WebAssembly, so the
// structures are sent as they are.
#pragma once

#include "DistrhoPluginInfo.h"

#if ! DISTRHO_PLUGIN_WANT_DIRECT_ACCESS

#include <cstdint>
#include <string>
#include <vector>

namespace ninjas_link
{
enum Frame : uint8_t
{
    // to the page
    sampleBegin = 64, // SampleHeader, name
    sampleData,       // the waveform as the editor draws it: int16_t of one channel, in pieces
    program,          // uint32_t index, Program
    onsets,           // uint32_t for each
    status,           // Status
    note,             // int32_t slice: a key was pressed
    voices,           // Voice for each that sounds
    message,          // text: why the file isn't loaded
    // to the plugin
    fileBegin,        // uint32_t size, name
    fileData,         // in pieces
    slice,            // SliceRequest
    sliceCount        // int32_t: the editor has split or joined slices, their positions follow as a state
};

struct SampleHeader
{
    uint32_t frames, channels;
    float sampleRate;
    uint32_t longest; // seconds, if the sample is kept but too long for this sample rate, otherwise 0
};

struct Slice
{
    uint32_t sliceStart, sliceEnd;
    int32_t playmode;
};

struct Program
{
    int32_t slices = 1, currentSlice = 0;
    Slice a_slices[128] {};
    float Attack[128], Decay[128], Sustain[128], Release[128];

    Program()
    {
        for (int i = 0; i < 128; ++i)
        {
            Attack[i] = Decay[i] = Release[i] = 0.001f;
            Sustain[i] = 1.0f;
        }
    }
};

struct Status
{
    int32_t programNumber, reload; // reload: the plugin has changed the slices
};

struct Voice
{
    int32_t key, notenumber, playbackIndex;
    float adsr_gain;
};

struct SliceRequest
{
    int32_t slices, slicemode;
};

constexpr uint32_t maxFileSize = 64u << 20;
constexpr size_t pieceSize = 1u << 20;

/** The editor's copy of what it shows of the plugin, with the plugin's names. */
struct View
{
    struct ShownVoice
    {
        bool active = false;
        int notenumber = 0, playbackIndex = 0;
        struct { float adsr_gain = 0.0f; } adsr;
    };

    int programNumber = 0, sampleSize = 0, sampleChannels = 1;
    bool bypass = true;
    uint32_t longest = 0; // see SampleHeader
    std::string filepath;
    std::vector<short> waveform;
    std::vector<uint32_t> onsets;
    Program Programs[16];
    ShownVoice voices[128];
};
} // namespace ninjas_link

#endif
