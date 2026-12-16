
#include "AudioOutput.h"

#include <algorithm>
#include <array>
#include <new>

namespace
{
    constexpr int SAMPLE_RATE = 44100;
}

AudioOutput::~AudioOutput()
{
    shutdown();
}

bool AudioOutput::initialize()
{
    if (isInitialized())
        return true;

    pcmRingBuffer_.reset(
        new (std::nothrow) PcmRingBuffer()
    );

    if (!pcmRingBuffer_)
        return false;

    underrunSamples.store(
        0,
        std::memory_order_relaxed
    );
    submittedStreamSamples.store(
        0,
        std::memory_order_relaxed
    );
    submittedRingSamples.store(
        0,
        std::memory_order_relaxed
    );
    submittedSilenceSamples.store(
        0,
        std::memory_order_relaxed
    );
    ringAcceptedSamples.store(
        0,
        std::memory_order_relaxed
    );

    streamTimelineWritePosition_.store(
        0,
        std::memory_order_relaxed
    );

    streamTimelineReadPosition_.store(
        0,
        std::memory_order_relaxed
    );

    streamTimelineReadOffset_ = 0;
    timelineSubmittedSamples_ = 0;
    streamConsumedSamples_ = 0;

    streamTimelineResetInProgress_.store(
        false,
        std::memory_order_relaxed
    );

    streamTimelineTrackingValid_.store(
        true,
        std::memory_order_relaxed
    );
    pcmSubmissionFailed_.store(
        false,
        std::memory_order_relaxed
    );
    draining_.store(
        false,
        std::memory_order_relaxed
    );
    postmixElapsedNanoseconds.store(0, std::memory_order_relaxed);
    postmixSampleRate.store(0, std::memory_order_relaxed);
    postmixChannels.store(0, std::memory_order_relaxed);

    postmixDevice_ = 0;
    postmixCallbackRegistered_ = false;

    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_F32;
    spec.channels = 1;
    spec.freq = SAMPLE_RATE;

    stream_ = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
        &spec,
        nullptr,
        nullptr
    );

    if (!stream_)
    {
        pcmRingBuffer_.reset();
        return false;
    }

    if (!SDL_SetAudioStreamGetCallback(
        stream_,
        audioCallback,
        this))
    {
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
        pcmRingBuffer_.reset();
        return false;
    }
    // Postmix monitoring is optional.
    // Failure to register must not prevent audio playback.
    postmixDevice_ = SDL_GetAudioStreamDevice(stream_);

    if (postmixDevice_ != 0)
    {
        postmixCallbackRegistered_ =
            SDL_SetAudioPostmixCallback(
                postmixDevice_,
                postmixCallback,
                this
            );
    }
    return true;
}

void AudioOutput::shutdown()
{
    // Unregister first so no postmix callback can access this object
    // while the stream and its resources are being destroyed.
    if (postmixCallbackRegistered_ && postmixDevice_ != 0)
    {
        SDL_SetAudioPostmixCallback(
            postmixDevice_,
            nullptr,
            nullptr
        );

        postmixCallbackRegistered_ = false;
    }

    postmixDevice_ = 0;

    if (stream_)
    {
        SDL_SetAudioStreamGetCallback(
            stream_,
            nullptr,
            nullptr
        );

        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }

    pcmRingBuffer_.reset();
}

bool AudioOutput::isInitialized() const
{
    return stream_ != nullptr &&
        pcmRingBuffer_ != nullptr;
}
void AudioOutput::setDraining(bool draining)
{
    draining_.store(
        draining,
        std::memory_order_release
    );
}
std::size_t AudioOutput::available() const
{
    if (!pcmRingBuffer_)
        return 0;

    return pcmRingBuffer_->available();
}

std::size_t AudioOutput::freeSpace() const
{
    if (!pcmRingBuffer_)
        return 0;

    return pcmRingBuffer_->freeSpace();
}

std::size_t AudioOutput::write(
    const float* source,
    std::size_t count
)
{
    return writeWithMetadata(
        source,
        nullptr,
        count
    );
}

std::size_t AudioOutput::writeWithMetadata(
    const float* source,
    const PcmSampleMetadata* metadata,
    std::size_t count
)
{
    if (!pcmRingBuffer_)
        return 0;

    const std::size_t samplesWritten =
        pcmRingBuffer_->writeWithMetadata(
            source,
            metadata,
            count
        );

    ringAcceptedSamples.fetch_add(
        samplesWritten,
        std::memory_order_relaxed
    );

    return samplesWritten;
}

