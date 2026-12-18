// JC3248W535 speaker: the board's I2S amplifier (BCLK 42, LRCLK 2, DOUT 41;
// the speaker connector).  Sine waves; a task plays queued notes, so the
// callers (the LVGL task) never wait.  The same calls as cyd_sound.hpp.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <cstddef>

namespace jc3248 {

struct Note {
    int hz;  // 0: rest
    int ms;
};

// Set up the I2S output and the player task; false if that fails
bool sound_init();

// Queue notes (dropped when the queue is full); volume 0-100 % of
// CONFIG_JC3248_SPEAKER_VOLUME
void play(const Note *notes, size_t n, int volume = 100);
inline void beep(int hz, int ms, int volume = 100)
{
    Note n = {hz, ms};
    play(&n, 1, volume);
}

} // namespace jc3248
