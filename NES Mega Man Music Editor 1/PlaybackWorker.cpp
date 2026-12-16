
#include "PlaybackWorker.h"
#include "KeyboardAudio.h"
#include "PlaybackNoteState.h"
#include "PlaybackDocumentSnapshot.h"
#include "PlaybackInternal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <iterator>
PlaybackWorker::PlaybackWorker() = default;

PlaybackWorker::~PlaybackWorker()
{
    shutdown();
}

void PlaybackWorker::start()
{
    std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (started_ || shuttingDown_)
            return;
    }

    workerThread_ = std::jthread(
        [this](std::stop_token stopToken)
        {
            workerLoop(stopToken);
        }
    );

    {
        std::lock_guard<std::mutex> lock(mutex_);
        started_ = true;
    }
}

void PlaybackWorker::shutdown()
{
    std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);
    std::deque<Command> abandonedCommands;
    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!shuttingDown_)
        {
            shuttingDown_ = true;
            // Preserve pending completions before discarding commands.
            abandonedCommands.swap(commands_);

            commands_.push_back({
                PlaybackDetail::PlaybackCommandType::Shutdown,
                0
                });
        }
    }
    // Explicitly fail commands that will not be processed.
    // Do this outside mutex_ to avoid holding the command queue lock.
    for (auto& command : abandonedCommands)
    {
        if (command.completion)
        {
            try
            {
                command.completion->set_value(false);
            }
            catch (const std::future_error&)
            {
                // The completion was already satisfied.
            }
        }
    }

    condition_.notify_all();

    if (workerThread_.joinable())
        workerThread_.join();
}

bool PlaybackWorker::setDocumentSnapshotAndWait(
    std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot> document)
{
    auto completion = std::make_shared<std::promise<bool>>();
    auto completed = completion->get_future();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!started_ || shuttingDown_)
            return false;

        const auto commandType = document
            ? PlaybackDetail::PlaybackCommandType::LoadDocument
            : PlaybackDetail::PlaybackCommandType::ResetDocument;

        commands_.push_back({
            commandType,
            0,
            std::move(document),
            completion
            });
    }

    condition_.notify_one();

    try
    {
        return completed.get();
    }
    catch (const std::future_error&)
    {
        return false;
    }
}

void PlaybackWorker::requestPlay()
{
    enqueueCommand({
        PlaybackDetail::PlaybackCommandType::Play,
        0
        });
}

void PlaybackWorker::requestPause()
{
    enqueueCommand({
        PlaybackDetail::PlaybackCommandType::Pause,
        0
        });
}
bool PlaybackWorker::requestPauseAndWait()
{
    auto completion = std::make_shared<std::promise<bool>>();
    auto completed = completion->get_future();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!started_ || shuttingDown_)
            return false;

        commands_.push_back({
            PlaybackDetail::PlaybackCommandType::Pause,
            0,
            nullptr,
            completion
            });
    }

    condition_.notify_one();

    try
    {
        return completed.get();
    }
    catch (const std::future_error&)
    {
        return false;
    }
}
void PlaybackWorker::requestToggle()
{
    enqueueCommand({
        PlaybackDetail::PlaybackCommandType::Toggle,
        0
        });
}

void PlaybackWorker::requestStop()
{
    enqueueCommand({
        PlaybackDetail::PlaybackCommandType::Stop,
        0
        });
}

void PlaybackWorker::requestSeek(int position)
{
    enqueueCommand({
        PlaybackDetail::PlaybackCommandType::Seek,
        position
        });
}
bool PlaybackWorker::requestPlayAndWait()
{
    auto completion = std::make_shared<std::promise<bool>>();
    auto completed = completion->get_future();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!started_ || shuttingDown_)
            return false;

        commands_.push_back({
            PlaybackDetail::PlaybackCommandType::Play,
            0,
            nullptr,
            completion
            });
    }

    condition_.notify_one();
    try
    {
        return completed.get();
    }
    catch (const std::future_error&)
    {
        return false;
    }
}
bool PlaybackWorker::requestStopAndWait()
{
    auto completion = std::make_shared<std::promise<bool>>();
    auto completed = completion->get_future();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!started_ || shuttingDown_)
            return false;

        commands_.push_back({
            PlaybackDetail::PlaybackCommandType::Stop,
            0,
            nullptr,
            completion
            });
    }

    condition_.notify_one();
    try
    {
        return completed.get();
    }
    catch (const std::future_error&)
    {
        return false;
    }
}
bool PlaybackWorker::requestSeekAndWait(int position)
{
    auto completion = std::make_shared<std::promise<bool>>();
    auto completed = completion->get_future();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!started_ || shuttingDown_)
            return false;

        commands_.push_back({
            PlaybackDetail::PlaybackCommandType::Seek,
            position,
            nullptr,
            completion
            });
    }

    condition_.notify_one();
    try
    {
        return completed.get();
    }
    catch (const std::future_error&)
    {
        return false;
    }
}
PlaybackDetail::PlaybackWorkerSnapshot
PlaybackWorker::getSnapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