std::size_t AudioOutput::discardPcm()
{
    if (!pcmRingBuffer_)
        return 0;

    return pcmRingBuffer_->discardAll();
}
std::uint64_t AudioOutput::getRingAcceptedSamples() const
{
    return ringAcceptedSamples.load(
        std::memory_order_relaxed
    );
}

void AudioOutput::appendStreamTimelineSamples(
    const PcmSampleMetadata* metadata,
    std::size_t count
) noexcept
{
    if (!metadata || count == 0)
        return;

    if (!streamTimelineTrackingValid_.load(
        std::memory_order_relaxed))
    {
        return;
    }

    std::uint64_t writePos =
        streamTimelineWritePosition_.load(
            std::memory_order_relaxed
        );

    const std::uint64_t readPos =
        streamTimelineReadPosition_.load(
            std::memory_order_acquire
        );

    std::size_t index = 0;

    while (index < count)
    {
        const PcmSampleMetadata& first = metadata[index];

        std::size_t segmentCount = 1;

        // Merge adjacent samples only when their timeline
        // relationship is continuous.
        while (index + segmentCount < count)
        {
            const PcmSampleMetadata& next =
                metadata[index + segmentCount];

            if (next.isMusic != first.isMusic ||
                next.epoch != first.epoch)
            {
                break;
            }

            if (first.isMusic)
            {
                const std::uint64_t expectedPosition =
                    first.musicSamplePosition + segmentCount;

                if (next.musicSamplePosition != expectedPosition)
                    break;
            }

            ++segmentCount;
        }

        const std::uint64_t used =
            writePos - readPos;

        if (used >= STREAM_TIMELINE_CAPACITY)
        {
            streamTimelineTrackingValid_.store(
                false,
                std::memory_order_release
            );
            draining_.store(
                false,
                std::memory_order_release
            );
            return;
        }

        const StreamTimelineSegment segment
        {
            first.epoch,
            first.musicSamplePosition,
            static_cast<std::uint32_t>(segmentCount),
            first.isMusic
        };

        const std::size_t slot =
            static_cast<std::size_t>(writePos) %
            STREAM_TIMELINE_CAPACITY;

        streamTimelineBuffer_[slot] = segment;

        ++writePos;

        // Publish this segment.
        streamTimelineWritePosition_.store(
            writePos,
            std::memory_order_release
        );

        index += segmentCount;
    }
}

std::uint64_t AudioOutput::consumeStreamTimelineSamplesUnlocked(
    std::uint64_t sampleCount,
    std::uint64_t& epoch,
    std::uint64_t& musicSamplePosition,
    bool& hasMusicPosition
)
{

    if (sampleCount == 0)
        return 0;

    if (!streamTimelineTrackingValid_.load(
        std::memory_order_acquire))
    {
        return 0;
    }

    std::uint64_t consumed = 0;

    std::uint64_t readPos =
        streamTimelineReadPosition_.load(
            std::memory_order_relaxed
        );

    while (consumed < sampleCount)
    {
        const std::uint64_t writePos =
            streamTimelineWritePosition_.load(
                std::memory_order_acquire
            );

        if (readPos == writePos)
            break;

        const std::size_t slot =
            static_cast<std::size_t>(readPos) %
            STREAM_TIMELINE_CAPACITY;

        const StreamTimelineSegment& segment =
            streamTimelineBuffer_[slot];

        const std::uint32_t remainingInSegment =
            segment.sampleCount - streamTimelineReadOffset_;

        const std::uint64_t remainingRequested =
            sampleCount - consumed;

        const std::uint32_t take =
            static_cast<std::uint32_t>(
                (std::min)(
                    static_cast<std::uint64_t>(remainingInSegment),
                    remainingRequested
                )
            );

        if (segment.isMusic && take > 0)
        {
            epoch = segment.epoch;

            musicSamplePosition =
                segment.firstMusicSample +
                streamTimelineReadOffset_ +
                take;

            hasMusicPosition = true;
        }

        streamTimelineReadOffset_ += take;
        consumed += take;

        if (streamTimelineReadOffset_ >= segment.sampleCount)
        {
            streamTimelineReadOffset_ = 0;
            ++readPos;

            streamTimelineReadPosition_.store(
                readPos,
                std::memory_order_release
            );
        }
    }

    return consumed;
}
bool AudioOutput::updateStreamTimelinePosition(
    std::uint64_t& epoch,
    std::uint64_t& musicSamplePosition,
    bool& hasMusicPosition
)
{
    // Keep the same lock order as clearStream():
    // timeline consumer mutex -> SDL stream lock.
    std::lock_guard<std::mutex> consumerLock(
        streamTimelineConsumerMutex_
    );

    if (!stream_ ||
        !streamTimelineTrackingValid_.load(
            std::memory_order_acquire))
    {
        return false;
    }

    if (!SDL_LockAudioStream(stream_))
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        return false;
    }

    const int queuedBytes =
        SDL_GetAudioStreamQueued(stream_);

    if (queuedBytes < 0 ||
        queuedBytes % static_cast<int>(sizeof(float)) != 0)
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        SDL_UnlockAudioStream(stream_);
        return false;
    }

    const std::uint64_t queuedSamples =
        static_cast<std::uint64_t>(queuedBytes) /
        sizeof(float);

    const std::uint64_t submittedSamples =
        timelineSubmittedSamples_;

    if (queuedSamples > submittedSamples)
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        SDL_UnlockAudioStream(stream_);
        return false;
    }

    const std::uint64_t consumedSamples =
        submittedSamples - queuedSamples;

    // The estimated consumed count must never move backwards.
    if (consumedSamples < streamConsumedSamples_)
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        SDL_UnlockAudioStream(stream_);
        return false;
    }

    const std::uint64_t samplesToConsume =
        consumedSamples - streamConsumedSamples_;

    // Work on local values. Do not publish partially updated
    // position data if the FIFO cannot satisfy the full request.
    std::uint64_t newEpoch = epoch;
    std::uint64_t newMusicPosition = musicSamplePosition;
    bool newHasMusicPosition = hasMusicPosition;

    const std::uint64_t actuallyConsumed =
        consumeStreamTimelineSamplesUnlocked(
            samplesToConsume,
            newEpoch,
            newMusicPosition,
            newHasMusicPosition
        );

    if (actuallyConsumed != samplesToConsume)
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        SDL_UnlockAudioStream(stream_);
        return false;
    }

    streamConsumedSamples_ = consumedSamples;

    if (!SDL_UnlockAudioStream(stream_))
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        return false;
    }

    epoch = newEpoch;
    musicSamplePosition = newMusicPosition;
    hasMusicPosition = newHasMusicPosition;

    return true;
}

