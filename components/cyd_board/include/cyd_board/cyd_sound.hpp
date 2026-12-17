// CYD speaker (the "SPEAK" connector: GPIO26 into the board's amplifier).
// Sine waves from the DAC; a task plays queued notes, so the callers (the
// LVGL task) never wait.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <cstddef>

namespace cyd {

struct Note {
    int hz;  // 0: rest
    int ms;
};

// Set up the speaker pin and the player task (CONFIG_CYD_SPEAKER_GPIO);
// false if there is no speaker
bool sound_init();

// Queue notes (dropped when the queue is full); volume 0-100 % of
// CONFIG_CYD_SPEAKER_VOLUME
void play(const Note *notes, size_t n, int volume = 100);
inline void beep(int hz, int ms, int volume = 100)
{
    Note n = {hz, ms};
    play(&n, 1, volume);
}

} // namespace cyd
