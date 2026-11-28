# simimod

A music player for the ClockworkPi PicoCalc with a Raspberry Pi Pico 2
or 2 W: tracker modules (.MOD), C64 SID tunes (.SID) and MIDI files
(.MID) from the SD card. Its screen, keyboard and SD card code comes
from PicoWikiGuide.

Version 0.0.2 (28 Nov 2026): bring-up. The file browser and the audio
path with test tones work; playing the files does not yet.

## Changes

* 0.0.2: the status line no longer overlaps the key help (one list row
  fewer).
* 0.0.1: first build. Screen, keyboard, battery, file list of the
  card's `SIMIMOD` folder (and folders in it), PWM + DMA stereo audio
  at 32 kHz on core 1 with volume, soft clipping, level meters, a load
  figure and a click (underrun) counter; test tones.

## On the PicoCalc

1. Make a folder `SIMIMOD` in the top of the FAT32 SD card and put
   .MOD, .SID and .MID files in it (folders inside it are fine). Names
   must be 8.3 for now (`AXELF.MOD`, not `Axel F remix.mod`).
2. Copy `simimod-VERSION.uf2` into the card's `pico2-apps` folder and
   choose it from pelrun's UF2 loader menu (or hold BOOTSEL and copy it
   to the Pico's drive).

Keys:

| Key | Does |
|---|---|
| Up / Down, PgUp / PgDn, Home / End | move in the list |
| Enter | open a folder (files: not yet) |
| Esc or Backspace | up a folder |
| + / - | volume (starts at 8 of 32, 16 = unchanged) |
| 1 | 1 kHz tone, both channels |
| 2 / 3 | 1 kHz, left only / right only (checks the channels) |
| 4 | 440 Hz left, 660 Hz right |
| 0 or Space | stop |
| Shift+M | back to the UF2 loader's menu |

The bottom lines show the sample rate, volume, how much of core 1 the
sound takes, and "clicks": buffers that were not ready in time (should
stay 0).

## How the sound works

GP26 (left) and GP27 (right) are PWM slice 5, channels A and B, wrap
1023: a 146 kHz carrier at 150 MHz, 10 bits a sample. One 32-bit DMA
write to the slice's CC register sets both channels, so the buffers
hold one word per stereo frame. A DMA timer paces the writes (32000 Hz
exactly: 150 MHz x 2 / 9375). Two DMA channels of 512 frames each are
chained in a ping-pong; core 1 takes the DMA interrupt and refills the
buffer that has just played by calling the current source
(`audio_set_source`). Core 0 runs the screen, keyboard and SD card.

## Build

Needs the Pico SDK 2.x and the Arm GCC toolchain.

    cd ~/CLAUDE/pico/simimod
    export PICO_SDK_PATH=~/CLAUDE/pico/sdk-pico
    rm -rf build-pico
    cmake -S pico -B build-pico -DPICO_BOARD=pico2
    make -C build-pico -j
    cp build-pico/simimod.uf2 simimod-0.0.2.uf2

## Layout

* `pico/`: the PicoCalc side: `main.c` (the app), `audio.c` (PWM + DMA
  sound), and from PicoWikiGuide `lcd.c`, `kbd.c`, `sd.c`.
* `src/`: code that does not touch the hardware: `tone.c` (test tones),
  and from PicoWikiGuide the FAT32 reader, block cache, fonts and
  drawing.
* `fonts/`: the built-in fonts (from PicoWikiGuide).

## Next

1. MOD playback (micromod) from the card, a now-playing screen.
2. A PC build that writes the sound to WAV files for tests.
3. SID (cSID or TinySID), then MIDI (TinySoundFont with a small
   SoundFont in flash).
4. Long file names, pattern view, play a whole folder, screen off while
   playing, battery switch-off.

## Licence

As PicoWikiGuide: see `COPYING` and the notes in each file.
