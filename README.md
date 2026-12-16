# simimod

A music player for the ClockworkPi PicoCalc with a Raspberry Pi Pico 2
or 2 W: tracker modules (.MOD, .S3M, .XM, .IT), C64 SID tunes (.SID),
MIDI files (.MID) and recordings (.MP3, .FLAC, .WAV) from the SD card. Its screen, keyboard and SD card code comes
from PicoWikiGuide.

Version 0.13.17 (16 Dec 2026).

## Changes

* 0.13.17: FLAC and WAV at 88.2 and 96 kHz play, halved to 44.1 and
  48 kHz on core 1 by a 39-tap half-band filter (flat to 0.1 dB up to
  20 kHz, 66 dB down past 30 kHz). The format line says so ("96 kHz
  stereo, to 48 kHz"). They get a 128 KB card buffer if there is room
  (64 KB otherwise), as they need twice the bytes a second. Files at
  48 kHz and below go the same way as before (checked bit for bit on
  FLAC, MP3 and WAV); over 96 kHz (176.4, 192) still do not play, and
  now say "convert to 48 kHz".
* 0.13.16: Switching Bluetooth on after _mercury.xm (17 KB left) hung
  the keyboard side (the music played on): a malloc failed in code that
  does not check. Bluetooth now only takes its sound buffer with 24 KB
  to spare after it, and otherwise says so ("stop the tune first") or
  plays through the speaker. IT modules use less RAM: the loader's
  64 KB buffer is given back after the samples and patterns use one
  grown to their size; the track lists keep only the tracks kept after
  sharing (a big IT had thousands of empty slots). _qre2.it now peaks
  at 234 KB on the PC (was 315), _mercury.xm at 247. Output unchanged,
  bit for bit, on both and on six MODs.
* 0.13.15: From a tester (thank you): the Bluetooth gap count went on
  climbing with nothing playing, though nothing could be heard; running
  short of silence is no longer counted. Shift+M (back to the shell) is
  now on the first help page, in both lists; it was below the fold.
* 0.13.14: _mercury.xm still failed (252 KB free). Measured again on
  the PC, by allocation: the XM loader reserved 1024 sample headers
  (about 70 KB) for a moment before cutting them down to the 22 used;
  now it starts at one per instrument and grows. The mix buffers are
  sized for 32 BPM (the slowest MOD, XM, S3M and IT can set), 30 KB
  instead of 48. Envelopes hold 25 points (IT's most) instead of 32.
  With Bluetooth on, its 32 KB sound buffer is given back while an XM
  or IT module loads and taken again after (16 KB if 32 no longer
  fits; the headphones hear nothing during the load). Loading
  _mercury.xm now peaks at 258 KB on the PC (was 381 in 0.13.12), less
  on the PicoCalc. Output unchanged, bit for bit, on both test modules.
* 0.13.13: Still not enough RAM for _mercury.xm with about 300 KB free
  (measured on the PC: about 330 KB kept, 380 KB at the peak of the
  load). Now: the XM loader's 64 KB pattern buffer grows only to the
  largest pattern (a few KB), samples are streamed into PSRAM through
  4 KB instead of 32 KB, and a load that runs out of memory is tried
  again with no small samples kept in RAM (all from PSRAM). Together
  about 80 KB less at the peak. The output is unchanged (the same
  samples, bit for bit, on both test modules). A load that fails part
  way now says "could not load it (out of memory?)" with the RAM free,
  instead of "not a module it can play".
* 0.13.12: XM and IT modules failed ("not a module it can play") since
  Bluetooth came in: libxmp ran short of RAM (its loaders report a
  failed allocation that way), as Bluetooth's sound buffer took 64 KB
  for good. The buffer is now 32 KB and is only taken once Bluetooth
  is switched on, so with it off simimod has its RAM as before 0.13;
  with it on, the small samples kept in RAM (beside PSRAM) get 32 KB
  instead of 64. The waiting sound limit is now 150 ms (100 ms gathered
  at the start).
* 0.13.11: The event log showed why there was no sound: headphones
  connect to their last player by themselves as soon as it is on, at
  the same moment as simimod connects to them. simimod's attempt then
  failed (0x0b, "connection already exists"), and the headphones'
  connection, which worked and set up the sound, was ignored as not
  ours. Now a connection the headphones make is taken as ours, and a
  0x0b waits for theirs. While Bluetooth is off, simimod cannot be
  connected to.
* 0.13.10: Bluetooth off and on, then connecting, still gave no sound;
  and at start a tune begun before the headphones had connected stayed
  silent. A new connection now waits until the last disconnection has
  really finished (up to 6 s). L on the Bluetooth page shows the last
  12 Bluetooth events with their times, to see on the device what
  happens.
* 0.13.9: After FTP mode, Bluetooth reconnected by itself but no sound
  came; disconnecting and connecting again by hand cured it. Now
  simimod does that itself: connected, sound waiting, and no packet
  sent for 3 s, it disconnects and connects again (at most once in 20
  s; counted as "restarts" on the Bluetooth page). Leaving FTP mode
  also puts Wi-Fi back into power saving, so it sleeps beside
  Bluetooth.
* 0.13.8: FTP did not work after Bluetooth had been used. With the
  chip shared with Bluetooth, the first try at joining often misses the
  network, and simimod gave up at once. Now, as PicoC64 does: Wi-Fi
  power saving off while FTP is open, and joining tries again (leave,
  join) after a failure or 15 s without an answer, for up to 45 s; the
  chip is given 100 ms to settle before Wi-Fi is switched off.
* 0.13.7: Bluetooth off and on again left the chip not answering.
  Off no longer powers BTstack down: it disconnects and stops any
  search, and the chip waits idle, so on again is at once. The
  Bluetooth page shows where the time goes while sound is going out:
  packets sent a second against those needed, the longest wait between
  two polls of the radio and the longest a packet waited to go. Up to
  4 packets can be in the chip at once (was 3).
* 0.13.6: Bluetooth searching and connecting no longer overlap. A
  search keeps the radio busy in two parts (the inquiry, then reading
  names one at a time); Enter during it used to start a connection
  while a name was still being read, a search that timed out could
  leave a late name answer that landed in the next search's list, and S
  could start a new search before the old one had finished. Now
  Enter during a search stops it and connects once the radio is free,
  late answers are matched by address and dropped, and S waits for the
  last search to finish. The radio is never polled inside itself.
* 0.13.5: 0.13.4 broke the start (the chip never answered). Back to
  0.13.3's start exactly: the radio set up with the worldwide rules,
  and the radio not serviced during screen updates until sound is
  going out. FTP mode, sharing the radio, gives Wi-Fi its own
  `country=` instead. If the chip does not answer, the message says how
  far BTstack got (HCI state).
* 0.13.4: Bluetooth works (0.13.3), but switching it off crashed, and
  the sound was choppy. Off is now only BTstack's power, as PicoC64
  does: the radio stays set up once Bluetooth has run (it is set up
  with `country=` from `config_ftp.conf`), and FTP mode shares it. The
  choppy sound: the screen being sent held up Bluetooth, the waiting
  sound went over the 200 ms limit and some was thrown away (the
  "skips"); the radio is now serviced while the screen is sent, and the
  limit is 300 ms (150 ms gathered at the start). The play screens
  show the skips too.
* 0.13.3: Bluetooth got past the set-up in 0.13.2 but the chip never
  answered. The radio is now started as FTP mode and PicoC64 start it
  (`cyw43_arch`, polled), with BTstack run from the main loop, instead
  of a separate background context. A packet is encoded as soon as the
  last one has gone. If the firmware does not load, it says so.
* 0.13.2: Bluetooth still stopped in step 4 (BTstack set-up) on the
  first test of 0.13.1. Step 4 is now kept in 11 parts, so after the
  watchdog restart the list says "step 4.N", which shows the call. The
  sending timer only runs while sound is going out. The watchdog is fed
  while the main loop runs, so only a real hang restarts; a chip that
  never answers gives up after 20 s with a message instead.
* 0.13.1: Bluetooth hung while starting (0.13.0, first test): the
  Bluetooth firmware was loaded with BTstack's lock held, which blocks
  the radio's background work it waits for; now loaded without it, as
  in the Pico SDK's examples. The Bluetooth page's lists moved off core
  0's small stack. Starting shows each step on screen, with the
  watchdog on: if it still hangs, simimod restarts by itself and says
  at which step (and does not start Bluetooth by itself again).
* 0.13.0: Bluetooth headphones and speakers (Pico 2 W): Shift+B,
  S to search, Enter to connect; the music goes on through them
  (A2DP, SBC at 44.1 or 48 kHz), and they are connected again at the
  next start. Pairing keys are kept on the card
  (`/SIMIMOD/BTKEYS.BIN`), never in flash. If the connection drops, the
  music pauses rather than carrying on out of the speaker. See
  "Bluetooth headphones". FTP mode: `country=` in `config_ftp.conf`
  sets the Wi-Fi rules for where you are (it was always the UK); with
  none, the worldwide set, which has no channels 12 and 13. If joining
  fails, the screen says which country is in use. Joining gives up
  after 30 s. The Shift+T page shows how much of core 0's stack has
  never been used.
* 0.12.2: RSIDs whose interrupt routine ends with JMP $EA7E (Rob
  Hubbard's The Last V8) no longer run into empty ROM space after
  every frame: any jump from the tune into $E000+ while the KERNAL is
  banked in now ends the frame (cSID-light only knew $EA31 and $EA81).
  The garbage run cost about 40% more CPU and could change the tune's
  memory.
* 0.12.1: SIDs whose init runs long now play (cSID-light stopped init
  after 100,000 instructions; Georg Feil's Synth Sample unpacks for
  139,000, and was silent): now 4 million. And the subtune count is read
  from the file again, so , and . reach every tune in a SID (all SIDs
  showed "1 of 1").
* 0.12.0: cover art on the play screen for .MP3, .FLAC and .WAV: the
  JPEG in an MP3's ID3v2 tag (APIC) or a FLAC's PICTURE block (the
  front cover if there are several), else cover.jpg, folder.jpg,
  front.jpg or album.jpg in the same folder. Decoded with TJpgDec,
  scaled to fit 112 by 112 keeping its shape, dithered to the screen's
  colour picture format. PNG and progressive JPEG are not shown.
* 0.11.2: .MODs over 300 KB play through libxmp with their samples in
  PSRAM (when it passed its check at boot), not copied into flash first:
  no wait, no flash wear, any size. Smaller ones and the editor stay on
  micromod; without the PSRAM, big ones go to flash as before.
* 0.11.1: Shift+T's PSRAM check while the sound runs no longer beeps
  (its tone is at no volume: the same work for core 1); the SoundFont
  area has a line of its own.
* 0.11.0: XM, IT and S3M samples go into the 8 MB PSRAM when it is
  there: loading writes no flash and takes no first-time wait, and up
  to 8 MB of samples fit. Samples up to 16 KB (drums, short loops) stay
  in RAM while 64 KB lasts. libxmp's mixer fetches what each mix reads
  into a 4 KB window (by DMA); the output is the same, bit for bit, as
  with the samples in memory (checked on 155 modules). The play screen
  shows the PSRAM's read rate and core 1's time waiting for it. At boot
  the PSRAM is set to the timing the test found (fast pins, 30 MHz),
  checked, else 18.7 MHz, else not used (then flash, as before). Reads
  go by DMA; writes keep interrupts off for each short command. Shift+T
  now also shows RAM free, the flash areas, the PSRAM's state, the
  card's read speed, and 5 s of PSRAM reads checked while a tone plays.
* 0.10.6: the PSRAM test sweeps the read timing: for 37.5, 30, 25 and
  21 MHz, every point from 3 clocks after SCK falls to just before the
  next fall, with the pins at normal and at fast edges. It shows the
  grid, picks the fastest with room either side, and checks all 8 MB
  with that. The read loops are built at run time.
* 0.10.5: the PSRAM test adds a full-clock way: writes at 75 MHz and
  reads at 37.5 MHz, each bit read 20 ns after SCK falls (0.10.4 showed
  the data good from somewhere between 13 and 20 ns, and reading at the
  next fall failed now and then).
* 0.10.4: the PSRAM test checks writing and reading apart, and reads
  three ways at each speed: as SCK rises (0.10.3, which only worked at
  18.7 MHz), or as it falls, with or without the pin's input
  synchronizer. The full 8 MB check uses the fastest that worked.
* 0.10.3: Shift+T tests the PicoCalc's 8 MB PSRAM (on the mainboard,
  not in the address space: CS GP20, SCK GP21, MOSI GP2, MISO GP3,
  through PIO): its ID, read and write speed at four clock speeds
  (64 KB each), then all 8 MB written and read back at the fastest
  that worked. Nothing uses it yet: the numbers decide what is worth
  putting there.
* 0.10.2: F5 shows the keys for the screen you are on (the list or
  playing; the editor's F5 is its own); Up/Down scroll, any other key
  goes back.
* 0.10.1: .MP3, .FLAC and .WAV of any size (0.10.0 still applied the
  .MOD size limit, so files over 448 KB said "too big").
* 0.10.0: .MP3, .FLAC and .WAV (dr_mp3, dr_flac, dr_wav). They play
  from the card as they go (core 0 keeps a 64 KB buffer topped up,
  core 1 decodes), at the file's own rate up to 48 kHz: MP3 (MPEG 1, 2
  and 2.5 layer III, CBR and VBR, ID3 title and artist), FLAC (16 and
  24 bit, its title and artist), WAV (8, 16, 24 and 32 bit, float,
  A-law, u-law, MS and IMA ADPCM). Left/Right moves 10 seconds. Auto
  play (A, kept in the settings): the file the cursor stops on starts
  playing; files that need writing into flash first wait for Enter. Search
  (S): type part of a name, Enter jumps to it; N and Shift+N go to the
  next and previous match.
* 0.9.3: sound buffers twice as long (32 ms each): libxmp mixes a
  whole tick at a time, so on a busy module one buffer could get more
  than a buffer's worth of work and click, even at 60% on average.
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

1. Put .MOD, .S3M, .XM, .IT, .SID, .MID, .MP3, .FLAC and .WAV files in a folder `SIMIMOD` in the top of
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
| F5 | the keys for this screen (also while playing) |
| A | auto play on / off: the file the cursor stops on plays |
| S | search: type part of a name, Enter jumps to the first match, Esc cancels |
| N / Shift+N | the next / previous match |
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
| Shift+B | Bluetooth headphones (see "Bluetooth headphones") |
| Shift+R | restart simimod |
| Shift+O | switch off |
| Shift+T | test the 8 MB PSRAM: speed, and all of it written and read back |

On the now-playing screen:

| Key | Does |
|---|---|
| Space | pause / go on |
| Left / Right | MOD, XM, IT, S3M: previous / next position in the song; SID, MIDI, MP3, FLAC, WAV: 10 seconds back / on |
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

Add `country=XX` with your two-letter country code (GB, US, DE, FR,
JP ...; UK works too) for that country's Wi-Fi channels. Without it
the radio uses the worldwide rules, which leave out channels 12 and
13: a router on one of those is not found. The FTP screen shows which
rules are in use.

Use any FTP client (FileZilla, WinSCP, `lftp`, `curl`) in passive mode
(the usual default) on port 21; data ports are 21000 to 21009. Active
mode is not supported. Transfers are always binary, so files arrive
exactly as sent. Plain FTP sends the password unencrypted: use it on
your own network. Writing to the card is slower than reading.

## Bluetooth headphones

On a Pico 2 W, simimod can play through Bluetooth headphones or a
Bluetooth speaker (A2DP). Shift+B opens the Bluetooth page; the music
keeps playing while it is open.

| Key | Does |
|---|---|
| o | radio on / off |
| S | search (put the headphones in pairing mode first; about 7 s, then the names) |
| Up / Down | choose |
| Enter | connect to the one chosen (switches the radio on if needed; during a search, stops it first) |
| D | disconnect: back to the speaker |
| L | the event log instead of the list (what Bluetooth did, newest first) |
| X | forget the paired one chosen |
| + / - | volume |
| Esc, Shift+B | back (Bluetooth stays on) |

Once connected, simimod reconnects to the same headphones at the next
start (`bluetooth=1` in `SIMIMOD.CFG`); D or o stops that. Once
Bluetooth has been on, the radio chip stays set up until simimod is
restarted (o disconnects and leaves it idle). Up to 4
paired headphones are remembered in `/SIMIMOD/BTKEYS.BIN` (delete the
file to forget them all). FTP mode switches Bluetooth off while it
runs (one radio), and on again afterwards.

The page shows the rate (44.1 or 48 kHz, as the headphones choose),
the SBC bitpool, how much of core 0 the encoder takes, how much sound
is waiting, and two counts: gaps (sending ran out of sound: a gap was
heard) and skips (sending fell behind and old sound was dropped). The
play screens show the encoder's share and the gaps too. Bluetooth adds
about 0.2 s of delay, as it does everywhere.

How it works: core 1 renders exactly as before; each buffer, after the
volume, goes into a ring (about 0.2 s) instead of to the speaker (which stays
quiet; the ring takes 32 KB of RAM once Bluetooth is first switched on).
BTstack runs on core 0 from the main loop (the radio is polled
every 2 ms while Bluetooth is on, as PicoC64 does), takes
the sound out of the ring, converts it to the headphones' rate (32 kHz
to 44.1 kHz for the trackers, SID and MIDI; MP3 and FLAC at 44.1 kHz
go through unchanged) and encodes it as SBC. Sending only what has
arrived keeps the timing: the ring is filled at exactly the playing
rate by the audio DMA timer, so there is no second clock to drift.

Build without it: `cmake ... -DSIMIMOD_BLUETOOTH=OFF`.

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

Needs the Pico SDK 2.x (with its `lib/cyw43-driver`, `lib/lwip` and
`lib/btstack` submodules, for FTP mode and Bluetooth:
`git -C $PICO_SDK_PATH submodule update --init`)
and the Arm GCC toolchain.

    cd ~/CLAUDE/pico/simimod
    export PICO_SDK_PATH=~/CLAUDE/pico/sdk-pico
    rm -rf build-pico
    cmake -S pico -B build-pico -DPICO_BOARD=pico2_w
    make -C build-pico -j
    cp build-pico/simimod.uf2 simimod-0.13.17.uf2

PC test (any Linux with gcc):

    make -C host
    host/smwav SONG.MOD out.wav          # whole song, 32 kHz
    host/smwav SONG.MOD out.wav 32000 30 # first 30 s
    host/smwav SONG.XM out.wav           # .XM, .IT or .S3M (libxmp)
    host/strmtest SONG.MP3 out.wav       # .MP3, .FLAC, .WAV (make strmtest)
    host/smwav TUNE.SID out.wav 32000 60 2  # 60 s of subtune 2
    host/smwav SONG.MID out.wav 32000 0 FONT.sf2   # 0: to the end

## Layout

* `pico/`: the PicoCalc side: `main.c` (the app), `edit.c` (the
  editor's screens), `ui.h`, `audio.c` (PWM + DMA
  sound), `ftp_net.c` and `lwipopts.h` (Wi-Fi and TCP for FTP mode),
  `bt.c` and `btstack_config.h` (Bluetooth headphones),
  `diskio_sd.c` (FatFs to the SD card), `sfflash.c` (the SoundFont in
  flash), and from PicoWikiGuide `lcd.c`, `kbd.c`, `sd.c`.
* `src/`: code that does not touch the hardware: `ftpd.c` (the FTP
  server), `modedit.c` (editing a module in place), `midiplay.c` (.MID playback), `basicfont.c`, `modplay.c` (.MOD
  playback), `sidplay.c` (.SID playback), `songlen.c` (Songlengths.md5),
  `md5.c` (`sm_md5.h`; renamed so BTstack's own `md5.h` is found), `store.c` (whole files over FatFs), `lencache.c` (song
  length cache), `tone.c` (test tones),
  and from PicoWikiGuide the fonts and
  drawing.
* `fonts/`: the built-in fonts (from PicoWikiGuide).
* `third_party/micromod/`: Martin Cameron's micromod (BSD licence, see
  its `LICENCE.txt`), with a small addition for the position shown.