void PlaybackWorker::enqueueCommand(const Command& command)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (shuttingDown_)
            return;

        commands_.push_back(command);
    }

    condition_.notify_one();
}

bool PlaybackWorker::waitForCommand(
    std::stop_token stopToken,
    Command& command)
{
    std::unique_lock<std::mutex> lock(mutex_);

    condition_.wait(
        lock,
        stopToken,
        [this]()
        {
            return !commands_.empty() || shuttingDown_;
        }
    );

    if (stopToken.stop_requested())
        return false;

    if (commands_.empty())
        return false;

    command = commands_.front();
    commands_.pop_front();

    return true;
}

bool PlaybackWorker::waitForCommandOrInterval(
    std::stop_token stopToken,
    Command& command)
{
    std::unique_lock<std::mutex> lock(mutex_);

    const bool commandReceived = condition_.wait_for(
        lock,
        stopToken,
        std::chrono::duration<double>(
            PlaybackInternal::TIMER_INTERVAL
        ),
        [this]()
        {
            return !commands_.empty() || shuttingDown_;
        }
    );

    if (stopToken.stop_requested())
        return false;

    if (!commandReceived || commands_.empty())
        return false;

    command = commands_.front();
    commands_.pop_front();

    return true;
}

void PlaybackWorker::workerLoop(std::stop_token stopToken)
{
    using PlaybackDetail::PlaybackWorkerState;
    using PlaybackDetail::PlaybackCommandType;
    // Handle SDL PCM submission failures on the PlaybackWorker thread.
    // Reuse the existing Stop/Flush path; never perform recovery
    // directly from the SDL callback.
    const auto handlePcmSubmissionFailure =
        [this]() -> bool
    {
        if (!workerKeyboardAudio_ ||
            !workerKeyboardAudio_->
            isPcmOutputSubmissionFailed())
        {
            return false;
        }

        const bool recoverySucceeded =
            notifyAudioTimeline(
                AudioTransportEvent::Stop
            );

        audioOutputRecoveryFailed_ =
            !recoverySucceeded;

        state_ = PlaybackWorkerState::Stopped;
        playbackFinished_ = false;
        lastTickTime_ = {};

        clearNoteEventPointers();
        workerActiveNotes_.clear();

        return true;
    };

    while (!stopToken.stop_requested())
    {
        Command command;
        bool hasCommand = false;

        if (state_ == PlaybackWorkerState::Playing ||
            state_ == PlaybackWorkerState::Draining ||
            workerKeyboardAudio_ != nullptr)
        {
            hasCommand = waitForCommandOrInterval(
                stopToken,
                command
            );

            if (!hasCommand)
            {
                if (stopToken.stop_requested())
                    break;

                const bool playbackWasActive =
                    state_ == PlaybackWorkerState::Playing ||
                    state_ == PlaybackWorkerState::Draining;

                if (handlePcmSubmissionFailure())
                {
                    updateNoteState();
                    updateSnapshot();
                    continue;
                }
                if (state_ == PlaybackWorkerState::Playing)
                {
                    const auto now =
                        std::chrono::steady_clock::now();

                    double elapsedSeconds =
                        std::chrono::duration<double>(
                            now - lastTickTime_
                        ).count();

                    lastTickTime_ = now;

                    elapsedSeconds = (std::max)(
                        0.0,
                        elapsedSeconds
                    );

                    advancePlayback(elapsedSeconds);
                }

                else if (state_ == PlaybackWorkerState::Draining)
                {
                    bool drainFinished = !workerKeyboardAudio_;
                    bool playbackDrainedNormally =
                        !workerKeyboardAudio_;

                    if (!workerKeyboardAudio_->
                        isPcmOutputTrackingValid())
                    {
                        // Timeline tracking is no longer reliable.
                        // Attempt to discard pending PCM and reset
                        // the timeline through the existing Stop path.
                        //
                        // Even if cleanup fails, do not remain in
                        // Draining indefinitely.
                        const bool recoverySucceeded =
                            notifyAudioTimeline(
                                AudioTransportEvent::Stop
                            );

                        audioOutputRecoveryFailed_ =
                            !recoverySucceeded;

                        drainFinished = true;
                    }
                    else
                    {
                        drainFinished =
                            workerKeyboardAudio_->
                            isPcmOutputDrained();

                        playbackDrainedNormally =
                            drainFinished;
                    }

                    if (drainFinished)
                    {
                        state_ = PlaybackWorkerState::Stopped;
                        playbackFinished_ =
                            playbackDrainedNormally;
                        lastTickTime_ = {};

                        clearNoteEventPointers();
                        workerActiveNotes_.clear();
                    }
                }


                if (playbackWasActive)
                {
                    updateNoteState();
                    updateSnapshot();
                }

                continue;
            }
        }
        else
        {
            hasCommand = waitForCommand(
                stopToken,
                command
            );

            if (!hasCommand)
                break;
        }

        if (command.type == PlaybackCommandType::Shutdown)
        {
            notifyAudioTimeline(AudioTransportEvent::Stop);
            notifyAudioTimelineDocumentSnapshot(nullptr);
            workerKeyboardAudio_ = nullptr;
            break;
        }
        // A queued command must not bypass a pending SDL submission
        // failure. Recover first, then process the requested command.
        (void)handlePcmSubmissionFailure();

        const bool commandSucceeded = processCommand(command);
        updateNoteState();
        updateSnapshot();

        // 只有在 Reset 已经处理并发布状态快照后，
        // 才通知等待中的 GUI 线程。
        if (command.completion)
        {
            command.completion->set_value(commandSucceeded);
        }
    }
}
void PlaybackWorker::settlePlaybackClock()
{
    const auto now = std::chrono::steady_clock::now();

    double elapsedSeconds =
        std::chrono::duration<double>(
            now - lastTickTime_
        ).count();

    lastTickTime_ = now;

    elapsedSeconds = (std::max)(
        0.0,
        elapsedSeconds
        );

    advancePlayback(elapsedSeconds);
}

