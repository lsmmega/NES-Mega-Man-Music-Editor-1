#include "KeyboardAudio.h"
#include "PlaybackDocumentSnapshot.h"
#include <chrono>
#include <cstddef>
#include <mutex>
#include <thread>

void KeyboardAudio::requestAudioWorkerStop()
{
    {
        std::lock_guard<std::mutex> lock(
            pcmReadyMutex
        );

        workerStopRequested.store(
            true,
            std::memory_order_release
        );
    }

    pcmReadyCondition.notify_all();
}

void KeyboardAudio::audioWorkerLoop()
{
    constexpr std::size_t BATCH_SAMPLES = 256;
    constexpr std::size_t TARGET_BUFFERED_SAMPLES = 2048;

    while (!workerStopRequested.load(
        std::memory_order_acquire))
    {
        if (!audioOutput.isInitialized() ||
            !playbackCore.isInitialized())
        {
            requestAudioWorkerStop();
            break;
        }

        // Handle pause requests at a batch boundary.
        {
            std::unique_lock<std::mutex> lock(
                pcmReadyMutex
            );

            if (workerPauseRequested.load(
                std::memory_order_acquire))
            {
                workerPaused.store(
                    true,
                    std::memory_order_release
                );

                pcmReadyCondition.notify_all();

                pcmReadyCondition.wait(
                    lock,
                    [this]()
                    {
                        return workerStopRequested.load(
                            std::memory_order_acquire
                        ) ||
                            !workerPauseRequested.load(
                                std::memory_order_acquire
                            );
                    }
                );

                workerPaused.store(
                    false,
                    std::memory_order_release
                );

                pcmReadyCondition.notify_all();
            }
        }

        if (workerStopRequested.load(
            std::memory_order_acquire))
        {
            break;
        }

        // 每个 PCM 批次开始前处理时间轴命令。
        processAudioTimelineCommands();

        if (workerStopRequested.load(
            std::memory_order_acquire))
        {
            break;
        }

        // 根据当前音乐位置计算并发布四声道音频状态。
        updateAudioTimelineNoteState();

        // 检查是否已经到达自然播放终点。
        const auto& document =
            audioTimelineState_.documentSnapshot;

        if (audioTimelineState_.transportActive &&
            !audioTimelineState_.transportPaused &&
            document &&
            document->metadata)
        {
            const auto& metadata = *document->metadata;

            const bool hasValidLoop =
                metadata.hasLoop &&
                metadata.loopEnd > metadata.loopStart;

            if (!hasValidLoop &&
                metadata.playbackEnd > 0 &&
                audioTimelineState_.generatedPosition >=
                static_cast<double>(metadata.playbackEnd))
            {
                audioTimelineProducerFinished_.store(
                    true,
                    std::memory_order_release
                );
            }
        }

        // ----------------------------------------------------
        // 自然结束 Drain 等待阶段。
        //
        // 生产者必须停止生成所有 PCM。
        // 已经提交的 PCM 由 AudioOutput 正常排空。
        // 手动试听请求在此期间保留，不允许进入 PCM 队列。
        // ----------------------------------------------------
        if (audioTimelineState_.transportActive &&
            !audioTimelineState_.transportPaused &&
            audioTimelineProducerFinished_.load(
                std::memory_order_acquire
            ))
        {
            audioOutput.setDraining(true);

            std::unique_lock<std::mutex> lock(
                pcmReadyMutex
            );

            workerWaitingForTransportCommand_.store(
                true,
                std::memory_order_release
            );

            workerPaused.store(
                true,
                std::memory_order_release
            );

            pcmReadyCondition.notify_all();

            pcmReadyCondition.wait(
                lock,
                [this]()
                {
                    if (workerStopRequested.load(
                        std::memory_order_acquire))
                    {
                        return true;
                    }

                    // 外部暂停请求需要让 Worker 回到循环顶部，
                    // 由统一的暂停处理逻辑完成同步。
                    if (workerPauseRequested.load(
                        std::memory_order_acquire))
                    {
                        return true;
                    }

                    // 手动试听请求不能结束自然 Drain。
                    // 只有新的时间轴命令才能结束此等待。
                    std::lock_guard<std::mutex> commandLock(
                        audioTimelineCommandMutex_
                    );

                    return !audioTimelineCommands_.empty();
                }
            );

            workerWaitingForTransportCommand_.store(
                false,
                std::memory_order_release
            );

            workerPaused.store(
                false,
                std::memory_order_release
            );

            pcmReadyCondition.notify_all();

            if (workerStopRequested.load(
                std::memory_order_acquire))
            {
                break;
            }

            // 回到循环顶部处理 Stop 或其他时间轴命令。
            continue;
        }

        // 时间轴未激活或处于暂停状态时，允许手动试听。
        // 暂停期间不推进音乐时间轴。
        const bool manualPreviewEnabled =
            !audioTimelineState_.transportActive ||
            audioTimelineState_.transportPaused;

        if (manualPreviewEnabled)
        {
            audioOutput.setDraining(true);
        }

        // ----------------------------------------------------
        // 手动试听空闲等待阶段。
        //
        // 初始化预缓冲期间不能进入此等待。
        // 必须等到：
        // 1. 所有声道均已关闭；
        // 2. Envelope 已完全释放；
        // 3. 当前请求版本已经应用；
        // 4. 没有待处理的时间轴命令。
        //
        // 新的手动请求通过 pcmReadyCondition 唤醒 Worker。
        // ----------------------------------------------------
        if (manualPreviewEnabled &&
            initialized.load(std::memory_order_acquire) &&
            !playbackCore.pulse1Enabled &&
            !playbackCore.pulse2Enabled &&
            !playbackCore.triangleEnabled &&
            !playbackCore.noiseEnabled &&
            playbackCore.envelope <= 0.0f)
        {
            const std::uint64_t requestedVersion =
                timelineRequestState.version.load(
                    std::memory_order_seq_cst
                );

            const std::uint64_t appliedVersion =
                audioWorkerAppliedRequestVersion.load(
                    std::memory_order_acquire
                );

            const bool requestVersionStable =
                !(requestedVersion & 1);

            const bool requestAlreadyApplied =
                requestVersionStable &&
                requestedVersion == appliedVersion &&
                playbackCore.currentTimelineRequest.version ==
                requestedVersion;

            if (requestAlreadyApplied)
            {
                std::unique_lock<std::mutex> lock(
                    pcmReadyMutex
                );

                // 与 enqueueAudioTimelineCommand() 保持相同锁顺序：
                // pcmReadyMutex -> audioTimelineCommandMutex_。
                bool hasPendingTimelineCommand = false;

                {
                    std::lock_guard<std::mutex> commandLock(
                        audioTimelineCommandMutex_
                    );

                    hasPendingTimelineCommand =
                        !audioTimelineCommands_.empty();
                }

                if (!hasPendingTimelineCommand)
                {
                    pcmReadyCondition.wait(
                        lock,
                        [this, appliedVersion]()
                        {
                            if (workerStopRequested.load(
                                std::memory_order_acquire))
                            {
                                return true;
                            }

                            if (workerPauseRequested.load(
                                std::memory_order_acquire))
                            {
                                return true;
                            }

                            // 只有完整的偶数版本才表示一次请求写入完成。
                            const std::uint64_t currentVersion =
                                timelineRequestState.version.load(
                                    std::memory_order_seq_cst
                                );

                            if (!(currentVersion & 1) &&
                                currentVersion != appliedVersion)
                            {
                                return true;
                            }

                            std::lock_guard<std::mutex> commandLock(
                                audioTimelineCommandMutex_
                            );

                            return !audioTimelineCommands_.empty();
                        }
                    );
                }

                if (workerStopRequested.load(
                    std::memory_order_acquire))
                {
                    break;
                }

                // 请求变化或收到时间轴命令后，
                // 回到循环顶部重新处理。
                continue;
            }
        }

        // 达到目标填充量后，暂时让出 CPU。
        if (audioOutput.available() >=
            TARGET_BUFFERED_SAMPLES)
        {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(1)
            );

            continue;
        }

        // 根据最近的时间轴事件动态决定本次 PCM 批次长度。
        const std::size_t batchSamples =
            manualPreviewEnabled
            ? BATCH_SAMPLES
            : getNextAudioTimelineBatchSize(BATCH_SAMPLES);

        if (audioOutput.freeSpace() < batchSamples)
        {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(1)
            );

            continue;
        }

        bool batchGenerated = false;

        {
            std::lock_guard<std::mutex> apuLock(
                apuAccessMutex
            );

            if (workerStopRequested.load(
                std::memory_order_acquire))
            {
                break;
            }

            const bool isMusicPcm =
                audioTimelineState_.transportActive &&
                !audioTimelineState_.transportPaused &&
                !manualPreviewEnabled;

            const bool generated =
                playbackEngine.generateAudio(
                    static_cast<int>(batchSamples),
                    audioTimelineState_.epoch,
                    audioTimelineState_.generatedSamplePosition,
                    isMusicPcm,
                    manualPreviewEnabled,
                    playbackCore,
                    timelineRequestState,
                    audioOutput,
                    registerMonitor
                );

            if (!generated)
            {
                requestAudioWorkerStop();
            }
            else
            {
                if (!manualPreviewEnabled)
                {
                    audioTimelineState_.apuGeneratedSamples +=
                        static_cast<std::uint64_t>(batchSamples);

                    advanceAudioTimeline(batchSamples);
                }

                // 只有整批 PCM 成功生成后，
                // 才确认本批实际使用的请求版本。
                audioWorkerAppliedRequestVersion.store(
                    playbackCore.currentTimelineRequest.version,
                    std::memory_order_release
                );

                batchGenerated = true;
            }
        }

        // APU 锁释放后，计算下一个 PCM 批次所需的音符状态。
        // 暂停期间只处理手动试听，不重新发布时间轴音符状态。
        if (batchGenerated &&
            !audioTimelineState_.transportPaused)
        {
            updateAudioTimelineNoteState();
        }

        // 与等待线程使用同一把 mutex 协调条件变量通知，
        // 避免丢失唤醒。
        {
            std::lock_guard<std::mutex> lock(
                pcmReadyMutex
            );
        }

        pcmReadyCondition.notify_all();
    }

    {
        std::lock_guard<std::mutex> lock(
            pcmReadyMutex
        );

        workerPaused.store(
            false,
            std::memory_order_release
        );
    }

    workerWaitingForTransportCommand_.store(
        false,
        std::memory_order_release
    );

    pcmReadyCondition.notify_all();
}

