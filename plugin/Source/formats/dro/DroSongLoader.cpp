#include "DroSongLoader.h"

#include <utility>

#include "DroCommandReader.h"

namespace toybox::formats::dro
{
namespace
{
	/** Maps a DRO selector onto the project's (chip slot, register port), mirroring
		DROPlayer::WriteReg (droplayer.cpp:1083-1098): the selector is split by the hardware's
		port shift, an index past the device list is dropped, and the remaining low bit is the
		register port.

		- single OPL2: selector 1 addresses no second chip, so the player drops it;
		- DualOPL2: selector 0/1 picks the first/second YM3812, each on port 0;
		- OPL3: one YMF262, selector 0/1 is register bank 0/1 (the project's `port`). */
	bool routeSelector (Hardware hardware, uint8_t selector, uint32_t& deviceId, uint8_t& port)
	{
		switch (hardware)
		{
		case Hardware::opl2:
			if (selector != 0)
			{
				return false;
			}

			deviceId = 0;
			port = 0;
			return true;

		case Hardware::dualOpl2:
			if (selector > 1)
			{
				return false;
			}

			deviceId = selector;
			port = 0;
			return true;

		case Hardware::opl3:
		default:
			if (selector > 1)
			{
				return false;
			}

			deviceId = 0;
			port = selector;
			return true;
		}
	}

	/** One slot per device DROPlayer creates, in its device order
		(droplayer.cpp:214-232): instance 0, then instance 1 for a second YM3812. The clock
		stays zero so the runtime's `PLR_DEV_INFO` is the single source for it. */
	void addChips (midi::SongIr& song, Hardware hardware)
	{
		const auto addSlot = [&song] (midi::ChipKind kind, int instance)
		{
			midi::ChipSlot slot;
			slot.kind = kind;
			slot.instance = instance;
			song.chips.push_back (slot);
		};

		switch (hardware)
		{
		case Hardware::opl2:
			addSlot (midi::ChipKind::ym3812, 0);
			break;

		case Hardware::dualOpl2:
			addSlot (midi::ChipKind::ym3812, 0);
			addSlot (midi::ChipKind::ym3812, 1);
			break;

		case Hardware::opl3:
		default:
			addSlot (midi::ChipKind::ymf262, 0);
			break;
		}
	}
}

bool DroSongLoader::load (const void* data, std::size_t size, midi::SongIr& out, std::string& error)
{
	out = midi::SongIr {};

	DroCommandReader reader (data, size);
	if (! reader.isValid ())
	{
		error = reader.error ();
		return false;
	}

	const Hardware hardware = reader.hardware ();

	midi::SongIr parsed;
	parsed.tickRate = 1000.0;		// DRO's tick is one millisecond (droplayer.cpp:44, :368-369)
	addChips (parsed, hardware);

	DroCommand command;
	while (reader.next (command))
	{
		uint32_t deviceId = 0;
		uint8_t port = 0;
		if (! routeSelector (hardware, command.selector, deviceId, port))
		{
			continue;		// libvgm's WriteReg drops writes to a device that does not exist
		}

		chips::RegisterWrite write;
		write.deviceId = deviceId;
		write.port = port;
		write.reg = command.reg;
		write.value = command.data;
		write.sampleTime = command.tick;
		write.streamOrder = command.streamOrder;
		parsed.writes.push_back (write);
	}

	if (! reader.isValid ())
	{
		error = reader.error ();
		return false;
	}

	parsed.totalTicks = reader.timeTicks ();
	out = std::move (parsed);
	return true;
}

} // namespace toybox::formats::dro
