# seqstream

Renders game music stored as sequences to PCM, behind a small C++ API (`include/seqstream.h`).

Version 0.1 plays DirectMusic segments (`.sgt`) with DLS level 1 banks, through FluidSynth.

## Build

Needs CMake 3.16, a C++17 compiler and FluidSynth 2.1 or later (2.5 or later avoids the glib
dependency). FluidSynth is found through its CMake package, else through pkg-config.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## Tool

```
seqstream_render [-dls BANK] [-gm BANK] [-bios HEBIOS] [-loops N] [-fade S] [-rate HZ] [-noreverb] [-max S] SONG OUT.wav
```

`-dls` gives the bank of the instruments, referenced by name or not (FF8.dls), `-gm` the one
searched for the instruments it does not have (Windows gm.dls). Like the Microsoft synth of FF8,
the GM instruments of a band without a reference come from the `-dls` bank when it has them.

The synth follows the Microsoft software synth (dmsynth.dll), checked on recordings of FF8 and FF7:
sample gains of the `wsmp` chunks, linear interpolation, its pan law, and its reverb, a Waves
SimpleVerb with the default settings applied to the whole stereo mix (CC91 and CC93 ignored). FF8
has the reverb; FF7, which plays its MIDI files through the default MIDI synth of Windows, does not.
Both games run that synth at 22050 Hz: `-rate 22050` gives the same bandwidth.

For FF7, play the files of the `midi` set (midi.lgp) with Windows gm.dls as `-dls` bank and
`-noreverb`.

## AKAO and PSF

With `SEQSTREAM_OPENPSF`, seqstream plays PSF songs (`.psf`, `.minipsf`, PSF2) and AKAO songs
(`.akaom`) with OpenPSF, found with `find_package` (set `CMAKE_PREFIX_PATH` to where it is
installed).

Through its API, these songs open from their path only (their `.akaoi` and `.psflib` are read next
to them), at their native rate (44100 Hz, PSF2 48000 Hz), with the length and fade of their tags
(`loop_count` -1 plays forever). PSF needs the BIOS of Highly Experimental first: `set_psf_bios()`
or `-bios`; AKAO songs do not.

## License

GNU General Public License version 3 or later, see `COPYING`.