bool AudioOutput::isStreamTimelineTrackingValid() const
{
    return streamTimelineTrackingValid_.load(
        std::memory_order_acquire
    );
}
bool AudioOutput::isPcmOutputDrained()
{
    if (!stream_ ||
        !pcmRingBuffer_ ||
        !draining_.load(std::memory_order_acquire))
    {
        return false;
    }

    // Keep the same lock order as clearStream() and
    // updateStreamTimelinePosition():
    // timeline consumer mutex -> SDL stream lock.
    std::lock_guard<std::mutex> consumerLock(
        streamTimelineConsumerMutex_
    );

    if (!streamTimelineTrackingValid_.load(
        std::memory_order_acquire))
    {
        return false;
    }

    if (!SDL_LockAudioStream(stream_))
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        return false;
    }

    bool drained = false;

    const int queuedBytes =
        SDL_GetAudioStreamQueued(stream_);

    if (queuedBytes < 0 ||
        queuedBytes % static_cast<int>(sizeof(float)) != 0)
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );
    }
    else
    {
        const std::uint64_t queuedSamples =
            static_cast<std::uint64_t>(queuedBytes) /
            sizeof(float);

        const std::uint64_t submittedSamples =
            timelineSubmittedSamples_;

        if (queuedSamples > submittedSamples)
        {
            streamTimelineTrackingValid_.store(
                false,
                std::memory_order_release
            );
        }
        else
        {
            const std::uint64_t consumedSamples =
                submittedSamples - queuedSamples;

            if (consumedSamples < streamConsumedSamples_)
            {
                streamTimelineTrackingValid_.store(
                    false,
                    std::memory_order_release
                );
            }
            else
            {
                const std::uint64_t samplesToConsume =
                    consumedSamples - streamConsumedSamples_;

                // The drain query does not need to publish a
                // music position, but it must consume the FIFO
                // metadata corresponding to SDL-consumed PCM.
                std::uint64_t ignoredEpoch = 0;
                std::uint64_t ignoredMusicPosition = 0;
                bool ignoredHasMusicPosition = false;

                const std::uint64_t actuallyConsumed =
                    consumeStreamTimelineSamplesUnlocked(
                        samplesToConsume,
                        ignoredEpoch,
                        ignoredMusicPosition,
                        ignoredHasMusicPosition
                    );

                if (actuallyConsumed != samplesToConsume)
                {
                    streamTimelineTrackingValid_.store(
                        false,
                        std::memory_order_release
                    );
                }
                else
                {
                    streamConsumedSamples_ = consumedSamples;

                    const std::uint64_t readPosition =
                        streamTimelineReadPosition_.load(
                            std::memory_order_acquire
                        );

                    const std::uint64_t writePosition =
                        streamTimelineWritePosition_.load(
                            std::memory_order_acquire
                        );

                    const bool timelineEmpty =
                        readPosition == writePosition &&
                        streamTimelineReadOffset_ == 0;

                    const bool ringEmpty =
                        pcmRingBuffer_->available() == 0;

                    drained =
                        queuedSamples == 0 &&
                        ringEmpty &&
                        timelineEmpty;
                }
            }
        }
    }

    if (!SDL_UnlockAudioStream(stream_))
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        return false;
    }

    if (!streamTimelineTrackingValid_.load(
        std::memory_order_acquire))
    {
        return false;
    }

    return drained;
}
bool AudioOutput::lockStream()
{
    if (!stream_)
        return false;

    return SDL_LockAudioStream(stream_);
}

