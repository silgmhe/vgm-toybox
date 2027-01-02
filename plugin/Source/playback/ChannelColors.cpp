#include "playback/ChannelColors.h"

namespace toybox::playback
{

namespace
{
	int wrapSlot (int value)
	{
		const int slot = value % kChannelColorCount;
		return slot < 0 ? slot + kChannelColorCount : slot;
	}
} // namespace

int channelColorSlot (ColorMode mode, chips::ChannelFamily family, int chipIndex, int trackIndex)
{
	switch (mode)
	{
		case ColorMode::family:
		{
			// `ChannelFamily` is ordered none, pulse, ..., pcm: the seven drawable families map
			// onto slots 0..6 in that order. `none` has no colour of its own.
			if (family == chips::ChannelFamily::none)
			{
				return -1;
			}

			return (int) family - (int) chips::ChannelFamily::pulse;
		}

		case ColorMode::chip:
			return wrapSlot (chipIndex < 0 ? 0 : chipIndex);

		case ColorMode::single:
			return 0;

		case ColorMode::track:
			return wrapSlot (trackIndex < 0 ? 0 : trackIndex);
	}

	return -1;
}

int channelColorSlotForChannel (ColorMode mode, chips::ChannelKind liveKind,
								chips::ChannelKind trackKind, int chipIndex, int trackIndex)
{
	chips::ChannelFamily family = chips::familyOf (liveKind);

	if (family == chips::ChannelFamily::none)
	{
		family = chips::familyOf (trackKind);
	}

	return channelColorSlot (mode, family, chipIndex, trackIndex);
}

} // namespace toybox::playback