bool PlaybackWorker::notifyAudioTimeline(
    AudioTransportEvent event,
    double position)
{
    if (!workerKeyboardAudio_)
        return true;

    using CommandType =
        KeyboardAudio::AudioTimelineCommandType;

    switch (event)
    {
    case AudioTransportEvent::Start:
        return workerKeyboardAudio_->flushPcmBufferAndEnqueueAudioTimelineCommand(
            CommandType::Start,
            position
        );

    case AudioTransportEvent::Pause:
        workerKeyboardAudio_->enqueueAudioTimelineCommand(
            CommandType::Pause
        );
        return true;

    case AudioTransportEvent::Resume:
        workerKeyboardAudio_->enqueueAudioTimelineCommand(
            CommandType::Resume
        );
        return true;

    case AudioTransportEvent::Stop:
        return workerKeyboardAudio_->flushPcmBufferAndEnqueueAudioTimelineCommand(
            CommandType::Stop
        );

    case AudioTransportEvent::Seek:
        return workerKeyboardAudio_->flushPcmBufferAndEnqueueAudioTimelineCommand(
            CommandType::Seek,
            position
        );
    }
    return false;
}

void PlaybackWorker::notifyAudioTimelineDocumentSnapshot(
    std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot>
        snapshot)
{
    if (!workerKeyboardAudio_)
        return;

    workerKeyboardAudio_->enqueueAudioTimelineDocumentSnapshot(
        std::move(snapshot)
    );
}
bool PlaybackWorker::processCommand(const Command& command)
{
    using PlaybackDetail::PlaybackCommandType;
    using PlaybackDetail::PlaybackWorkerState;

    switch (command.type)
    {
    case PlaybackCommandType::BindKeyboardAudio:
        if (workerKeyboardAudio_ &&
            workerKeyboardAudio_ != command.keyboardAudio)
        {
            notifyAudioTimeline(AudioTransportEvent::Stop);
            notifyAudioTimelineDocumentSnapshot(nullptr);
        }

        workerKeyboardAudio_ = command.keyboardAudio;
        notifyAudioTimelineDocumentSnapshot(workerDocumentSnapshot_);
        break;

    case PlaybackCommandType::UnbindKeyboardAudio:
    {
        const bool stopSucceeded =
            notifyAudioTimeline(AudioTransportEvent::Stop);
        notifyAudioTimelineDocumentSnapshot(nullptr);
        workerKeyboardAudio_ = nullptr;
        return stopSucceeded;
    }

    case PlaybackCommandType::Play:
        if (documentLoaded_ &&
            workerDocumentSnapshot_ &&
            workerDocumentSnapshot_->metadata &&
            state_ != PlaybackWorkerState::Playing &&
            state_ != PlaybackWorkerState::Draining)
        {
            const bool resume =
                state_ == PlaybackWorkerState::Paused;
            if (!notifyAudioTimeline(
                resume
                    ? AudioTransportEvent::Resume
                    : AudioTransportEvent::Start,
                position_
            ))
            {
                return false;
            }
            audioOutputRecoveryFailed_ = false;
            // 开始或恢复播放前，清除旧音符事件身份。
            clearNoteEventPointers();

            state_ = PlaybackWorkerState::Playing;
            playbackFinished_ = false;
            lastTickTime_ = std::chrono::steady_clock::now();
        }
        return true;

    case PlaybackCommandType::Pause:
        if (state_ == PlaybackWorkerState::Playing)
        {
            settlePlaybackClock();

            // 结算期间可能刚好到达播放终点。
            if (state_ == PlaybackWorkerState::Playing)
            {
                state_ = PlaybackWorkerState::Paused;
                lastTickTime_ = {};
                notifyAudioTimeline(AudioTransportEvent::Pause);
            }
        }
        return true;

    case PlaybackCommandType::Toggle:
        if (state_ == PlaybackWorkerState::Playing)
        {
            settlePlaybackClock();

            // 如果结算时已经自然结束，不再切换成 Paused。
            if (state_ == PlaybackWorkerState::Playing)
            {
                state_ = PlaybackWorkerState::Paused;
                lastTickTime_ = {};
                notifyAudioTimeline(AudioTransportEvent::Pause);
            }
        }
        else if (documentLoaded_ &&
            workerDocumentSnapshot_ &&
            workerDocumentSnapshot_->metadata &&
            state_ != PlaybackWorkerState::Draining)
        {
            const bool resume =
                state_ == PlaybackWorkerState::Paused;

            if (!notifyAudioTimeline(
                resume
                ? AudioTransportEvent::Resume
                : AudioTransportEvent::Start,
                position_
            ))
            {
                return false;
            }
            audioOutputRecoveryFailed_ = false;
            // 从暂停状态恢复时也需要重新建立音符事件身份。
            clearNoteEventPointers();

            state_ = PlaybackWorkerState::Playing;
            playbackFinished_ = false;
            lastTickTime_ = std::chrono::steady_clock::now();
        }
        return true;

    case PlaybackCommandType::Stop:
        clearNoteEventPointers();
        workerActiveNotes_.clear();

        state_ = PlaybackWorkerState::Stopped;
        position_ = 0.0;
        elapsedPlaybackSeconds_ = 0.0;
        virtualPreviewCompleted_ = false;
        lastTickTime_ = {};
        playbackFinished_ = false;
        return notifyAudioTimeline(AudioTransportEvent::Stop);

    case PlaybackCommandType::Seek:
        if (state_ != PlaybackWorkerState::Playing &&
            state_ != PlaybackWorkerState::Draining &&
            workerDocumentSnapshot_ &&
            workerDocumentSnapshot_->metadata)
        {
            const int playbackEnd =
                workerDocumentSnapshot_->metadata->playbackEnd;

            int clampedPosition = (std::max)(
                0,
                command.position
                );

            if (playbackEnd > 0)
            {
                clampedPosition = (std::min)(
                    clampedPosition,
                    playbackEnd
                    );
            }

            const double newPosition =
                static_cast<double>(clampedPosition);

            if (!notifyAudioTimeline(
                AudioTransportEvent::Seek,
                newPosition
            ))
            {
                return false;
            }

            position_ = newPosition;

            virtualPreviewCompleted_ = false;

            elapsedPlaybackSeconds_ =
                calculateElapsedTimeAtPosition(position_);

            lastTickTime_ = std::chrono::steady_clock::now();
            playbackFinished_ = false;
        }
        return true;

    case PlaybackCommandType::ResetDocument:
    {
        // 必须在释放旧文档快照之前清理裸指针。
        clearNoteEventPointers();
        workerActiveNotes_.clear();
        const bool stopSucceeded =
            notifyAudioTimeline(AudioTransportEvent::Stop);
        workerDocumentSnapshot_.reset();
        notifyAudioTimelineDocumentSnapshot(nullptr);
        state_ = PlaybackWorkerState::Stopped;
        position_ = 0.0;
        elapsedPlaybackSeconds_ = 0.0;
        virtualPreviewCompleted_ = false;
        lastTickTime_ = {};

        documentLoaded_ = false;
        playbackFinished_ = false;
        loopWrapCount_ = 0;
        ++generation_;
        return stopSucceeded;
    }

    case PlaybackCommandType::LoadDocument:
    {
        // 必须在替换旧文档快照之前清理裸指针。
        clearNoteEventPointers();
        workerActiveNotes_.clear();
        const bool stopSucceeded =
            notifyAudioTimeline(AudioTransportEvent::Stop);

        if (stopSucceeded)
        {
            workerDocumentSnapshot_ = command.document;
            notifyAudioTimelineDocumentSnapshot(workerDocumentSnapshot_);
        }
        else
        {
            // Stop/Flush 失败时，不允许继续使用旧文档进行播放计算，
            // 也不能将新文档发布为加载成功。
            workerDocumentSnapshot_.reset();
            notifyAudioTimelineDocumentSnapshot(nullptr);
        }

        state_ = PlaybackWorkerState::Stopped;
        position_ = 0.0;
        elapsedPlaybackSeconds_ = 0.0;
        virtualPreviewCompleted_ = false;
        lastTickTime_ = {};

        documentLoaded_ =
            stopSucceeded &&
            workerDocumentSnapshot_ &&
            workerDocumentSnapshot_->metadata;

        playbackFinished_ = false;
        loopWrapCount_ = 0;
        ++generation_;
        return stopSucceeded;
    }

    case PlaybackCommandType::Shutdown:
        clearNoteEventPointers();
        workerActiveNotes_.clear();
        notifyAudioTimeline(AudioTransportEvent::Stop);
        break;
    }
    return true;
}

