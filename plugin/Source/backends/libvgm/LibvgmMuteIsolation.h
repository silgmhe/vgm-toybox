#pragma once

#include "stdtype.h"
#include "chips/Ymf271Tables.h"
#include "emu/SoundDevs.h"
#include "player/playerbase.hpp"

namespace toybox::backends::libvgm
{

/** What the device linked behind a chip is, relative to that chip.

	The distinction decides whether one mute mask can serve both halves of a chain:

	- `extraVoices` the linked device is a voice set of its own with its own numbering - the SSG
	               behind an OPN chip, or the YMF262 FM half behind a YMF278B. The parent's mask
	               means something else there, so the linked device must be kept out of a parent
	               track's render entirely and given tracks of its own.
	- `mirror`     the linked device repeats the parent's own channel numbering (the second half
	               of a T6W28). A parent's mask is valid in both halves; it is not a voice set to
	               be listed separately.

	**An OPL4 is not a mirror.** libvgm's YMF278B parent is the 24 PCM voices; its linked YMF262
	is the 18 FM + 5 rhythm half, numbered from zero again. Treating the child as the parent's
	channel n is what made WT1 solo include FM1.
*/
enum class LinkedDeviceKind
{
	mirror,
	extraVoices
};

inline LinkedDeviceKind linkedDeviceKindFor (DEV_ID type)
{
	switch (type)
	{
	case DEVID_AY8910:		// SSG: AY-3-8910 and its clones, three channels of its own
	case DEVID_YMF262:		// OPL4's FM half: 18 FM + 5 rhythm, behind the 24 PCM voices
		return LinkedDeviceKind::extraVoices;

	default:
		return LinkedDeviceKind::mirror;
	}
}

/** The bits of PLR_MUTE_OPTS::disable: what a mute suspends, in a chain of one main device and the
	devices linked behind it. Naming them keeps the three call sites - the chips card, a parent
	track's isolation and a linked track's - from each writing a bare 0x01 or 0x02 with a comment. */
inline constexpr uint8_t kSuspendMainDevice = 0x01;
inline constexpr uint8_t kSuspendLinkedDevices = 0x02;
inline constexpr uint8_t kSuspendWholeChain = 0xFF;

/** How many channels a linked SSG has. One number for the layout, the isolation and the MIDI
	capability, which otherwise each carry their own copy of "three". */
inline constexpr int kSsgChannels = 3;

/** The channels a device declares - its index space, and the offset at which the devices linked
	behind it start. A decl that says nothing contributes none. */
inline int channelCountOf (const PLR_DEV_INFO& info)
{
	return (info.devDecl != nullptr && info.devDecl->channelCount != nullptr)
			   ? (int) info.devDecl->channelCount (info.devCfg)
			   : 0;
}

/** Channel number -> position of its mute bit inside PLR_MUTE_OPTS::chnMute[2] (32 bits each). */
inline int channelMuteHalf (int channelIndex) { return channelIndex / 32; }
inline uint32_t channelMuteBit (int channelIndex) { return 1u << (channelIndex % 32); }

/** Suspends a device completely. `disable` skips the emulation, which is what makes a dozen
	isolated players affordable - the devices a track does not need cost no CPU at all. */
inline PLR_MUTE_OPTS suspendedMuteOptions (void)
{
	PLR_MUTE_OPTS opts = {};
	opts.disable = kSuspendWholeChain;
	opts.chnMute[0] = 0xFFFFFFFF;
	opts.chnMute[1] = 0xFFFFFFFF;
	return opts;
}

/** Keeps the whole device audible (every channel of it). */
inline PLR_MUTE_OPTS wholeDeviceMuteOptions (void)
{
	PLR_MUTE_OPTS opts = {};
	opts.disable = 0x00;
	opts.chnMute[0] = 0x00;
	opts.chnMute[1] = 0x00;
	return opts;
}

/** Keeps exactly one channel of the device audible; `channelIndex < 0` (or a device whose core
	cannot mute single channels) leaves the whole device audible.

	For a **mirror** child the two words carry the same mask: libvgm applies `chnMute[1]` to the
	linked device, and a mirror repeats the parent's channel numbering.

	**An extra voice set is not a mirror.** The SSG behind an OPN chip and the YMF262 behind an
	OPL4 have their own zero-based numbering; their tracks are isolated in
	LibvgmTrackPlayer::applyIsolation by suspending the other half, not by reusing this mask. The
	second word below is therefore ignored for them (the first half is suspended), and it must
	never be used to keep "the same channel" alive in a child that numbers its own voices. */
inline PLR_MUTE_OPTS singleChannelMuteOptions (int channelIndex, bool isolatable)
{
	PLR_MUTE_OPTS opts = {};
	opts.disable = 0x00;

	uint32_t mask = 0x00;
	if (isolatable && channelIndex >= 0)
	{
		mask = 0xFFFFFFFF & ~channelMuteBit (channelIndex);
	}

	// A mirror needs the same bit in both halves; an extra voice set is suspended on its own
	// side, where this mask is not read.
	opts.chnMute[0] = mask;
	opts.chnMute[1] = mask;

	return opts;
}

/** **The OPX's row mask, in the core's own slot numbering.**

	The row a mixer track names is `组-槽` (`group * 4 + bank`); the core numbers its slots
	`bank * 12 + group`, because a group's four operators are one stride apart there. Handing the
	row number straight to `ymf271_set_slot_mute` unmutes *another* slot - and the only symptom is
	that the row is silent and a different voice plays under a different track.
*/
inline PLR_MUTE_OPTS singleSlotMuteOptions (int slotIndex, bool isolatable)
{
	PLR_MUTE_OPTS opts = {};
	opts.disable = 0x00;

	uint64_t mask = 0;

	// **The chip's own slot count, not 64.** The mask has 64 bits, but a slot index past 48 is a
	// row this chip does not have; silently treating it as "everything audible" would mute nothing
	// and look like a working solo.
	if (isolatable && slotIndex >= 0 && slotIndex < toybox::chips::opx::kSlots)
	{
		mask = ~((uint64_t) 1 << slotIndex);
	}

	opts.chnMute[0] = (uint32_t) (mask & 0xFFFFFFFFu);
	opts.chnMute[1] = (uint32_t) (mask >> 32);

	return opts;
}

/** A mixer row → the mask that leaves exactly that row audible. */
inline PLR_MUTE_OPTS ymf271RowMuteOptions (int rowIndex, bool isolatable)
{
	return singleSlotMuteOptions (toybox::chips::opx::slotIndexOfRow (rowIndex), isolatable);
}

/** Mutes one device through the chips card. Mixer tracks mute the main device (`0x01`, the
	linked devices are suspended on their own), the plain player mutes main + linked (`0x03`). */
inline PLR_MUTE_OPTS chipMuteOptions (bool muted, bool isolatedPlayer)
{
	PLR_MUTE_OPTS opts = wholeDeviceMuteOptions();
	opts.disable = muted ? (isolatedPlayer ? kSuspendMainDevice
										   : (kSuspendMainDevice | kSuspendLinkedDevices))
						 : 0x00;
	return opts;
}

} // namespace toybox::backends::libvgm
