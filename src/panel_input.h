/* SPDX-License-Identifier: MIT */
#ifndef H4N_PANEL_INPUT_H
#define H4N_PANEL_INPUT_H
#include "recorder.h"

/* Private to panel.c and transport.c. Screens consume control_action(). */
typedef struct {
    Word keys, transport, play, input_a, input_b, chord;
} PanelInput;
extern PanelInput buttons;
#endif