int PlaybackWorker::findActiveTempo(double position) const
{
    if (!workerDocumentSnapshot_ ||
        !workerDocumentSnapshot_->metadata)
    {
        return 0;
    }

    const auto& tempos =
        workerDocumentSnapshot_->metadata->tempos;

    const auto tempoIt = std::upper_bound(
        tempos.begin(),
        tempos.end(),
        position,
        [](double value, const PlaybackDetail::TempoPoint& tempo)
        {
            return value < static_cast<double>(tempo.position);
        }
    );

    if (tempoIt == tempos.begin())
        return 0;

    return std::prev(tempoIt)->tempo;
}

double PlaybackWorker::calculateElapsedTimeAtPosition(
    double position) const
{
    if (!workerDocumentSnapshot_ ||
        !workerDocumentSnapshot_->metadata)
    {
        return 0.0;
    }

    const auto& tempos =
        workerDocumentSnapshot_->metadata->tempos;

    double elapsed = 0.0;
    double cursor = 0.0;
    int segmentTempo = 0;

    auto tempoIt = std::upper_bound(
        tempos.begin(),
        tempos.end(),
        cursor,
        [](double value, const PlaybackDetail::TempoPoint& tempo)
        {
            return value < static_cast<double>(tempo.position);
        }
    );

    if (tempoIt != tempos.begin())
        segmentTempo = std::prev(tempoIt)->tempo;

    for (; tempoIt != tempos.end() &&
        tempoIt->position < position;
        ++tempoIt)
    {
        const double tempoPosition =
            static_cast<double>(tempoIt->position);

        if (tempoPosition > cursor)
        {
            const double pixelsPerSecond =
                PlaybackInternal::pixelsPerSecondForTempo(
                    segmentTempo
                );

            if (pixelsPerSecond > 0.0)
            {
                elapsed +=
                    (tempoPosition - cursor) / pixelsPerSecond;
            }

            cursor = tempoPosition;
        }

        segmentTempo = tempoIt->tempo;
    }

    if (position > cursor)
    {
        const double pixelsPerSecond =
            PlaybackInternal::pixelsPerSecondForTempo(
                segmentTempo
            );

        if (pixelsPerSecond > 0.0)
        {
            elapsed +=
                (position - cursor) / pixelsPerSecond;
        }
    }

    return elapsed;
}

