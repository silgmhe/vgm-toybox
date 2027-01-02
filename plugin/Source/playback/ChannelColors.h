#pragma once

#include "chips/ChipTypes.h"

namespace toybox::playback
{

/** How many theme colours the channel palette has (Theme::channelColor wraps modulo this). */
constexpr int kChannelColorCount = 32;

/** Which source picks a channel's colour. The slot itself is resolved by `channelColorSlot()`. */
enum class ColorMode
{
	family,		// the channel family's fixed slot (0..6)
	chip,		// the chip card entry the channel belongs to
	single,		// slot 0 for every channel
	track		// the track's own index
};

/** **The palette slot for a channel**, or -1 for "no slot" (`ChannelFamily::none` in `family`
	mode, where the caller falls back to the theme's secondary text colour). `chipIndex` is the
	chip card entry (a negative value falls back to slot 0), `trackIndex` is the engine track (a
	negative value falls back to slot 0). All slots wrap modulo `kChannelColorCount` (32), so
	groups and tracks beyond 32 recycle the theme colours. Shared by the oscilloscope and the
	keyboard.
*/
int channelColorSlot (ColorMode mode, chips::ChannelFamily family, int chipIndex, int trackIndex);

} // namespace toybox::playback