void KeyboardAudio::stopAudioWorker()
{
    {
        std::lock_guard<std::mutex> lock(
            pcmReadyMutex
        );

        workerStopRequested.store(
            true,
            std::memory_order_release
        );

        // Ensure a paused Worker can leave its wait.
        workerPauseRequested.store(
            false,
            std::memory_order_release
        );
    }

    pcmReadyCondition.notify_all();

    if (audioWorkerThread.joinable())
        audioWorkerThread.join();

    workerPaused.store(
        false,
        std::memory_order_release
    );
}

bool KeyboardAudio::pauseAudioWorker()
{
    if (!audioWorkerThread.joinable())
        return false;

    std::unique_lock<std::mutex> lock(
        pcmReadyMutex
    );

    if (workerStopRequested.load(
        std::memory_order_acquire))
    {
        return false;
    }

    workerPauseRequested.store(
        true,
        std::memory_order_release
    );

    pcmReadyCondition.notify_all();

    pcmReadyCondition.wait(
        lock,
        [this]()
        {
            return workerPaused.load(
                std::memory_order_acquire
            ) ||
                workerStopRequested.load(
                    std::memory_order_acquire
                );
        }
    );

    return workerPaused.load(
        std::memory_order_acquire
    ) &&
        !workerStopRequested.load(
            std::memory_order_acquire
        );
}

void KeyboardAudio::resumeAudioWorker()
{
    std::unique_lock<std::mutex> lock(
        pcmReadyMutex
    );

    if (workerStopRequested.load(
        std::memory_order_acquire))
    {
        return;
    }

    workerPauseRequested.store(
        false,
        std::memory_order_release
    );

    pcmReadyCondition.notify_all();

    // Wait until the Worker has actually left its paused state.
    pcmReadyCondition.wait(
        lock,
        [this]()
        {
            return !workerPaused.load(
                std::memory_order_acquire
            ) ||
                workerWaitingForTransportCommand_.load(
                    std::memory_order_acquire
                ) ||
                workerStopRequested.load(
                    std::memory_order_acquire
                );
        }
    );
}