#include "RegisterMonitor.h"
#include <array>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <map>
#include <new>

namespace
{
    // 将绝对 APU CPU Cycle 转换为外层硬件 Frame。
    // 外层 Frame 长度从 29781 开始，
    // 之后 29780、29781 交替。
    std::uint64_t cycleToFrame(std::uint64_t cycle)
    {
        constexpr std::uint64_t framePairLength = 59561;
        constexpr std::uint64_t firstFrameLength = 29781;

        const std::uint64_t pair = cycle / framePairLength;
        const std::uint64_t remainder = cycle % framePairLength;

        return pair * 2 +
            (remainder >= firstFrameLength ? 1 : 0);
    }
}

bool RegisterMonitor::initialize()
{
    if (registerLogEvents)
        return true;

    registerLogEvents.reset(
        new (std::nothrow) RegisterWriteEvent[REGISTER_LOG_CAPACITY]
    );

    if (!registerLogEvents)
        return false;

    clearSession();
    clearSnapshot();

    return true;
}

void RegisterMonitor::shutdown()
{
    clearSession();
    registerLogEvents.reset();
    clearSnapshot();
}

bool RegisterMonitor::hasStorage() const
{
    return registerLogEvents != nullptr;
}

void RegisterMonitor::clearSession()
{
    registerLogRecording.store(
        false,
        std::memory_order_release
    );

    registerLogSessionValid = false;

    registerLogEventCount = 0;
    registerLogDroppedCount = 0;

    registerLogStartCycle = 0;
    registerLogEndCycle = 0;
}

bool RegisterMonitor::beginSession(std::uint64_t startCycle)
{
    if (!registerLogEvents)
    {
        clearSession();
        return false;
    }

    registerLogRecording.store(
        false,
        std::memory_order_release
    );

    registerLogEventCount = 0;
    registerLogDroppedCount = 0;

    registerLogStartCycle = startCycle;
    registerLogEndCycle = startCycle;

    registerLogSessionValid = true;

    registerLogRecording.store(
        true,
        std::memory_order_release
    );

    return true;
}

void RegisterMonitor::setRecording(
    bool enabled,
    std::uint64_t currentCycle)
{
    if (!registerLogEvents)
    {
        disableRecording();
        return;
    }

    if (enabled && !registerLogSessionValid)
    {
        disableRecording();
        return;
    }

    if (!enabled)
        registerLogEndCycle = currentCycle;

    registerLogRecording.store(
        enabled,
        std::memory_order_release
    );
}

void RegisterMonitor::disableRecording()
{
    registerLogRecording.store(
        false,
        std::memory_order_release
    );
}

bool RegisterMonitor::isRecording() const
{
    return registerLogRecording.load(
        std::memory_order_acquire
    );
}

void RegisterMonitor::recordWrite(
    std::uint64_t cycle,
    std::uint16_t address,
    std::uint8_t value)
{
    if (!registerLogEvents)
        return;

    if (!registerLogRecording.load(
        std::memory_order_acquire))
    {
        return;
    }

    if (registerLogEventCount < REGISTER_LOG_CAPACITY)
    {
        RegisterWriteEvent& event =
            registerLogEvents[registerLogEventCount++];

        event.cycle = cycle;
        event.address = address;
        event.value = value;
    }
    else
    {
        ++registerLogDroppedCount;
    }
}

void RegisterMonitor::publishSnapshot(
    const std::uint8_t* registers,
    std::uint8_t status,
    std::uint8_t frameCounter)
{
    if (!registers)
        return;

    // 单写入者：独立音频生产线程。
    // 奇数版本表示正在写入，偶数版本表示快照完整。
    registerSnapshotVersion.fetch_add(
        1,
        std::memory_order_acq_rel
    );

    for (int i = 0; i < 20; ++i)
    {
        registerSnapshot[i].store(
            registers[i],
            std::memory_order_relaxed
        );
    }

    registerSnapshot[20].store(
        status,
        std::memory_order_relaxed
    );

    registerSnapshot[21].store(
        frameCounter,
        std::memory_order_relaxed
    );

    hasRegisterSnapshot.store(
        true,
        std::memory_order_relaxed
    );

    registerSnapshotVersion.fetch_add(
        1,
        std::memory_order_release
    );
}

