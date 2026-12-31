# Ninjas 2

A WCLAP port of [Ninjas 2](https://github.com/clearly-broken-software/ninjas2) by Rob van den Berg, with widgets by Patrick Desaulniers
(GPL-3.0-or-later). It is not an official build. It is based on the original's newest commit, of which three changes came after the
release 0.2.0.

Build: `git submodule update --init`, in `dpf` the same for `dgl/src/pugl-upstream`, then `scripts/build-port.sh ../ninjas2` in
`circuit-forge`.

It is silent until a sample is loaded: the button to the right of the file name opens a file of the computer. It plays WAV, AIFF, FLAC,
Ogg Vorbis, MP3 and the other formats of libsndfile, except Opus. A file can have up to 64 MB and, once decoded, 67 million samples
(2^26) of all channels together, at its own rate and at the host's: 11:39 minutes of stereo at 48 kHz, 5:49 at 96 kHz. There is no sample
in it, and the original has no presets.

If the host changes to a rate at which the sample is too long, it is silent and the field with its name says so. The file, its slices and the
programs stay in the session, and it plays again as soon as the rate allows it.

## What works

Tried by script in the kit's test page, in Chromium and Firefox at 100 % and WebKit at 200 %: loading WAV, AIFF, FLAC, Ogg Vorbis and MP3,
files with a capital extension, spaces, a comma, `#` and 140 characters in their name, and at another sample rate; an empty, a cut and a
text file are refused and change nothing. Slicing evenly and at onsets, keys for the slices, the four play modes, the knobs, programs, the
keyboard on the screen, also when the mouse is released outside. Loading a session with the editor open, also while a key is held, and
after reopening. With the audio stopped by the host: loading a file and a session, slicing. Dragging the markers of the slices, at the top and
at the bottom, and splitting a slice by a double click. The file name's field says why a file is refused. A reset by the host ends
a held loop, closing the editor ends a key held on its keyboard.

`module.wasm`'s sources were compared with the original's, both built natively, in 48 renders of 12 s: three files, 44.1 and 48 kHz, eight
scenes with slices, play modes, envelopes and pitch bend. All are identical to the bit.

## What doesn't

- **A session holds the sample's file**, because a web page can't open it again by its path. Sessions with a long sample are large.
  Sessions of the original load, but hold only the path: the sample has to be chosen again.
- The original shows the path of the sample, this build its name.
- Ogg files with FLAC in them don't load, as in libsndfile itself.
- While the host has stopped the audio, it only hears with the next action in the editor that a loaded file is there to be saved.

Not tested: the page in a native host, touch.

## What was changed

- `dpf` is a newer DPF (d4c2ce6), because the old one can't draw with WebGL. The widgets are adapted to it and draw in the editor's
  context; before, each had one of its own, which browsers limit.
- The editor reads the plugin's memory in the original. Here the two are separate modules: `link.h` and `module.cpp` carry the sample, the programs
  and the voices between them.
- Decoding, resampling, slicing and the search for onsets happen beside the audio thread. It is silent for a block while a finished
  sample or program is copied. Before, a change of the sensitivity searched for onsets on the audio thread.
- After slicing at onsets the host and the editor get the number of slices that were found; the original left the parameter at the number
  asked for. The editor sends the number together with the request and not as a parameter, so that the two can't overtake each other.
- The length of a file is checked before it is decoded, and the message names the limit.
- Sessions and files are checked: values out of range, slices outside of the sample, damaged files. A file that can't be read leaves the
  loaded sample as it is; the original went silent.
- The play mode buttons act when pressed, not when a session sets them to 0.
- "All sound off" and "all notes off" work. The output is limited to 40 dB above full scale, which only damaged samples reach.
- libsndfile 1.2.2, libFLAC, libogg and libvorbis are submodules in `libraries`, in place of the original's older libsndfile.
- Left out: `Drumloop4.wav`, whose origin isn't known, and the unused font Dungeon, which isn't free.

New are this folder, the workflow, and a line in the README. The original's workflow is gone.
