#include "KeyboardAudio.h"
#include "PlaybackInternal.h"
#include "PlaybackDocumentSnapshot.h"
#include "PlaybackNoteState.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <deque>
#include <iterator>
#include <limits>
#include <mutex>
#include <utility>

void KeyboardAudio::enqueueAudioTimelineCommand(
    AudioTimelineCommandType type,
    double position)
{
    // 与暂停等待使用同一把 mutex，避免条件变量通知丢失。
    std::lock_guard<std::mutex> readyLock(
        pcmReadyMutex
    );

    {
        std::lock_guard<std::mutex> commandLock(
            audioTimelineCommandMutex_
        );

        audioTimelineCommands_.push_back({
            type,
            position
            });
    }

    pcmReadyCondition.notify_all();
}

void KeyboardAudio::enqueueAudioTimelineDocumentSnapshot(
    std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot>
    snapshot)
{
    std::lock_guard<std::mutex> readyLock(
        pcmReadyMutex
    );

    {
        std::lock_guard<std::mutex> commandLock(
            audioTimelineCommandMutex_
        );

        AudioTimelineCommand command;
        command.type =
            AudioTimelineCommandType::SetDocumentSnapshot;

        command.documentSnapshot = std::move(snapshot);

        audioTimelineCommands_.push_back(
            std::move(command)
        );
    }

    pcmReadyCondition.notify_all();
}
void KeyboardAudio::processAudioTimelineCommands()
{
    // 先将队列内容移到局部变量，避免处理命令期间持有队列锁。
    std::deque<AudioTimelineCommand> commands;

    {
        std::lock_guard<std::mutex> lock(
            audioTimelineCommandMutex_
        );

        commands.swap(audioTimelineCommands_);
    }

    // 本函数只由 audioWorkerLoop 调用，因此可以直接修改
    // audioTimelineState_，不需要额外的状态锁。
    // 根据当前生成位置重新定位音频事件和命令游标。
    const auto resetAudioEventCursors =
        [this]()
        {
            const auto& document =
                audioTimelineState_.documentSnapshot;

            audioTimelineState_.audioEventCursor = 0;
            audioTimelineState_.audioCommandCursor = 0;

            if (!document || !document->audioEvents)
                return;

            const double position =
                audioTimelineState_.generatedPosition;

            const auto& events =
                document->audioEvents->events;

            const auto eventIt = std::upper_bound(
                events.begin(),
                events.end(),
                position,
                [](double position,
                    const PlaybackDetail::PlaybackAudioEvent& event)
                {
                    return position <
                        static_cast<double>(event.position);
                }
            );

            audioTimelineState_.audioEventCursor =
                static_cast<std::size_t>(
                    std::distance(events.begin(), eventIt)
                );

            const auto& commands =
                document->audioEvents->commands;

            const auto commandIt = std::upper_bound(
                commands.begin(),
                commands.end(),
                position,
                [](double position,
                    const PlaybackDetail::PlaybackAudioCommand& command)
                {
                    return position <
                        static_cast<double>(command.position);
                }
            );

            audioTimelineState_.audioCommandCursor =
                static_cast<std::size_t>(
                    std::distance(commands.begin(), commandIt)
                );
        };
    for (const auto& command : commands)
    {
        // 文档快照绑定命令：替换快照并重置事件游标。
        if (command.type == AudioTimelineCommandType::SetDocumentSnapshot)
        {
            if (audioNoteEventState_)
                *audioNoteEventState_ = {};

            audioTimelineState_.documentSnapshot =
                command.documentSnapshot;

            resetAudioEventCursors();

            continue;
        }

        switch (command.type)
        {
        case AudioTimelineCommandType::Start:
            ++audioTimelineState_.epoch;
            audioTimelineState_.transportActive = true;
            audioTimelineState_.transportPaused = false;
            audioOutput.setDraining(false);
            audioTimelineState_.transportPositionAnchor =
                command.position;
            audioTimelineState_.virtualPreviewCompleted = false;
            audioTimelineProducerFinished_.store(
                false,
                std::memory_order_release
            );
            if (audioNoteEventState_)
                *audioNoteEventState_ = {};

            audioTimelineState_.generatedSamplePosition = 0;
            audioTimelineState_.generatedElapsedSeconds = 0.0;
            audioTimelineState_.generatedPosition = command.position;
            audioTimelineState_.loopWrapCount = 0;
            resetAudioEventCursors();
            break;

        case AudioTimelineCommandType::Pause:
            if (audioTimelineState_.transportActive)
            {
                audioTimelineState_.transportPaused = true;
            }
            break;

        case AudioTimelineCommandType::Resume:
            if (audioTimelineState_.transportActive)
            {
                audioTimelineState_.transportPaused = false;
            }
            break;

        case AudioTimelineCommandType::Stop:
            ++audioTimelineState_.epoch;
            audioTimelineState_.transportActive = false;
            audioTimelineState_.transportPaused = false;
            audioTimelineState_.transportPositionAnchor = 0.0;
            audioTimelineState_.virtualPreviewCompleted = false;
            audioTimelineProducerFinished_.store(
                false,
                std::memory_order_release
            );
            if (audioNoteEventState_)
                *audioNoteEventState_ = {};

            audioTimelineState_.generatedSamplePosition = 0;
            audioTimelineState_.generatedElapsedSeconds = 0.0;
            audioTimelineState_.generatedPosition = 0.0;
            audioTimelineState_.loopWrapCount = 0;
            resetAudioEventCursors();
            break;

        case AudioTimelineCommandType::Seek:
            ++audioTimelineState_.epoch;
            audioTimelineState_.transportPositionAnchor =
                command.position;
            audioTimelineProducerFinished_.store(
                false,
                std::memory_order_release
            );
            if (audioNoteEventState_)
                *audioNoteEventState_ = {};

            audioTimelineState_.generatedSamplePosition = 0;
            audioTimelineState_.generatedElapsedSeconds = 0.0;
            audioTimelineState_.generatedPosition = command.position;
            audioTimelineState_.loopWrapCount = 0;
            audioTimelineState_.virtualPreviewCompleted = false;
            resetAudioEventCursors();
            break;

        case AudioTimelineCommandType::SetDocumentSnapshot:
            audioTimelineState_.virtualPreviewCompleted = false;
            break;
        }
    }
}
void KeyboardAudio::updateAudioTimelineNoteState()
{
    if (!audioNoteEventState_)
        return;

    // 暂停期间保留最后一次音频状态。
    if (audioTimelineState_.transportPaused)
        return;

    // 未播放时清除事件身份并请求静音。
    if (!audioTimelineState_.transportActive)
    {
        *audioNoteEventState_ = {};

        if (initialized.load(std::memory_order_acquire))
            setTimelineNotes(-1, -1);

        return;
    }

    const auto& document =
        audioTimelineState_.documentSnapshot;

    // 文档或音符快照无效时，不能继续使用旧音符指针。
    if (!document ||
        !document->metadata ||
        !document->notes)
    {
        *audioNoteEventState_ = {};

        if (initialized.load(std::memory_order_acquire))
            setTimelineNotes(-1, -1);

        return;
    }

    const auto noteState =
        PlaybackDetail::calculateActiveNoteState(
            *document->notes,
            audioTimelineState_.generatedPosition,
            *document->metadata,
            document->audioEvents->tieGroupIds,
            document->audioEvents->notecutPositions,
            true,
            *audioNoteEventState_,
            audioTimelineState_.loopWrapCount
        );

    if (!noteState.updateTimelineAudio)
        return;

    // 初始化预缓冲阶段 initialized 尚未置 true。
    // 正式播放命令只能在初始化完成后处理。
    if (!initialized.load(std::memory_order_acquire))
        return;

    setTimelineNotes(
        noteState.pulse1Note,
        noteState.pulse2Note,
        noteState.pulse1Duty,
        noteState.pulse2Duty,
        noteState.pulse1Volume,
        noteState.pulse2Volume,
        noteState.pulse1TriggerId,
        noteState.pulse2TriggerId,
        noteState.noiseNote,
        noteState.noiseTriggerId,
        noteState.noiseDutyCycle,
        noteState.noiseVolume,
        noteState.noisePitchEnvelopeOffset,
        noteState.triangleNote,
        noteState.triangleTriggerId,
        noteState.triangleNoteLength,
        noteState.pulse1TimerOffset,
        noteState.pulse2TimerOffset,
        noteState.triangleTimerOffset,
        noteState.pulse1Notecut,
        noteState.pulse2Notecut,
        noteState.triangleNotecut,
        noteState.noiseNotecut,
        noteState.pulse1VolumeEnabled,
        noteState.pulse2VolumeEnabled,
        noteState.noiseVolumeEnabled
    );
}
void KeyboardAudio::advanceAudioTimeline(
    std::size_t sampleCount)
{
    constexpr double AUDIO_SAMPLE_RATE = 44100.0;

    if (sampleCount == 0 ||
        !audioTimelineState_.transportActive ||
        audioTimelineState_.transportPaused)
    {
        return;
    }

    const double elapsedSeconds =
        static_cast<double>(sampleCount) / AUDIO_SAMPLE_RATE;

    // 记录本次成功生成的音乐 PCM 样本进度。
    audioTimelineState_.generatedSamplePosition +=
        static_cast<std::uint64_t>(sampleCount);

    audioTimelineState_.generatedElapsedSeconds +=
        elapsedSeconds;

    const auto& document =
        audioTimelineState_.documentSnapshot;

    if (!document || !document->metadata)
        return;

    const auto& metadata = *document->metadata;
    const auto& tempos = metadata.tempos;

    double remainingSeconds = elapsedSeconds;

    // 按 Tempo Marker 分段推进音乐位置。
    while (remainingSeconds > 0.0)
    {
        const auto tempoIt = std::upper_bound(
            tempos.begin(),
            tempos.end(),
            audioTimelineState_.generatedPosition,
            [](double position,
                const PlaybackDetail::TempoPoint& tempo)
            {
                return position <
                    static_cast<double>(tempo.position);
            }
        );

        // 沿用原有规则：没有生效的 Tempo 时不推进位置。
        if (tempoIt == tempos.begin())
            break;

        const int activeTempo = std::prev(tempoIt)->tempo;

        const double pixelsPerSecond =
            PlaybackInternal::pixelsPerSecondForTempo(
                activeTempo
            );

        if (pixelsPerSecond <= 0.0)
            break;

        double boundary =
            (std::numeric_limits<double>::max)();

        // 下一个 Tempo Marker 是一个时间边界。
        if (tempoIt != tempos.end())
        {
            boundary = (std::min)(
                boundary,
                static_cast<double>(tempoIt->position)
                );
        }

        // 当前阶段只限制 Loop 终点，不在这里执行回绕。
        const bool hasValidLoop =
            metadata.hasLoop &&
            metadata.loopEnd > metadata.loopStart;

        const bool previewingVirtualNotes =
            hasValidLoop &&
            metadata.hasVirtualNotesBeyondLoopEnd &&
            !audioTimelineState_.virtualPreviewCompleted &&
            metadata.playbackEnd > metadata.loopEnd;

        if (hasValidLoop && !previewingVirtualNotes)
        {
            boundary = (std::min)(
                boundary,
                static_cast<double>(metadata.loopEnd)
                );
        }
        else if (metadata.playbackEnd > 0)
        {
            boundary = (std::min)(
                boundary,
                static_cast<double>(metadata.playbackEnd)
                );
        }

        if (boundary <= audioTimelineState_.generatedPosition)
        {
            if (previewingVirtualNotes &&
                audioTimelineState_.generatedPosition >=
                static_cast<double>(metadata.playbackEnd))
            {
                audioTimelineState_.generatedPosition =
                    static_cast<double>(metadata.loopStart);

                audioTimelineState_.virtualPreviewCompleted = true;
                ++audioTimelineState_.loopWrapCount;

                if (document->audioEvents)
                {
                    const auto& events =
                        document->audioEvents->events;

                    const auto eventIt = std::upper_bound(
                        events.begin(),
                        events.end(),
                        audioTimelineState_.generatedPosition,
                        [](double position,
                            const PlaybackDetail::PlaybackAudioEvent& event)
                        {
                            return position <
                                static_cast<double>(event.position);
                        }
                    );

                    audioTimelineState_.audioEventCursor =
                        static_cast<std::size_t>(
                            std::distance(events.begin(), eventIt)
                            );

                    const auto& commands =
                        document->audioEvents->commands;

                    const auto commandIt = std::upper_bound(
                        commands.begin(),
                        commands.end(),
                        audioTimelineState_.generatedPosition,
                        [](double position,
                            const PlaybackDetail::PlaybackAudioCommand& command)
                        {
                            return position <
                                static_cast<double>(command.position);
                        }
                    );

                    audioTimelineState_.audioCommandCursor =
                        static_cast<std::size_t>(
                            std::distance(commands.begin(), commandIt)
                            );
                }

                continue;
            }

            if (hasValidLoop &&
                !previewingVirtualNotes &&
                audioTimelineState_.generatedPosition >=
                static_cast<double>(metadata.loopEnd))
            {
                audioTimelineState_.generatedPosition =
                    static_cast<double>(metadata.loopStart);

                ++audioTimelineState_.loopWrapCount;

                if (document->audioEvents)
                {
                    const auto& events =
                        document->audioEvents->events;

                    const auto eventIt = std::upper_bound(
                        events.begin(),
                        events.end(),
                        audioTimelineState_.generatedPosition,
                        [](double position,
                            const PlaybackDetail::PlaybackAudioEvent& event)
                        {
                            return position <
                                static_cast<double>(event.position);
                        }
                    );

                    audioTimelineState_.audioEventCursor =
                        static_cast<std::size_t>(
                            std::distance(events.begin(), eventIt)
                            );

                    const auto& commands =
                        document->audioEvents->commands;

                    const auto commandIt = std::upper_bound(
                        commands.begin(),
                        commands.end(),
                        audioTimelineState_.generatedPosition,
                        [](double position,
                            const PlaybackDetail::PlaybackAudioCommand& command)
                        {
                            return position <
                                static_cast<double>(command.position);
                        }
                    );

                    audioTimelineState_.audioCommandCursor =
                        static_cast<std::size_t>(
                            std::distance(commands.begin(), commandIt)
                            );
                }

                continue;
            }

            break;
        }

        const double distanceToBoundary =
            boundary - audioTimelineState_.generatedPosition;

        const double secondsToBoundary =
            distanceToBoundary / pixelsPerSecond;

        if (remainingSeconds < secondsToBoundary)
        {
            audioTimelineState_.generatedPosition +=
                pixelsPerSecond * remainingSeconds;

            remainingSeconds = 0.0;
        }
        else
        {
            audioTimelineState_.generatedPosition = boundary;
            remainingSeconds -= secondsToBoundary;

            // 只有确实存在越过 loopEnd 的虚拟音符时，才延长首次播放。
            if (previewingVirtualNotes &&
                audioTimelineState_.generatedPosition >=
                static_cast<double>(metadata.playbackEnd))
            {
                audioTimelineState_.generatedPosition =
                    static_cast<double>(metadata.loopStart);
                audioTimelineState_.virtualPreviewCompleted = true;
                ++audioTimelineState_.loopWrapCount;

                // 回绕后重新定位事件游标。
                // upper_bound 会跳过位置 <= loopStart 的事件，
                // 使游标与当前时间轴位置保持一致。
                if (document->audioEvents)
                {
                    const auto& events =
                        document->audioEvents->events;

                    const auto eventIt = std::upper_bound(
                        events.begin(),
                        events.end(),
                        audioTimelineState_.generatedPosition,
                        [](double position,
                            const PlaybackDetail::PlaybackAudioEvent& event)
                        {
                            return position <
                                static_cast<double>(event.position);
                        }
                    );

                    audioTimelineState_.audioEventCursor =
                        static_cast<std::size_t>(
                            std::distance(events.begin(), eventIt)
                            );

                    const auto& commands =
                        document->audioEvents->commands;

                    const auto commandIt = std::upper_bound(
                        commands.begin(),
                        commands.end(),
                        audioTimelineState_.generatedPosition,
                        [](double position,
                            const PlaybackDetail::PlaybackAudioCommand& command)
                        {
                            return position <
                                static_cast<double>(command.position);
                        }
                    );

                    audioTimelineState_.audioCommandCursor =
                        static_cast<std::size_t>(
                            std::distance(commands.begin(), commandIt)
                            );
                }

                // 不丢弃 remainingSeconds。
                // 继续循环，将本批次剩余时间从 loopStart 开始推进。
                continue;
            }
            // 首次预览完成后，恢复普通 Loop 行为。
            // Loop 区间采用 [loopStart, loopEnd)。
            if (hasValidLoop &&
                !previewingVirtualNotes &&
                audioTimelineState_.generatedPosition >=
                static_cast<double>(metadata.loopEnd))
            {
                audioTimelineState_.generatedPosition =
                    static_cast<double>(metadata.loopStart);

                ++audioTimelineState_.loopWrapCount;

                // 回绕后重新定位事件游标。
                // upper_bound 会跳过位置 <= loopStart 的事件，
                // 使游标与当前时间轴位置保持一致。
                if (document->audioEvents)
                {
                    const auto& events =
                        document->audioEvents->events;

                    const auto eventIt = std::upper_bound(
                        events.begin(),
                        events.end(),
                        audioTimelineState_.generatedPosition,
                        [](double position,
                            const PlaybackDetail::PlaybackAudioEvent& event)
                        {
                            return position <
                                static_cast<double>(event.position);
                        }
                    );

                    audioTimelineState_.audioEventCursor =
                        static_cast<std::size_t>(
                            std::distance(events.begin(), eventIt)
                        );

                    const auto& commands =
                        document->audioEvents->commands;

                    const auto commandIt = std::upper_bound(
                        commands.begin(),
                        commands.end(),
                        audioTimelineState_.generatedPosition,
                        [](double position,
                            const PlaybackDetail::PlaybackAudioCommand& command)
                        {
                            return position <
                                static_cast<double>(command.position);
                        }
                    );

                    audioTimelineState_.audioCommandCursor =
                        static_cast<std::size_t>(
                            std::distance(commands.begin(), commandIt)
                        );
                }

                // 不丢弃 remainingSeconds。
                // 继续循环，将本批次剩余时间从 loopStart 开始推进。
                continue;
            }

            // 自然播放终点由传输命令处理。
            if (!hasValidLoop &&
                metadata.playbackEnd > 0 &&
                audioTimelineState_.generatedPosition >=
                static_cast<double>(metadata.playbackEnd))
            {
                audioTimelineProducerFinished_.store(
                    true,
                    std::memory_order_release
                );

                break;
            }
        }
    }

    // 推进音频事件游标。
    if (document->audioEvents)
    {
        const auto& events =
            document->audioEvents->events;

        while (audioTimelineState_.audioEventCursor <
            events.size())
        {
            const auto& event =
                events[audioTimelineState_.audioEventCursor];

            if (static_cast<double>(event.position) >
                audioTimelineState_.generatedPosition)
            {
                break;
            }

            ++audioTimelineState_.audioEventCursor;
        }

        // 推进音频命令游标。
        // audioCommands 必须已经按 position 稳定排序。
        const auto& commands =
            document->audioEvents->commands;

        while (audioTimelineState_.audioCommandCursor <
            commands.size())
        {
            const auto& command =
                commands[audioTimelineState_.audioCommandCursor];

            if (static_cast<double>(command.position) >
                audioTimelineState_.generatedPosition)
            {
                break;
            }

            ++audioTimelineState_.audioCommandCursor;
        }
    }
}

