#include "AudioPlaybackShared.h"
#include "ApuPlaybackCore.h"
#include <algorithm>
#include <cstdint>

namespace
{
    constexpr int MIN_AUDIBLE_NOTE = 9;
    constexpr int MAX_NOTE = 95;

    static constexpr std::uint16_t PULSE_TIMER_TABLE[] =
    {
        0x0000, 0x0000, 0x0000, 0x0000,
        0x0000, 0x0000, 0x0000, 0x0000,
        0x0000, 0x07F2, 0x07D6, 0x0714,
        0x06AE, 0x064E, 0x05F3, 0x0594,
        0x054D, 0x0501, 0x04BB, 0x0475,
        0x0436, 0x03F9, 0x03BF, 0x038A,
        0x0357, 0x0327, 0x02FA, 0x02CF,
        0x02A7, 0x0281, 0x025D, 0x023B,
        0x021A, 0x01FC, 0x01E0, 0x01C5,
        0x01AB, 0x0193, 0x017D, 0x0167,
        0x0153, 0x0140, 0x012E, 0x011D,
        0x010D, 0x00FE, 0x00F0, 0x00E2,
        0x00D5, 0x00C9, 0x00BE, 0x00B3,
        0x00A9, 0x00A0, 0x0097, 0x008E,
        0x0086, 0x007F, 0x0078, 0x0071,
        0x006A, 0x0064, 0x005F, 0x0059,
        0x0054, 0x0050, 0x004B, 0x0047,
        0x0043, 0x003F, 0x003C, 0x0038,
        0x0035, 0x0032, 0x002F, 0x002C,
        0x002A, 0x0028, 0x0025, 0x0023,
        0x0021, 0x001F, 0x001E, 0x001C,
        0x001A, 0x0019, 0x0017, 0x0016,
        0x0015, 0x0014, 0x0012, 0x0011,
        0x0010, 0x000F, 0x000F, 0x000E
    };

    int noteToPulseTimer(int note)
    {
        constexpr int TABLE_SIZE =
            static_cast<int>(
                sizeof(PULSE_TIMER_TABLE) /
                sizeof(PULSE_TIMER_TABLE[0])
                );

        if (note < 0 || note >= TABLE_SIZE)
            return 0;

        return PULSE_TIMER_TABLE[note];
    }

    int noteToTriangleTimer(int note)
    {
        constexpr int TABLE_SIZE =
            static_cast<int>(
                sizeof(PULSE_TIMER_TABLE) /
                sizeof(PULSE_TIMER_TABLE[0])
                );

        if (note < 0 || note >= TABLE_SIZE)
            return 0;

        return PULSE_TIMER_TABLE[note];
    }

    int noteToNoisePeriodIndex(int note)
    {
        constexpr int NOISE_PERIOD_COUNT = 16;
        constexpr int NOISE_INDEX_REFERENCE_NOTE = 95;

        int index =
            (NOISE_INDEX_REFERENCE_NOTE - note) %
            NOISE_PERIOD_COUNT;

        if (index < 0)
            index += NOISE_PERIOD_COUNT;

        return index;
    }
}