* `third_party/tjpgd/`: TJpgDec R0.03 by ChaN (free software, no
  restriction on use: see its `LICENSE`), for cover art; `src/cover.c`
  finds the picture and draws it.
* `third_party/dr_libs/`: dr_mp3, dr_flac and dr_wav by David Reid
  (public domain or MIT-0, see its `LICENSE`); dr_mp3 is based on
  minimp3 by lieff (CC0). `src/drlibs.c` builds them, `src/strmplay.c`
  plays through them, `pico/strmio.c` feeds them from the card. Changed:
  dr_wav's 4 KB stack buffers are 1 KB.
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
3. ZIP browsing (Deflate), with a chip format such as SAP or VGM.
4. SoundFonts in PSRAM too (windows in TinySoundFont's mixer).
5. FTP: limit password guesses (per connection, with a growing wait
   between connections) and show failed logins on the FTP screen.
   (Over-long command lines and paths are already refused.)
6. A build option to leave out Wi-Fi (FTP mode) as well as Bluetooth.
7. Bluetooth: the headphones' play/pause, next and volume buttons
   (AVRCP).

## Credits

simimod is built on other people's work, with thanks:

* **micromod** by Martin Cameron plays .MOD modules and drives the editor (BSD licence).
* **TJpgDec** by ChaN decodes cover art (free software, no
  restriction on use).
* **dr_mp3, dr_flac, dr_wav** by David Reid play .MP3, .FLAC and .WAV
  (public domain or MIT-0); dr_mp3 is based on **minimp3** by lieff
  (CC0).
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
* **BTstack** by BlueKitchen GmbH runs Bluetooth (under Raspberry Pi's
  licence for the Pico 2 W); simimod's sending follows the order of its
  `a2dp_source_demo.c`. The **SBC encoder** is Broadcom's, from Android
  (Bluedroid, Apache 2.0), as shipped with BTstack.
* **yashturkar's PicoPod** showed Bluetooth A2DP working on the
  PicoCalc first (no code taken).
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
