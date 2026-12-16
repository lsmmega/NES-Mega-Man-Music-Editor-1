
// Nes_Snd_Emu 0.1.7. http://www.slack.net/~ant/libs/

#include "Simple_Apu.h"
#include <algorithm>
#include <limits>
#include <cstdio>
/* Copyright (C) 2003-2005 Shay Green. This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for
more details. You should have received a copy of the GNU Lesser General
Public License along with this module; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA */

static int null_dmc_reader( void*, cpu_addr_t )
{
	return 0x55; // causes dmc sample to be flat
}

Simple_Apu::Simple_Apu()
{
	time = 0;
	frame_length = 29781;
	apu.dmc_reader( null_dmc_reader, NULL );
}

Simple_Apu::~Simple_Apu()
{
}

void Simple_Apu::dmc_reader( int (*f)( void* user_data, cpu_addr_t ), void* p )
{
	assert( f );
	apu.dmc_reader( f, p );
}

blargg_err_t Simple_Apu::sample_rate( long rate )
{
	apu.output( &buf );
	buf.clock_rate( 1789773 );
	return buf.sample_rate( rate );
}

std::uint64_t Simple_Apu::write_register(cpu_addr_t addr, int data)
{
	const blip_time_t writeTime = clock();
	apu.write_register( writeTime, addr, data );
	return elapsedCycles + static_cast<std::uint64_t>( writeTime );
}

std::uint64_t Simple_Apu::current_cycle() const
{
    return elapsedCycles + static_cast<std::uint64_t>(time);
}

bool Simple_Apu::advance_to(std::uint64_t targetCycle)
{
    if (time < 0 || frame_length <= 0)
        return false;

    std::uint64_t currentCycle = current_cycle();

    if (targetCycle < currentCycle)
        return false;

    const std::uint64_t maxTime =
        static_cast<std::uint64_t>(
            std::numeric_limits<cpu_time_t>::max()
        );

    while (currentCycle < targetCycle)
    {
        if (frameProgress >=
            static_cast<std::uint64_t>(frame_length))
        {
            return false;
        }

        const std::uint64_t remainingFrame =
            static_cast<std::uint64_t>(frame_length) -
            frameProgress;

        const std::uint64_t currentFrameTime =
            static_cast<std::uint64_t>(time);

        if (currentFrameTime > remainingFrame)
        {
            const std::uint64_t previousElapsed = elapsedCycles;
            const std::uint64_t previousFrameIndex = frameIndex;

            end_frame(time);

            if (elapsedCycles == previousElapsed &&
                frameIndex == previousFrameIndex)
            {
                return false;
            }

            currentCycle = current_cycle();
            continue;
        }

        const std::uint64_t availableInFrame =
            remainingFrame - currentFrameTime;

        const std::uint64_t delta =
            targetCycle - currentCycle;

        if (delta <= availableInFrame)
        {
            const std::uint64_t targetFrameTime =
                currentFrameTime + delta;

            if (targetFrameTime > maxTime)
                return false;

            end_frame(
                static_cast<cpu_time_t>(targetFrameTime)
            );

            return current_cycle() == targetCycle;
        }

        const std::uint64_t previousElapsed = elapsedCycles;
        const std::uint64_t previousFrameIndex = frameIndex;

        end_frame(
            static_cast<cpu_time_t>(remainingFrame)
        );

        if (elapsedCycles == previousElapsed &&
            frameIndex == previousFrameIndex)
        {
            return false;
        }

        currentCycle = current_cycle();
    }

    return currentCycle == targetCycle;
}

bool Simple_Apu::write_register_at_cycle(
    std::uint64_t targetCycle,
    cpu_addr_t addr,
    int data)
{
    if (time < 0)
        return false;

    const std::uint64_t currentCycle = current_cycle();

    if (targetCycle < currentCycle)
        return false;

    const std::uint64_t relativeTime =
        targetCycle - elapsedCycles;

    if (frame_length <= 0 ||
        frameProgress >=
            static_cast<std::uint64_t>(frame_length))
    {
        return false;
    }

    if (relativeTime >
        static_cast<std::uint64_t>(frame_length) -
        frameProgress)
    {
        return false;
    }

    if (relativeTime >
        static_cast<std::uint64_t>(
            std::numeric_limits<cpu_time_t>::max()
        ))
    {
        return false;
    }

    write_register_at(
        static_cast<cpu_time_t>(relativeTime),
        addr,
        data
    );

    return current_cycle() == targetCycle;
}
std::uint64_t Simple_Apu::write_register_at(
	cpu_time_t cpuTime,
	cpu_addr_t addr,
	int data
)
{

	if (cpuTime < 0 || cpuTime < time)
		return elapsedCycles + static_cast<std::uint64_t>(time);

	time = cpuTime;
	apu.write_register( time, addr, data );

	return elapsedCycles + static_cast<std::uint64_t>( time );
}

