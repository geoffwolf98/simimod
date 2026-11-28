# simimod

A music player for the ClockworkPi PicoCalc with a Raspberry Pi Pico 2
or 2 W: tracker modules (.MOD, .S3M, .XM, .IT), C64 SID tunes (.SID)
and MIDI files (.MID) from the SD card. Its screen, keyboard and SD card code comes
from PicoWikiGuide.

Version 0.9.2 (28 Nov 2026).

## Changes

* 0.9.2: XM and IT use less of core 1, for modules with many channels
  (clicks on a 40-channel IT): libxmp's mixing loops and simimod's
  sound refill run from RAM instead of flash (which also holds the
  samples), and libxmp's pitch maths uses the FPU (single precision)
  instead of slow double precision.
* 0.9.1: .S3M, .XM and .IT now load on the PicoCalc (0.9.0 said "not
  enough memory" for all of them: it gave libxmp no file handle).
* 0.9.0: .S3M (Scream Tracker 3), .XM (FastTracker 2) and .IT
  (Impulse Tracker) play through libxmp-lite, up to 64 channels. The
  file is read from the card as libxmp needs it, and the samples go
  into spare flash as they are unpacked (IT's compressed ones a block
  at a time), up to about 1.2 MB of samples: only the patterns take
  RAM (simimod's change to libxmp keeps identical tracks once, so empty
  channels cost nothing). The first time a module plays its samples
  are written (a few seconds a MB, with progress; Esc stops); after
  that they are found already there and it starts quickly. Now-playing
  screen with the format, position, row and voices in use; Left/Right
  moves by position, S sets the stereo blend as for .MOD. Copying into
  flash no longer crackles: the sound output is held still while the
  flash is busy (before, the sound DMA ran on past its buffers).
* 0.8.1: no noise while a module or SoundFont is copied into flash (the
  sound buffers are made silent first), and the copy no longer adds to
  the clicks count.
* 0.8.0: modules bigger than 300 KB (up to about 1.2 MB) play from
  spare flash instead of RAM: copied in the first time (with a
  progress bar; Esc stops), and the last one is kept there, so playing
  it again starts at once. The flash copier now has two areas: the
  SoundFont at the top, a big module below it.
* 0.7.2: the `SIMIMOD` folder is made on the card if it is not there.
  FTP mode switches off after 10 minutes with no key and no FTP
  activity (commands or data; a client only connected no longer keeps
  it on), with a 30 second warning. Licences: simimod's own code is
  0BSD, and everyone else's work is credited (see COPYING and Credits
  below). The fonts not used are left out (the UF2 is about 300 KB
  smaller).
* 0.7.1: leaving FTP mode (or the editor) after more than 5 minutes no
  longer switches off at once: the idle timer took the time from before
  it started.
* 0.7.0: the module editor, a tracker: E on a .MOD edits it, Ctrl+N
  makes a new one. Pattern grid with note entry from the keyboard,
  effects in hex, copy and paste of patterns, live playback following
  the cursor, notes heard as typed; song order screen; samples screen
  with built-in waveforms (sine, square, saw, triangle, pulse, noise),
  volume and names; Ctrl+S saves.
* 0.6.1: the idle switch-off no longer switches off at once (a time
  taken just after the loop's clock wrapped round when subtracted).
* 0.6.0: .MID playback (format 0 and 1) with TinySoundFont, changed to
  play 16-bit samples straight from flash. A .sf2 in `SIMIMOD` is
  copied into spare flash once (checked by MD5 each session); without
  one, a small built-in SoundFont made from simple waveforms is used.
  Now-playing screen with the 16 channels. Idle switch-off: 5 minutes
  with no key and no music (or, in FTP mode, no client) switches off,
  with a 30 second warning.
* 0.5.0: FTP mode: Shift+F joins Wi-Fi and shares the whole card over
  FTP (passive mode, binary only, long names, resume); Esc stops it and
  switches Wi-Fi off. It reads the same `config_ftp.conf` as
  PicoCalc_FTP. Needs a Pico 2 W; the build is now for `pico2_w`.
* 0.4.1: Shift+R restarts simimod, Shift+O switches off (both stop
  the music and save settings first). A big module after a SID no
  longer says "not enough memory" the first time: the SID player now
  takes one block (its C64 memory, tables and its own copy of the file)
  instead of two, and a failed load gives the heap back together and
  tries once more.
* 0.4.0: the card is read and written with FatFs (ChaN) instead of
  PicoWikiGuide's read-only FAT code: long file names (and FAT32 or
  exFAT cards); `Songlengths.md5` under its own name; the song lengths
  found are kept in `SIMIMOD/LENCACHE.BIN`, so a folder's SIDs are
  looked up in the big list only once; volume, the SID limit and the
  MOD stereo blend are kept in `SIMIMOD/SIMIMOD.CFG` (saved 3 seconds
  after a change). Files are written under a new name and then renamed,
  so a power cut leaves the old file or the new one.
