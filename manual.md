# M45 Firmware for Zoom H4n · Recorder manual

[Project overview](README.md) · [Install firmware](README.md#install-to-internal-flash) · [Try from SD](README.md#try-from-sd) · [Battery life](batteries.md)

This guide covers M45 Software’s independent firmware for the **original Zoom H4n**. Open **Menu → Help** to see which firmware is running.

[First recording](#make-your-first-recording) · [Four channels](#record-four-channels) · [Controls](#controls) · [Quality](#choose-recording-quality) · [Inputs](#inputs-and-microphone-power) · [Folders](#name-a-folder) · [Playback](#playback-and-take-details) · [Checkpoints](#recording-checkpoints) · [Verify](#verify-and-copy-recordings) · [Cards](#cards-and-storage) · [STAMINA](#stamina-mode) · [Troubleshooting](#troubleshooting) · [Return to Zoom](#return-to-zoom-firmware)

## Make your first recording

**How do I know I’m recording?** Look for **REC** at the top and **ELAPSED** counting up at the bottom. If you see **STOP** and **NEXT**, the meters can still move, but no audio is being saved.

| STOP · Setting levels | REC · Recording |
| --- | --- |
| ![STOP with meters and NEXT 1](screenshots/stopped.png) | ![REC with TAKE 1 and five seconds elapsed](screenshots/rolling.png) |

**Avoid stopping a take by accident.** M45 skips standby. Press **REC** once to start and **STOP** to finish. A double press of REC or a stray tap on PLAY/PAUSE keeps the same take rolling. If you might bump STOP, slide the switch to [HOLD](#controls) after recording starts.

1. Start with a [recording card](#cards-and-storage) in the recorder. For a stereo test, check that **Tracks** is **2** in [Quality](#choose-recording-quality). Return home, press **MIC** and speak toward the built-in mics.
2. Watch the meters. Adjust **REC LEVEL** until loud sounds stay below 0 dB. Press the wheel to clear old clip marks.
3. Press **REC** once. Watch **NEXT** change to **TAKE** and check that **ELAPSED** advances.
4. Press **STOP** and wait for **Take saved** before removing the card or switching off.
5. Press **PLAY** to hear the latest numbered take. Use **VOL** to adjust playback volume.

### If you’re used to Zoom firmware

| Control or indicator | [Zoom firmware](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=22) in stereo | M45 |
| --- | --- | --- |
| First REC press from STOP | Enters standby | Starts recording |
| Blinking REC light | Standby or paused | Recording |
| PLAY/PAUSE while recording | Pauses the take | Recording continues |
| REC while recording a WAV | Adds a mark | Recording continues without a mark |

M45 also leaves out Zoom’s MP3 recording, multitrack overdubbing, effects and USB audio interface. If you rely on these, [try M45 from SD](README.md#try-from-sd) and keep Zoom installed.

## Record four channels

Capture two external sources and the stereo mics together. [Zoom’s 4CH mode](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=138) saves two stereo files at up to 48 kHz. M45 stores all four channels in each WAV part at up to 96 kHz / 24-bit.

1. Switch [STAMINA](#stamina-mode) off before startup. Connect your external sources to inputs 1 and 2. Check [microphone power](#inputs-and-microphone-power) if needed.
2. While stopped, press **4 · WAV/MP3**. Press the wheel to edit each row, turn to change the value and press again to keep it. Set **Tracks** to **4**, **Sample rate** to **96 kHz** and **Bit depth** to **24 bit**. “4CH WAV only” means four channels always use WAV.
3. Check the estimate at the top. These settings use about **69.1 MB/min**. Press **STOP** to return home.
4. Press the round **INPUT 1**, **INPUT 2** or **MIC** button, then use **REC LEVEL**. To link the external gains, press both round input buttons together. Both adopt the lower setting. Look for the bracket and recheck the levels.
5. Press **REC** once. Check all four meters and the advancing timer. Press **STOP**, wait for **Take saved**, then [verify the take](#verify-and-copy-recordings).

![Four tracks at 96 kHz and 24 bits with the storage estimate](screenshots/quality-96.png)

**In your editor**, channels 1 and 2 are the external inputs. Channels 3 and 4 are mic left and right. **On the recorder**, stereo playback averages 1 and 3 on the left and 2 and 4 on the right. The file keeps all four channels separate.

## Controls

Turn the wheel to move, press it to select, and press **MENU** to go back. **STOP** returns home from menus. During recording, **STOP** finishes the take.

| Button | When to use it |
| --- | --- |
| **1 · FOLDER** | While stopped, choose or name a folder. |
| **2 · FILE** | While stopped, browse the current folder's takes. |
| **3 · SPEED** | While playing or paused, change WAV playback speed. |
| **4 · WAV/MP3** | While stopped, open Quality. This firmware records WAV or stereo WavPack. |
| **MIC**, round **INPUT 1** and **INPUT 2** | Select a source or choose which gain to adjust. These are the round lights below the numbered buttons. |

Slide the power switch to **HOLD** to lock the buttons and wheel. Recording and playback continue. A blocked press shows **Controls locked** and **Slide to unlock** for two seconds. Slide back to center, release held buttons and press again.

To shut down, hold the power switch toward POWER for about 1.5 seconds. Release early to cancel. If you see **STOP RECORDING FIRST**, press **STOP**, wait for the save, then hold the switch again.

## Choose recording quality

Open **Menu → Settings → Quality** or press **4** while stopped. Press the wheel to edit a row, turn to change it and press again to keep the value. **STOP** returns home. If you see **STAMINA**, [restart with the switch off](#stamina-mode) to change quality.

![Quality menu showing the estimated storage per minute](screenshots/quality.png)

- **Sample rate** offers 44.1, 48 and 96 kHz. The home screen abbreviates 44.1 to **44**.
- **Bit depth** offers 16 or 24 bits for WAV. Stereo 48 kHz / 24-bit WAV is the starting setting unless the recorder has saved or imported settings.
- **Tracks** selects two or four channels. Four-channel mode records both input pairs in a single WAV file per part. Inputs 1 and 2 occupy the first two channels, followed by the stereo mic pair.
- **File type** offers WAV for uncompressed audio or **WV Lossy** for smaller stereo files. WV Lossy uses a 24-bit input and discards some audio detail. Long 96 kHz WV Lossy recording is still experimental.

The top line estimates megabytes per minute. For example, at 48 kHz / 24-bit, stereo WAV uses about 17.3 MB/min, four-channel WAV about 34.6 MB/min and stereo WV Lossy about 3.6 MB/min.

## Inputs and microphone power

![Four recording meters with input labels, remaining time and take number](screenshots/recording.png)

**Stereo.** Press **MIC** for the mic pair or either round **INPUT** button for the external pair. Input 1 is left and input 2 is right. In STAMINA, choose the pair before starting the take.

**Four channels.** Both pairs continue recording while you adjust levels. Press **MIC**, **INPUT 1** or **INPUT 2**, then use **REC LEVEL**. The pop-up names the gain you are changing. Hold a level button to repeat.

**Linked gain.** Press both round input buttons together on the home screen to link or unlink the external gains. They start independent. Linking sets both to the lower gain. A bracket beside the meters identifies a linked pair. The built-in mics always share one gain.

### XLR and quarter-inch inputs

Open **Settings → Inputs → Input types**. Each jack can follow the plug detector with **Auto**, or you can choose **Balanced** for XLR or **1/4 Phone** for the unbalanced quarter-inch input. Meter labels show the selected path.

**Both XLR sockets share one phantom power setting.** Before enabling power, check that both connected devices accept the selected voltage.

1. While stopped, open **Settings → Inputs → Phantom power**.
2. Choose **24V** or **48V**, press the wheel and review the confirmation. Press **REC** to turn it on or **MENU** to cancel.
3. Check the voltage beside the meters. To turn power off, select **Off** and press the wheel.

### Rear EXT MIC jack

The rear 3.5 mm input shares the MIC pair. Look for **EXT** beside L/R or tracks 3 and 4. Leave plug-in power off for a self-powered mic. If the mic requires it, connect the mic while stopped, open **Settings → Inputs → Input types → EXT MIC**, press the wheel and confirm with **REC**.

Unplugging the rear mic switches plug-in power off. Rear jack detection and plug-in voltage still need hardware confirmation. Both this setting and XLR phantom power start off at every boot.

## Recording alerts and display

- **Clipping Flash** under **Settings → Inputs** flashes the affected input light three times. **All LEDs** flashes the input lights, mode lights and backlight together. **Off** leaves the clip marks on the display.
- **Time alert** under **Settings → Record + playback** sets a warning from 1 to 15 minutes. Remaining time blinks at 15 minutes. The backlight flashes when a take crosses your chosen threshold, which defaults to two minutes. Starting below that threshold skips the backlight alert.
- **Settings → Display** lets you preview eight contrast levels and choose a backlight timeout of 30 seconds, 1, 5 or 15 minutes, or leave it on or off. **Low battery dim** replaces normal lighting with brief warning pulses when the gauge is empty. Turn it off to keep normal lighting and the blinking battery icon.

The recorder saves preferences internally, including gains, volume and the selected folder. It batches changes and saves pending edits during normal shutdown. Settings can persist even when you run from SD.

## Name a folder

Press **FOLDER** or open **Menu → Folder**. A checkmark identifies the current folder. Each folder has its own numbering and playback list. Choose **New folder** or **Rename current**. Names can use up to 20 uppercase letters, digits, spaces and dashes. Leave spaces off the ends.

**With the wheel**, move to a character and press to edit. Turn to choose a replacement and press to keep it. **MENU** undoes that character edit. In the editor, **1** jumps to letters and spaces, **2** to digits and dash, **3** inserts a character and **4** deletes one.

**By voice**, press **REC** when the screen offers **SPEAK**. Wait for **Listening**, then say one letter or number at a time with short pauses. You can also say “dash” or “space.” Press **REC** for **DONE** or pause for three seconds. A session lasts up to 30 seconds. Recognition is experimental. Check underlined characters carefully.

**To save**, press **REC** for **DONE** if you're still editing. Wait for the full preview, release **REC**, then press **REC** again to save. Press **MENU** to correct the name instead. If the field stays empty, return to the folder list and reopen **Rename current** to restore the existing name.

## Playback and take details

Press **2 · FILE** to browse numbered M45 takes in the selected folder. Zoom’s original recording folders won’t appear here. Highlight a take and press **PLAY** to listen. Press the wheel instead to see its filename, folder, duration, size, recording quality, number of parts and checksum status.

While playing or paused, **CARD LEFT** estimates how much more you can record on the card. **ELAPSED** shows your position in the take. Open the take’s details for its full length.

Press **3 · SPEED** while playing or paused to change WAV playback speed. If you see **Press PLAY first**, start playback and try again. WavPack plays at normal speed, but you can still seek through the take.

| During playback or pause | Action |
| --- | --- |
| **PLAY** | Pause or resume. |
| Turn the wheel | Down moves ahead, up goes back. Slow turns move one second, fast turns move ten. Pause briefly or press the wheel to apply. |
| Tap **REW** or **FF** | Jump to the older or newer take in this folder. |
| Hold **REW** or **FF** | Scan in ten-second steps. Release to seek. |
| **SPEED** | Cycle through 1×, 1.25×, 1.5×, 1.75×, 2× and 0.5× for WAV. WavPack plays at 1×. |
| **MENU** or **STOP** | MENU returns to the file list if you started there. STOP returns home. |

**Settings → Record + playback → Keep pitch** is on by default. Turn it off to let pitch change with playback speed. Use 1× when judging sound quality. Speed changes affect playback only.

**To delete a take**, press **REC** on its details screen. Release the button, review the confirmation and press **REC** again. **MENU** cancels. Deletion removes every part of the take and its associated checksums and reports. It cannot be undone.

## Recording checkpoints

M45 updates the playable length of the current take about **every 5 seconds** in normal mode and **every 30 seconds** in STAMINA. These updates are called checkpoints. They happen automatically while you record, in the same file.

If power cuts out, you may still be able to play the take up to the last completed checkpoint. The recorder gives audio capture priority, so the interval can be longer. A power cut before the first checkpoint or during a file update can leave the take unplayable.

For a complete take, press **STOP** and wait for **Take saved** before switching off.

## Verify and copy recordings

**To check one take**, press **2 · FILE**, highlight it and press the wheel for details. Press the wheel again to check the file. **Verified** means the file matches its saved checksum. On this screen **REC** opens a delete confirmation. Press **MENU** to cancel it.

For example, copy `H4NTAKES/T0001.WAV` and `H4NTAKES/T0001.SFV` together. If you chose another folder, look there instead.

**Settings → Record + playback → Include checksums** is on by default in normal mode. Each saved part gets a matching `.sfv` file. Copy those files alongside the audio. Keep every part of a long take together, including files such as `T0001.WAV` and `T0001_1.WAV`.

![Checking take two of six in a folder](screenshots/verify.png)

### Check the whole folder

1. Open **Menu → Verify take**. The newest take is selected. Turn up one step for **Verify all** in the current folder.
2. Press the wheel to start. The document fills from the top as the recorder checks the current take. After about a second, an estimate of the time left appears. Short checks may finish sooner. With **Verify all**, the heading shows your place in the folder. The percentage and time left cover the current take, including all its parts, and reset for each take. **STOP** or **MENU** cancels.
3. After a folder check, choose **VIEW** to see individual results.

**Ready to check** means the take has a saved checksum. Select **CHECK** in the take’s details to verify it. Verification compares the stored file with its saved checksum. It cannot detect sound that never reached the file. If you see **Take saved WITH GAP**, keep the accompanying text report and listen to the take even if verification passes.

## Cards and storage

**SD trial and firmware update.** Use a FAT32 SDHC card. A smaller card or partition loads firmware faster.

**Recording and playback.** Use FAT32 or exFAT. We tested recording, playback, verification and speed tests on a 64 GB exFAT card. FAT16 is unsupported. If you started M45 from SD, wait for the home screen before swapping in an exFAT card. Only swap cards while stopped, after saves and other card operations finish. Wait for the home screen again before pressing REC.

**Long recordings.** FAT32 splits long takes into parts. On exFAT, M45 uses RF64 for WAV files larger than 4 GiB. If your editor can’t open RF64, turn on **Settings → Record + playback → Split at 4 GB** before recording. Leave the hidden recovery file `H4NLOG.DAT` on the exFAT card.

**SDXC support is experimental.** We tested a **512 GB card** and the H4n recognized it. The firmware can theoretically address cards up to **2 TB**. We haven't tested cards larger than 512 GB on hardware. Zoom's bootloader handles SD startup and firmware updates separately.

- **Checking card** shows moving dots while the recorder detects the card. If it needs to count free space, the card capacity appears above the icon. The icon fills from the top and the percentage shows how much it has checked. You can record once Home appears, even if the background scan is still running.
- **Menu → Card → Speed test** needs 16 MB free. Press the wheel to start. The recorder writes a temporary file, then reads it back. The card icon fills once for **Writing** and again for **Reading**. The results show the average speed and longest transfer time for each direction.
- **Auto cleanup** under **Settings → Record + playback** applies to FAT32 only and is on by default. A spinning half-circle means the recorder is checking free space. It can reclaim space left behind by interrupted writes when stopped.
- **Menu → Card → Erase card** deletes all partitions and files, including any boot files, then creates one FAT32 or exFAT volume. Choose FAT32 for an SD trial or firmware update. Back up the whole card first. Follow both confirmation screens only if you intend to erase everything.

## STAMINA mode

Set the switch in the battery compartment before starting on batteries. Look for **STAMINA** and **44/16** on the home screen. Switch changes take effect after a restart. To restore normal quality settings, switch STAMINA off and restart.

STAMINA uses 44.1 kHz / 16-bit stereo WAV for recording and playback. The REC light pulses briefly every two seconds. The backlight times out within ten seconds. New takes skip checksums. You can still verify older takes that have checksum files.

[Compare estimated recording times for two AA batteries](batteries.md)

## Troubleshooting

| What you see | What to do |
| --- | --- |
| **NO CARD** | Insert a FAT32 or exFAT recording card. The meters can still move without a card. |
| **Unsupported format** | Check the card's format on a computer. Back up the files before considering erasure. |
| **Cannot read card** | Press **STOP** to retry. If the error returns, try a known working card. |
| **CARD FULL** | The recorder tries to save what it has written. Press **STOP** to dismiss the warning and check the take. |
| **Cannot verify** | Check for a matching SFV file. STAMINA and normal recordings made with checksums off won't have one. |
| **CHECK FAILED** | Keep the original audio and checksum together. Make a separate copy before investigating. |
| **Settings NOT SAVED** | Check **Menu → Help**. Enable **Settings → Display → Debug info** and note the settings status, codes and build ID. Settings are stored inside the H4n. |

## Return to Zoom firmware

**After an SD trial**, press STOP and wait for any save to finish. Turn the recorder off, remove the trial card and start normally without holding any buttons. The installed firmware starts again. M45 can save its own settings internally during a trial.

**After installation**, removing the card leaves M45 installed. Before installing, keep a verified copy of your recorder’s flash memory and download the firmware for the **original H4n** from [Zoom support](https://zoomcorp.com/en/us/handheld-recorders/handheld-recorders/h4n/h4n-support/). Copying your recordings or downloading an updater does not back up the recorder’s flash. If you need a guaranteed way back, use the SD trial.

To reinstall Zoom firmware on a working recorder, follow [Zoom’s update instructions](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=134) with **Zoom’s SYSTEM.BIN** on a separate FAT32 card. Hold **PLAY/PAUSE** while powering on. Check the target against Zoom’s download before confirming. If the updater rejects the file or shows an unexpected target, stop. Keep power connected and the card inserted throughout any update. Recovery after an interrupted update is untested.

[Back to the project overview](README.md)
