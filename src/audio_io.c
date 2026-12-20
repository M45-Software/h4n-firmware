/* SPDX-License-Identifier: MIT */
#include "audio.h"

/* Only one synchronous SD request can be outstanding. Capture owns the
 * immutable TX source through all FAT runs and retries. Verify uses the
 * previous RX bank. Playback can only consume published source slots. */
static const Word *crc_input;
static Word pending;
static U32 digest;

/* During capture the encoder owns the fast Verify table overlay.
 * Bound the checksum work between RX services to three sectors. */
static void record_step(void)
{
    Word n = pending > 3 * SECTOR ? 3 * SECTOR : pending;
    digest = crc_words(digest, crc_input, n);
    crc_input += n;
    pending -= n;
}

/* Called only from the foreground data wait. No path here may start
 * another bus transfer. Service DMA deadlines before speculative work. */
Word sd_service(void)
{
    service_audio();
    if (pending)
        record_step();
    else if (verify_pending) {
        verify_step();
        return verify_pending;
    } else if (mode == LISTEN && !fault)
        prepare_audio();
    return 0;
}

/* WAV, WavPack batches and the final partial sector share this path.
 * Hash only the actual words, never sector padding. The retry loop lives
 * below this call, so a retry cannot include the same samples twice. */
Word write_audio(File *file, const Word *p, Word words, U32 *crc)
{
    crc_input = p;
    pending = checksums ? words : 0;
    digest = *crc;
    if (!append_data(file, p, (words + SECTOR - 1) >> 8)) {
        pending = 0;
        return 0;
    }
    while (pending) {
        record_step();
        service_audio();
    }
    *crc = digest;
    return 1;
}
