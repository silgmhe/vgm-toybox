// OPX (YMF271): 12 groups x 4 slots, sync modes, PCM samples and patch capture.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/Ymf271Decoder.h"
#include "chips/Ymf271Tables.h"
#include "midi/ChipPlans.h"

namespace
{
	using namespace toybox::chip_test;

	// --- YMF271 / OPX: twelve groups, four sync modes ----------------------------------

	std::vector<NoteEvent> runOpx (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::Ymf271Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** One FM register write: the address byte is register << 4 | group. */
	void writeOpx (Stream& stream, uint32_t time, uint8_t port, uint8_t reg,
				   uint8_t group, uint8_t value)
	{
		stream.at (time, port, (uint8_t) ((reg << 4) | group), value);
	}

	/** A four-operator group at block 4, fns 0x51C, multiple 1: 440 Hz, A4. The pitch and the
		algorithm go to bank 0, where the group copies them to the other operators. */
	void startOpxFm (Stream& stream, uint8_t group, uint8_t algorithm)
	{
		for (uint8_t port = 0; port < 4; ++port)
		{
			writeOpx (stream, 0, port, 0x3, group, 0x01);		// multiple 1 on every operator
		}
		writeOpx (stream, 0, 0, 0xA, group, 0x45);				// block 4, fns high nibble 5
		writeOpx (stream, 0, 0, 0x9, group, 0x1C);				// fns low byte
		writeOpx (stream, 0, 0, 0xC, group, algorithm);			// copies to the group
	}

	void testOpxFmNote (void)
	{
		Stream stream;
		startOpxFm (stream, 0, 0x08);						// algorithm 8: S1 and S4 carry
		writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key on
		writeOpx (stream, 8000, 0, 0x0, 0, 0x00);			// key off

		const auto notes = runOpx (stream, 12000);

		// **Every row is a slot**, so the two carriers of algorithm 8 are two notes - rows 0 and
		// 3 of group 0. They are the same pitch because the pitch registers are synced, which is
		// what a four-operator voice is: two operators that reach the output together.
		check (notes.size() == 2, "algorithm 8 keys the two carriers it lets through");
		if (notes.size() != 2)
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "block 4, fns 0x51C, multiple 1 is A4");
		check (notes[0].logicalChannel == 0 && notes[1].logicalChannel == 3,
			   "the carriers are their own rows: group 0 banks 0 and 3");
		check (absoluteNote (notes[1]) == 69, "both carriers are tuned alike");
		check (notes[0].channelKind == toybox::chips::ChannelKind::fm, "the note carries the FM family");
		check (! notes[0].isDrum, "a four-operator group is melodic");
		check (notes[0].velocity == 127, "total level 0 is full velocity");
		check (distance (notes[0].endSample, 8000) <= 64, "the key-off ends the note");
	}

	/** The algorithm, not the bank order, decides what reaches the output: under algorithm 5
		only S4 (bank 3) carries, so silencing it leaves the group silent; algorithm 8 brings
		S1 (bank 0) in and the same silenced S4 no longer matters. */
	void testOpxAlgorithmDecidesTheCarrier (void)
	{
		Stream silent;
		startOpxFm (silent, 0, 0x05);
		writeOpx (silent, 0, 3, 0x4, 0, 0x7F);				// S4 at maximum attenuation
		writeOpx (silent, 100, 0, 0x0, 0, 0x01);			// key on

		Stream audible;
		startOpxFm (audible, 0, 0x08);
		writeOpx (audible, 0, 3, 0x4, 0, 0x7F);				// the same silenced S4
		writeOpx (audible, 100, 0, 0x0, 0, 0x01);

		check (runOpx (silent, 8000).empty(),
			   "algorithm 5 with a silenced carrier makes no note");
		check (runOpx (audible, 8000).size() == 1,
			   "algorithm 8 adds S1 beside the silenced S4");
	}

	/** Register 0xD is the group's two output levels: 13 and up are -96 dB in the core, so a
		muted group must not look like a sounding one. */
	void testOpxGroupLevelMutes (void)
	{
		Stream loud;
		startOpxFm (loud, 0, 0x08);
		writeOpx (loud, 0, 0, 0xD, 0, 0x00);				// both outputs at 0 dB
		writeOpx (loud, 100, 0, 0x0, 0, 0x01);

		Stream muted;
		startOpxFm (muted, 0, 0x08);
		writeOpx (muted, 0, 0, 0xD, 0, 0xDD);				// both outputs at -96 dB
		writeOpx (muted, 100, 0, 0x0, 0, 0x01);

		check (runOpx (loud, 4000).size() == 2, "a group at 0 dB sounds, one note per carrier");
		check (runOpx (muted, 4000).empty(), "a group at -96 dB is not a note");
	}