* 0.3.1: SID lengths now found: Songlengths.md5 is keyed by
  libsidplayfp's tune fingerprint (MD5 of the C64 data plus init and
  play address, song count, speeds, NTSC), not the MD5 of the whole
  file as 0.3.0 assumed. (C still shows the whole file's MD5, for
  checking copies with md5sum.)
* 0.3.0: SID tune lengths: HVSC's `Songlengths.md5` on the card (as
  `SONGLEN.MD5`) gives each tune's real length, with a progress bar;
  without it a tune ends after 5 seconds of silence, or at a limit (L:
  5, 10, 20 minutes, never; 10 by default). Seeking shows how far it
  has got, Esc stops it, and keys pressed meanwhile are dropped; it
  does not go past a known end. C on a file shows its size and MD5, to
  check a copy against `md5sum` on a PC.
* 0.2.2: SID: Left / Right now go 10 seconds back or on (the tune's
  player code runs on without sound, about ten times faster than
  playing; back starts the tune again and runs on to the point). The
  previous / next tune in a file moved to , and . (or PgUp / PgDn),
  and no longer starts the tune again when the file has only one.
* 0.2.1: more RAM for modules, from about 280 KB to about 430 KB:
  the SID player's 82 KB (C64 memory, filter tables) is only taken
  while a SID plays; the screen keeps a fingerprint per row instead of
  a 25 KB copy; the card's block cache is 16 KB instead of 64 KB. The
  list screen shows at start the largest file that fits.
* 0.2.0: .SID playback (Hermit's cSID-light: 6510 CPU and SID
  emulation, 6581 and 8580, 2SID and 3SID tunes in mono). Subtunes
  with Left/Right; a SID has no end, so after a set time (3 minutes;
  L for 2, 3, 5 minutes or never) it goes on to the next subtune, then
  the next file. cSID changed to single precision maths with its
  waveform and filter curves in tables (checked against the original:
  the same sound to within rounding). `host/smwav` plays .SID too.
* 0.1.0: .MOD playback (micromod: ProTracker and compatible, 4 to 32
  channels) from the card, up to 400 KB a module (it is loaded into
  RAM). Now-playing screen: title, time and length, progress bar,
  position and row, stereo blend. At the end of a song it goes on to
  the next .MOD in the folder. PC test program `host/smwav` (module to
  WAV through the same code).
* 0.0.2: the status line no longer overlaps the key help (one list row
  fewer).
* 0.0.1: first build. Screen, keyboard, battery, file list of the
  card's `SIMIMOD` folder (and folders in it), PWM + DMA stereo audio
  at 32 kHz on core 1 with volume, soft clipping, level meters, a load
  figure and a click (underrun) counter; test tones.

## On the PicoCalc

1. Put .MOD, .S3M, .XM, .IT, .SID and .MID files in a folder `SIMIMOD` in the top of
   the SD card (FAT32 or exFAT; folders inside it and long names are
   fine). simimod makes the folder if it is not there.
2. Copy `simimod-VERSION.uf2` into the card's `pico2-apps` folder and
   choose it from pelrun's UF2 loader menu (or hold BOOTSEL and copy it
   to the Pico's drive).

Keys:

