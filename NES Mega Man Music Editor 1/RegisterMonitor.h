#pragma once
#ifndef REGISTER_MONITOR_H
#define REGISTER_MONITOR_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class RegisterMonitor
{
public:
    static constexpr std::size_t REGISTER_LOG_CAPACITY = 262144;

    struct RegisterWriteEvent
    {
        std::uint64_t cycle = 0;
        std::uint16_t address = 0;
        std::uint8_t value = 0;
    };

    struct LogSnapshot
    {
        std::vector<RegisterWriteEvent> events;

        std::uint64_t droppedCount = 0;
        std::uint64_t startCycle = 0;
        std::uint64_t endCycle = 0;

        bool recording = false;
    };

    RegisterMonitor() = default;

    RegisterMonitor(const RegisterMonitor&) = delete;
    RegisterMonitor& operator=(const RegisterMonitor&) = delete;

    bool initialize();
    void shutdown();

    bool hasStorage() const;

    // 以下日志状态操作由 KeyboardAudio 在 apuAccessMutex
    // 保护范围内调用。
    void clearSession();
    bool beginSession(std::uint64_t startCycle);
    void setRecording(bool enabled, std::uint64_t currentCycle);
    void disableRecording();

    bool isRecording() const;

    // 必须在 APU write_register() 返回 Cycle 后调用。
    void recordWrite(
        std::uint64_t cycle,
        std::uint16_t address,
        std::uint8_t value
    );

    // Snapshot 由独立音频生产线程发布。
    void publishSnapshot(
        const std::uint8_t* registers,
        std::uint8_t status,
        std::uint8_t frameCounter
    );

    void clearSnapshot();

    bool getSnapshot(std::uint8_t(&out)[22]) const;

    // 调用者应在 apuAccessMutex 保护范围内调用。
    // 调用前应在锁外 reserve 足够的 events 容量。
    bool copyLogSnapshot(
        std::uint64_t currentCycle,
        LogSnapshot& out,
        std::string& error
    ) const;

    // 文件格式化和磁盘 I/O 不需要持有 apuAccessMutex。
    static bool saveRegisterLog(
        const char* path,
        const LogSnapshot& snapshot,
        std::string& error
    );

    static bool saveRawRegisterSequence(
        const char* path,
        const LogSnapshot& snapshot,
        std::string& error
    );

private:
    std::unique_ptr<RegisterWriteEvent[]> registerLogEvents;

    // 以下字段由 KeyboardAudio::apuAccessMutex 保护。
    std::size_t registerLogEventCount = 0;
    std::uint64_t registerLogDroppedCount = 0;

    std::uint64_t registerLogStartCycle = 0;
    std::uint64_t registerLogEndCycle = 0;

    bool registerLogSessionValid = false;

    std::atomic<bool> registerLogRecording{ false };

    // Snapshot 使用原有原子字节和版本号协议。
    std::atomic<std::uint64_t> registerSnapshotVersion{ 0 };
    std::atomic<std::uint8_t> registerSnapshot[22]{};
    std::atomic<bool> hasRegisterSnapshot{ false };
};

#endif