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

The default build writes both images to `build/manual/`. It keeps wheel editing and omits speech prompts and recognition. **Menu → Help** shows **0.6.89**.

The two downloads include the V27 model. To reproduce them in `build/v27/` and compare both files byte for byte, supply the separate model locally. The source tree omits that data file.

```sh
make check TI_CGT=/path/to/ti-cgt-c5500 VOICE_MODEL=/path/to/v27.dat
```

<details>
<summary>MIT license and third-party notices</summary>

```text
MIT License

Copyright (c) 2026 Distortions81

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

Victoria Medium by usr_share (assets/victoria.pbm)
CC0 1.0 Universal https://creativecommons.org/publicdomain/zero/1.0/
Font license and source collection https://github.com/olikraus/u8g2/wiki/fntgrpopengameart
Source https://github.com/olikraus/u8g2/blob/8dfee1cedef1c576f8a28fa6333fc84608cb9b60/tools/font/bdf/VictoriaMedium-8.bdf
The LCD subset uses seven-pixel capitals with one row for descenders.
Blank side bearings are trimmed.

Texas Instruments C5500 Code Generation Tools 4.4.1
Runtime support routines linked into the hardware image from rts55x.lib

Copyright (c) 1997-2012 Texas Instruments Incorporated
Copyright (c) 2002-2012 Texas Instruments Incorporated
Copyright (c) 2007-2012 Texas Instruments Incorporated
Copyright (c) 1993-2012 Texas Instruments Incorporated
http://www.ti.com/

 Redistribution and  use in source  and binary forms, with  or without
 modification,  are permitted provided  that the  following conditions
 are met:

    Redistributions  of source  code must  retain the  above copyright
    notice, this list of conditions and the following disclaimer.

    Redistributions in binary form  must reproduce the above copyright
    notice, this  list of conditions  and the following  disclaimer in
    the  documentation  and/or   other  materials  provided  with  the
    distribution.

    Neither the  name of Texas Instruments Incorporated  nor the names
    of its  contributors may  be used to  endorse or  promote products
    derived  from   this  software  without   specific  prior  written
    permission.

 THIS SOFTWARE  IS PROVIDED BY THE COPYRIGHT  HOLDERS AND CONTRIBUTORS
 "AS IS"  AND ANY  EXPRESS OR IMPLIED  WARRANTIES, INCLUDING,  BUT NOT
 LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 A PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT
 OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 SPECIAL,  EXEMPLARY,  OR CONSEQUENTIAL  DAMAGES  (INCLUDING, BUT  NOT
 LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 THEORY OF  LIABILITY, WHETHER IN CONTRACT, STRICT  LIABILITY, OR TORT
 (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

```

</details>
