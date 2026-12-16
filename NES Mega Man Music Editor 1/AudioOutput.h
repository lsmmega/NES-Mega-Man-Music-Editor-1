
#pragma once
#ifndef AUDIO_OUTPUT_H
#define AUDIO_OUTPUT_H
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <SDL3/SDL_audio.h>

#include "PcmRingBuffer.h"

class AudioOutput
{
public:
    AudioOutput() = default;
    ~AudioOutput();

    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    // SDL audio subsystem remains owned by KeyboardAudio.
    bool initialize();
    void shutdown();

    bool isInitialized() const;

    // PCM producer interface.
    std::size_t available() const;
    std::size_t freeSpace() const;

    std::size_t write(
        const float* source,
        std::size_t count
    );
    // PCM and its music timeline metadata are published together.
    // The metadata describes the first sample and consecutive samples
    // in the supplied array.
    std::size_t writeWithMetadata(
        const float* source,
        const PcmSampleMetadata* metadata,
        std::size_t count
    );

    // PCM consumer synchronization and queue management.
    std::size_t discardPcm();

    bool lockStream();
    bool unlockStream();
    bool clearStream();
    // Enable or disable PCM draining mode.
    void setDraining(bool draining);
    bool resume();

    std::uint64_t getUnderrunSamples() const;
    // Audio output monitoring.
    std::uint64_t getSubmittedStreamSamples() const;
    std::uint64_t getSubmittedRingSamples() const;
    std::uint64_t getSubmittedSilenceSamples() const;
    std::uint64_t getRingAcceptedSamples() const;

    // Update the estimated SDL-consumed input position and map it
    // through the stream timeline FIFO.
    //
    // This is not a physical speaker playback position.
    bool updateStreamTimelinePosition(
        std::uint64_t& epoch,
        std::uint64_t& musicSamplePosition,
        bool& hasMusicPosition
    );

    bool isStreamTimelineTrackingValid() const;
    // True after SDL rejects a PCM submission.
    // The flag remains set until a successful stream clear.
    bool isPcmSubmissionFailed() const
    {
        return pcmSubmissionFailed_.load(
            std::memory_order_acquire
        );
    }
    // Returns true when the PCM ring buffer, SDL input queue,
    // and stream timeline FIFO are all drained.
    //
    // The audio producer must have stopped and draining mode
    // must be enabled before calling this function.
    //
    // This does not guarantee physical speaker playback completion.
    bool isPcmOutputDrained();
    std::uint64_t getPostmixElapsedNanoseconds() const;
    int getPostmixSampleRate() const;
    int getPostmixChannels() const;

private:
    // When draining, submit only available PCM.
    // Do not generate additional silence on underrun.
    std::atomic<bool> draining_{ false };
    // Total PCM samples successfully accepted by PcmRingBuffer.
    std::atomic<std::uint64_t> ringAcceptedSamples{ 0 };

    struct StreamTimelineSegment
    {
        std::uint64_t epoch = 0;
        std::uint64_t firstMusicSample = 0;
        std::uint32_t sampleCount = 0;
        bool isMusic = false;
    };

    static constexpr std::size_t STREAM_TIMELINE_CAPACITY = 8192;

    // SDL callback is the sole producer.
    // Timeline consumer is the sole consumer.
    std::array<StreamTimelineSegment, STREAM_TIMELINE_CAPACITY>
        streamTimelineBuffer_{};

    alignas(64)
    std::atomic<std::uint64_t> streamTimelineWritePosition_{ 0 };

    alignas(64)
    std::atomic<std::uint64_t> streamTimelineReadPosition_{ 0 };

    // Accessed only by the timeline consumer.
    std::uint32_t streamTimelineReadOffset_ = 0;
    // Serializes timeline consumption against FIFO reset/query.
    // The SDL callback must never acquire this mutex.
    mutable std::mutex streamTimelineConsumerMutex_;

    // Cumulative samples successfully submitted to SDL in the
    // current stream timeline epoch.
    // Accessed by the SDL callback and while holding SDL stream lock.
    std::uint64_t timelineSubmittedSamples_ = 0;

    // Estimated samples consumed from SDL's input queue.
    // Protected by streamTimelineConsumerMutex_.
    std::uint64_t streamConsumedSamples_ = 0;

    // Prevents new callback submissions while clearStream()
    // is clearing SDL's queue and resetting the timeline FIFO.
    std::atomic<bool> streamTimelineResetInProgress_{ false };

    std::atomic<bool> streamTimelineTrackingValid_{ true };
    // Written by the SDL callback and read by non-callback threads.
    // Cleared only after a successful stream clear or reinitialization.
    std::atomic<bool> pcmSubmissionFailed_{ false };
    void appendStreamTimelineSamples(
        const PcmSampleMetadata* metadata,
        std::size_t count
    ) noexcept;
    std::uint64_t consumeStreamTimelineSamplesUnlocked(
        std::uint64_t sampleCount,
        std::uint64_t& epoch,
        std::uint64_t& musicSamplePosition,
        bool& hasMusicPosition
    );

    static void SDLCALL audioCallback(
        void* userdata,
        SDL_AudioStream* stream,
        int additionalAmount,
        int totalAmount
    );
    static void SDLCALL postmixCallback(
        void* userdata,
        const SDL_AudioSpec* spec,
        float* buffer,
        int buflen
    );

    SDL_AudioStream* stream_ = nullptr;
    std::unique_ptr<PcmRingBuffer> pcmRingBuffer_;

    std::atomic<std::uint64_t> underrunSamples{ 0 };

    // Samples successfully submitted to SDL AudioStream.
    std::atomic<std::uint64_t> submittedStreamSamples{ 0 };

    // Samples successfully submitted from PcmRingBuffer.
    std::atomic<std::uint64_t> submittedRingSamples{ 0 };

    // Silence samples successfully submitted to SDL AudioStream.
    std::atomic<std::uint64_t> submittedSilenceSamples{ 0 };

    // Device postmix time, including silence.
    std::atomic<std::uint64_t> postmixElapsedNanoseconds{ 0 };

    std::atomic<int> postmixSampleRate{ 0 };
    std::atomic<int> postmixChannels{ 0 };

    SDL_AudioDeviceID postmixDevice_ = 0;
    bool postmixCallbackRegistered_ = false;
};

#endif // AUDIO_OUTPUT_H
