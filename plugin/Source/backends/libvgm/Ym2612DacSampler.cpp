#include "Ym2612DacSampler.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "midi/SongIr.h"

namespace toybox::backends::libvgm::dac
{
namespace
{
	bool isStreamByte (const chips::RegisterWrite& write, std::size_t device)
	{
		return (std::size_t) write.deviceId == device && write.port == 0 && write.reg == 0x2A
			   && write.fromStream;
	}

	/** Whether `block` is one of the two PCM block types `bankFor` reads. */
	bool isPcmBlock (const midi::RomBlock& block)
	{
		// Type 0x00 is the plain PCM block; 0x80 is the same bytes tagged as ROM, and the reader has
		// already spent its eight-byte size/offset header.
		return ! block.isRam && block.data != nullptr
			   && (block.memoryType == 0x00 || block.memoryType == 0x80);
	}
}

std::vector<uint8_t> bankFor (const midi::SongIr& ir, std::size_t maxBytes, std::size_t device)
{
	std::vector<uint8_t> bank;

	// A VGM's bank is its data blocks, whatever the stream writes happen to be. Check the block
	// presence first rather than falling back when the fill happened to copy zero bytes: a zero-size
	// PCM block is still a block, and must not make the bank come from 0x2A writes instead.
	const bool hasPcmBlocks = std::any_of (ir.roms.begin (), ir.roms.end (),
										   [] (const midi::RomBlock& block) { return isPcmBlock (block); });

	if (hasPcmBlocks)
	{
		for (const auto& block : ir.roms)
		{
			if (bank.size () >= maxBytes)
			{
				break;
			}

			if (! isPcmBlock (block))
			{
				continue;
			}

			const std::size_t count = (std::min) (block.size, maxBytes - bank.size ());
			bank.insert (bank.end (), block.data, block.data + count);
		}

		return bank;
	}

	// No PCM block: a format like GYM streams the sample bytes themselves through `0x2A` and has no
	// ROM to point at. The concatenated stream bytes are the bank, and `Sampler`'s run offsets are
	// their indices (see `bankFor` in the header).
	if (device >= ir.chips.size () || ir.chips[device].kind != midi::ChipKind::ym2612)
	{
		return bank;
	}

	for (const auto& write : ir.writes)
	{
		if (bank.size () >= maxBytes)
		{
			break;
		}

		if (isStreamByte (write, device))
		{
			bank.push_back ((uint8_t) write.value);
		}
	}

	return bank;
}

std::vector<Run> runsFor (const midi::SongIr& ir, std::size_t device, uint32_t tickRate)
{
	Sampler sampler (tickRate);

	// **Two inputs, one timeline, one pass.** The `0x8n` writes and the `0xE0` seeks are both already
	// in stream order, so merging them needs no event list and no sort. Building that list and
	// sorting it cost 16 ms per call on `02 Green Hill Zone` (459 546 writes, a 7 MB temporary), and
	// it was paid once per track player.
	const auto& writes = ir.writes;
	const auto& seeks = ir.dacSeeks;

	std::size_t w = 0;
	std::size_t s = 0;

	for (;;)
	{
		while (w < writes.size () && ! isStreamByte (writes[w], device))
		{
			++w;
		}

		const bool haveByte = w < writes.size ();
		const bool haveSeek = s < seeks.size ();

		if (! haveByte && ! haveSeek)
		{
			break;
		}

		const auto byteTime = haveByte ? writes[w].sampleTime : std::numeric_limits<uint32_t>::max ();
		const auto seekTime = haveSeek ? seeks[s].sampleTime : std::numeric_limits<uint32_t>::max ();

		// A seek at the same instant comes first: the driver moves the pointer, then feeds it. That is
		// the order the sort used to produce, and the runs - and the exported names - depend on it.
		if (haveSeek && seekTime <= byteTime)
		{
			sampler.seek (seekTime, seeks[s].offset);
			++s;
		}
		else
		{
			sampler.byte (byteTime);
			++w;
		}
	}

	sampler.finish ();

	return sampler.runs ();
}

std::shared_ptr<const Table> buildTable (const midi::SongIr& ir, std::size_t maxBankBytes)
{
	auto table = std::make_shared<Table> ();
	table->tickRate = (uint32_t) std::llround (ir.tickRate > 0.0 ? ir.tickRate : 44100.0);

	// Find the YM2612 first: the bank needs it when the song has no PCM block (see `bankFor`), and
	// the runs do too. `ir.chips.size()` is the "no YM2612" sentinel, so the stream fallback cannot
	// read another chip's 0x2A writes by accident.
	std::size_t device = ir.chips.size ();

	for (std::size_t index = 0; index < ir.chips.size (); ++index)
	{
		if (ir.chips[index].kind == midi::ChipKind::ym2612)
		{
			device = index;
			break;			// one YM2612: `0xE0` names no chip, and the loader creates one
		}
	}

	table->bank = bankFor (ir, maxBankBytes, device);

	if (device < ir.chips.size ())
	{
		table->device = device;
		table->runs = runsFor (ir, device, table->tickRate);
	}

	assignSampleIndices (table->runs, table->bank.size ());

	return table;
}

} // namespace toybox::backends::libvgm::dac