void RegisterMonitor::clearSnapshot()
{
    registerSnapshotVersion.fetch_add(
        1,
        std::memory_order_acq_rel
    );

    for (auto& value : registerSnapshot)
    {
        value.store(
            0,
            std::memory_order_relaxed
        );
    }

    hasRegisterSnapshot.store(
        false,
        std::memory_order_relaxed
    );

    registerSnapshotVersion.fetch_add(
        1,
        std::memory_order_release
    );
}

bool RegisterMonitor::getSnapshot(
    std::uint8_t(&out)[22]) const
{
    constexpr int MAX_ATTEMPTS = 3;

    for (int attempt = 0; attempt < MAX_ATTEMPTS; ++attempt)
    {
        if (!hasRegisterSnapshot.load(
            std::memory_order_acquire))
        {
            return false;
        }

        const std::uint64_t before =
            registerSnapshotVersion.load(
                std::memory_order_acquire
            );

        if (before & 1)
            continue;
        // 先读取到局部缓冲区，验证快照一致后再更新调用者的数据。
        std::uint8_t snapshot[22];

        for (int i = 0; i < 22; ++i)
        {
            snapshot[i] =
                registerSnapshot[i].load(std::memory_order_relaxed);
        }

        const bool hasSnapshot =
            hasRegisterSnapshot.load(
                std::memory_order_acquire
            );

        const std::uint64_t after =
            registerSnapshotVersion.load(
                std::memory_order_acquire
            );

        if (before == after &&
            !(after & 1) &&
            hasSnapshot)
        {
            for (int i = 0; i < 22; ++i)
                out[i] = snapshot[i];

            return true;
        }
    }
    return false;
}

bool RegisterMonitor::copyLogSnapshot(
    std::uint64_t currentCycle,
    LogSnapshot& out,
    std::string& error) const
{
    if (!registerLogEvents)
    {
        error = "Audio system is not initialized.";
        return false;
    }

    if (!registerLogSessionValid)
    {
        error = "No valid register log session.";
        return false;
    }

    if (registerLogEventCount > REGISTER_LOG_CAPACITY)
    {
        error = "Register log event count exceeds buffer capacity.";
        return false;
    }

    // out.events 应已在锁外 reserve。
    out.events.insert(
        out.events.end(),
        registerLogEvents.get(),
        registerLogEvents.get() + registerLogEventCount
    );

    out.droppedCount = registerLogDroppedCount;
    out.startCycle = registerLogStartCycle;

    out.recording = registerLogRecording.load(
        std::memory_order_acquire
    );

    out.endCycle = out.recording
        ? currentCycle
        : registerLogEndCycle;

    return true;
}

