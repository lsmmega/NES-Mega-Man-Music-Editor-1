
// NES 2A03 APU sound chip emulator with simpler interface

// Nes_Snd_Emu 0.1.7. Copyright (C) 2003-2005 Shay Green. GNU LGPL license.

#ifndef SIMPLE_APU_H
#define SIMPLE_APU_H
#include <cstdint>
#include "nes_apu/Nes_Apu.h"
#include "nes_apu/Blip_Buffer.h"
#include "nes_apu/apu_snapshot.h"
class Simple_Apu {
public:
    std::uint64_t frame_index() const { return frameIndex; }

	Simple_Apu();
	~Simple_Apu();
	
	// This simpler interface works well for most games. Some benefit from
	// the higher precision of the full Nes_Apu interface, which provides
	// clock-cycle accurate register read/write and IRQ timing functions.
	
	// Set function for APU to call when it needs to read memory (DMC samples)
	void dmc_reader( int (*callback)( void* user_data, cpu_addr_t ), void* user_data = NULL );
	
	blargg_err_t sample_rate(long rate);

	std::uint64_t write_register(cpu_addr_t, int data);
	std::uint64_t update_timer_high(
		cpu_addr_t addr,
		int data
	);
	std::uint64_t write_register_at(
		cpu_time_t cpuTime,
		cpu_addr_t,
		int data
	);

	std::uint64_t current_cycle() const;

	bool advance_to(std::uint64_t targetCycle);

	bool write_register_at_cycle(
		std::uint64_t targetCycle,
		cpu_addr_t addr,
		int data
	);

	int read_status();
	
	void end_frame();

	void end_frame( cpu_time_t cpuCycles );	

	// Commit the current local APU time without advancing to another frame.
	bool commit_current_time();

	// Number of samples in buffer
	long samples_avail() const;
	
	// Read at most 'count' samples and return number of samples actually read
	typedef blip_sample_t sample_t;
	long read_samples( sample_t* buf, long buf_size );
	
	// Save/load snapshot of emulation state
	void save_snapshot( apu_snapshot_t* out ) const;
	void load_snapshot( apu_snapshot_t const& );
	bool save_buffer_state(Blip_Buffer::State& state) const;
	bool load_buffer_state(const Blip_Buffer::State& state);

	// Complete checkpoint at a committed APU time boundary.
	struct State
	{
		apu_snapshot_t apu;
		Blip_Buffer::State buffer;

		blip_time_t time;
		blip_time_t frame_length;

		std::uint64_t elapsedCycles;
		std::uint64_t frameIndex;
		std::uint64_t frameProgress;
	};

	bool save_state(State& out) const;
	bool load_state(const State& state);
private:
	Nes_Apu apu;
	Blip_Buffer buf;
	blip_time_t time;
	blip_time_t frame_length;
	std::uint64_t elapsedCycles = 0;
	std::uint64_t frameIndex = 0;
	std::uint64_t frameProgress = 0;
	bool commit_frame_time(cpu_time_t cpuCycles);
	blip_time_t clock() { return time += 4; }
};

#endif

