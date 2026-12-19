# H4n recorder firmware · 0.6.114

For the **original Zoom H4n** with the TI C55x processor only. Do not install on the H4n Pro, H4essential or other models. This is independent, experimental firmware.

| Four-channel recording | Recording quality | Take verification |
| :---: | :---: | :---: |
| ![Four recording meters](screenshots/recording.png) | ![Quality settings for stereo WavPack](screenshots/quality.png) | ![Checking the second of six takes](screenshots/verify.png) |

## New in this release

- Press **MIC** or either round **INPUT** button to select the stereo source. Press **1 + 2** together to link or unlink the external gains. They start independent.
- **Settings → Inputs** groups jack types, linked gain, **Clipping Flash** and phantom power. The default **Channel** setting flashes the affected input light three times. Choose **All LEDs** for a more visible warning or **Off** for LCD clip marks alone.
- **Phantom power** controls both XLR sockets together. While stopped, choose **24 V** or **48 V** and press **REC** to confirm. Check that both connected devices accept the selected voltage before enabling it.
- The rear **EXT MIC** jack shares the MIC pair. An **EXT** label appears beside L/R or tracks 3 and 4. For a compatible mic that needs plug-in power, open **Settings → Inputs → Input types → EXT MIC** and confirm with **REC**. Unplugging switches it off. Both power controls start off at boot. Rear jack detection and plug-in voltage still need hardware confirmation.
- Set **STAMINA** before powering on with batteries. Moving the switch while running displays a restart reminder. In STAMINA, recording and playback use stereo 44.1 kHz / 16-bit WAV. The backlight times out within ten seconds, REC briefly pulses every two seconds and new takes skip checksums.

## Choose a card for booting or flashing

The H4n can load both `BOOT_DATA.BIN` and `SYSTEM.BIN` faster from a **smaller FAT32 card or partition**. An 8 GB SDHC card or a single 8 GB FAT32 partition on a larger SDHC card works well. A full 32 GB volume can leave the recorder on **Please Wait** much longer.

Back up your recordings before formatting or repartitioning a card.

## Try it from SD first

1. Use a spare **FAT32** SDHC card.
2. Download [BOOT_DATA.BIN](https://github.com/M45-Software/h4n-firmware/raw/refs/heads/main/BOOT_DATA.BIN) and copy it to the root of the card. Eject the card and insert it with the recorder off.
3. Hold **MENU + REC** while powering on. Release the buttons once startup begins. Check **Menu → Help** for **0.6.114 V27**.

This runs from RAM. Power on normally next time to use the installed firmware. Settings can still write to internal flash. **Auto cleanup** is on by default and can free unreferenced card space. Leave cards with recordings awaiting recovery out of the recorder.

## Install to internal flash

**Flashing replaces the installed application and clears custom settings.** Keep a verified flash backup and the original Zoom 1.90 update. An interrupted update can leave the recorder unable to start. Recovery after an interrupted flash is untested.

1. Copy [SYSTEM.BIN](https://github.com/M45-Software/h4n-firmware/raw/refs/heads/main/SYSTEM.BIN) to the root of a reliable FAT32 card. Eject it and insert it with the recorder off.
2. Connect reliable power. Hold **PLAY/PAUSE** while powering on to open the [Zoom updater](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=134).
3. Check that the target version reads **1.9C**, select **OK** and press the wheel. Leave the card and power connected until the update finishes.
4. Start normally and check **Menu → Help** for **0.6.114 V27**. With Debug info enabled, the build ID is `5F4CD51F`.

## Differences from Zoom 1.90

- Record stereo or four-channel WAV up to **96 kHz / 24-bit**. Four-channel mode writes one interleaved file per part. [Zoom's 4CH mode](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=40) writes two stereo files.
- Choose **WV Lossy** for smaller stereo recordings. Quality settings show MB per minute.
- Browse numbered takes, inspect file details and name folders with the wheel. The supplied images also support experimental microphone spelling.
- Seek with the wheel and play WAV at 0.5× to 2× with optional pitch preservation. WavPack plays at 1×.
- Save standard SFV checksums, verify a take or folder, and measure card read and write speeds. The recorder checkpoints recordings every five seconds in normal mode and every 30 seconds in STAMINA. Power loss can still cost recent audio.
- This firmware focuses on recording and playback. Zoom's MP3, MTR, effects and USB interface modes are unavailable.

## STAMINA battery estimates

**Rough room-temperature estimates only. Your runtime could be very different.** These are calculations for two AA cells in series. We measured 126 mA while recording and use 3 V as the reference supply. We haven't timed a full discharge.

| 48 V phantom load | Total at 3 V | Rechargeable NiMH | Disposable lithium¹ |
| --- | ---: | ---: | ---: |
| Off | 126 mA | 12.5 h | 22 h |
| On, empty sockets | 138 mA | 11.5 h | 20.5 h |
| One mic, average use | 175 mA | 9 h | 16 h |
| Two mics, average use | 212 mA | 7.5 h | 13 h |
| One mic, P48 maximum | 314 mA | 5 h | 9 h |
| Two mics, P48 maximum | 502 mA | 3 h | 5.5 h |

Average use extrapolates from one mic, assuming comparable idle readings of 111 mA with phantom off, 123 mA with empty sockets and 160 mA with one mic. The maximum-load example assumes 10 mA per mic at 48 V and 85% conversion efficiency. The H4n's maximum output remains unverified.

¹ [Zoom specifies alkaline or NiMH cells](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=19). We assume 4.8 Wh for two 2,000 mAh NiMH cells. Disposable lithium is an energy comparison only, assuming 8.4 Wh for two single-use lithium iron disulfide cells. Compatibility is unverified.

## Build

Use Linux, GNU Make 4.3+, a C99 host compiler, coreutils and TI C5500 Code Generation Tools 4.4.1 with 32-bit executable support. Set `TI_CGT` to the directory containing `bin/cl55` and `lib/rts55x.lib`.

```sh
make TI_CGT=/path/to/ti-cgt-c5500
```

The default build uses the [V27 voice model](assets/v27.dat) and writes both images to `build/v27/`. Run `make check` with the same `TI_CGT` setting to compare them byte for byte with the downloads.

For wheel-only folder editing, set `VOICE_MODEL=` on the make command line or leave out `assets/v27.dat`. This builds **0.6.114** in `build/manual/` with speech recognition and its menu prompts disabled.

## License

The [MIT License](LICENSE) covers our source code, firmware, artwork, documentation, screenshots and [V27 voice model](assets/v27.dat). The model includes speaker-specific pronunciation templates for 38 symbols, classifier weights and lookup tables. It contains no audio recordings.

The Victoria Medium font and TI runtime retain their own terms. Include the [third-party notices](THIRD_PARTY_NOTICES.txt) and [license](LICENSE) when redistributing the firmware.
