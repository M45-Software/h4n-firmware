/* SPDX-License-Identifier: MIT */
#include "ui.h"

/* Session only. The boot path initializes GPB6 low. A choice becomes
 * active only after the separate selector and enable writes succeed. */
Word phantom, phantom_choice, phantom_problem, jack_mask;
Word ext_mic, plug_power, plug_problem;
static Word mic_time, mic_count, mic_retry;
static Word last_detected;
static Word disabled_at, sample_time, retry_time, consecutive[2], candidate;
enum { SAMPLE_MS = 4, STABLE = 17, DISCHARGE_MS = 100, TIMEOUT_MS = 1000 };

void phantom_reset(void)
{
    ext_mic = mic_count = plug_problem = 0;
    plug_power = PLUG_OFF;
    mic_time = ticks;
    phantom = phantom_choice = PH_OFF;
    phantom_problem = PH_OK;
    jack_mask = ADC_INVALID;
    last_detected = 3; /* GPIO0/1 start low until detection settles. */
    consecutive[0] = consecutive[1] = 0;
    sample_time = ticks;
}

/* The rear stereo jack uses ADC1 with opposite polarity to the combo
 * jacks. Debounce insertion, but revoke power on the first lost sample. */
static Word mic_present(void)
{
    Word value = read_adc(1);
    return value != ADC_INVALID && value >= 512;
}

void plug_off(void)
{
    if (set_mic_bias(0))
        plug_power = PLUG_OFF;
    else {
        if (plug_power != PLUG_UNKNOWN)
            plug_problem = 1;
        plug_power = PLUG_UNKNOWN;
        mic_retry = ticks;
    }
    redraw = 1;
}

void plug_on(void)
{
    if (mode != MONITOR || plug_power || !ext_mic)
        return;
    if (mic_count || !mic_present()) {
        ext_mic = mic_count = 0;
        return;
    }
    if (set_mic_bias(1))
        plug_power = PLUG_ON;
    else {
        plug_problem = 1;
        plug_off();
    }
}

static void watch_mic(void)
{
    Word present, urgent;
    if (shutdown_ready)
        return;
    if (plug_power == PLUG_UNKNOWN && TICKS(mic_retry) >= 250)
        plug_off();
    if (TICKS(mic_time) < (mic_count || plug_power || page == PLUG_CONFIRM ? SAMPLE_MS : 32))
        return;
    mic_time = ticks;
    present = mic_present();
    urgent = !present && (page == PLUG_CONFIRM || plug_power);
    if (!present && plug_power == PLUG_ON)
        plug_off();
    if (present == ext_mic)
        mic_count = 0;
    else if (urgent || ++mic_count >= STABLE) {
        ext_mic = present;
        mic_count = 0;
        redraw = 1;
    }
}

void phantom_off(void)
{
    phantom = set_phantom(PH_OFF) ? PH_OFF : PH_UNKNOWN;
    retry_time = ticks;
    if (phantom == PH_UNKNOWN)
        phantom_problem = PH_BUS;
    redraw = 1;
}

/* Keep physical detection independent of the analog path selected by
 * the user. An XLR override cannot authorize phantom on a phone plug. */
Word jack_routes(void)
{
    Word i, mask = jack_mask == ADC_INVALID ? last_detected : jack_mask;
    for (i = 0; i < 2; ++i) {
        if (jack_type[i] == JACK_PHONE)
            mask |= 1u << i;
        else if (jack_type[i] == JACK_XLR)
            mask &= ~(1u << i);
    }
    return mask;
}

static Word power_blocked(void)
{
    return (jack_mask | jack_routes()) >= 3;
}

void apply_jacks(void)
{
    if (phantom && power_blocked())
        phantom_off();
    route_jacks(jack_routes());
    redraw = 1;
}

void phantom_begin(void)
{
    phantom_off();
    disabled_at = sample_time = ticks;
    consecutive[0] = consecutive[1] = 0;
}

static Word settled(void)
{
    return consecutive[0] == STABLE && consecutive[1] == STABLE;
}

/* Stock 03E06B debounces each detector independently. Once both inputs
 * are known, contact bounce on one must not block routing the other. */
static void sample_jacks(Word mask)
{
    Word i, next = jack_mask;
    for (i = 0; i < 2; ++i) {
        Word bit = 1u << i;
        if ((mask ^ candidate) & bit)
            consecutive[i] = 0;
        if (consecutive[i] < STABLE)
            ++consecutive[i];
        if (consecutive[i] == STABLE && next != ADC_INVALID)
            next = (next & ~bit) | (mask & bit);
    }
    candidate = mask;
    if (settled())
        next = mask;
    if (next != jack_mask) {
        jack_mask = last_detected = next;
        apply_jacks();
    }
}

/* Keep the analog inputs ready across menu, MIC and four-track changes.
 * Only a confirmed supply request may enable phantom power. */
void phantom_watch(void)
{
    Word a, b;
    Word checking_power = phantom || page == PHANTOM_WAIT;
    watch_mic();
    if (phantom == PH_UNKNOWN) {
        /* Keep the warning visible without reopening a dismissed dialog. */
        if (TICKS(retry_time) >= 250) {
            if (set_phantom(PH_OFF)) {
                phantom = PH_OFF;
                redraw = 1;
            }
            retry_time = ticks;
        }
        return;
    }
    if (shutdown_ready || TICKS(sample_time) < (!checking_power && settled() ? 32 : SAMPLE_MS))
        return;
    sample_time = ticks;
    a = read_adc(2);
    b = read_adc(3);
    if (a == ADC_INVALID || b == ADC_INVALID) {
        consecutive[0] = consecutive[1] = 0;
        jack_mask = ADC_INVALID;
        if (!checking_power)
            return;
        phantom_problem = PH_ADC;
    } else {
        sample_jacks((a <= 511) | ((b <= 511) << 1));
        if (!checking_power || !power_blocked() || (page == PHANTOM_WAIT && !settled()))
            return;
        /* Normal interlock, not a fault. Cancel even a pending enable so
         * removal before the next button poll cannot turn power back on. */
        if (page == PHANTOM_WAIT)
            phantom_choice = PH_OFF;
    }
    if (phantom)
        phantom_off();
}

/* Only the stopped, confirmed page calls this after a valid panel poll.
 * The discharge wait spans polls so Stop, Menu and power still work. */
Word phantom_ready(void)
{
    if (phantom_problem || phantom_choice == PH_OFF)
        return 1;
    if (TICKS(disabled_at) >= TIMEOUT_MS) {
        phantom_problem = PH_ADC;
        return 1;
    }
    if (TICKS(disabled_at) < DISCHARGE_MS || !settled())
        return 0;
    if (mode != MONITOR || phantom != PH_OFF || power_blocked() ||
        (phantom_choice != PH_24 && phantom_choice != PH_48))
        return 1;
    if (!set_phantom(phantom_choice)) {
        phantom_problem = PH_BUS;
        phantom_off();
    } else
        phantom = phantom_choice;
    return 1;
}