| Key | Does |
|---|---|
| Up / Down, PgUp / PgDn, Home / End | move in the list |
| Enter | open a folder, or play the file |
| Esc or Backspace | up a folder |
| P | back to the now-playing screen |
| C | the file's size and MD5 (compare with `md5sum` on a PC) |
| E | edit the module (see "The editor") |
| Ctrl+N | a new module |
| + / - | volume (starts at 8 of 32, 16 = unchanged) |
| 1 | 1 kHz tone, both channels |
| 2 / 3 | 1 kHz, left only / right only (checks the channels) |
| 4 | 440 Hz left, 660 Hz right |
| 0 or Space | stop |
| Shift+M | back to the UF2 loader's menu |
| Shift+F | FTP mode (Esc stops it) |
| Shift+R | restart simimod |
| Shift+O | switch off |

On the now-playing screen:

| Key | Does |
|---|---|
| Space | pause / go on |
| Left / Right | MOD: previous / next position in the song; SID and MIDI: 10 seconds back / on |
| , and . (or PgUp / PgDn) | SID: previous / next tune in the file |
| Up / Down | previous / next file in the folder |
| S | MOD: stereo blend: hard (Amiga) left/right, soft (25%), mono |
| L | SID without a known length: the longest it plays: 5, 10, 20 minutes, never |
| 0 | stop |
| Esc | back to the list (it keeps playing; `>>` marks it) |
| + / - | volume |

SID tune lengths: a .SID file does not say how long its tunes are.
simimod ends a tune at the first of: its length in HVSC's song length
list, if that is on the card; 5 seconds of silence; the limit set with L.
For the list, copy `C64Music/DOCUMENTS/Songlengths.md5` from HVSC to the
card's `SIMIMOD` folder (or the top folder; `SONGLEN.MD5` also works).
The first time a folder with SIDs is opened, its tunes are looked up in
the list (a few seconds; Esc skips it); what is found, or not found, is
kept in `SIMIMOD/LENCACHE.BIN`, so after that the folder opens at once.
The list screen says how many were found. A new list (another size or
date) starts the cache again. The list is keyed by libsidplayfp's tune
fingerprint, which simimod works out from each file.

simimod writes only these files, all in `SIMIMOD`: `SIMIMOD.CFG`
(settings) and `LENCACHE.BIN`.

SID tunes: PSID files play; RSID files (which expect a whole C64 with
its interrupts) often do not. The High Voltage SID Collection
(hvsc.c64.org) has some 60,000 tunes.

Modules bigger than 300 KB play from the PicoCalc's spare flash rather
than RAM: the first time, simimod copies the module in (a few seconds a
MB, with a progress bar; Esc stops it), and the last big module stays
there, so it starts at once next time. Up to about 1.2 MB fits (the
area is from the end of simimod's firmware to 2 MB). Loading
PicoWikiGuide from the loader writes over that area; simimod notices
(an MD5 check) and copies the module again. Big modules play but
cannot be edited (the editor needs the module in RAM; up to about 430
KB, the start screen shows the figure).

Free test modules: the `songs` folder of github.com/martincameron/micromod.

The bottom lines show the sample rate, volume, how much of core 1 the
sound takes, and "clicks": buffers that were not ready in time (should
stay 0).

## The editor

E on a .MOD in the list opens it in the editor; Ctrl+N starts a new
4-channel module (sample 1 a square wave). Three screens:

* **Pattern** (the tracker grid): one row per line, for each channel
  the note, the sample (2 hex digits) and the effect (3 hex digits).
  Arrows move, PgUp/PgDn 16 rows, Tab the next channel. In the note
  column the keyboard is a piano: Z S X D C V G B H N J M is one octave
  (Z = C), Q 2 W 3 E R 5 T 6 Y 7 U the next; F1/F2 change the octave
  (ProTracker has three, C-1 to B-3) and F3/F4 the sample notes are
  written with. Sample and effect columns take 0-9 and A-F. Del clears,
  Ins inserts a row, Backspace deletes one (in this channel). Enter
  plays the note under the cursor. Ctrl+Up/Down go to the previous/next
  position of the song; Ctrl+C / Ctrl+V copy and paste a whole pattern.
* **Order** (Ctrl+O): the song's positions and the pattern each plays;
  Left/Right change the pattern (one past the last makes a new one),
  Ins adds a position, Del removes one, Enter edits it, T the title.
* **Samples** (Ctrl+I): the 31 sample slots; 1 to 6 fill the slot with
  a sine, square, saw, triangle, 25% pulse or noise; Left/Right volume;
  Enter makes it the sample notes are written with; R renames; Del
  clears.

Space plays from the current position (the grid follows the player) or
stops. Ctrl+S saves (a new module asks for a name; it goes in the folder
shown). F5 shows the keys. Esc leaves (asking first if not saved). If
the PicoCalc switches itself off while you edit, unsaved work is kept as
`NAME.autosave.mod`.

Effects (ProTracker): 0xy arpeggio, 1xx/2xx slide up/down, 3xx slide to
note, 4xy vibrato, Axy volume slide, Bxx jump to position, Cxx volume
(00-40), Dxx next pattern at row, Fxx speed (01-1F) or tempo (20-FF).

## MIDI and SoundFonts

A MIDI file holds notes, not sound: the sound comes from a SoundFont
(.sf2). Put one in the card's `SIMIMOD` folder (the first .sf2 there by
name is used, or set `soundfont=NAME.sf2` in `SIMIMOD/SIMIMOD.CFG`). The
first MIDI played copies it into the PicoCalc's spare flash (a few
seconds a MB; Esc stops it); after that it plays from flash and uses no
RAM. It is copied again only when the file changes, or when another app
has written over that part of the flash (an MD5 is checked once each
time simimod starts).

