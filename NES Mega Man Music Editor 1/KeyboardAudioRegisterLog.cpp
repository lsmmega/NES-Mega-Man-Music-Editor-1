#include "KeyboardAudio.h"

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

bool KeyboardAudio::beginRegisterLogSession()
{
    if (!audioOutput.isInitialized())
        return false;

    std::lock_guard<std::mutex> apuLock(
        apuAccessMutex
    );

    std::uint64_t currentCycle = 0;

    if (!playbackCore.currentCycle(currentCycle))
    {
        registerMonitor.clearSession();
        return false;
    }

    return registerMonitor.beginSession(currentCycle);
}

void KeyboardAudio::setRegisterLogRecording(bool enabled)
{
    if (!audioOutput.isInitialized())
    {
        registerMonitor.disableRecording();
        return;
    }

    std::lock_guard<std::mutex> apuLock(
        apuAccessMutex
    );

    std::uint64_t currentCycle = 0;

    if (!playbackCore.currentCycle(currentCycle))
    {
        registerMonitor.disableRecording();
        return;
    }

    registerMonitor.setRecording(
        enabled,
        currentCycle
    );
}

bool KeyboardAudio::saveRegisterLog(
    const char* path,
    std::string& error) const
{
    error.clear();

    if (!path || !path[0])
    {
        error = "Invalid log file path.";
        return false;
    }

    if (!audioOutput.isInitialized())
    {
        error = "Audio stream is not initialized.";
        return false;
    }

    // 在锁外预留内存，避免持有音频锁时进行内存分配。
    RegisterMonitor::LogSnapshot snapshot;
    snapshot.events.reserve(
        RegisterMonitor::REGISTER_LOG_CAPACITY
    );

    {
        std::lock_guard<std::mutex> apuLock(
            apuAccessMutex
        );

        std::uint64_t currentCycle = 0;

        if (!playbackCore.currentCycle(currentCycle))
        {
            error = "Audio system is not initialized.";
            return false;
        }

        if (!registerMonitor.copyLogSnapshot(
            currentCycle,
            snapshot,
            error))
        {
            return false;
        }
    }

    // 文件格式化和磁盘 I/O 在释放音频锁后执行。
    return RegisterMonitor::saveRegisterLog(
        path,
        snapshot,
        error
    );
}

bool KeyboardAudio::saveRawRegisterSequence(
    const char* path,
    std::string& error) const
{
    error.clear();

    if (!path || !path[0])
    {
        error = "Invalid raw register sequence file path.";
        return false;
    }

    if (!audioOutput.isInitialized())
    {
        error = "Audio stream is not initialized.";
        return false;
    }

    // 在锁外预留内存。
    RegisterMonitor::LogSnapshot snapshot;
    snapshot.events.reserve(
        RegisterMonitor::REGISTER_LOG_CAPACITY
    );

    {
        std::lock_guard<std::mutex> apuLock(
            apuAccessMutex
        );

        std::uint64_t currentCycle = 0;

        if (!playbackCore.currentCycle(currentCycle))
        {
            error = "Audio system is not initialized.";
            return false;
        }

        if (!registerMonitor.copyLogSnapshot(
            currentCycle,
            snapshot,
            error))
        {
            return false;
        }
    }

    // 保持原始事件顺序，不进行 Frame 汇总。
    return RegisterMonitor::saveRawRegisterSequence(
        path,
        snapshot,
        error
    );
}

bool KeyboardAudio::getRegisterSnapshot(
    std::uint8_t(&out)[22]) const
{
    return registerMonitor.getSnapshot(out);
}