void PlaybackWorker::advancePlayback(double elapsedSeconds)
{
    using PlaybackDetail::PlaybackWorkerState;

    if (!workerDocumentSnapshot_ ||
        !workerDocumentSnapshot_->metadata ||
        state_ != PlaybackWorkerState::Playing)
    {
        return;
    }

    elapsedPlaybackSeconds_ += elapsedSeconds;

    const auto& metadata =
        *workerDocumentSnapshot_->metadata;

    const int playbackEnd = metadata.playbackEnd;

    const int loopStart = metadata.loopStart;

    const int loopEnd = metadata.loopEnd;

    const bool hasValidLoop =
        metadata.hasLoop &&
        metadata.loopChannel > 0 &&
        loopEnd > loopStart;

    double remainingSeconds = elapsedSeconds;

    while (remainingSeconds > 0.0)
    {
        const int activeTempo = findActiveTempo(position_);

        const double pixelsPerSecond =
            PlaybackInternal::pixelsPerSecondForTempo(
                activeTempo
            );

        if (pixelsPerSecond <= 0.0)
            break;

        double boundary =
            (std::numeric_limits<double>::max)();

        const auto& tempos = metadata.tempos;

        const auto tempoIt = std::upper_bound(
            tempos.begin(),
            tempos.end(),
            position_,
            [](double value, const PlaybackDetail::TempoPoint& tempo)
            {
                return value < static_cast<double>(tempo.position);
            }
        );

        if (tempoIt != tempos.end())
        {
            boundary = static_cast<double>(
                tempoIt->position
                );
        }

        // Extend the first pass only when virtual notes cross loopEnd.
        const bool previewingVirtualNotes =
            hasValidLoop &&
            metadata.hasVirtualNotesBeyondLoopEnd &&
            !virtualPreviewCompleted_ &&
            playbackEnd > loopEnd;

        if (hasValidLoop && !previewingVirtualNotes)
        {
            boundary = (std::min)(
                boundary,
                static_cast<double>(loopEnd)
                );
        }
        else if (playbackEnd > 0)
        {
            boundary = (std::min)(
                boundary,
                static_cast<double>(playbackEnd)
                );
        }

        if (boundary <= position_)
        {
            // Finish the required virtual-note preview at playbackEnd.
            if (previewingVirtualNotes &&
                position_ >= static_cast<double>(playbackEnd))
            {
                position_ = static_cast<double>(loopStart);
                virtualPreviewCompleted_ = true;
                ++loopWrapCount_;

                continue;
            }

            // After the preview pass, restore normal Loop behavior.
            if (hasValidLoop &&
                !previewingVirtualNotes &&
                position_ >= static_cast<double>(loopEnd))
            {
                position_ = static_cast<double>(loopStart);
                ++loopWrapCount_;

                continue;
            }

            if (!hasValidLoop &&
                playbackEnd > 0 &&
                position_ >= static_cast<double>(playbackEnd))
            {
                position_ = static_cast<double>(playbackEnd);
                state_ = PlaybackWorkerState::Draining;
                playbackFinished_ = false;
                lastTickTime_ = {};
            }

            break;
        }

        const double distanceToBoundary =
            boundary - position_;

        const double secondsToBoundary =
            distanceToBoundary / pixelsPerSecond;

        if (remainingSeconds < secondsToBoundary)
        {
            position_ += pixelsPerSecond * remainingSeconds;
            remainingSeconds = 0.0;
        }
        else
        {
            position_ = boundary;
            remainingSeconds -= secondsToBoundary;

            // Resolve a required virtual-note preview at playbackEnd.
            if (previewingVirtualNotes &&
                position_ >= static_cast<double>(playbackEnd))
            {
                position_ = static_cast<double>(loopStart);
                virtualPreviewCompleted_ = true;
                ++loopWrapCount_;

                clearNoteEventPointers();

                continue;
            }

            // Restore normal Loop behavior after the preview pass.
            if (hasValidLoop &&
                !previewingVirtualNotes &&
                position_ >= static_cast<double>(loopEnd))
            {
                position_ = static_cast<double>(loopStart);
                ++loopWrapCount_;

                clearNoteEventPointers();

                continue;
            }
            else if (!hasValidLoop &&
                playbackEnd > 0 &&
                position_ >= static_cast<double>(playbackEnd))
            {
                position_ = static_cast<double>(playbackEnd);
                state_ = PlaybackWorkerState::Draining;
                playbackFinished_ = false;
                lastTickTime_ = {};
                break;
            }
        }
    }
}

