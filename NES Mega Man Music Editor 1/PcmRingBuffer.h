
#ifndef PCM_RING_BUFFER_H
#define PCM_RING_BUFFER_H

#include <array>
#include <atomic>
#include <algorithm>
#include <cstddef>
#include <cstdint>

struct PcmSampleMetadata
{
    // Playback timeline generation.
    std::uint64_t epoch = 0;

    // Position in the music timeline, measured in samples.
    std::uint64_t musicSamplePosition = 0;

    // False for silence, preview, or other non-music PCM.
    bool isMusic = false;
};

class PcmRingBuffer
{
public:
    static constexpr std::size_t CAPACITY = 8192;

    static_assert(
        (CAPACITY& (CAPACITY - 1)) == 0,
        "CAPACITY must be a power of two"
        );

    PcmRingBuffer() = default;

    PcmRingBuffer(const PcmRingBuffer&) = delete;
    PcmRingBuffer& operator=(const PcmRingBuffer&) = delete;

    // Producer only.
    // Writes PCM without music timeline metadata.
    // Such samples are marked as non-music PCM.
    std::size_t write(
        const float* source,
        std::size_t count
    ) noexcept
    {
        return writeWithMetadata(
            source,
            nullptr,
            count
        );
    }

    // Producer only.
    // PCM and metadata are published together.
    //
    // If metadata is nullptr, all written samples are
    // marked as non-music PCM.
    std::size_t writeWithMetadata(
        const float* source,
        const PcmSampleMetadata* metadata,
        std::size_t count
    ) noexcept
    {
        if (!source || count == 0)
            return 0;

        const std::uint64_t writePos =
            writePosition.load(std::memory_order_relaxed);

        const std::uint64_t readPos =
            readPosition.load(std::memory_order_acquire);

        const std::uint64_t used =
            writePos - readPos;

        if (used >= CAPACITY)
            return 0;

        const std::size_t available =
            CAPACITY - static_cast<std::size_t>(used);

        const std::size_t written =
            std::min(count, available);

        const std::size_t index =
            static_cast<std::size_t>(writePos) & (CAPACITY - 1);

        const std::size_t firstPart =
            std::min(written, CAPACITY - index);

        // Write PCM data.
        std::copy_n(
            source,
            firstPart,
            buffer.data() + index
        );

        const std::size_t secondPart =
            written - firstPart;

        if (secondPart > 0)
        {
            std::copy_n(
                source + firstPart,
                secondPart,
                buffer.data()
            );
        }

        // Write corresponding metadata.
        if (metadata)
        {
            std::copy_n(
                metadata,
                firstPart,
                metadataBuffer.data() + index
            );

            if (secondPart > 0)
            {
                std::copy_n(
                    metadata + firstPart,
                    secondPart,
                    metadataBuffer.data()
                );
            }
        }
        else
        {
            const PcmSampleMetadata nonMusicMetadata{};

            std::fill_n(
                metadataBuffer.data() + index,
                firstPart,
                nonMusicMetadata
            );

            if (secondPart > 0)
            {
                std::fill_n(
                    metadataBuffer.data(),
                    secondPart,
                    nonMusicMetadata
                );
            }
        }

        // Publish PCM and metadata together.
        writePosition.store(
            writePos + written,
            std::memory_order_release
        );

        return written;
    }

    // Consumer only.
    // Reads PCM without returning metadata.
    // Corresponding metadata is consumed together with PCM.
    std::size_t read(
        float* destination,
        std::size_t count
    ) noexcept
    {
        return readWithMetadata(
            destination,
            nullptr,
            count
        );
    }

    // Consumer only.
    // Reads PCM and its corresponding metadata together.
    //
    // If metadataDestination is nullptr, metadata is consumed
    // but not copied to the caller.
    std::size_t readWithMetadata(
        float* destination,
        PcmSampleMetadata* metadataDestination,
        std::size_t count
    ) noexcept
    {
        if (!destination || count == 0)
            return 0;

        const std::uint64_t readPos =
            readPosition.load(std::memory_order_relaxed);

        const std::uint64_t writePos =
            writePosition.load(std::memory_order_acquire);

        const std::uint64_t available =
            writePos - readPos;

        const std::size_t readable =
            static_cast<std::size_t>(
                std::min<std::uint64_t>(
                    available,
                    count
                )
                );

        const std::size_t index =
            static_cast<std::size_t>(readPos) & (CAPACITY - 1);

        const std::size_t firstPart =
            std::min(readable, CAPACITY - index);

        // Read PCM data.
        std::copy_n(
            buffer.data() + index,
            firstPart,
            destination
        );

        const std::size_t secondPart =
            readable - firstPart;

        if (secondPart > 0)
        {
            std::copy_n(
                buffer.data(),
                secondPart,
                destination + firstPart
            );
        }

        // Read corresponding metadata.
        if (metadataDestination)
        {
            std::copy_n(
                metadataBuffer.data() + index,
                firstPart,
                metadataDestination
            );

            if (secondPart > 0)
            {
                std::copy_n(
                    metadataBuffer.data(),
                    secondPart,
                    metadataDestination + firstPart
                );
            }
        }

        // Release PCM and metadata together.
        readPosition.store(
            readPos + readable,
            std::memory_order_release
        );

        return readable;
    }

    // Consumer only.
    //
    // Discards all samples currently published by the producer.
    // PCM and corresponding metadata are discarded together.
    //
    // The producer must be stopped before calling this function.
    // The consumer operation must also be externally serialized
    // against read(), for example by locking the SDL AudioStream.
    std::size_t discardAll() noexcept
    {
        const std::uint64_t readPos =
            readPosition.load(std::memory_order_relaxed);

        const std::uint64_t writePos =
            writePosition.load(std::memory_order_acquire);

        const std::uint64_t discarded =
            writePos - readPos;

        readPosition.store(
            writePos,
            std::memory_order_release
        );

        return static_cast<std::size_t>(
            std::min<std::uint64_t>(
                discarded,
                CAPACITY
            )
            );
    }

    // Approximate number of samples currently buffered.
    // Intended for monitoring, not synchronization.
    std::size_t available() const noexcept
    {
        const std::uint64_t readPos =
            readPosition.load(std::memory_order_acquire);

        const std::uint64_t writePos =
            writePosition.load(std::memory_order_acquire);

        const std::uint64_t count =
            writePos - readPos;

        return static_cast<std::size_t>(
            std::min<std::uint64_t>(
                count,
                CAPACITY
            )
            );
    }

    std::size_t freeSpace() const noexcept
    {
        return CAPACITY - available();
    }

private:
    alignas(64)
        std::array<float, CAPACITY> buffer{};

    alignas(64)
        std::array<PcmSampleMetadata, CAPACITY> metadataBuffer{};

    alignas(64)
        std::atomic<std::uint64_t> writePosition{ 0 };

    alignas(64)
        std::atomic<std::uint64_t> readPosition{ 0 };
};

#endif // PCM_RING_BUFFER_H
