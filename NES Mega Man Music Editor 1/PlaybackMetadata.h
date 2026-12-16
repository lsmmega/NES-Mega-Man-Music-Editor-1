
#pragma once

#ifndef PLAYBACK_METADATA_H
#define PLAYBACK_METADATA_H

#include <vector>

namespace PlaybackDetail
{
    struct TempoPoint
    {
        int position = 0;
        int tempo = 0;
    };

    struct PlaybackMetadata
    {
        int playbackEnd = 0;

        bool hasLoop = false;
        int loopStart = 0;
        int loopEnd = 0;
        int loopChannel = 0;
        int loopEndAnchor = 0;

        // Only extend the first pass beyond loopEnd when parser-generated
        // virtual notes actually continue past the loop boundary.
        bool hasVirtualNotesBeyondLoopEnd = false;

        std::vector<TempoPoint> tempos;
    };
}

#endif
