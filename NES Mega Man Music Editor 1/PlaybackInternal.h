#pragma once

namespace PlaybackInternal
{
    constexpr double PIXELS_PER_BEAT = 96.0;
    constexpr double NES_FRAME_RATE = 60.0988;
    constexpr double TIMER_INTERVAL = 1.0 / NES_FRAME_RATE;

    // ASM tempo is the number of NES frames for duration 4.
    inline double pixelsPerSecondForTempo(int tempo)
    {
        if (tempo <= 0)
            return 0.0;

        return PIXELS_PER_BEAT * NES_FRAME_RATE /
            (4.0 * static_cast<double>(tempo));
    }
}