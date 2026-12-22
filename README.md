# seqstream

Renders game music stored as sequences to PCM, behind a small C++ API (`include/seqstream.h`).

Compatible formats:
- .mid
- .sgt/.dls
- .akaom/.akaoi
- .psf/.psflib/.minipsf

## Build

Needs CMake, a C++17 compiler, FluidSynth 2.5+, openpsf 2+.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## Tool

```
seqstream_render [-dls BANK] [-bank BANK]... [-bios HEBIOS] [-loops N] [-fade S] [-rate HZ] [-tempo RATIO] [-noreverb] [-max S] SONG OUT.wav
```

`-dls` gives the collection that the segments refer to by name (FF8.dls), also the first bank;
each `-bank` adds one after it (Windows gm.dls). An instrument comes from the collection of its
band, else from the first bank that has it; a GS or XG variation found nowhere plays its GM
instrument, a missing drum kit the standard one. Like the Microsoft synth of FF8, the GM
instruments of a band without a reference come from FF8.dls when it has them.

`-tempo` changes the speed without the pitch (1.5: one and a half times as fast), not for PSF songs.

The synth follows the Microsoft software synth (dmsynth.dll), checked on recordings of FF8 and FF7:
sample gains of the `wsmp` chunks, linear interpolation, its pan law, and its reverb, a Waves
SimpleVerb with the default settings applied to the whole stereo mix (CC91 and CC93 ignored). FF8
has the reverb; FF7, which plays its MIDI files through the default MIDI synth of Windows, does not.
Both games run that synth at 22050 Hz: `-rate 22050` gives the same bandwidth.

For FF7, play the files of the `midi` set (midi.lgp) with `-bank` Windows gm.dls and `-noreverb`.

### SoundFonts

The banks can also be SoundFont 2 (`.sf2`). Its presets are played as the FluidSynth
loader does: same generators, modulators and attenuation, so the voices match those of FluidSynth. The bank select picks the preset bank (MSB, else LSB), the drums use bank 128. The mix
stays the one of the Microsoft synth: pan law of CC10, gain and reverb.

Compressed SoundFonts (SF3) are not supported. Samples stored in the ROM of an EMU or AWE synth
are skipped, and the zones that use them stay silent: the SoundFonts of FF7 for the AWE cards use
some (`FF7.sf2` least of all, 17 of its 197 samples).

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