void PlaybackWorker::updateSnapshot()
{
    std::lock_guard<std::mutex> lock(mutex_);

    snapshot_.state = state_;
    snapshot_.position = position_;
    snapshot_.elapsedPlaybackSeconds =
        elapsedPlaybackSeconds_;

    snapshot_.activeTempo = findActiveTempo(position_);

    snapshot_.documentLoaded = documentLoaded_;
    snapshot_.playbackFinished = playbackFinished_;
    snapshot_.audioOutputRecoveryFailed =
        audioOutputRecoveryFailed_;

    snapshot_.loopWrapCount = loopWrapCount_;
    snapshot_.generation = generation_;
    snapshot_.activeNotes = workerActiveNotes_;
    snapshot_.virtualPreviewCompleted = virtualPreviewCompleted_;
}
bool PlaybackWorker::resetDocumentAndWait()
{
    return setDocumentSnapshotAndWait(nullptr);
}
bool PlaybackWorker::bindKeyboardAudioAndWait(
    KeyboardAudio* audio)
{
    if (!audio)
        return false;

    auto completion = std::make_shared<std::promise<bool>>();
    auto completed = completion->get_future();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!started_ || shuttingDown_)
            return false;

        commands_.push_back({
            PlaybackDetail::PlaybackCommandType::BindKeyboardAudio,
            0,
            nullptr,
            completion,
            audio
            });
    }

    condition_.notify_one();

    try
    {
        return completed.get();
    }
    catch (const std::future_error&)
    {
        return false;
    }
}
bool PlaybackWorker::unbindKeyboardAudioAndWait()
{
    auto completion = std::make_shared<std::promise<bool>>();
    auto completed = completion->get_future();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        // 尚未启动时，不可能已经通过 Worker 命令绑定。
        if (!started_)
            return true;

        if (shuttingDown_)
            return false;

        commands_.push_back({
            PlaybackDetail::PlaybackCommandType::UnbindKeyboardAudio,
            0,
            nullptr,
            completion,
            nullptr
            });
    }

    condition_.notify_one();

    try
    {
        return completed.get();
    }
    catch (const std::future_error&)
    {
        return false;
    }
}
void PlaybackWorker::clearNoteEventPointers()
{
    noteEventState_.lastPulse1TimelineNote_ = nullptr;
    noteEventState_.lastPulse2TimelineNote_ = nullptr;
    noteEventState_.lastTriangleTimelineNote_ = nullptr;
    noteEventState_.lastNoiseTimelineNote_ = nullptr;
}