bool AudioOutput::unlockStream()
{
    if (!stream_)
        return false;

    return SDL_UnlockAudioStream(stream_);
}



bool AudioOutput::clearStream()
{
    if (!stream_)
        return false;

    // Lock order:
    // 1. Timeline consumer mutex
    // 2. SDL stream lock
    //
    // Keep this order consistent with future stream queue
    // consumption queries.
    std::lock_guard<std::mutex> consumerLock(
        streamTimelineConsumerMutex_
    );

    streamTimelineResetInProgress_.store(
        true,
        std::memory_order_release
    );
    draining_.store(
        false,
        std::memory_order_release
    );

    // Wait for any callback that already passed the reset flag
    // check to finish.
    if (!SDL_LockAudioStream(stream_))
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        streamTimelineResetInProgress_.store(
            false,
            std::memory_order_release
        );

        return false;
    }

    if (!SDL_ClearAudioStream(stream_))
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        if (SDL_UnlockAudioStream(stream_))
        {
            streamTimelineResetInProgress_.store(
                false,
                std::memory_order_release
            );
        }

        return false;
    }

    streamTimelineWritePosition_.store(
        0,
        std::memory_order_relaxed
    );

    streamTimelineReadPosition_.store(
        0,
        std::memory_order_relaxed
    );

    streamTimelineReadOffset_ = 0;
    timelineSubmittedSamples_ = 0;
    streamConsumedSamples_ = 0;

    streamTimelineTrackingValid_.store(
        true,
        std::memory_order_release
    );

    if (!SDL_UnlockAudioStream(stream_))
    {
        streamTimelineTrackingValid_.store(
            false,
            std::memory_order_release
        );

        // Fail closed: do not allow further callback submissions
        // if the stream lock could not be released.
        return false;
    }
    pcmSubmissionFailed_.store(
        false,
        std::memory_order_release
    );

    streamTimelineResetInProgress_.store(
        false,
        std::memory_order_release
    );

    return true;
}


bool AudioOutput::resume()
{
    if (!stream_)
        return false;

    return SDL_ResumeAudioStreamDevice(stream_);
}

std::uint64_t AudioOutput::getUnderrunSamples() const
{
    return underrunSamples.load(
        std::memory_order_relaxed
    );
}
std::uint64_t AudioOutput::getSubmittedStreamSamples() const
{
    return submittedStreamSamples.load(
        std::memory_order_relaxed
    );
}

std::uint64_t AudioOutput::getSubmittedRingSamples() const
{
    return submittedRingSamples.load(
        std::memory_order_relaxed
    );
}

std::uint64_t AudioOutput::getSubmittedSilenceSamples() const
{
    return submittedSilenceSamples.load(
        std::memory_order_relaxed
    );
}

std::uint64_t AudioOutput::getPostmixElapsedNanoseconds() const
{
    return postmixElapsedNanoseconds.load(
        std::memory_order_relaxed
    );
}

int AudioOutput::getPostmixSampleRate() const
{
    return postmixSampleRate.load(
        std::memory_order_relaxed
    );
}

int AudioOutput::getPostmixChannels() const
{
    return postmixChannels.load(
        std::memory_order_relaxed
    );
}

