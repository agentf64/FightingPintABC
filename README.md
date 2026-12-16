# Fighting Pint ABC Sequencer - First playback milestone

This is a test build, not the completed ABC interpreter.

Implemented:
- 3 editable song tabs, saved in Rack patches
- ABC notes, octave marks, rests, explicit accidentals, major/minor key signatures, L: and Q: headers
- Chords (up to 16 output channels), (3 triplets, note-length multipliers
- V/oct pitch (C4=0V), 10V gates (90% note length), 10ms EOC on each completed song
- Play, stop, reset, next and previous via button and CV
- Internal tempo and optional 1 pulse-per-quarter-note clock, with play waiting for next rising clock edge
- Global repeat 2/3/4/infinite and next-song wrap

Not yet implemented or fully supported:
- Full ABC 2.1 compatibility, multiple independent voices, ties, broken rhythms, dotted notation, ABC repeat/ending semantics, editor popup
- Stable voice-to-polyphonic-channel allocation for complex overlapping voices
- Sample-accurate external clock transport/phase correction; tempo is estimated from clock pulses
- External-clock repeat/song transitions quantized to the next beat
- Inline key/tempo changes, advanced key modes and grace notes

The panel editor is still compact. For now, test simple melodies and bracketed chords.

## Build in MSYS2 MinGW64

    cd /c/dev/ABCSequencer
    make clean
    make -j4
    make install

The Makefile assumes RACK_DIR=../Rack-SDK. If your SDK differs, use RACK_DIR=... on each command.
Restart VCV Rack after installation.

## Test ABC

X:1
T:Test Melody
M:4/4
L:1/4
Q:1/4=120
K:C
C D E F | G A B c |
c B A G | F E D C |]

Connect V/OCT to oscillator pitch, GATE to an envelope, envelope to VCA, oscillator to VCA, and VCA to audio output. Press PLAY with CLOCK unpatched.