Up to about 1.9 MB fits. Small General MIDI SoundFonts that fit include
NitroShoe's HyperSound (1.4 MB, from polyphone.io: credit the author).
Without a .sf2 simimod uses its own small built-in one (`src/basicfont.h`,
made by `tools/mksf2.py` from simple waveforms): every instrument family
has a sound, plus a drum kit, but it is plain.

Up to 24 notes sound at once. MIDI files up to 256 KB.

## Switching off

After 5 minutes with no key pressed and nothing playing (paused counts
as nothing), simimod switches off; the last 30 seconds are shown, and
any key starts the 5 minutes again. In FTP mode it is 10 minutes with
no key and no FTP commands or data (a client that is only connected
does not count).

## FTP mode

Shift+F stops the music, joins your Wi-Fi and shares the whole SD card
over FTP; the screen shows the address (`ftp://a.b.c.d`), the user and
password, and what is being sent. Esc stops it and switches Wi-Fi off
(it uses RAM and battery only while on).

It needs `config_ftp.conf` in the top folder of the card, the same file
as TheKiwil's PicoCalc_FTP:

    ssid=Your_WiFi_SSID
    password=Your_WiFi_Password
    ftp_user=FTP_Username
    ftp_password=FTP_Password

Use any FTP client (FileZilla, WinSCP, `lftp`, `curl`) in passive mode
(the usual default) on port 21; data ports are 21000 to 21009. Active
mode is not supported. Transfers are always binary, so files arrive
exactly as sent. Plain FTP sends the password unencrypted: use it on
your own network. Writing to the card is slower than reading.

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

Needs the Pico SDK 2.x (with its `lib/cyw43-driver` and `lib/lwip`
submodules, for FTP mode: `git -C $PICO_SDK_PATH submodule update --init`)
and the Arm GCC toolchain.

    cd ~/CLAUDE/pico/simimod
    export PICO_SDK_PATH=~/CLAUDE/pico/sdk-pico
    rm -rf build-pico
    cmake -S pico -B build-pico -DPICO_BOARD=pico2_w
    make -C build-pico -j
    cp build-pico/simimod.uf2 simimod-0.9.2.uf2

PC test (any Linux with gcc):

    make -C host
    host/smwav SONG.MOD out.wav          # whole song, 32 kHz
    host/smwav SONG.MOD out.wav 32000 30 # first 30 s
    host/smwav SONG.XM out.wav           # .XM, .IT or .S3M (libxmp)
    host/smwav TUNE.SID out.wav 32000 60 2  # 60 s of subtune 2
    host/smwav SONG.MID out.wav 32000 0 FONT.sf2   # 0: to the end

## Layout