void PlaybackWorker::updateNoteState()
{
    // 文档不存在：清理事件状态和 GUI 活动音符。
    // 音频静音由 KeyboardAudio Worker 负责。
    if (!workerDocumentSnapshot_ ||
        !workerDocumentSnapshot_->metadata ||
        !workerDocumentSnapshot_->notes)
    {
        clearNoteEventPointers();
        workerActiveNotes_.clear();
        return;
    }

    // 暂停时保留最后一次活动音符状态。
    if (state_ == PlaybackDetail::PlaybackWorkerState::Paused)
        return;

    // 停止或自然结束：清除 GUI 活动音符。
    if (state_ != PlaybackDetail::PlaybackWorkerState::Playing)
    {
        clearNoteEventPointers();
        workerActiveNotes_.clear();
        return;
    }

    const auto noteState =
        PlaybackDetail::calculateActiveNoteState(
            *workerDocumentSnapshot_->notes,
            position_,
            *workerDocumentSnapshot_->metadata,
            workerDocumentSnapshot_->audioEvents->tieGroupIds,
            workerDocumentSnapshot_->audioEvents->notecutPositions,
            true,
            noteEventState_,
            loopWrapCount_
        );

    // PlaybackWorker 只负责 GUI 活动音符状态，
    // 不再向 KeyboardAudio 发布时间轴音频状态。
    workerActiveNotes_ = noteState.activeNotes;
}