	void testOpxBlockIsAnOctave (void)
	{
		Stream low;
		startOpxFm (low, 0, 0x08);
		writeOpx (low, 100, 0, 0x0, 0, 0x01);

		// 0xA only latches the high byte: the core recomputes fns and block on the next 0x9
		Stream high;
		startOpxFm (high, 0, 0x08);
		writeOpx (high, 0, 0, 0xA, 0, 0x55);				// block 5: same fns, one octave up
		writeOpx (high, 0, 0, 0x9, 0, 0x1C);
		writeOpx (high, 100, 0, 0x0, 0, 0x01);

		const auto lowNotes = runOpx (low, 4000);
		const auto highNotes = runOpx (high, 4000);

		check (! lowNotes.empty() && ! highNotes.empty(), "both octaves sound");
		if (lowNotes.empty() || highNotes.empty())
		{
			return;
		}

		check (highNotes[0].note == lowNotes[0].note + 12, "one block is one octave");
	}

	/** Sync mode 1 splits the group into banks 0/2 and 1/3. Under algorithm 0 the carrier is
		bank 2, which is never written directly - only the bank-0 key-on can ever sound it. */
	void testOpxSyncOneCopiesToThePair (void)
	{
		Stream stream;
		stream.at (0, 6, 0x00, 0x01);						// group 0: two 2-operator voices
		writeOpx (stream, 0, 0, 0x3, 0, 0x01);				// multiple 1, pair A slot 1
		writeOpx (stream, 0, 2, 0x3, 0, 0x01);				// multiple 1, pair A slot 2
		writeOpx (stream, 0, 0, 0xA, 0, 0x45);				// pitch, copied to bank 2
		writeOpx (stream, 0, 0, 0x9, 0, 0x1C);
		writeOpx (stream, 0, 0, 0xC, 0, 0x00);				// algorithm 0: S3 (bank 2) carries
		writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key on pair A

		const auto notes = runOpx (stream, 4000);

		check (notes.size() == 1, "a pair A key-on copies into bank 2");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "the pair's carrier plays A4");
		check (notes[0].logicalChannel == 2,
			   "the pair's carrier is its own row: group 0, bank 2");
	}

	/** Sync mode 3 makes the four banks four PCM slots. A sample has no pitch and no readable
		end, so it is a C4 marker closed by the decoder's own 80 ms gate - and the driver's key
		off arriving later changes nothing. */
	/** **A PCM slot with no ROM is still a visible hit.** There are no bytes to measure, so no
		period, so the C4 trigger - and the note's length is the key the driver released, not a
		window the decoder invented. */
	/** **A PCM slot lasts as long as the driver holds its key.** The name used to say "one-shot"
		because the decoder invented an 80 ms window; since M5 the gate is the key's own edge, and
		the sample is measured from the song's ROM. Without a ROM it is still a C4 marker, which
		is the drum convention every sampled chip here shares.
	*/
	void testOpxPcmFollowsTheKey (void)
	{
		Stream stream;
		stream.at (0, 6, 0x00, 0x03);						// group 0: four PCM slots
		writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key on bank 0
		writeOpx (stream, 5000, 0, 0x0, 0, 0x00);			// key off 111 ms later

		const auto notes = runOpx (stream, 12000);

		check (notes.size() == 1, "a PCM key-on is one sample note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 60, "with no ROM the sample is a C4 marker");
		check (notes[0].isDrum, "and a drum, because nothing repeats");
		check (notes[0].channelKind == toybox::chips::ChannelKind::adpcmDrum,
			   "the note carries the ADPCM family");
		check (distance (notes[0].startSample, 100) <= 64, "the note starts at the key-on");
		check (distance (notes[0].endSample, 5000) <= 64, "and ends at the key-off");
	}

	/** A ROM with `period` bytes a cycle at 0x1000: two kilobytes of it. */
	std::vector<uint8_t> makeOpxSineRom (int period, int bytes)
	{
		std::vector<std::uint8_t> rom (0x1000 + (std::size_t) bytes, 0);

		for (int i = 0; i < bytes; ++i)
		{
			const double phase = 2.0 * 3.14159265358979323846 * (double) i / (double) period;
			rom[0x1000 + (std::size_t) i]
				= (std::uint8_t) (std::int8_t) std::lround (std::sin (phase) * 100.0);
		}

		return rom;
	}

	std::vector<NoteEvent> runOpxWithRom (const Stream& stream, std::vector<std::uint8_t> rom,
										  uint32_t totalSamples)
	{
		toybox::chips::Ymf271Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
		decoder.setRom (std::move (rom));
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** **The sample's own pitch, not a marker.** A 32-byte cycle read at 44 100 bytes a second
		is 1 378 Hz, which is F6; the row draws the bytes and reports that note instead of C4. */
	void testOpxPcmSampleIsMeasured (void)
	{
		Stream stream;
		stream.at (0, 6, 0x00, 0x03);						// group 0: four PCM slots
		stream.at (0, 4, 0x00, 0x00);						// start = 0x1000 (slot 0, low)
		stream.at (0, 4, 0x10, 0x10);						// start middle
		stream.at (0, 4, 0x20, 0x00);						// start high
		stream.at (0, 4, 0x30, 0xFF);						// end = 0x07FF: 2048 bytes
		stream.at (0, 4, 0x40, 0x07);
		stream.at (0, 4, 0x50, 0x00);
		stream.at (0, 4, 0x60, 0x00);						// loop = 0 (offsets from start)
		stream.at (0, 4, 0x70, 0x00);
		stream.at (0, 4, 0x80, 0x00);
		stream.at (0, 4, 0x90, 0x00);						// 8-bit, no frequency shift
		writeOpx (stream, 0, 0, 0x3, 0, 0x01);				// multiple 1
		writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key on
		writeOpx (stream, 5000, 0, 0x0, 0, 0x00);			// key off

		const auto rom = makeOpxSineRom (32, 2048);

		toybox::chips::Ymf271Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
		decoder.setRom (rom);

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);
		check (state.wave != nullptr && state.wave->size () == 2048,
			   "the row holds the sample's bytes");
		check (state.sampleRate > 44099.0f && state.sampleRate < 44101.0f,
			   "and declares the rate the chip reads them at");
		check (! decoder.isDrum (0), "a 32-byte cycle is a pitch, not a drum");
		check (decoder.channelKind (0) == toybox::chips::ChannelKind::ymf271Pcm,
			   "so the row is a sampled voice, not a drum");

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 12000, 44100.0);
		check (notes.size() == 1, "one key-on is one note");
		if (! notes.empty())
		{
			// **Two layers, as the C352 reports them**: `note` is the rate register against the
			// chip's reference rate - here the same, so middle C - and the sample's own root is
			// the correction beside it. Their sum is the pitch that is heard.
			check (absoluteNote (notes[0]) == 89, "44 100 bytes a second over a 32-byte cycle is F6 (89)");
			check (notes[0].note == 60, "and the register alone reads as middle C");
		}
	}

	/** **Twelve-bit samples are three bytes into two samples**, exactly as the core reads them:
		`b0<<8 | (b1&0xF0)` for the even one and `b2<<8 | ((b1<<4)&0xF0)` for the odd. The rate is
		two samples per three bytes. */
	void testOpxPcmTwelveBitDecodes (void)
	{
		constexpr int kPeriod = 48;			// samples
		constexpr int kSamples = 960;		// twenty cycles
		constexpr int kBytes = (kSamples / 2) * 3;

		std::vector<std::uint8_t> rom (0x1000 + (std::size_t) kBytes, 0);

		for (int i = 0; i < kSamples; ++i)
		{
			const double phase = 2.0 * 3.14159265358979323846 * (double) i / (double) kPeriod;
			const int value = (int) std::lround (std::sin (phase) * 2047.0);
			const std::size_t pair = 0x1000 + (std::size_t) (i / 2) * 3;
			const std::uint8_t high = (std::uint8_t) ((value >> 4) & 0xFF);
			const std::uint8_t nibble = (std::uint8_t) (value & 0x0F);

			if ((i & 1) == 0)
			{
				rom[pair] = high;
				rom[pair + 1] = (std::uint8_t) (nibble << 4);
			}
			else
			{
				rom[pair + 2] = high;
				rom[pair + 1] = (std::uint8_t) (rom[pair + 1] | nibble);
			}
		}

		Stream stream;
		stream.at (0, 6, 0x00, 0x03);
		stream.at (0, 4, 0x00, 0x00);						// start = 0x1000
		stream.at (0, 4, 0x10, 0x10);
		stream.at (0, 4, 0x20, 0x00);
		stream.at (0, 4, 0x30, (std::uint8_t) (kBytes - 1));	// end: the last offset
		stream.at (0, 4, 0x40, (std::uint8_t) ((kBytes - 1) >> 8));
		stream.at (0, 4, 0x50, 0x00);
		stream.at (0, 4, 0x90, 0x04);						// 12-bit packing
		writeOpx (stream, 0, 0, 0x3, 0, 0x01);				// multiple 1
		writeOpx (stream, 100, 0, 0x0, 0, 0x01);

		toybox::chips::Ymf271Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
		decoder.setRom (std::move (rom));

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);
		check (state.wave != nullptr && state.wave->size () == (std::size_t) kSamples,
			   "three bytes decode into two samples");
		check (state.sampleRate > 29399.0f && state.sampleRate < 29401.0f,
			   "and the rate is two thirds of the byte rate");

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 4000, 44100.0);
		check (! notes.empty (), "the sample makes a note");
		if (! notes.empty ())
		{
			// 29 400 samples a second over a 48-sample cycle is 612.5 Hz, between D#5 and E5.
			check (absoluteNote (notes[0]) == 75, "and it is the sample's own pitch");
		}
	}

	/** **The patch is the whole group**: four operator banks of fifteen registers behind one
		sync byte, with no key bit in it. A sync-3 group is four PCM slots and cannot be one
		voice, so it says so rather than handing back the first operator's registers.
	*/
	void testOpxCapturePatch (void)
	{
		toybox::chips::Ymf271Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

		Stream stream;
		startOpxFm (stream, 1, 0x08);						// group 1: four operators
		writeOpx (stream, 100, 0, 0x0, 1, 0x01);			// key on, which must not travel

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		toybox::chips::VoicePatch patch;
		check (decoder.capturePatch (4, patch), "an OPX group in sync 0 is one patch");
		check (patch.model == toybox::chips::ChipModel::ymf271, "the patch names the OPX");
		check (! patch.regs.empty () && patch.regs.front ().first == 0x601,
			   "the group's sync byte leads the patch");
		check (patch.regs.size () == 1 + 4 * 15, "four operator banks of fifteen registers");
		check (! patch.oneShot, "a four-operator voice is not a one-shot");

		bool carriesKeyOn = false;

		for (const auto& reg : patch.regs)
		{
			if ((reg.first & 0x0F) == 1 && (reg.first & 0xF0) == 0x00 && (reg.second & 0x01) != 0)
			{
				carriesKeyOn = true;
			}
		}

		check (! carriesKeyOn, "the patch does not carry a key-on");

		// Sync 3 on the same decoder: four PCM slots, no single voice to serialise.
		Stream pcm;
		writeOpx (pcm, 0, 6, 0x0, 0, 0x03);

		for (const auto& write : pcm.writes)
		{
			decoder.write (write);
		}

		check (! decoder.capturePatch (0, patch), "a sync-3 group is not one FM patch");

		// **Sync 2 is three operators plus a PCM slot**, so its patch is the three banks that
		// make the voice - the fourth slot is the sample, not an operator.
		Stream threeOperator;
		writeOpx (threeOperator, 0, 6, 0x0, 2, 0x02);		// group 2: 3-op FM + PCM
		startOpxFm (threeOperator, 2, 0x04);				// algorithm 4: S2 and S3 carry
		writeOpx (threeOperator, 100, 0, 0x0, 2, 0x01);	// key on the key bank

		toybox::chips::Ymf271Decoder second;
		second.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

		for (const auto& write : threeOperator.writes)
		{
			second.write (write);
		}

		check (second.capturePatch (8, patch), "a sync-2 group's FM half is one patch");
		check (patch.regs.size () == 1 + 3 * 15, "sync 2 captures three banks, not four");
		check (patch.regs.front ().first == 0x602, "and its sync byte still leads");
		check (! second.capturePatch (11, patch), "and its fourth bank is the sample, not a voice");
	}

	/** **Sync 1 has two voices in one group, and each pair is its own patch**: banks 0+2 and
		banks 1+3, each keyed by its own bank. Capturing one pair alone is what lets the row for
		its carrier be drawn and soloed without the other pair.
	*/
	void testOpxSyncOnePairsAreSeparatePatches (void)
	{
		Stream stream;
		stream.at (0, 6, 0x00, 0x01);						// group 0: two 2-operator voices

		for (uint8_t port = 0; port < 4; ++port)
		{
			writeOpx (stream, 0, port, 0x3, 0, 0x01);		// multiple 1 on every slot
		}

		writeOpx (stream, 0, 0, 0xA, 0, 0x45);				// pair A pitch, copied to bank 2
		writeOpx (stream, 0, 1, 0xA, 0, 0x55);				// pair B an octave up, copied to bank 3
		writeOpx (stream, 0, 0, 0x9, 0, 0x1C);
		writeOpx (stream, 0, 1, 0x9, 0, 0x1C);
		writeOpx (stream, 0, 0, 0xC, 0, 0x00);				// algorithm 0: the second slot carries
		writeOpx (stream, 0, 1, 0xC, 0, 0x00);
		writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key pair A
		writeOpx (stream, 200, 1, 0x0, 0, 0x01);			// key pair B

		toybox::chips::Ymf271Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		toybox::chips::VoicePatch patch;
		check (decoder.capturePatch (2, patch), "pair A's carrier is a patch");
		check (patch.regs.size () == 1 + 2 * 15, "a pair is two banks, not four");
		check (patch.regs[1].first == 0x000, "pair A's first bank is bank 0");
		check (patch.regs[1 + 15].first == 0x200, "and its second bank is bank 2");

		check (decoder.capturePatch (3, patch), "pair B's carrier is a patch of its own");
		check (patch.regs.size () == 1 + 2 * 15, "also two banks");
		check (patch.regs[1].first == 0x100, "pair B's first bank is bank 1");
		check (patch.regs[1 + 15].first == 0x300, "and its second bank is bank 3");
	}

	/** **A sync change rebuilds what every row means, never how many rows there are.** That
		is the whole reason a row is a slot: the alternative - rows that follow the mode - would
		have to add and remove tracks while the song plays.
	*/
	void testOpxSyncChangeKeepsTheRows (void)
	{
		toybox::chips::Ymf271Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

		Stream fm;
		startOpxFm (fm, 0, 0x00);
		writeOpx (fm, 100, 0, 0x0, 0, 0x01);

		for (const auto& write : fm.writes)
		{
			decoder.write (write);
		}

		check (decoder.channelCount () == 48, "the chip has 48 rows in every mode");
		check (decoder.channelKind (0) == toybox::chips::ChannelKind::fm,
			   "slot 1 is an operator while the group is sync 0");
		check (decoder.channelState (0).audible == false,
			   "and slot 1 modulates under algorithm 0, so it is not a voice");
		check (decoder.channelState (3).audible == true,
			   "while slot 4 is the carrier that does reach the mix");

		Stream pcm;
		pcm.at (0, 6, 0x00, 0x03);						// group 0: four PCM slots
		writeOpx (pcm, 200, 2, 0x0, 0, 0x01);				// key the sample in bank 2

		for (const auto& write : pcm.writes)
		{
			decoder.write (write);
		}

		check (decoder.channelCount () == 48, "still 48 rows after the change");
		check (decoder.channelKind (0) == toybox::chips::ChannelKind::adpcmDrum,
			   "and slot 1 is now a sample");

		toybox::chips::VoicePatch patch;
		check (! decoder.capturePatch (0, patch), "a sample slot has no FM patch");
	}

	/** In PCM mode the port is the bank and the address's low nibble the group - and the
		nibbles 3, 7, 11 and 15 have no group behind them. */
	void testOpxPcmBanksAreIndependent (void)
	{
		Stream stream;
		stream.at (0, 6, 0x00, 0x03);						// group 0: PCM
		stream.at (0, 6, 0x04, 0x03);						// nibble 4 is group 3: PCM as well
		writeOpx (stream, 100, 1, 0x0, 0x00, 0x01);			// bank 1, group 0
		writeOpx (stream, 200, 2, 0x0, 0x04, 0x01);			// bank 2, group 3

		const auto notes = runOpx (stream, 8000);

		check (notes.size() == 2, "two PCM slots key two notes");
		if (notes.size() != 2)
		{
			return;
		}

		check (notes[0].logicalChannel == 1 && notes[1].logicalChannel == 14,
			   "the port picks the bank, the low nibble the group, and 3/7/11/15 are holes");
	}

	/** **The row's name is built in one place**, and this is what "one place" has to mean: the
		first row is `1-1`, the last is `12-4`, and the boundary between groups is a new group
		number rather than a bank 5. Two call sites used to spell the arithmetic out (the mixer's
		track names and the snapshot's fallback), which is a name that drifts in one of them.
	*/
	void testOpxRowNames (void)
	{
		check (toybox::chips::opx::rowName (0) == "1-1", "row 0 is group 1 slot 1");
		check (toybox::chips::opx::rowName (3) == "1-4", "the fourth row is still group 1");
		check (toybox::chips::opx::rowName (4) == "2-1", "the fifth row is group 2");
		check (toybox::chips::opx::rowName (47) == "12-4", "the last row is group 12 slot 4");
	}

	/** **The plan and the decoder must agree about how many rows a chip has.** The plan decides
		what the MIDI side promises and how rows are numbered past the plan; the decoder decides
		how many rows exist. Nothing tied them together, so a change to one would misname rows
		rather than fail - the YMF271's 48 was written in both places by hand.
	*/
	void testOpxPlanMatchesRows (void)
	{
		const auto plan = toybox::midi::channelPlanFor (toybox::midi::ChipKind::ymf271);
		const int promised = plan.melodicCount + plan.oneShotCount + plan.tailMelodicCount;

		toybox::chips::Ymf271Decoder decoder;

		check (promised == decoder.channelCount (),
			   "the OPX plan promises as many rows as the decoder reports");
		check (decoder.channelCount () == toybox::chips::opx::kSlots,
			   "and that is the chip's own slot count");
	}

	/** **The decoder's `audible` and the driver's carrier choice are one rule.** The row is drawn
		from the first and the pitch is solved from the second; if they pick different operators,
		the panel names a note the ear does not hear. Both now go through
		`opx::bestCarrierBank` / `opx::isCarrier`, so this walks all sixteen algorithms and asks
		whether the chosen bank is one of the rows the decoder calls audible.
	*/
	void testOpxCarrierAgreesWithAudible (void)
	{
		for (int algorithm = 0; algorithm < 16; ++algorithm)
		{
			// S4 is the only loud operator, so the driver must build the pitch on bank 3 - and
			// bank 3 is a carrier in every four-operator algorithm (kCarriers4 has bit 3 set in
			// all sixteen). The decoder's registers say the same thing, which is the point:
			// one of them reads `tl`, the other reads `audible`, and they must name one bank.
			const uint8_t tl[4] = { 0x7F, 0x7F, 0x7F, 0x00 };
			const bool present[4] = { true, true, true, true };

			Stream stream;
			startOpxFm (stream, 0, (uint8_t) algorithm);

			for (int bank = 0; bank < 4; ++bank)
			{
				writeOpx (stream, 0, (uint8_t) bank, 0x4, 0, tl[bank]);
			}

			toybox::chips::Ymf271Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

			for (const auto& write : stream.writes)
			{
				decoder.write (write);
			}

			const int best = toybox::chips::opx::bestCarrierBank (0, algorithm, tl, present);

			check (best == 3, "the only loud carrier is S4, so the pitch is built on it");
			check (decoder.channelState (3).audible, "and the decoder calls that row audible");

			if (best >= 0)
			{
				check (toybox::chips::opx::isCarrier (0, algorithm, best),
					   "the chosen bank is a carrier of this algorithm");
			}

			// Every row the decoder calls audible must be a carrier, and every silenced carrier
			// must not be - the two halves of the same rule.
			for (int bank = 0; bank < 4; ++bank)
			{
				const bool audible = decoder.channelState (bank).audible;
				const bool carrier = toybox::chips::opx::isCarrier (0, algorithm, bank);

				if (audible)
				{
					check (carrier, "an audible row is a carrier");
				}

				if (carrier && tl[bank] >= 0x7F)
				{
					check (! audible, "a carrier at maximum attenuation is not audible");
				}
			}
		}
	}
}

void runOpxTests (void)
{
	testOpxFmNote ();
	testOpxAlgorithmDecidesTheCarrier ();
	testOpxGroupLevelMutes ();
	testOpxBlockIsAnOctave ();
	testOpxSyncOneCopiesToThePair ();
	testOpxPcmFollowsTheKey ();
	testOpxPcmSampleIsMeasured ();
	testOpxPcmTwelveBitDecodes ();
	testOpxCapturePatch ();
	testOpxSyncOnePairsAreSeparatePatches ();
	testOpxSyncChangeKeepsTheRows ();
	testOpxPcmBanksAreIndependent ();
	testOpxRowNames ();
	testOpxPlanMatchesRows ();
	testOpxCarrierAgreesWithAudible ();
}