* `pico/`: the PicoCalc side: `main.c` (the app), `edit.c` (the
  editor's screens), `ui.h`, `audio.c` (PWM + DMA
  sound), `ftp_net.c` and `lwipopts.h` (Wi-Fi and TCP for FTP mode),
  `diskio_sd.c` (FatFs to the SD card), `sfflash.c` (the SoundFont in
  flash), and from PicoWikiGuide `lcd.c`, `kbd.c`, `sd.c`.
* `src/`: code that does not touch the hardware: `ftpd.c` (the FTP
  server), `modedit.c` (editing a module in place), `midiplay.c` (.MID playback), `basicfont.c`, `modplay.c` (.MOD
  playback), `sidplay.c` (.SID playback), `songlen.c` (Songlengths.md5),
  `md5.c`, `store.c` (whole files over FatFs), `lencache.c` (song
  length cache), `tone.c` (test tones),
  and from PicoWikiGuide the fonts and
  drawing.
* `fonts/`: the built-in fonts (from PicoWikiGuide).
* `third_party/micromod/`: Martin Cameron's micromod (BSD licence, see
  its `LICENCE.txt`), with a small addition for the position shown.
* `third_party/libxmp-lite/`: libxmp-lite 4.7.4 by Claudio Matsuoka,
  Hipolito Carraro Jr and the libxmp authors (MIT, see its `LICENSE`),
  for .S3M, .XM and .IT; the changes are in its `SIMIMOD-CHANGES.txt`.
  `src/xmplay.c` drives it, `src/xmstore.c` keeps its samples in flash.
* `third_party/tsf/`: Bernhard Schelling's TinySoundFont (MIT, see its
  `LICENSE`), changed to play samples from flash (see the top of
  `tsf.h`).
* `tools/mksf2.py`: makes the built-in SoundFont.
* `third_party/fatfs/`: ChaN's FatFs R0.16 (BSD-style, see its
  `LICENSE.txt`); settings at the top of `ffconf.h`.
* `third_party/csid/`: Hermit's cSID-light (see its `README.txt`).
* `tools/mkcsidwf.c`: makes cSID's waveform tables.
* `host/`: PC test programs: `smwav` (music to WAV) and `fstest` (the
  card code on a card image: `mkfs.vfat` an image, `mcopy` files in,
  run, then `fsck.vfat -n` it) and `ftptest` (the FTP server on a card
  image over sockets: `host/ftptest card.img 2121`, then an FTP client
  on 127.0.0.1 port 2121, user pico, password calc).

## Next

1. Play through subfolders.
2. Editor: samples from other modules or WAV files, more channels,
   undo.

## Credits

simimod is built on other people's work, with thanks:

* **micromod** by Martin Cameron plays .MOD modules and drives the editor (BSD licence).
* **libxmp** (libxmp-lite) by Claudio Matsuoka, Hipolito Carraro Jr
  and the libxmp authors plays .S3M, .XM and .IT (MIT licence).
* **cSID-light** by Hermit (Mihály Horváth), through possan's csid-mod,
  emulates the C64 and its SID chip.
* **TinySoundFont** by Bernhard Schelling plays MIDI with SoundFonts
  (MIT licence).
* **FatFs** by ChaN reads and writes the SD card (BSD style licence).
* **puff.c** by Mark Adler is the basis of the small deflate decoder
  (zlib licence).
* The **Liberation fonts** (Ascender Corporation, Red Hat) are the
  letters on the screen.
* The **Raspberry Pi Pico SDK**, **lwIP** (Adam Dunkels and others) and
  the **cyw43-driver** (Georg Robotics, Raspberry Pi) run the hardware
  and the Wi-Fi.
* **ClockworkPi** documented the PicoCalc's screen and keyboard.
* **libsidplayfp** showed how HVSC's song length fingerprint is made,
  and the **High Voltage SID Collection** keeps the song length list.
* **TheKiwil's PicoCalc_FTP** set the `config_ftp.conf` layout.

Changes made to other people's code are noted at the top of each file.

## Licence

simimod's own code is under the Zero-Clause BSD licence (0BSD): use it
for anything, no conditions. The parts by other people keep their own
licences, all of them permissive; `COPYING` lists each with its author,
licence and source. No music, SoundFonts or SID tunes are included.
