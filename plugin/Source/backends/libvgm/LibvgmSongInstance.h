#pragma once

#include <memory>
#include <vector>

#include <juce_core/juce_core.h>

#include "playback/SongBackend.h"
#include "midi/SongIr.h"

#include "LibvgmTrackPlayer.h"

namespace toybox::backends::libvgm
{

/**
	One open libvgm song - the adapter's ISongInstance.

	It owns a *probe* player used for everything the core asks about the song (tags, devices,
	tracks, timeline facts) and as the factory for the players the mixer renders with. The
	probe is never rendered, so it costs no CPU - it only holds one player state (and it is how
	the mixer keeps its "one player per track, all over the same image" model).

	All of this is message-thread work; the object is created and destroyed while the engine
	holds its lock.
*/
class LibvgmSongInstance final : public playback::ISongInstance
{
public:
	explicit LibvgmSongInstance (const playback::SongMemory& image);

	/** Unpacks a compressed image (.vgz) if needed - call right after construction. */
	bool unpackImage (juce::String& errorMessage);

	// --- playback::ISongInstance ----------------------------------------------------
	bool prepare (double hostSampleRate, int maxBlockSize, juce::String& errorMessage) override;
	const playback::SongInfo& getInfo (void) const override { return info; }
	const playback::MidiSequence* getMidiSequence (void) const override { return midiSequence.get(); }
	const std::vector<playback::TrackInfo>& getTracks (void) const override { return tracks; }
	playback::BackendCapabilities getCapabilities (void) const override;
	void setTimeline (int loopCount, double fadeSeconds) override;
	std::unique_ptr<playback::ITrackPlayer> createPlayer (int trackIndex,
														 juce::String& errorMessage) override;

private:
	void enumerate (void);
	void refreshTimelineFacts (void);
	void applyTimelineTo (LibvgmTrackPlayer& player) const;

	playback::SongMemory memory;
	juce::MemoryBlock ownedImage;			// only filled when the image had to be unpacked
	playback::SongMemory playerMemory;		// the bytes every player loads (owned or the core's)

	std::unique_ptr<LibvgmTrackPlayer> probe;
	double sampleRate = 44100.0;
	int maxBlockSize = 512;
	int loopCount = 1;
	double fadeSeconds = 0.0;

	playback::SongInfo info;
	std::vector<playback::TrackInfo> tracks;
	std::vector<PLR_DEV_INFO> deviceInfo;
	std::unique_ptr<playback::MidiSequence> midiSequence;

	/** The 2A03's DPCM samples, collected once in prepare() from the image the players load.

		Shared by every player of the song rather than collected per player: it is a property of
		the file, and a VGM states it in its command stream, so one walk answers for all of them.
	*/
	std::shared_ptr<const std::vector<playback::DecodedSample>> dpcmSamples;

	/** The song parsed into register writes, shared by every player for the same reason.

		The display needs it while the song plays, and parsing per frame would be the same walk sixty
		times a second. One parse at load: `RegisterWrite` is twelve bytes, so a long rip of a few
		hundred thousand writes is a few megabytes - that figure comes from the struct's size and an
		estimate of the write count, not from a measurement of a particular file.
	*/
	std::shared_ptr<const midi::SongIr> songIr;

	/** **Which tracks produced any event at all.** The register stream is parsed once at load, so
		whether a track plays is knowable before any player exists - and a track with no events is a
		track whose emulation would cost a chip's whole private state, a sample ROM included, to
		output silence.

		**Evidence, not a decision.** `createPlayer` also asks
		`settings::libvgm::skipSilentTracks`, so a user who meets a channel that sounds while
		producing nothing here can stop the skip without this list having to be right.

		Empty means "do not skip anything", which is what a backend that cannot answer should say.
	*/
	std::vector<bool> trackProducedEvents;

	/** **One copy of each chip's memory, for every player in this song.**

		A Neo Geo file's YM2610 image is eight megabytes, and `memory::forRequirements` returned a
		fresh vector to every player that asked - sixteen of them for a sixteen-row mixer. The bytes
		are the chip's, not the track's, so they live here and the players share them. */
	RomCache romCache;

	/** **The YM2612 DAC's table, built once for the whole song.**

		Eleven track players and the export all need the same hits, and building them costs a pass over
		every `0x8n` byte (459 546 on `02 Green Hill Zone`). Built here, in `prepare()`, so each player
		borrows it instead of rebuilding - that was about 200 ms of load time spent on tables nobody
		read. Null for songs without a YM2612.
	*/
	std::shared_ptr<const dac::Table> dacTable;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LibvgmSongInstance)
};

/** **Which chip-card entry each device belongs to**, parallel to `devices`: the index into
	`SongInfo::chips` for a device that has a card entry, or -1 when it has none.

	A track device normally owns the next card entry in device order. The second half of a
	T6W28 (a stereo-coupled SN76496 with an odd instance) is hidden from the card because its
	group would only repeat its sibling's; its channels still carry audio as mixer tracks, so
	it shares the entry of its even-instance sibling of the same type and config.

	Pure over the device records so the attribution is asserted with synthetic devices (a
	T6W28 song is not needed), and independent of whether the sibling is listed before or after
	the hidden half.
*/
std::vector<int> chipCardIndices (const std::vector<PLR_DEV_INFO>& devices);

} // namespace toybox::backends::libvgm
