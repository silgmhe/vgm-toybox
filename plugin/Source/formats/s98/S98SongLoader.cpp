#include "S98SongLoader.h"

#include <map>
#include <vector>

#include "S98CommandReader.h"

namespace toybox::formats::s98
{

midi::ChipKind chipKindForS98Device (uint32_t s98DeviceType)
{
	using midi::ChipKind;

	switch (s98DeviceType)
	{
	case 1:		return ChipKind::ay8910;	// PSGYM: YM2149
	case 2:		return ChipKind::ym2203;	// OPN
	case 3:		return ChipKind::ym2612;	// OPN2
	case 4:		return ChipKind::ym2608;	// OPNA
	case 5:		return ChipKind::ym2151;	// OPM
	case 6:		return ChipKind::ym2413;	// OPLL
	case 7:		return ChipKind::ym3526;	// OPL
	case 8:		return ChipKind::ym3812;	// OPL2
	case 9:		return ChipKind::ymf262;	// OPL3
	case 15:	return ChipKind::ay8910;	// PSGAY: AY-3-8910
	case 16:	return ChipKind::sn76489;	// DCSG
	default:	return ChipKind::unknown;
	}
}

bool S98SongLoader::load (const void* data, std::size_t size, midi::SongIr& out, std::string& error)
{
	S98CommandReader reader (data, size);
	if (! reader.isValid())
	{
		error = "not an S98 stream";
		return false;
	}

	out = midi::SongIr {};

	// One tick lasts tickMult/tickDiv seconds, so the time base is its reciprocal. The reader
	// has already applied libvgm's version-specific defaults (10/1000 for v0 and v1).
	out.tickRate = (double) reader.tickDiv() / (double) reader.tickMult();

	const auto& headers = reader.devices();
	std::vector<int> slotOfDevice (headers.size(), -1);
	std::map<midi::ChipKind, int> nextInstance;

	for (std::size_t i = 0; i < headers.size(); ++i)
	{
		const midi::ChipKind kind = chipKindForS98Device (headers[i].devType);
		if (kind == midi::ChipKind::unknown)
		{
			continue;		// a device libvgm itself skips; no slot and no writes reach it
		}

		midi::ChipSlot slot;
		slot.kind = kind;
		slot.instance = nextInstance[kind]++;
		out.chips.push_back (slot);
		slotOfDevice[i] = (int) out.chips.size() - 1;
	}

	S98Command command;
	while (reader.next (command))
	{
		if (command.kind != S98Command::Kind::registerWrite
			|| command.device >= slotOfDevice.size())
		{
			continue;
		}

		const int slotIndex = slotOfDevice[command.device];
		if (slotIndex < 0)
		{
			continue;
		}

		const midi::ChipKind kind = out.chips[(std::size_t) slotIndex].kind;

		chips::RegisterWrite write;
		write.deviceId = (uint32_t) slotIndex;
		write.sampleTime = command.tick;
		write.streamOrder = command.streamOrder;

		if (kind == midi::ChipKind::sn76489)
		{
			// S98 DCSG writes carry the SN76489 latch byte in `data`; address 1 is the Game Gear
			// stereo switch (libvgm s98player.cpp:1394-1400), which this decoder does not model
			// and the VGM loader also drops (0x4F). Sn76489Decoder reads `reg`, so mirror the
			// VGM loader's representation of 0x50: reg = value = the byte.
			if (command.reg == 1)
			{
				continue;
			}

			write.reg = command.data;
			write.value = command.data;
			write.port = 0;
		}
		else
		{
			write.port = command.port;
			write.reg = command.reg;
			write.value = command.data;
		}

		out.writes.push_back (write);
	}

	if (! reader.isValid())
	{
		error = "damaged S98 stream";
		out = midi::SongIr {};
		return false;
	}

	out.totalTicks = reader.timeTicks();
	return true;
}

} // namespace toybox::formats::s98