bool RegisterMonitor::saveRegisterLog(
    const char* path,
    const LogSnapshot& snapshot,
    std::string& error)
{
    error.clear();

    if (!path || !path[0])
    {
        error = "Invalid log file path.";
        return false;
    }

    const std::vector<RegisterWriteEvent>& events =
        snapshot.events;

    const std::uint64_t droppedCount =
        snapshot.droppedCount;

    const std::uint64_t startCycle =
        snapshot.startCycle;

    const std::uint64_t endCycle =
        snapshot.endCycle;

    const std::uint64_t startFrame =
        cycleToFrame(startCycle);

    const std::uint64_t endFrame =
        cycleToFrame(endCycle);

    // 磁盘 I/O 不持有 apuAccessMutex。
    std::ofstream file(path, std::ios::out | std::ios::trunc);

    if (!file)
    {
        error = "Failed to open the log file.";
        return false;
    }

    constexpr int REGISTER_COUNT = 17;

    static constexpr std::uint16_t REGISTER_ADDRESSES[REGISTER_COUNT] =
    {
        0x4000, 0x4001, 0x4002, 0x4003,
        0x4004, 0x4005, 0x4006, 0x4007,
        0x4008, 0x4009, 0x400A, 0x400B,
        0x400C, 0x400D, 0x400E, 0x400F,
        0x4015
    };

    using RegisterValues = std::array<int, REGISTER_COUNT>;

    std::map<std::uint64_t, RegisterValues> frameRegisters;

    for (const RegisterWriteEvent& event : events)
    {
        if (event.cycle < startCycle ||
            event.cycle > endCycle)
        {
            continue;
        }

        int registerIndex = -1;

        for (int i = 0; i < REGISTER_COUNT; ++i)
        {
            if (REGISTER_ADDRESSES[i] == event.address)
            {
                registerIndex = i;
                break;
            }
        }

        if (registerIndex < 0)
            continue;

        const std::uint64_t frame =
            cycleToFrame(event.cycle);

        auto result = frameRegisters.emplace(
            frame,
            RegisterValues{}
        );

        if (result.second)
            result.first->second.fill(-1);

        result.first->second[registerIndex] =
            static_cast<int>(event.value);
    }

    file << "# NES APU Register Log\n";
    file << "# Frame numbering starts at 0.\n";
    file << "# One row represents one frame.\n";
    file << "# Repeated writes to the same register keep the last value.\n";

    file << "Frame";

    for (int i = 0; i < REGISTER_COUNT; ++i)
    {
        char addressText[8];

        std::snprintf(
            addressText,
            sizeof(addressText),
            "$%04X",
            static_cast<unsigned int>(REGISTER_ADDRESSES[i])
        );

        file << '\t' << addressText;
    }

    file << '\n';

    if (endFrame >= startFrame)
    {
        for (std::uint64_t frame = startFrame; ; ++frame)
        {
            file << frame;

            const auto found = frameRegisters.find(frame);

            for (int i = 0; i < REGISTER_COUNT; ++i)
            {
                int value = -1;

                if (found != frameRegisters.end())
                {
                    value = found->second[i];
                }

                file << '\t';

                if (value < 0)
                {
                    file << "--";
                }
                else
                {
                    char valueText[4];

                    std::snprintf(
                        valueText,
                        sizeof(valueText),
                        "$%02X",
                        static_cast<unsigned int>(value)
                    );

                    file << valueText;
                }
            }

            file << '\n';

            if (frame == endFrame)
                break;
        }
    }

    file << "# Recorded events: " << events.size() << '\n';
    file << "# Dropped events: " << droppedCount << '\n';

    file.flush();

    if (!file)
    {
        error = "Failed while writing the log file.";
        return false;
    }

    return true;
}

bool RegisterMonitor::saveRawRegisterSequence(
    const char* path,
    const LogSnapshot& snapshot,
    std::string& error)
{
    error.clear();

    if (!path || !path[0])
    {
        error = "Invalid raw register sequence file path.";
        return false;
    }

    const std::vector<RegisterWriteEvent>& events =
        snapshot.events;

    const std::uint64_t droppedCount =
        snapshot.droppedCount;

    const std::uint64_t startCycle =
        snapshot.startCycle;

    const std::uint64_t endCycle =
        snapshot.endCycle;

    const bool recording =
        snapshot.recording;

    // 文件 I/O 不持有 apuAccessMutex。
    std::ofstream file(
        path,
        std::ios::out | std::ios::trunc
    );

    if (!file)
    {
        error = "Failed to open the raw register sequence file.";
        return false;
    }

    file << "# NES APU Raw Register Write Sequence\n";
    file << "# Sequence numbering starts at 0.\n";
    file << "# Original write order is preserved.\n";
    file << "# Cycle values are absolute APU CPU Cycles.\n";
    file << "# Start Cycle: " << startCycle << '\n';
    file << "# End Cycle: " << endCycle << '\n';
    file << "# Recording: " << (recording ? "Yes" : "No") << '\n';
    file << "# Recorded events: " << events.size() << '\n';
    file << "# Dropped events: " << droppedCount << '\n';

    if (droppedCount > 0)
    {
        file << "# WARNING: The original event sequence is incomplete "
            "because the fixed-capacity buffer overflowed.\n";
    }

    file << "Sequence\tCycle\tAddress\tValue\n";

    for (std::size_t i = 0; i < events.size(); ++i)
    {
        const RegisterWriteEvent& event = events[i];

        file
            << i
            << '\t'
            << event.cycle
            << "\t$"
            << std::uppercase
            << std::hex
            << std::setw(4)
            << std::setfill('0')
            << static_cast<unsigned int>(event.address)
            << "\t$"
            << std::setw(2)
            << static_cast<unsigned int>(event.value)
            << std::dec
            << '\n';
    }

    file.flush();

    if (!file)
    {
        error = "Failed while writing the raw register sequence file.";
        return false;
    }

    return true;
}