void AudioPlaybackShared::applyRegisterState(
    ApuPlaybackCore& playbackCore,
    const AudioPlaybackRequest& request,
    RegisterWriteCallback writeCallback,
    TimerHighUpdateCallback timerHighUpdateCallback,
    void* context
)
{
    const auto writeRegister =
        [writeCallback, context](cpu_addr_t address, int data)
        {
            writeCallback(context, address, data);
        };
    const auto updateTimerHigh =
        [timerHighUpdateCallback, context](
            cpu_addr_t address,
            int data)
        {
            timerHighUpdateCallback(
                context,
                address,
                data
            );
        };
    const int requestedPulse1 = request.pulse1Note;
    const int requestedPulse2 = request.pulse2Note;
    const int requestedNoise = request.noiseNote;
    const int requestedTriangle = request.triangleNote;

    const int pulse1TimerOffsetRequest =
        request.pulse1TimerOffset;
    const int pulse2TimerOffsetRequest =
        request.pulse2TimerOffset;
    const int triangleTimerOffsetRequest =
        request.triangleTimerOffset;

    const int triangleNoteLengthRequest =
        request.triangleNoteLength;

    const int requestedTimelineNoiseDutyCycle =
        request.noiseDutyCycle;
    const int requestedTimelineNoiseVolume =
        request.noiseVolume;
    const int requestedTimelineNoisePitchEnvelopeOffset =
        request.noisePitchEnvelopeOffset;

    const bool timelineNoiseHasNote =
        request.timelineNoiseHasNote;

    const std::uint64_t requestedPulse1TriggerId =
        request.pulse1TriggerId;
    const std::uint64_t requestedPulse2TriggerId =
        request.pulse2TriggerId;
    const std::uint64_t requestedNoiseTriggerId =
        request.noiseTriggerId;
    const std::uint64_t requestedTriangleTriggerId =
        request.triangleTriggerId;

    const int pulse1DutyRequest = request.pulse1Duty;
    const int pulse2DutyRequest = request.pulse2Duty;
    const int pulse1VolumeRequest = request.pulse1Volume;
    const int pulse2VolumeRequest = request.pulse2Volume;

    const unsigned int channelMask = request.channelMask;
    const int previousPulse1Note =
        playbackCore.currentPulse1Note;

    const int previousPulse2Note =
        playbackCore.currentPulse2Note;

    const int previousNoiseNote =
        playbackCore.currentNoiseNote;

    const int previousTriangleNote =
        playbackCore.currentTriangleNote;
    const bool pulse1NoteChanged =
        requestedPulse1 != playbackCore.currentPulse1Note;

    const bool pulse2NoteChanged =
        requestedPulse2 != playbackCore.currentPulse2Note;
    const bool noiseNoteChanged =
        requestedNoise != playbackCore.currentNoiseNote;
    const bool triangleNoteChanged =
        requestedTriangle != playbackCore.currentTriangleNote;

    const bool pulse1TimerOffsetChanged =
        pulse1TimerOffsetRequest != playbackCore.currentPulse1TimerOffset;

    const bool pulse2TimerOffsetChanged =
        pulse2TimerOffsetRequest != playbackCore.currentPulse2TimerOffset;

    const bool triangleTimerOffsetChanged =
        triangleTimerOffsetRequest != playbackCore.currentTriangleTimerOffset;
    const bool triangleNoteLengthChanged =
        triangleNoteLengthRequest != playbackCore.currentTriangleNoteLength;

    const bool noiseDutyCycleChanged =
        requestedTimelineNoiseDutyCycle != playbackCore.currentNoiseDutyCycle;
    const bool noiseVolumeChanged =
        requestedTimelineNoiseVolume != playbackCore.currentNoiseVolume;
    const bool noiseVolumeEnabledChanged =
        request.noiseVolumeEnabled != playbackCore.currentNoiseVolumeEnabled;
    const bool noisePitchEnvelopeChanged =
        requestedTimelineNoisePitchEnvelopeOffset !=
        playbackCore.currentNoisePitchEnvelopeOffset;
    const bool noiseTriggerChanged =
        timelineNoiseHasNote &&
        requestedNoiseTriggerId != playbackCore.currentNoiseTriggerId;
    const bool pulse1SourceChanged =
        request.manualPreview !=
        playbackCore.currentPulse1ManualPreview;

    const bool pulse2SourceChanged =
        request.manualPreview !=
        playbackCore.currentPulse2ManualPreview;

    const bool triangleSourceChanged =
        request.manualPreview !=
        playbackCore.currentTriangleManualPreview;

    const bool triangleTriggerChanged =
        requestedTriangleTriggerId != playbackCore.currentTriangleTriggerId ||
        triangleSourceChanged;

    const bool pulse1TriggerChanged =
        requestedPulse1TriggerId != playbackCore.currentPulse1TriggerId ||
        pulse1SourceChanged;

    const bool pulse2TriggerChanged =
        requestedPulse2TriggerId != playbackCore.currentPulse2TriggerId ||
        pulse2SourceChanged;
    const bool pulse1TieContinuation =
        pulse1NoteChanged &&
        previousPulse1Note >= MIN_AUDIBLE_NOTE &&
        previousPulse1Note <= MAX_NOTE &&
        requestedPulse1 >= MIN_AUDIBLE_NOTE &&
        requestedPulse1 <= MAX_NOTE &&
        !pulse1TriggerChanged;

    const bool pulse2TieContinuation =
        pulse2NoteChanged &&
        previousPulse2Note >= MIN_AUDIBLE_NOTE &&
        previousPulse2Note <= MAX_NOTE &&
        requestedPulse2 >= MIN_AUDIBLE_NOTE &&
        requestedPulse2 <= MAX_NOTE &&
        !pulse2TriggerChanged;

    const bool triangleTieContinuation =
        triangleNoteChanged &&
        previousTriangleNote >= MIN_AUDIBLE_NOTE &&
        previousTriangleNote <= MAX_NOTE &&
        requestedTriangle >= MIN_AUDIBLE_NOTE &&
        requestedTriangle <= MAX_NOTE &&
        !triangleTriggerChanged;

    const bool noiseTieContinuation =
        timelineNoiseHasNote &&
        noiseNoteChanged &&
        previousNoiseNote >= MIN_AUDIBLE_NOTE &&
        previousNoiseNote <= MAX_NOTE &&
        requestedNoise >= MIN_AUDIBLE_NOTE &&
        requestedNoise <= MAX_NOTE &&
        !noiseTriggerChanged;

    const bool pulse1DutyChanged =
        pulse1DutyRequest != playbackCore.currentPulse1Duty;

    const bool pulse2DutyChanged =
        pulse2DutyRequest != playbackCore.currentPulse2Duty;
    const bool pulse1VolumeChanged =
        pulse1VolumeRequest != playbackCore.currentPulse1Volume;
    const bool pulse1VolumeEnabledChanged =
        request.pulse1VolumeEnabled != playbackCore.currentPulse1VolumeEnabled;
    const bool pulse2VolumeChanged =
        pulse2VolumeRequest != playbackCore.currentPulse2Volume;
    const bool pulse2VolumeEnabledChanged =
        request.pulse2VolumeEnabled != playbackCore.currentPulse2VolumeEnabled;
    if (pulse1NoteChanged)
        playbackCore.currentPulse1Note = requestedPulse1;

    if (pulse2NoteChanged)
        playbackCore.currentPulse2Note = requestedPulse2;
    if (noiseNoteChanged)
        playbackCore.currentNoiseNote = requestedNoise;
    if (triangleNoteChanged)
        playbackCore.currentTriangleNote = requestedTriangle;

    const int previousPulse1TimerOffset =
        playbackCore.currentPulse1TimerOffset;

    const int previousPulse2TimerOffset =
        playbackCore.currentPulse2TimerOffset;

    const int previousTriangleTimerOffset =
        playbackCore.currentTriangleTimerOffset;
    if (pulse1TimerOffsetChanged)
        playbackCore.currentPulse1TimerOffset = pulse1TimerOffsetRequest;

    if (pulse2TimerOffsetChanged)
        playbackCore.currentPulse2TimerOffset = pulse2TimerOffsetRequest;

    if (triangleTimerOffsetChanged)
        playbackCore.currentTriangleTimerOffset = triangleTimerOffsetRequest;
    if (triangleNoteLengthChanged)
        playbackCore.currentTriangleNoteLength = triangleNoteLengthRequest;
    if (noiseDutyCycleChanged)
        playbackCore.currentNoiseDutyCycle = requestedTimelineNoiseDutyCycle;

    if (noiseVolumeChanged)
        playbackCore.currentNoiseVolume = requestedTimelineNoiseVolume;
    if (noiseVolumeEnabledChanged)
        playbackCore.currentNoiseVolumeEnabled = request.noiseVolumeEnabled;
    if (noisePitchEnvelopeChanged)
    {
        playbackCore.currentNoisePitchEnvelopeOffset =
            requestedTimelineNoisePitchEnvelopeOffset;
    }
    playbackCore.currentPulse1TriggerId = requestedPulse1TriggerId;
    playbackCore.currentPulse2TriggerId = requestedPulse2TriggerId;
    playbackCore.currentNoiseTriggerId = requestedNoiseTriggerId;
    playbackCore.currentTriangleTriggerId = requestedTriangleTriggerId;

    playbackCore.currentPulse1ManualPreview = request.manualPreview;
    playbackCore.currentPulse2ManualPreview = request.manualPreview;
    playbackCore.currentTriangleManualPreview = request.manualPreview;
    if (pulse1DutyChanged)
        playbackCore.currentPulse1Duty = pulse1DutyRequest;

    if (pulse2DutyChanged)
        playbackCore.currentPulse2Duty = pulse2DutyRequest;
    if (pulse1VolumeChanged)
        playbackCore.currentPulse1Volume = pulse1VolumeRequest;
    if (pulse1VolumeEnabledChanged)
        playbackCore.currentPulse1VolumeEnabled = request.pulse1VolumeEnabled;
    if (pulse2VolumeChanged)
        playbackCore.currentPulse2Volume = pulse2VolumeRequest;
    if (pulse2VolumeEnabledChanged)
        playbackCore.currentPulse2VolumeEnabled = request.pulse2VolumeEnabled;
    const bool pulse1HasNote =
        playbackCore.currentPulse1Note >= MIN_AUDIBLE_NOTE &&
        playbackCore.currentPulse1Note <= MAX_NOTE;

    const bool pulse2HasNote =
        playbackCore.currentPulse2Note >= MIN_AUDIBLE_NOTE &&
        playbackCore.currentPulse2Note <= MAX_NOTE;

    const bool pulse1ShouldEnable =
        pulse1HasNote &&
        (channelMask & 0x01) &&
        !request.pulse1Notecut;

    const bool pulse2ShouldEnable =
        pulse2HasNote &&
        (channelMask & 0x02) &&
        !request.pulse2Notecut;

    const bool noiseHasNote =
        playbackCore.currentNoiseNote >= MIN_AUDIBLE_NOTE &&
        playbackCore.currentNoiseNote <= MAX_NOTE;

    const bool noiseShouldEnable =
        noiseHasNote &&
        (channelMask & 0x08) &&
        !(timelineNoiseHasNote && request.noiseNotecut);

    const int noiseBasePeriodIndex = noiseHasNote
        ? noteToNoisePeriodIndex(playbackCore.currentNoiseNote)
        : 0;

    const int adjustedNoisePeriodIndex = noiseHasNote
        ? (
            noiseBasePeriodIndex +
            playbackCore.currentNoisePitchEnvelopeOffset
            ) & 0x0F
        : 0;
    const bool triangleHasNote =
        playbackCore.currentTriangleNote >= MIN_AUDIBLE_NOTE &&
        playbackCore.currentTriangleNote <= MAX_NOTE;

    const int pulse1BaseTimer = pulse1HasNote
        ? noteToPulseTimer(playbackCore.currentPulse1Note)
        : 0;

    const int pulse2BaseTimer = pulse2HasNote
        ? noteToPulseTimer(playbackCore.currentPulse2Note)
        : 0;

    const int triangleBaseTimer = triangleHasNote
        ? noteToTriangleTimer(playbackCore.currentTriangleNote)
        : 0;

    const int pulse1Timer = pulse1HasNote
        ? std::clamp(
            pulse1BaseTimer + playbackCore.currentPulse1TimerOffset,
            0,
            2047
        )
        : 0;

    const int pulse2Timer = pulse2HasNote
        ? std::clamp(
            pulse2BaseTimer + playbackCore.currentPulse2TimerOffset,
            0,
            2047
        )
        : 0;

    const int triangleTimer = triangleHasNote
        ? std::clamp(
            triangleBaseTimer + playbackCore.currentTriangleTimerOffset,
            0,
            2047
        )
        : 0;

    const bool triangleShouldEnable =
        triangleHasNote &&
        (channelMask & 0x04) &&
        !request.triangleNotecut;

    const bool previousPulse1HasNote =
        previousPulse1Note >= MIN_AUDIBLE_NOTE &&
        previousPulse1Note <= MAX_NOTE;

    const bool previousPulse2HasNote =
        previousPulse2Note >= MIN_AUDIBLE_NOTE &&
        previousPulse2Note <= MAX_NOTE;

    const bool previousTriangleHasNote =
        previousTriangleNote >= MIN_AUDIBLE_NOTE &&
        previousTriangleNote <= MAX_NOTE;

    const int previousPulse1Timer = previousPulse1HasNote
        ? std::clamp(
            noteToPulseTimer(previousPulse1Note) +
            previousPulse1TimerOffset,
            0,
            2047
        )
        : 0;

    const int previousPulse2Timer = previousPulse2HasNote
        ? std::clamp(
            noteToPulseTimer(previousPulse2Note) +
            previousPulse2TimerOffset,
            0,
            2047
        )
        : 0;

    const int previousTriangleTimer = previousTriangleHasNote
        ? std::clamp(
            noteToTriangleTimer(previousTriangleNote) +
            previousTriangleTimerOffset,
            0,
            2047
        )
        : 0;

    const bool pulse1TimerHighChanged =
        pulse1TimerOffsetChanged &&
        !pulse1NoteChanged &&
        ((pulse1Timer >> 8) != (previousPulse1Timer >> 8));

    const bool pulse2TimerHighChanged =
        pulse2TimerOffsetChanged &&
        !pulse2NoteChanged &&
        ((pulse2Timer >> 8) != (previousPulse2Timer >> 8));

    const bool triangleTimerHighChanged =
        triangleTimerOffsetChanged &&
        !triangleNoteChanged &&
        ((triangleTimer >> 8) != (previousTriangleTimer >> 8));
    const bool pulse1TieTimerHighChanged =
        pulse1TieContinuation &&
        ((pulse1Timer >> 8) != (previousPulse1Timer >> 8));

    const bool pulse1WillRetrigger =
        pulse1ShouldEnable &&
        ((pulse1NoteChanged && !pulse1TieContinuation) ||
            pulse1TriggerChanged ||
            !playbackCore.pulse1Enabled ||
            pulse1TimerHighChanged);
    const bool pulse2WillRetrigger =
        pulse2ShouldEnable &&
        ((pulse2NoteChanged && !pulse2TieContinuation) ||
            pulse2TriggerChanged ||
            !playbackCore.pulse2Enabled ||
            pulse2TimerHighChanged);

    const bool triangleWillRetrigger =
        triangleShouldEnable &&
        ((triangleNoteChanged && !triangleTieContinuation) ||
            triangleTriggerChanged ||
            !playbackCore.triangleEnabled ||
            triangleTimerHighChanged);

    const bool noiseWillRetrigger =
        noiseShouldEnable &&
        ((noiseNoteChanged && !noiseTieContinuation) ||
            noiseTriggerChanged ||
            !playbackCore.noiseEnabled);

    const bool pulse2TieTimerHighChanged =
        pulse2TieContinuation &&
        ((pulse2Timer >> 8) != (previousPulse2Timer >> 8));

    const bool triangleTieTimerHighChanged =
        triangleTieContinuation &&
        ((triangleTimer >> 8) != (previousTriangleTimer >> 8));
    if (pulse1DutyChanged ||
        pulse1VolumeChanged ||
        pulse1VolumeEnabledChanged ||
        (pulse1NoteChanged &&
            pulse1TriggerChanged &&
            pulse1HasNote))
    {
        const int control =
            (playbackCore.currentPulse1Duty << 6) |
            (playbackCore.currentPulse1VolumeEnabled ? 0x30 : 0x00) |
            playbackCore.currentPulse1Volume;

        writeRegister(0x4000, control);
    }

    if ((pulse1NoteChanged ||
        pulse1TriggerChanged ||
        pulse1TimerOffsetChanged) &&
        pulse1HasNote)
    {
        if (pulse1NoteChanged)
            writeRegister(0x4001, 0x00);

        writeRegister(0x4002, pulse1Timer & 0xFF);
    }

    if (pulse1NoteChanged && !pulse1HasNote)
    {
        writeRegister(0x4002, 0x00);
        writeRegister(0x4003, 0x00);
    }

    if (pulse2DutyChanged ||
        pulse2VolumeChanged ||
        pulse2VolumeEnabledChanged ||
        (pulse2NoteChanged &&
            pulse2TriggerChanged &&
            pulse2HasNote))
    {
        const int control =
            (playbackCore.currentPulse2Duty << 6) |
            (playbackCore.currentPulse2VolumeEnabled ? 0x30 : 0x00) |
            playbackCore.currentPulse2Volume;

        writeRegister(0x4004, control);
    }

    if ((pulse2NoteChanged ||
        pulse2TriggerChanged ||
        pulse2TimerOffsetChanged) &&
        pulse2HasNote)
    {
        if (pulse2NoteChanged)
            writeRegister(0x4005, 0x00);

        writeRegister(0x4006, pulse2Timer & 0xFF);
    }

    if (pulse2NoteChanged && !pulse2HasNote)
    {
        writeRegister(0x4006, 0x00);
        writeRegister(0x4007, 0x00);
    }

    if (triangleShouldEnable &&
        (triangleNoteChanged ||
            triangleNoteLengthChanged ||
            !playbackCore.triangleEnabled))
    {
        writeRegister(
            0x4008,
            playbackCore.currentTriangleNoteLength
        );
    }

    if ((triangleNoteChanged || triangleTimerOffsetChanged) &&
        triangleHasNote)
    {
        writeRegister(0x400A, triangleTimer & 0xFF);
    }
    if (noiseVolumeChanged || noiseVolumeEnabledChanged)
    {
        const int noiseControl =
            (playbackCore.currentNoiseVolumeEnabled ? 0x30 : 0x00) |
            playbackCore.currentNoiseVolume;

        writeRegister(0x400C, noiseControl);
    }

    if (noiseShouldEnable &&
        (noiseNoteChanged ||
            noiseDutyCycleChanged ||
            noisePitchEnvelopeChanged ||
            !playbackCore.noiseEnabled))
    {
        // 同一 Tie Group 内切换 Note 时，不因 NoteChanged
        // 单独重写 Noise Volume Control。
        // 独立的 Duty、Pitch Envelope 和启用状态变化仍保留原行为。
        const bool noiseControlRefreshRequired =
            (noiseNoteChanged && noiseTriggerChanged) ||
            noiseDutyCycleChanged ||
            noisePitchEnvelopeChanged ||
            !playbackCore.noiseEnabled;

        if (!noiseVolumeChanged &&
            !noiseVolumeEnabledChanged &&
            noiseControlRefreshRequired)
        {
            const int noiseControl =
                (playbackCore.currentNoiseVolumeEnabled ? 0x30 : 0x00) |
                playbackCore.currentNoiseVolume;

            writeRegister(0x400C, noiseControl);
        }

        const int noiseModeBit =
            playbackCore.currentNoiseDutyCycle ? 0x80 : 0x00;

        writeRegister(
            0x400E,
            noiseModeBit | (adjustedNoisePeriodIndex & 0x0F)
        );
    }

    const int enableMask =
        (pulse1ShouldEnable ? 0x01 : 0x00) |
        (pulse2ShouldEnable ? 0x02 : 0x00) |
        (triangleShouldEnable ? 0x04 : 0x00) |
        (noiseShouldEnable ? 0x08 : 0x00);

    writeRegister(0x4015, enableMask);

    if (noiseWillRetrigger)
    {
        writeRegister(0x400F, 0x08);
    }

    if (pulse1WillRetrigger)
    {
        writeRegister(
            0x4003,
            ((pulse1Timer >> 8) & 0x07) | 0x08
        );
    }
    else if (pulse1ShouldEnable &&
        pulse1TieTimerHighChanged)
    {
        updateTimerHigh(
            0x4003,
            ((pulse1Timer >> 8) & 0x07) | 0x08
        );
    }

    if (pulse2WillRetrigger)
    {
        writeRegister(
            0x4007,
            ((pulse2Timer >> 8) & 0x07) | 0x08
        );
    }
    else if (pulse2ShouldEnable &&
        pulse2TieTimerHighChanged)
    {
        updateTimerHigh(
            0x4007,
            ((pulse2Timer >> 8) & 0x07) | 0x08
        );
    }

    if (triangleWillRetrigger)
    {
        writeRegister(
            0x400B,
            0x08 | ((triangleTimer >> 8) & 0x07)
        );
    }
    else if (triangleShouldEnable &&
        triangleTieTimerHighChanged)
    {
        updateTimerHigh(
            0x400B,
            0x08 | ((triangleTimer >> 8) & 0x07)
        );
    }

    playbackCore.pulse1Enabled = pulse1ShouldEnable;
    playbackCore.pulse2Enabled = pulse2ShouldEnable;
    playbackCore.noiseEnabled = noiseShouldEnable;
    playbackCore.triangleEnabled = triangleShouldEnable;
}