std::size_t KeyboardAudio::getNextAudioTimelineBatchSize(
    std::size_t maxSamples) const
{
    constexpr double AUDIO_SAMPLE_RATE = 44100.0;

    if (maxSamples == 0 ||
        !audioTimelineState_.transportActive ||
        audioTimelineState_.transportPaused)
    {
        return maxSamples;
    }

    const auto& document =
        audioTimelineState_.documentSnapshot;

    if (!document || !document->metadata)
        return maxSamples;

    const auto& metadata = *document->metadata;
    const double currentPosition =
        audioTimelineState_.generatedPosition;

    // 查找当前已经生效的 Tempo。
    const auto tempoIt = std::upper_bound(
        metadata.tempos.begin(),
        metadata.tempos.end(),
        currentPosition,
        [](double position,
            const PlaybackDetail::TempoPoint& tempo)
        {
            return position <
                static_cast<double>(tempo.position);
        }
    );

    // 没有生效的 Tempo 时，沿用现有规则：
    // 音乐位置不推进。
    if (tempoIt == metadata.tempos.begin())
        return maxSamples;

    const int activeTempo = std::prev(tempoIt)->tempo;

    const double pixelsPerSecond =
        PlaybackInternal::pixelsPerSecondForTempo(
            activeTempo
        );

    if (pixelsPerSecond <= 0.0)
        return maxSamples;

    // 找出下一个需要更新音频状态的事件位置。
    double nextBoundary =
        (std::numeric_limits<double>::max)();
    if (document->audioEvents)
    {
        const auto& events =
            document->audioEvents->events;

        const auto eventIt = std::upper_bound(
            events.begin(),
            events.end(),
            currentPosition,
            [](double position,
                const PlaybackDetail::PlaybackAudioEvent& event)
            {
                return position <
                    static_cast<double>(event.position);
            }
        );

        if (eventIt != events.end())
        {
            nextBoundary = (std::min)(
                nextBoundary,
                static_cast<double>(eventIt->position)
                );
        }

        // Notecut 精确位置也作为 PCM 批次边界。
        const auto& notecutPositions =
            document->audioEvents->notecutPositions;

        const auto notecutIt = std::upper_bound(
            notecutPositions.begin(),
            notecutPositions.end(),
            currentPosition,
            [](double position,
                const PlaybackDetail::PlaybackNotecutPoint& point)
            {
                return position < point.position;
            }
        );

        if (notecutIt != notecutPositions.end())
        {
            nextBoundary = (std::min)(
                nextBoundary,
                notecutIt->position
                );
        }
    }

    // Tempo Marker 也是独立的时间边界。
    if (tempoIt != metadata.tempos.end())
    {
        nextBoundary = (std::min)(
            nextBoundary,
            static_cast<double>(tempoIt->position)
            );
    }

    // 保持现有 Loop / Playback End 边界规则。
    const bool hasValidLoop =
        metadata.hasLoop &&
        metadata.loopEnd > metadata.loopStart;

    const bool previewingVirtualNotes =
        hasValidLoop &&
        metadata.hasVirtualNotesBeyondLoopEnd &&
        !audioTimelineState_.virtualPreviewCompleted &&
        metadata.playbackEnd > metadata.loopEnd;

    if (hasValidLoop && !previewingVirtualNotes)
    {
        if (metadata.loopEnd > currentPosition)
        {
            nextBoundary = (std::min)(
                nextBoundary,
                static_cast<double>(metadata.loopEnd)
                );
        }
    }
    else if (metadata.playbackEnd > 0 &&
        metadata.playbackEnd > currentPosition)
    {
        nextBoundary = (std::min)(
            nextBoundary,
            static_cast<double>(metadata.playbackEnd)
            );
    }

    if (nextBoundary ==
        (std::numeric_limits<double>::max)())
    {
        return maxSamples;
    }

    const double distance =
        nextBoundary - currentPosition;

    if (distance <= 0.0)
        return maxSamples;

    // 将事件边界转换为样本距离。
    //
    // 使用 ceil：事件发生前的最后一个完整采样仍使用旧状态，
    // 从事件边界之后的第一个采样开始使用新状态。
    const double samplesToBoundary =
        distance / pixelsPerSecond *
        AUDIO_SAMPLE_RATE;

    if (samplesToBoundary >=
        static_cast<double>(maxSamples))
    {
        return maxSamples;
    }

    const std::size_t boundarySamples =
        static_cast<std::size_t>(
            std::ceil(samplesToBoundary)
            );

    // 即使事件距离小于一个采样，也至少生成一个采样，
    // 避免出现零长度 PCM 批次。
    return (std::max)(
        static_cast<std::size_t>(1),
        boundarySamples
        );
}