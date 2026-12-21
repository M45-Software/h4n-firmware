# M45 Firmware for Zoom H4n

Independent, [MIT-licensed](LICENSE) firmware developed by **M45 Software**. Zoom and H4n are trademarks or product names of Zoom Corporation. Zoom Corporation is unaffiliated with this project and does not sponsor or endorse it.

Record four channels in one WAV file, spot clipping from across the room and check your takes before you pack up. Install M45 firmware to run it at every startup, or try it from an SD card for one session.

**Original Zoom H4n only.** This experimental build is for the TI C55x model. Do not use it on the H4n Pro, H4essential or any other recorder.

> **Use at your own risk.** This experimental firmware comes [without warranty](LICENSE), whether you install it or run it from SD. Recordings can be lost or corrupted. Back up your files and make a test recording before an important session.

**[Install guide](#install-to-internal-flash)** · [SD trial guide](#try-from-sd) · [Recorder manual](manual.md) · [Battery life and STAMINA](batteries.md) · [Join Discord](https://discord.gg/WQphbp59R9)

**[Download the latest release](https://github.com/M45-Software/h4n-firmware/releases/latest)**. Choose `SYSTEM.BIN` to install the firmware or `BOOT_DATA.BIN` to try it from SD.

## What you gain over stock firmware

### Start recording sooner

With a 32 GB card in our original H4n, we waited **about 3 seconds after the Zoom logo appeared**, down from **about 45 seconds with Zoom’s stock firmware**. Power-up, the bootloader and the opening animation took about four seconds on both. That puts the total wait from the power switch at **roughly 7 seconds versus 49 seconds** in this test.

When you swap FAT32 cards, M45 uses the saved free-space count if it’s valid. We tested a 32 GB card with that count marked unknown. **Checking Card took under 3 seconds.** We could start recording as soon as the home screen appeared, while the rest of the scan ran in the background.

| 32 GB card test | Elapsed time |
| --- | ---: |
| Free-space recount | Under 3 seconds |
| Background scan | About 5 seconds |
| **Recount and scan combined** | **About 8 seconds** |
| Quick FAT32 format (separate test) | About 2 seconds |

We measured these times on an original H4n running M45 firmware. Results vary by card.

**Erase card** lets you choose FAT32 or exFAT. Back up the card first. Formatting deletes all partitions and files.

### Record four channels in one file

Capture two external inputs and the built-in stereo mics at up to **96 kHz / 24-bit**. [Zoom's 4CH mode](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=40) saves two stereo files. This firmware keeps all four channels in one WAV file per part, so you can bring each part into your editor in one step.

| Four-channel recording | Recording quality | Take verification |
| :---: | :---: | :---: |
| ![Four recording meters](screenshots/recording.png) | ![Quality settings for stereo WavPack](screenshots/quality.png) | ![Checking the second of six takes](screenshots/verify.png) |

### See what you're recording

- **Start with one press of REC.** Recording starts immediately. Pressing REC again or tapping PLAY/PAUSE keeps the take rolling. Press STOP to finish.
- **Four live meters** show each channel's peaks and clipping. Beside the meters you can see which inputs share gain, whether a jack is set to XLR or ¼″, and where phantom power is active.
- **Set levels without losing sight of the meters.** A small pop-up shows the gain or volume as you adjust it. Set the two external gains separately or press both round input buttons together to link them.
- **Pick up where you left off.** The recorder remembers your gains, playback volume, recording settings and selected folder across restarts and card changes. Mic power starts off each time.
- **Make the screen easier to read.** Preview eight contrast levels and choose how long the backlight stays on. A blinking battery icon and optional backlight pulses warn you when power is low.

### Catch problems in the field

- **Spot clipping without watching the screen.** The affected input light flashes three times. Choose **All LEDs** to flash the input lights, mode lights and backlight together.
- **Know when time is running out.** See the take number, elapsed time and remaining card time at a glance. Choose a warning from 1 to 15 minutes. The backlight flashes when a recording crosses that limit.
- **Lock the controls during a take.** Slide to **HOLD** to block accidental button presses and wheel turns. The meters and alerts stay active. If you try a control, a brief dialog shows how to unlock it.
- **[Automatic recording checkpoints](manual.md#recording-checkpoints).** M45 updates the playable length of the take about every five seconds, or every 30 seconds in STAMINA. If power cuts out, you may still be able to play the take up to the last completed checkpoint.
- **Check files before you pack up.** [Verify a take or a whole folder](manual.md#verify-and-copy-recordings) against saved checksums. Verify estimates the time left for each take. A separate recording report flags gaps in the captured audio.

### Make space for longer sessions

- **See the cost of each quality setting.** At 48 kHz / 24-bit, stereo WAV uses about **17.3 MB per minute**. Stereo **WV Lossy** uses **3.6 MB per minute**. The [Quality screen](manual.md#choose-recording-quality) updates as you turn the wheel.
- **Experimental SDXC support.** We tested a **512 GB card** and the H4n recognized it. Larger cards up to **2 TB** may work, but we haven't tested them on hardware. Use [FAT32 or exFAT for recordings](manual.md#cards-and-storage). SD boot and firmware updates require FAT32.
- **Keep long WAV recordings together.** On exFAT, the recorder switches to RF64 for files larger than 4 GiB. If your editor needs smaller files, enable **Split at 4 GB**.
- **Reclaim unused space.** A background scan checks FAT32 cards while you work. [Auto cleanup](manual.md#cards-and-storage) can free space left behind by interrupted writes once the recorder is stopped.
- **Stretch a pair of AAs.** STAMINA slows the processor, switches off unused inputs and limits the lights. [Compare estimated recording times](batteries.md) for alkaline, rechargeable NiMH and disposable lithium batteries, with and without phantom power.

### Find and review takes

- **Name folders on location.** Use the wheel or [spell a name aloud](manual.md#name-a-folder), one letter or number at a time. Review and correct the name before saving. Voice recognition is experimental.
- **See what's in a take.** Check the filename, folder, duration, size, audio quality and verification status. The recorder groups the parts of a long take so you can play, verify or delete them together.
- **Review an interview faster.** Play WAV recordings at **0.5× to 2×** with **Keep pitch** on or off. Turn the wheel slowly to seek by one second or quickly to jump ten seconds. WavPack plays at 1×.

**Before you switch** — This firmware omits Zoom's MP3 recording, multitrack overdubbing (MTR), effects and USB audio interface. If you use those features, keep Zoom's firmware installed and [try M45 from SD](#try-from-sd).

## Install to internal flash

Install **SYSTEM.BIN** once to start M45 firmware every time you turn on the original H4n. After the update finishes, you can remove the update card.

**Installation replaces the installed firmware and clears custom settings.** Keep a verified backup of the recorder's flash memory and the original Zoom update for your H4n. If power fails during installation, the recorder may no longer start. Recovery after an interrupted update is untested.

1. Download **SYSTEM.BIN** from the latest release on [GitHub Releases](https://github.com/M45-Software/h4n-firmware/releases). Copy it to the top level of a reliable FAT32 card. Eject the card and insert it with the H4n off.
2. Connect reliable power. Hold **PLAY/PAUSE** while powering on to open the [Zoom updater](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=134).
3. Review the update prompt. If the target matches the release instructions, select **OK** and press the wheel. Leave the card and power connected until the update finishes.
4. Start the recorder normally. You can check the installed firmware under **Menu → Help**.

## Try from SD

You'll need a spare **FAT32 SDHC card**. Zoom’s bootloader loads firmware and installs updates faster from a smaller card or partition. Back up your recordings before formatting or repartitioning.

1. Download **BOOT_DATA.BIN** from the latest release on [GitHub Releases](https://github.com/M45-Software/h4n-firmware/releases). Copy it to the top level of the card, outside any folder.
2. Eject the card from your computer and insert it with the H4n off.
3. Hold **MENU + REC** while powering on. Release the buttons once startup begins.
4. Once the home screen appears, you can check the running firmware under **Menu → Help**.

**To go back**, turn the H4n off and power on normally. The SD version runs from memory for one session. Changes to settings can still be saved inside the recorder.

## Start recording

[Make your first recording](manual.md#make-your-first-recording) · [Set up four channels](manual.md#choose-recording-quality) · [Connect microphones](manual.md#inputs-and-microphone-power) · [Plan battery life](batteries.md)

## Build

We build both firmware images locally and upload them manually to [GitHub Releases](https://github.com/M45-Software/h4n-firmware/releases). Our build uses TI’s C5500 compiler and linker, which TI distributes separately under its own license. We don’t bundle those tools or run firmware builds in GitHub Actions.

To build from source, obtain the Linux tools from [TI’s C55x compiler archive](https://software-dl.ti.com/codegen/non-esd/downloads/download_archive.htm#C5500).

Use Linux, GNU Make 4.3+, a C99 host compiler, coreutils and TI C5500 Code Generation Tools 4.4.1 with 32-bit executable support. Set `TI_CGT` to the directory containing `bin/cl55` and `lib/rts55x.lib`.

```sh
make TI_CGT=/path/to/ti-cgt-c5500
```

The default build uses the [voice model](assets/v27.dat) and writes both images to `build/v27/`. To verify a specific release, check out its Git tag and run `make check` with the same `TI_CGT` setting. This compares both rebuilt images byte for byte with the copies in that tag.

For wheel-only folder editing, set `VOICE_MODEL=` on the make command line or leave out `assets/v27.dat`. This writes the images to `build/manual/` with speech recognition and its menu prompts disabled.

## License

The [MIT License](LICENSE) covers our source code, firmware, artwork, documentation, screenshots and [voice model](assets/v27.dat). The model includes speaker-specific pronunciation templates for 38 symbols, classifier weights and lookup tables. It contains no audio recordings.

The Victoria Medium font and TI runtime retain their own terms. Include the [third-party notices](THIRD_PARTY_NOTICES.txt) and [license](LICENSE) when redistributing the firmware.
