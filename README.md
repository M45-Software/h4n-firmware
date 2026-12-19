# H4n recorder firmware · 0.6.89

For the **original Zoom H4n** with the TI C55x processor only. Do not install on the H4n Pro, H4essential or other models. This is independent, experimental firmware.

| Four-channel recording | Recording quality | Take verification |
| :---: | :---: | :---: |
| ![Four recording meters](screenshots/recording.png) | ![Quality settings for stereo WavPack](screenshots/quality.png) | ![Checking the second of six takes](screenshots/verify.png) |

## Try it from SD first

1. Back up your recordings. Use a spare **FAT32** SDHC card. An 8 GB volume works well. Larger volumes can take longer at startup.
2. Download [BOOT_DATA.BIN](https://github.com/M45-Software/h4n-firmware/raw/refs/heads/main/BOOT_DATA.BIN) and copy it to the root of the card. Eject the card and insert it with the recorder off.
3. Hold **MENU + REC** while powering on. Release the buttons once startup begins. Check **Menu → Help** for **0.6.89 V27**.

This runs from RAM. Power on normally next time to use the installed firmware. Settings can still write to internal flash. **Auto cleanup** is on by default and can free unreferenced card space. Leave cards with recordings awaiting recovery out of the recorder.

## Install to internal flash

**Flashing replaces the installed application and clears custom settings.** Keep a verified flash backup and the original Zoom 1.90 update. An interrupted update can leave the recorder unable to start. Recovery after an interrupted flash is untested.

1. Copy [SYSTEM.BIN](https://github.com/M45-Software/h4n-firmware/raw/refs/heads/main/SYSTEM.BIN) to the root of a reliable FAT32 card. Eject it and insert it with the recorder off.
2. Connect reliable power. Hold **PLAY/PAUSE** while powering on to open the [Zoom updater](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=134).
3. Check that the target version reads **1.9C**, select **OK** and press the wheel. Leave the card and power connected until the update finishes.
4. Start normally and check **Menu → Help** for **0.6.89 V27**. With Debug info enabled, the build ID is `D9AE0F48`.

## Differences from Zoom 1.90

- Record stereo or four-channel WAV up to **96 kHz / 24-bit**. Four-channel mode writes one interleaved file per part. [Zoom's 4CH mode](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=40) writes two stereo files.
- Choose **WV Lossy** for smaller stereo recordings. Quality settings show MB per minute.
- Browse numbered takes, inspect file details and name folders with the wheel. The supplied images also support experimental microphone spelling.
- Seek with the wheel and play WAV at 0.5× to 2× with optional pitch preservation. WavPack plays at 1×.
- Save standard SFV checksums, verify a take or folder, and measure card read and write speeds. The recorder normally checkpoints recordings every five seconds. Power loss can still cost recent audio.
- This firmware focuses on recording and playback. Zoom's MP3, MTR, effects and USB interface modes are unavailable.

## Build

Use Linux, GNU Make 4.3+, a C99 host compiler, coreutils and TI C5500 Code Generation Tools 4.4.1 with 32-bit executable support. Set `TI_CGT` to the directory containing `bin/cl55` and `lib/rts55x.lib`.

```sh
make TI_CGT=/path/to/ti-cgt-c5500
```

The default build uses the [V27 voice model](assets/v27.dat) and writes both images to `build/v27/`. Run `make check` with the same `TI_CGT` setting to compare them byte for byte with the downloads.

For wheel-only folder editing, set `VOICE_MODEL=` on the make command line or leave out `assets/v27.dat`. This builds **0.6.89** in `build/manual/` with speech recognition and its menu prompts disabled.

## License

The [MIT License](LICENSE) covers our source code, firmware, artwork, documentation, screenshots and [V27 voice model](assets/v27.dat). The model includes speaker-specific pronunciation templates for 38 symbols, classifier weights and lookup tables. It contains no audio recordings.

The Victoria Medium font and TI runtime retain their own terms. Include the [third-party notices](THIRD_PARTY_NOTICES.txt) and [license](LICENSE) when redistributing the firmware.
