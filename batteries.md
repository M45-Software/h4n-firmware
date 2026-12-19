# M45 Firmware for Zoom H4n · Battery life

[Project overview](README.md) · [Recorder manual](manual.md) · [Set up STAMINA](manual.md#stamina-mode)

## Estimated recording time

**Rough room-temperature estimates for two AA cells.** We measured current and calculated recording times, rounded to the nearest half hour. We haven't timed a full discharge. Your runtime can vary considerably with battery condition, temperature, microphone choice, headphone volume, card activity and backlight use.

**For four channels or 96 kHz / 24-bit, turn STAMINA off.** For long stereo sessions, STAMINA uses 44.1 kHz / 16-bit WAV. The rows below run from longest to shortest estimated runtime.

| STAMINA | Recording format | 48 V phantom load | Total at 3 V | Alkaline AA | Rechargeable NiMH | Disposable lithium |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| **On** | Stereo, 44.1 kHz, 16-bit | Off | 126 mA | 14 h | 12.5 h | 22 h |
| **On** | Stereo, 44.1 kHz, 16-bit | On, empty sockets | 138 mA | 13 h | 11.5 h | 20.5 h |
| **On** | Stereo, 44.1 kHz, 16-bit | One mic, average use | 175 mA | 10 h | 9 h | 16 h |
| **On** | Stereo, 44.1 kHz, 16-bit | Two mics, average use | 212 mA | 8 h | 7.5 h | 13 h |
| **Off** | 4 channels, 96 kHz, 24-bit | Off, backlight on | 256 mA | 6 h | 6.5 h | 11 h |
| **Off** | 4 channels, 96 kHz, 24-bit | One mic, backlight on | 305 mA | 4.5 h | 5 h | 9 h |
| **On** | Stereo, 44.1 kHz, 16-bit | One mic, P48 maximum | 314 mA | 4.5 h | 5 h | 9 h |
| **Off** | 4 channels, 96 kHz, 24-bit | Two mics, backlight on | 342 mA | 4 h | 4.5 h | 8 h |
| **On** | Stereo, 44.1 kHz, 16-bit | Two mics, P48 maximum | 502 mA | 2 h | 3 h | 5.5 h |

We measured **126 mA** recording in STAMINA with phantom power off and **305 mA at 3 V** recording four channels with the backlight on and one 48 V mic. The other current figures are estimates. The two tests used different recording settings, so the difference includes more than the effect of the STAMINA switch.

## Choosing a setup

- **Long stereo interviews.** With phantom off, the STAMINA estimate is about 12.5 hours on two 2,000 mAh NiMH cells. Check that stereo 44.1 kHz / 16-bit WAV suits the job. STAMINA skips checksums for new takes.
- **Four-channel sessions.** With the backlight on and one mic like ours, plan around 5 hours on the same NiMH pair. A second similar mic brings the estimate to about 4.5 hours. Test your setup before counting on it for an entire session.
- **Phantom-powered mics.** The average-use rows use one test mic as a reference. The P48 maximum rows model a much heavier load. A mic's own power requirements can make a large difference.

## How we estimated the load

At idle we saw 111 mA with phantom off, 123 mA with phantom on and empty sockets, and 160 mA with one mic. Assuming comparable conditions, that gives **12 mA for the shared supply** and **37 mA per similar mic** at the battery input. We assume those differences carry over to recording.

- In STAMINA, adding the shared supply and two mics to 126 mA gives **212 mA**.
- With STAMINA off, the 305 mA reading already includes one mic and the shared supply. Subtracting 49 mA gives **256 mA** with phantom off. Adding 37 mA to the measured reading gives **342 mA** with two mics.

The P48 maximum examples assume 10 mA per mic at 48 V and 85% conversion efficiency. These are estimates of battery demand. The recorder's maximum output remains unverified.

## Battery assumptions and shutdown voltage

We divide the estimated energy of the pair by the recorder's power draw at 3 V. For example, 305 mA at 3 V is 0.915 W. Dividing 4.8 Wh by 0.915 W gives just under 5 hours and 15 minutes, which rounds to 5 hours in the table.

Our H4n shut down at about **1.65 V across both AAs** during four-channel recording with STAMINA off and about **1.4 V** during stereo recording with STAMINA on. These are observations from our recorder. The shutdown voltage can vary with the load.

The alkaline estimates use [Duracell Coppertop AA discharge curves](https://datasheet.ersaelectronics.com/static/datasheets/duracell/duracell-aa.pdf#page=2) down to 0.8 V per cell (1.6 V total). That may overestimate four-channel runtime and excludes any STAMINA runtime below 1.6 V. We assume 4.8 Wh for two 2,000 mAh NiMH cells and 8.4 Wh for two disposable lithium AAs.

Disposable 1.5 V lithium AAs (Li-FeS₂) worked in our original H4n. [Zoom's manual](https://zoomcorp.com/media/documents/H4n-manual.pdf#page=19) lists alkaline and NiMH cells.
