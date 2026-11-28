/* SPDX-License-Identifier: AGPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 CYD32 contributors */
#pragma once
// Built-in speaker. The codec is an ES8389 ALSA card. The AW8737A amp is
// switched by the kernel from the headphone detect pin; this code only
// unmutes the playback mixer and writes a short PCM tone.
int tone_pick_card(const char *cards_text);
const char *tone_status();
void tone_init();
void tone_beep();