int Simple_Apu::read_status()
{
	return apu.read_status( clock() );
}

void Simple_Apu::end_frame()
{
    if (time < 0 || frame_length <= 0)
        return;

    if (frameProgress >=
        static_cast<std::uint64_t>(frame_length))
    {
        return;
    }

    const std::uint64_t remainingFrame =
        static_cast<std::uint64_t>(frame_length) -
        frameProgress;

    const std::uint64_t targetTime =
        std::max(
            remainingFrame,
            static_cast<std::uint64_t>(time)
        );

    end_frame(static_cast<cpu_time_t>(targetTime));
}

bool Simple_Apu::commit_current_time()
{
    return commit_frame_time(time);
}

void Simple_Apu::end_frame(cpu_time_t cpuCycles)
{
    commit_frame_time(cpuCycles);
}

bool Simple_Apu::commit_frame_time(cpu_time_t cpuCycles)
{
    if (cpuCycles < 0 || cpuCycles < time || frame_length <= 0)
        return false;

    apu.end_frame(cpuCycles);
    buf.end_frame(cpuCycles);


    const std::uint64_t committedCycles =
        static_cast<std::uint64_t>(cpuCycles);

    elapsedCycles += committedCycles;
    time = 0;

    frameProgress += committedCycles;

    while (frameProgress >=
        static_cast<std::uint64_t>(frame_length))
    {
        frameProgress -=
            static_cast<std::uint64_t>(frame_length);

        ++frameIndex;

        frame_length ^= 1;
    }

    return true;
}
long Simple_Apu::samples_avail() const
{
	return buf.samples_avail();
}

long Simple_Apu::read_samples( sample_t* p, long s )
{
	return buf.read_samples( p, s );
}

void Simple_Apu::save_snapshot( apu_snapshot_t* out ) const
{
	apu.save_snapshot( out );
}

void Simple_Apu::load_snapshot( apu_snapshot_t const& in )
{
	apu.load_snapshot( in );
}
bool Simple_Apu::save_state(State& out) const
{
    // Only allow checkpoints at committed time boundaries.
    if (time != 0 || frame_length <= 0)
        return false;

    if (frameProgress >=
        static_cast<std::uint64_t>(frame_length))
    {
        return false;
    }

    State state{};

    apu.save_snapshot(&state.apu);

    if (!buf.save_state(state.buffer))
        return false;

    state.time = time;
    state.frame_length = frame_length;

    state.elapsedCycles = elapsedCycles;
    state.frameIndex = frameIndex;
    state.frameProgress = frameProgress;

    out = state;

    return true;
}


bool Simple_Apu::load_state(const State& state)
{
    // This version supports committed-boundary checkpoints only.
    if (state.time != 0 || state.frame_length <= 0)
        return false;

    if (state.frameProgress >=
        static_cast<std::uint64_t>(state.frame_length))
    {
        return false;
    }

    // First validate and load the buffer state.
    if (!buf.load_state(state.buffer))
        return false;

    // Restore the APU state.
    apu.load_snapshot(state.apu);

    // APU restoration may modify the audio buffer.
    // Restore it again so the checkpoint PCM state remains exact.
    if (!buf.load_state(state.buffer))
        return false;

    time = state.time;
    frame_length = state.frame_length;

    elapsedCycles = state.elapsedCycles;
    frameIndex = state.frameIndex;
    frameProgress = state.frameProgress;

    return true;
}
bool Simple_Apu::save_buffer_state(
    Blip_Buffer::State& state
) const
{
    return buf.save_state(state);
}

bool Simple_Apu::load_buffer_state(
    const Blip_Buffer::State& state
)
{
    return buf.load_state(state);
}
std::uint64_t Simple_Apu::update_timer_high(
    cpu_addr_t addr,
    int data
)
{
    const blip_time_t writeTime = clock();

    apu.update_timer_high(
        writeTime,
        addr,
        data
    );

    return elapsedCycles +
        static_cast<std::uint64_t>(writeTime);
}