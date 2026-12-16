#include "ApuPlaybackCore.h"
#include <new>
namespace
{
constexpr long APU_SAMPLE_RATE = 44100;
}

ApuPlaybackCore::~ApuPlaybackCore()
{
    shutdown();
}

bool ApuPlaybackCore::initialize()
{
    if (apu)
        return true;

    std::string error;
    return reset(error);
}

bool ApuPlaybackCore::reset(std::string& error)
{
    error.clear();

    // 先创建并验证新 APU，避免失败时破坏现有实例。
    std::unique_ptr<Simple_Apu> newApu(
        new (std::nothrow) Simple_Apu()
    );
    if (!newApu)
    {
        error = "Failed to allocate a new APU instance.";
        return false;
    }

    const blargg_err_t sampleRateError =
        newApu->sample_rate(APU_SAMPLE_RATE);

    if (sampleRateError)
    {
        error = sampleRateError;
        return false;
    }

    // APU 的三个音量控制寄存器从静音、非 Constant Volume 状态开始。
    // 初始化写入必须发生在 Cycle 0，不能通过 write_register()
    // 消耗每次写入的 4 个 CPU Cycle。
    newApu->write_register_at(0, 0x4000, 0);
    newApu->write_register_at(0, 0x4004, 0);
    newApu->write_register_at(0, 0x400C, 0);

    if (newApu->current_cycle() != 0 ||
        newApu->frame_index() != 0)
    {
        error = "New APU did not start at Cycle 0.";
        return false;
    }

    // 新 APU 验证成功后才替换旧实例。
    apu.swap(newApu);
    resetPlaybackState();

    return true;
}

void ApuPlaybackCore::shutdown()
{
    apu.reset();
    resetPlaybackState();
}
bool ApuPlaybackCore::saveSnapshot(apu_snapshot_t& snapshot) const
{
    if (!apu)
        return false;

    apu->save_snapshot(&snapshot);
    return true;
}
bool ApuPlaybackCore::writeRegister(
    cpu_addr_t address,
    int data,
    std::uint64_t& writeCycle
)
{
    if (!apu)
        return false;

    writeCycle = apu->write_register(address, data);
    return true;
}
bool ApuPlaybackCore::currentCycle(std::uint64_t& cycle) const
{
    if (!apu)
        return false;

    cycle = apu->current_cycle();
    return true;
}
void ApuPlaybackCore::resetPlaybackState()
{
    currentTimelineRequest = {};

    currentPulse1Note = -1;
    currentPulse2Note = -1;
    currentNoiseNote = -1;
    currentTriangleNote = -1;
    currentTriangleNoteLength = 0xFF;

    currentPulse1TriggerId = 0;
    currentPulse2TriggerId = 0;
    currentNoiseTriggerId = 0;
    currentTriangleTriggerId = 0;

    currentNoiseDutyCycle = 0;
    currentNoiseVolume = 0;
    currentNoiseVolumeEnabled = false;
    currentNoisePitchEnvelopeOffset = 0;

    currentPulse1Duty = 0;
    currentPulse2Duty = 0;
    currentPulse1Volume = 0;
    currentPulse2Volume = 0;
    currentPulse1VolumeEnabled = false;
    currentPulse2VolumeEnabled = false;

    currentPulse1TimerOffset = 0;
    currentPulse2TimerOffset = 0;
    currentTriangleTimerOffset = 0;

    envelope = 0.0f;

    pulse1Enabled = false;
    pulse2Enabled = false;
    noiseEnabled = false;
    triangleEnabled = false;
}
bool ApuPlaybackCore::isInitialized() const
{
    return apu != nullptr;
}
bool ApuPlaybackCore::readSamples(
    Simple_Apu::sample_t* buffer,
    long maxSamples,
    long& samplesRead
)
{
    samplesRead = 0;

    if (!apu || !buffer || maxSamples <= 0)
        return false;

    // 保持原有行为：没有可读样本时推进一个 APU Frame。
    if (apu->samples_avail() <= 0)
        apu->end_frame();

    const long available = apu->samples_avail();

    const long count =
        available < maxSamples
        ? available
        : maxSamples;

    if (count <= 0)
        return false;

    samplesRead = apu->read_samples(buffer, count);

    return samplesRead > 0;
}
bool ApuPlaybackCore::updateTimerHigh(
    cpu_addr_t address,
    int data,
    std::uint64_t& writeCycle
)
{
    if (!apu)
        return false;

    writeCycle = apu->update_timer_high(
        address,
        data
    );

    return true;
}