void SDLCALL AudioOutput::audioCallback(
    void* userdata,
    SDL_AudioStream* stream,
    int additionalAmount,
    int totalAmount
)
{
    (void)totalAmount;

    auto* output =
        static_cast<AudioOutput*>(userdata);

    if (!output || additionalAmount <= 0)
        return;
    // Stop consuming PCM after an SDL submission failure.
    // The Worker thread will perform the recovery through Stop/Flush.
    if (output->pcmSubmissionFailed_.load(
        std::memory_order_acquire))
    {
        return;
    }

    // Stop consuming PCM after a failed SDL submission.
    if (output->pcmSubmissionFailed_.load(
        std::memory_order_acquire))
    {
        return;
    }

    if (!output->pcmRingBuffer_)
        return;

    constexpr std::size_t CALLBACK_BUFFER_SAMPLES = 256;

    std::array<float, CALLBACK_BUFFER_SAMPLES> buffer{};
    std::array<PcmSampleMetadata, CALLBACK_BUFFER_SAMPLES>
        metadataBuffer{};

    int remainingSamples =
        additionalAmount / static_cast<int>(sizeof(float));

    while (remainingSamples > 0)
    {
        const std::size_t requestedSamples =
            std::min(
                static_cast<std::size_t>(remainingSamples),
                CALLBACK_BUFFER_SAMPLES
            );

        const std::size_t samplesRead =
            output->pcmRingBuffer_->readWithMetadata(
                buffer.data(),
                metadataBuffer.data(),
                requestedSamples
            );

        const bool draining =
            output->draining_.load(
                std::memory_order_acquire
            );

        // During draining, never submit additional silence.
        if (draining && samplesRead == 0)
        {
            break;
        }

        const std::size_t samplesToSubmit =
            draining ? samplesRead : requestedSamples;

        // Preserve the original underrun behavior during normal playback.
        if (!draining && samplesRead < requestedSamples)
        {
            std::fill(
                buffer.begin() + samplesRead,
                buffer.begin() + requestedSamples,
                0.0f
            );

            // Missing samples are silence and do not advance
            // the music timeline.
            const PcmSampleMetadata silenceMetadata{};

            std::fill(
                metadataBuffer.begin() + samplesRead,
                metadataBuffer.begin() + requestedSamples,
                silenceMetadata
            );

            output->underrunSamples.fetch_add(
                requestedSamples - samplesRead,
                std::memory_order_relaxed
            );
        }

        const int bytesToWrite =
            static_cast<int>(
                samplesToSubmit * sizeof(float)
                );

        if (!SDL_PutAudioStreamData(
            stream,
            buffer.data(),
            bytesToWrite))
        {
            output->pcmSubmissionFailed_.store(
                true,
                std::memory_order_release
            );
            return;
        }

        // Record only samples actually submitted to SDL.
        output->appendStreamTimelineSamples(
            metadataBuffer.data(),
            samplesToSubmit
        );

        output->timelineSubmittedSamples_ += samplesToSubmit;

        output->submittedStreamSamples.fetch_add(
            samplesToSubmit,
            std::memory_order_relaxed
        );

        output->submittedRingSamples.fetch_add(
            samplesRead,
            std::memory_order_relaxed
        );

        if (!draining)
        {
            output->submittedSilenceSamples.fetch_add(
                requestedSamples - samplesRead,
                std::memory_order_relaxed
            );
        }

        remainingSamples -=
            static_cast<int>(samplesToSubmit);

        // In draining mode, a partial read means the RingBuffer
        // has been exhausted. Do not attempt to fill the remainder.
        if (draining && samplesRead < requestedSamples)
        {
            break;
        }
    }
}

void SDLCALL AudioOutput::postmixCallback(
    void* userdata,
    const SDL_AudioSpec* spec,
    float* buffer,
    int buflen
)
{
    (void)buffer;

    auto* output =
        static_cast<AudioOutput*>(userdata);

    if (!output ||
        !spec ||
        buflen <= 0 ||
        spec->freq <= 0 ||
        spec->channels <= 0)
    {
        return;
    }

    const std::uint64_t bytesPerFrame =
        sizeof(float) *
        static_cast<std::uint64_t>(spec->channels);

    const std::uint64_t frames =
        static_cast<std::uint64_t>(buflen) /
        bytesPerFrame;

    const std::uint64_t elapsedNanoseconds =
        frames * 1000000000ULL /
        static_cast<std::uint64_t>(spec->freq);

    output->postmixSampleRate.store(
        spec->freq,
        std::memory_order_relaxed
    );

    output->postmixChannels.store(
        spec->channels,
        std::memory_order_relaxed
    );

    output->postmixElapsedNanoseconds.fetch_add(
        elapsedNanoseconds,
        std::memory_order_relaxed
    );
}