/* SPDX-License-Identifier: MIT */
#ifndef H4N_HAL_H
#define H4N_HAL_H
#include "types.h"
#include "layout.h"
/* HAL. Only the foreground may own I2C or SD. The wait loops can
 * service the audio queues but never re-enter these peripherals. */
Word board_init(void);
void power_down(void);
/* GPIO contains power and card detect. Never use it on a partial read. */
enum { PANEL_MISSED, PANEL_OK, PANEL_KEYS_ONLY };
Word panel_read(Word *report, Word *gpio);
Word panel_page(Word page, const Word *data);
enum { LED_STEREO = 0x80, LED_4CH = 0x40, LED_MTR = 0x20 };
enum { LED_MIC = 0x10, LED_IN1 = 0x20, LED_IN2 = 0x40, LED_REC = 1 };
Word lights(Word mode_led, Word flags);
Word panel_led_packet(Word *packet);
Word light(Word on);
Word set_input(void);
Word set_rate(Word fmt);
Word set_output(Word on);
Word set_volume(void);
/* Reserve the stock LCD bank. Keep all logical PCM slots, moving just
 * the displaced one to the former staging bank at the end. */
static inline U32 slot_address(Word index)
{
    return PCM_BASE + (index == LCD_STAGE_SLOT ? SLOTS : index) * SLOT_BYTES;
}
Word *slot(Word index);
void audio_stop(void);
/* RX uses four words per pair, right sample then left. Four-track frames
 * contain inputs 1/2 followed by the microphone pair in the same layout. */
Word audio_tail(Word *dst);
Word audio_gate(Word pause);
void audio_monitor(void);
const Word *audio_rx(Word *lost);
Word *audio_half(Word index);
void audio_play(Word paused);
/* Return the number of completed DMA halves, or a hardware error. */
#define TX_DMA_ERROR 0xffffu
Word audio_completed(void);
Word sd_init(void);
Word sd_identity(void);
/* One bounded foreground service pass during SD DMA. No nested I/O. */
void sd_service(void);
static inline Word sd_limit(Word write) { return write ? BURST : VERIFY_SECTORS; }
/* Raw device access for media.c only. Filesystem callers use media_io. */
Word sd_transfer(U32 lba, Word *data, Word n, Word writing);
#endif
