#pragma once
#include <rack.hpp>
#include <cstdint>
// Fixed-size, no allocations on the audio thread. Each ABC voice can carry up to 16 simultaneous pitches.
struct ABCVoiceFrame {
    uint32_t magic = 0x41424356;
    bool running = false;
    bool present[16] = {};
    int channels[16] = {};
    float pitch[16][16] = {};
    float gate[16][16] = {};
    // Optional quoted harmony, routed only to the final free output by the receiver.
    bool chordPresent = false;
    bool finalVoiceReserved = false;
    int chordChannels = 0;
    int chordEventIndex = -1;
    double chordPlaybackBeat = 0.0;
    float chordPitch[16] = {};
    float chordGate[16] = {};
};
