// Small tone generators: HuC6280, SCC (K051649), SAA1099, POKEY, WonderSwan, SN76489, AY8910.

#include <cstdint>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/Ay8910Decoder.h"
#include "chips/HuC6280Decoder.h"
#include "chips/K051649Decoder.h"
#include "chips/PokeyDecoder.h"
#include "chips/Saa1099Decoder.h"
#include "chips/Sn76489Decoder.h"
#include "chips/WswanDecoder.h"

namespace
{
	using namespace toybox::chip_test;

	// ---- HuC6280 (PC Engine) ----

	std::vector<NoteEvent> runC6280 (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::HuC6280Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** Register 0x00 selects the channel, 0x02/0x03 hold its 12-bit divider, 0x04 enables it. */
	void startC6280Note (Stream& stream, uint32_t time, uint8_t channel, int frequency)
	{
		stream.at (time, 0x00, channel);
		stream.at (time, 0x02, (uint8_t) (frequency & 0xFF));
		stream.at (time, 0x03, (uint8_t) ((frequency >> 8) & 0x0F));
		stream.at (time, 0x04, 0x9F);		// enable, volume 31
	}

	void testC6280WaveNote (void)
	{
		Stream stream;
		startC6280Note (stream, 0, 0, 254);		// 3579545 / (32 * 254) = 440.4 Hz

		const auto notes = runC6280 (stream, 22050);

		check (notes.size() == 1, "one wave note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "divider 254 decodes to A4");
		check (notes[0].logicalChannel == 0, "the selected channel is channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::c6280Wave, "the note carries the wave family");
		check (notes[0].velocity == 127, "volume 31 is full velocity");
		check (! notes[0].isDrum, "a wave channel is melodic");
	}

	void testC6280SelectsOneChannel (void)
	{
		Stream stream;
		startC6280Note (stream, 0, 0, 254);		// A4
		startC6280Note (stream, 0, 2, 508);		// 3579545 / (32 * 508) = 220.2 Hz, A3

		const auto notes = runC6280 (stream, 22050);

		check (notes.size() == 2, "two selected channels play two notes");
		if (notes.size() != 2)
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69 && notes[0].logicalChannel == 0,
			   "the first note keeps its own channel");
		check (absoluteNote (notes[1]) == 57 && notes[1].logicalChannel == 2,
			   "the high nibble of the divider reaches channel 2");
	}

	void testC6280NoiseIsADrum (void)
	{
		// channel 4 with noise on; the rate field counts down, so 0x1F is the fastest
		Stream fast;
		fast.at (0, 0x00, 0x04);
		fast.at (0, 0x04, 0x9F);
		fast.at (0, 0x07, 0x9F);

		Stream slow;
		slow.at (0, 0x00, 0x04);
		slow.at (0, 0x04, 0x9F);
		slow.at (0, 0x07, 0x80);

		const auto fastNotes = runC6280 (fast, 22050);
		const auto slowNotes = runC6280 (slow, 22050);

		check (fastNotes.size() == 1 && slowNotes.size() == 1, "one noise hit each");
		if (fastNotes.empty() || slowNotes.empty())
		{
			return;
		}

		check (fastNotes[0].isDrum, "the noise channel is a drum track");
		check (fastNotes[0].logicalChannel == 4, "the noise is channel 4");
		check (absoluteNote (fastNotes[0]) == 38, "the fastest noise lands on the first drum key");
		check (slowNotes[0].note > fastNotes[0].note, "a slower rate lands on a higher drum key");
	}

	void testC6280NoiseOnlyOnTheLastTwoChannels (void)
	{
		// the same register on channel 0: the core ignores it there, so the divider still decides
		Stream stream;
		startC6280Note (stream, 0, 0, 254);
		stream.at (0, 0x07, 0x9F);

		const auto notes = runC6280 (stream, 22050);

		check (notes.size() == 1, "channel 0 stays a tone channel");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69 && ! notes[0].isDrum, "the noise bit does nothing on channel 0");
	}

	/** The row draws the table the driver loaded, at the rate the counter walks it.

		The chip's wavetable is thirty-two steps of five bits, unsigned and centred on 16; the tone is
		that table walked at `clock / f` steps a second, which is why the note divides by `32 * f`.
	*/
	void testC6280WaveTable (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0x00);				// channel 0, still silent
		for (int i = 0; i < 32; ++i)
		{
			stream.at (0, 0x06, (uint8_t) i);	// the table, loaded while the channel is off
		}
		stream.at (0, 0x02, 254);				// A4: 3579545 / (32 * 254) = 440.4 Hz
		stream.at (0, 0x03, 0x00);
		stream.at (0, 0x04, 0x9F);				// key on, volume 31

		toybox::chips::HuC6280Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 32,
			   "the row carries the channel's thirty-two steps");
		check (state.tableWave, "and says it is one cycle, not a recording");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0] + 1.0f) < 1e-6f, "step 0 is the bottom of the range");
			check (std::abs ((*state.wave)[16]) < 1e-6f, "step 16 is the midpoint, not full scale");
			check (std::abs ((*state.wave)[31] - 0.9375f) < 1e-6f,
				   "step 31 is one sixteenth below full scale");
		}

		check (std::abs (state.sampleRate - 3579545.0f / 254.0f) < 1.0f,
			   "and the rate is clock / divider, the counter's own step rate");
	}

	/** Where the next `0x06` write lands: only a silent channel advances the index, and DDA off
		resets it. Copying this is what keeps the row's shape aligned with what the chip plays. */
	void testC6280WaveIndex (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0x00);
		stream.at (0, 0x06, 0x00);				// silent: writes step 0, index -> 1
		stream.at (0, 0x06, 0x00);				// step 1, index -> 2
		stream.at (0, 0x06, 0x00);				// step 2, index -> 3
		stream.at (0, 0x04, 0x9F);				// key on at index 3
		stream.at (0, 0x06, 0x1F);				// keyed: rewrites step 3, does not advance
		stream.at (0, 0x04, 0xC0);				// DDA on
		stream.at (0, 0x04, 0x80);				// DDA off: index back to 0
		stream.at (0, 0x06, 0x00);				// so this writes step 0 again

		toybox::chips::HuC6280Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 32, "the table is still there");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0] + 1.0f) < 1e-6f,
				   "DDA off put the pointer back, so the last write landed on step 0");
			check (std::abs ((*state.wave)[3] - 0.9375f) < 1e-6f,
				   "and the keyed write stayed on the step it was playing");
		}
	}

	/** A channel switched to noise says so, keeps its drum key, and has no table to draw. */
	void testC6280NoiseKind (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0x04);
		stream.at (0, 0x04, 0x9F);
		stream.at (0, 0x07, 0x9F);				// noise on, fastest rate

		toybox::chips::HuC6280Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		check (decoder.channelKind (4) == toybox::chips::ChannelKind::c6280Noise,
			   "channel 4 reports the noise generator, not a table");
		check (decoder.isDrum (4), "and stays a drum track");
		check (decoder.channelState (4).wave == nullptr, "with nothing for the row to draw as a table");
		check (decoder.channelKind (0) == toybox::chips::ChannelKind::c6280Wave,
			   "the other channels keep their wave kind");
	}

	/** One SCC access as the loader hands it over: the latch (register number) on the even offset,
		then the data on the odd one. `block` is the VGM port: 0/4 wave, 1 frequency, 2 volume, 3 key. */
	void sccWrite (Stream& stream, uint32_t time, int block, uint8_t reg, uint8_t value)
	{
		stream.at (time, (uint8_t) ((block << 1) | 0), reg);
		stream.at (time, (uint8_t) ((block << 1) | 1), value);
	}

	/** The row draws the channel's waveform RAM: thirty-two signed bytes walked at
		`2 * clock / (f + 1)` steps a second. */
	void testSccWaveTable (void)
	{
		constexpr uint32_t clock = 1789772;		// the MSX SCC clock these files carry

		Stream stream;
		for (int i = 0; i < 32; ++i)
		{
			sccWrite (stream, 0, 0, (uint8_t) i, (uint8_t) (i * 8 - 128));	// -128 .. +120
		}
		sccWrite (stream, 0, 1, 0x00, 254);		// ch0 frequency low
		sccWrite (stream, 0, 1, 0x01, 0x00);	// high nibble
		sccWrite (stream, 0, 2, 0x00, 0x0F);	// volume 15
		sccWrite (stream, 0, 3, 0x00, 0x01);	// key on channel 0

		toybox::chips::K051649Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0, 0, 0.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 32,
			   "the SCC row carries the channel's thirty-two steps");
		check (state.tableWave, "and says it is one cycle, not a recording");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0] + 1.0f) < 1e-6f, "signed 0x80 is the bottom of the range");
			check (std::abs ((*state.wave)[16]) < 1e-6f, "0x00 is the midpoint");
			check (std::abs ((*state.wave)[31] - 0.9375f) < 1e-6f, "0x78 is just below full scale");
		}

		check (std::abs (state.sampleRate - (float) (2.0 * clock / 255.0)) < 2.0f,
			   "and the rate is two clocks per step, the counter's own step rate");
	}

	/** SCC mode shares one table between channels 3 and 4: one write lands in both, whichever of the
		two waveform ports it arrived on. */
	void testSccSharedChannelFour (void)
	{
		Stream stream;
		sccWrite (stream, 0, 0, 0x60, 0x40);		// channel 3/4 table, step 0
		sccWrite (stream, 0, 4, 0x80, 0x80);		// the SCC+ half, still shared in SCC mode

		toybox::chips::K051649Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789772, 44100.0, 0, 0.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto three = decoder.channelState (3);
		const auto four = decoder.channelState (4);

		check (three.wave != nullptr && four.wave != nullptr, "both shared channels have a table");
		check (three.wave == four.wave, "SCC mode draws channels 3 and 4 from the same bytes");
		check (three.wave != nullptr && std::abs ((*three.wave)[0] + 1.0f) < 1e-6f,
			   "the second write overwrote step 0 for both");
	}

	/** SCC+ gives channel 4 its own half, so the two channels stop sharing. */
	void testSccPlusKeepsChannelFourSeparate (void)
	{
		Stream stream;
		sccWrite (stream, 0, 0, 0x60, 0x40);		// channel 3, step 0
		sccWrite (stream, 0, 0, 0x80, 0x80);		// channel 4, step 0 in SCC+ layout

		toybox::chips::K051649Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789772, 44100.0, 1, 0.0 });	// flags bit 0 = SCC+

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto three = decoder.channelState (3);
		const auto four = decoder.channelState (4);

		check (three.wave != nullptr && four.wave != nullptr, "both channels have a table");
		check (three.wave != four.wave, "SCC+ keeps channel 4's table apart from channel 3's");
		check (three.wave != nullptr && std::abs ((*three.wave)[0] - 0.5f) < 1e-6f,
			   "channel 3 keeps its own step 0");
		check (four.wave != nullptr && std::abs ((*four.wave)[0] + 1.0f) < 1e-6f,
			   "and channel 4 keeps the byte written at 0x80");
	}

	// ---- K051649 / SCC ----

	std::vector<NoteEvent> runScc (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::K051649Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** Every SCC access is a latch (even offset) and then a value (the offset after it). */
	void setSccRegister (Stream& stream, uint32_t time, uint8_t group, uint8_t latch,
						 uint8_t value)
	{
		stream.at (time, (uint8_t) (group * 2), latch);
		stream.at (time, (uint8_t) (group * 2 + 1), value);
	}

	void testSccWaveNote (void)
	{
		Stream stream;
		setSccRegister (stream, 0, 0x02, 0x00, 0x0F);		// volume 15 on channel 0
		setSccRegister (stream, 0, 0x01, 0x00, 0xFC);		// divider low: 0xFC = 252
		setSccRegister (stream, 0, 0x01, 0x01, 0x01);		// divider high: 0x1FC = 508
		setSccRegister (stream, 0, 0x03, 0x00, 0x01);		// key on channel 0

		const auto notes = runScc (stream, 22050);

		check (notes.size() == 1, "the key mask starts one note");
		if (notes.empty())
		{
			return;
		}

		// 3579545 / (16 * 509) = 439.5 Hz
		check (absoluteNote (notes[0]) == 69, "divider 508 is A4");
		check (notes[0].logicalChannel == 0, "the latch selected channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::sccWave, "the note carries the wave family");
		check (notes[0].velocity == 127, "volume 15 is full velocity");
	}

	void testSccKeyMaskEndsTheNote (void)
	{
		Stream stream;
		setSccRegister (stream, 0, 0x02, 0x00, 0x0F);
		setSccRegister (stream, 0, 0x01, 0x00, 0xFC);
		setSccRegister (stream, 0, 0x01, 0x01, 0x01);
		setSccRegister (stream, 0, 0x03, 0x00, 0x01);
		setSccRegister (stream, 22050, 0x03, 0x00, 0x00);	// key off

		const auto notes = runScc (stream, 44100);

		check (notes.size() == 1, "the key mask, not a timer, ends the note");
		if (notes.empty())
		{
			return;
		}

		check (distance (notes[0].endSample, 22050) <= 128, "the note ends with the key off");
	}

	void testSccLatchPicksTheChannel (void)
	{
		Stream stream;
		setSccRegister (stream, 0, 0x02, 0x01, 0x0F);		// volume 15 on channel 1
		setSccRegister (stream, 0, 0x01, 0x02, 0xFE);		// channel 1, low byte 254
		setSccRegister (stream, 0, 0x01, 0x03, 0x00);		// channel 1, high nibble 0
		setSccRegister (stream, 0, 0x03, 0x00, 0x02);		// key on channel 1

		const auto notes = runScc (stream, 22050);

		check (notes.size() == 1, "one note from the other channel");
		if (notes.empty())
		{
			return;
		}

		// 3579545 / (16 * 255) = 877.3 Hz
		check (absoluteNote (notes[0]) == 81, "divider 254 is A5");
		check (notes[0].logicalChannel == 1, "the frequency latch selected channel 1");
	}

	void testSccSilentWithoutVolume (void)
	{
		Stream stream;
		setSccRegister (stream, 0, 0x01, 0x00, 0xFC);
		setSccRegister (stream, 0, 0x01, 0x01, 0x01);
		setSccRegister (stream, 0, 0x03, 0x00, 0x01);		// key on, volume still 0

		check (runScc (stream, 22050).empty(), "a keyed channel at volume 0 makes no note");
	}

	// ---- SAA1099 ----

	std::vector<NoteEvent> runSaa (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::Saa1099Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	void testSaaSquareNote (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFF);			// amplitude: both sides 15
		stream.at (0, 0x08, 227);			// frequency 227 at octave 3
		stream.at (0, 0x10, 0x33);			// octave 3 for both channels of the pair
		stream.at (0, 0x14, 0x01);			// tone on channel 0
		stream.at (0, 0x1C, 0x01);			// the chip-wide enable

		const auto notes = runSaa (stream, 22050);

		check (notes.size() == 1, "one square note");
		if (notes.empty())
		{
			return;
		}

		// 8000000 * 8 / (512 * (511 - 227)) = 440.1 Hz
		check (absoluteNote (notes[0]) == 69, "octave 3 and frequency 227 are A4");
		check (notes[0].logicalChannel == 0, "the note is on channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::saaSquare, "the note carries the SAA family");
		check (notes[0].velocity == 127, "amplitude 15 is full velocity");
		check (! notes[0].isDrum, "a tone channel is melodic");
	}

	void testSaaOctaveIsAnOctave (void)
	{
		Stream low;
		low.at (0, 0x00, 0xFF);
		low.at (0, 0x08, 227);
		low.at (0, 0x10, 0x33);
		low.at (0, 0x14, 0x01);
		low.at (0, 0x1C, 0x01);

		Stream high = low;
		high.writes[2].value = 0x44;		// octave 4

		const auto lowNotes = runSaa (low, 22050);
		const auto highNotes = runSaa (high, 22050);

		check (lowNotes.size() == 1 && highNotes.size() == 1, "one note each");
		if (lowNotes.empty() || highNotes.empty())
		{
			return;
		}

		check (highNotes[0].note == lowNotes[0].note + 12, "one octave up doubles the pitch");
	}

	void testSaaNeedsTheChipEnable (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFF);
		stream.at (0, 0x08, 227);
		stream.at (0, 0x10, 0x33);
		stream.at (0, 0x14, 0x01);			// everything but register 0x1C

		check (runSaa (stream, 22050).empty(), "a disabled chip is silent");
	}

	void testSaaNoiseOnlyChannelIsADrum (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFF);
		stream.at (0, 0x15, 0x01);			// noise on channel 0
		stream.at (0, 0x16, 0x00);			// both noise generators on their fastest rate
		stream.at (0, 0x1C, 0x01);

		const auto notes = runSaa (stream, 22050);

		check (notes.size() == 1, "noise alone still carries a note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].isDrum, "a noise-only channel is a drum track");
		check (absoluteNote (notes[0]) == 38, "the fastest noise generator lands on the first drum key");
	}

	void testSaaNoiseRatePicksTheDrumKey (void)
	{
		Stream slow;
		slow.at (0, 0x00, 0xFF);
		slow.at (0, 0x15, 0x01);
		slow.at (0, 0x16, 0x02);			// generator 0 at its slowest rate
		slow.at (0, 0x1C, 0x01);

		const auto notes = runSaa (slow, 22050);

		check (notes.size() == 1, "one drum hit");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 42, "a slower generator lands on a higher drum key");
	}

	// ---- POKEY ----

	std::vector<NoteEvent> runPokey (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::PokeyDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789772, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	void testPokeySquareNote (void)
	{
		Stream stream;
		stream.at (0, 0x00, 72);			// AUDF1: divider 73
		stream.at (0, 0x01, 0x0F);			// AUDC1: distortion 0, volume 15

		const auto notes = runPokey (stream, 22050);

		check (notes.size() == 1, "one divider note");
		if (notes.empty())
		{
			return;
		}

		// (1789772 / 28) / (2 * 73) = 437.8 Hz
		check (absoluteNote (notes[0]) == 69, "divider 72 in the 64 kHz mode is A4");
		check (notes[0].logicalChannel == 0, "the note is on channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::pokeySquare, "the note carries the POKEY family");
		check (notes[0].velocity == 127, "volume 15 is full velocity");
	}

	void testPokeyClockModeChangesThePitch (void)
	{
		Stream fast;
		fast.at (0, 0x00, 72);
		fast.at (0, 0x01, 0x0F);

		Stream slow = fast;
		slow.at (0, 0x08, 0x01);			// AUDCTL: 15 kHz base clock

		const auto fastNotes = runPokey (fast, 22050);
		const auto slowNotes = runPokey (slow, 22050);

		check (fastNotes.size() == 1 && slowNotes.size() == 1, "one note each");
		if (fastNotes.empty() || slowNotes.empty())
		{
			return;
		}

		// 114 / 28 is two octaves and a bit: the same divider lands far lower
		check (slowNotes[0].note < fastNotes[0].note - 12, "the 15 kHz clock lowers the pitch");
	}

	void testPokeyJoinedPairIsOneVoice (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0x00);			// AUDF1 low byte 0
		stream.at (0, 0x01, 0x0F);			// AUDC1 volume 15
		stream.at (0, 0x02, 0x01);			// AUDF2 high byte 1
		stream.at (0, 0x08, 0x10);			// AUDCTL: join channels 1 and 2

		const auto notes = runPokey (stream, 22050);

		check (notes.size() == 1, "a joined pair is one voice");
		if (notes.empty())
		{
			return;
		}

		// 16-bit divider 0x100 + 1; 63920 / (2 * 257) = 124.4 Hz
		check (notes[0].logicalChannel == 0, "the pair reports on its low channel");
		check (absoluteNote (notes[0]) == 47, "the 16-bit divider is B2");
	}

	void testPokeyVolumeOnlyIsSilent (void)
	{
		Stream stream;
		stream.at (0, 0x00, 72);
		stream.at (0, 0x01, 0x1F);			// AUDC1 bit 4: a DC level, not a tone

		check (runPokey (stream, 22050).empty(), "volume-only mode makes no note");
	}

	// ---- WonderSwan ----

	std::vector<NoteEvent> runWswan (const Stream& stream, uint32_t totalSamples,
									 uint32_t clock = 3072000)
	{
		toybox::chips::WswanDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	void testWswanWaveNote (void)
	{
		Stream stream;
		stream.at (0, 0x80, 0x26);			// channel 0 divider 1830
		stream.at (0, 0x81, 0x07);
		stream.at (0, 0x88, 0xFF);			// full volume on both sides
		stream.at (0, 0x90, 0x01);			// channel 0 on

		const auto notes = runWswan (stream, 22050);

		check (notes.size() == 1, "one WonderSwan wave note");
		if (notes.empty())
		{
			return;
		}

		// 3072000 / (32 * (2048 - 1830)) = 440.4 Hz
		check (absoluteNote (notes[0]) == 69, "divider 1830 is A4");
		check (notes[0].logicalChannel == 0, "the note is on channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::wsWave,
			   "the note carries the WonderSwan family");
		check (notes[0].velocity == 127, "volume 15 is full velocity");

		const auto fallback = runWswan (stream, 22050, 0);
		check (fallback.size() == 1 && absoluteNote (fallback[0]) == 69,
			   "a header without a clock falls back to 3.072 MHz");
	}

	void testWswanEnableBitEndsTheNote (void)
	{
		Stream stream;
		stream.at (0, 0x80, 0x26);
		stream.at (0, 0x81, 0x07);
		stream.at (0, 0x88, 0xFF);
		stream.at (0, 0x90, 0x01);
		stream.at (11025, 0x90, 0x00);		// clear the enable bit: no key-off register exists

		const auto notes = runWswan (stream, 22050);

		check (notes.size() == 1, "clearing the enable bit ends the note");
		if (notes.empty())
		{
			return;
		}

		// the extractor polls every 64 samples, so the end lands on the next poll
		check (notes[0].endSample >= 11025 && notes[0].endSample <= 11089,
			   "the note ends where the bit was cleared");
	}

	void testWswanSilentWithoutVolume (void)
	{
		Stream stream;
		stream.at (0, 0x80, 0x26);
		stream.at (0, 0x81, 0x07);
		stream.at (0, 0x88, 0x00);			// volume 0
		stream.at (0, 0x90, 0x01);

		check (runWswan (stream, 22050).empty(), "volume 0 makes no note");
	}

	void testWswanNoiseIsADrum (void)
	{
		Stream stream;
		stream.at (0, 0x86, 0x00);			// channel 3 divider 0: the slowest noise rate
		stream.at (0, 0x87, 0x00);
		stream.at (0, 0x8B, 0xFF);
		stream.at (0, 0x90, 0x88);			// channel 3 on, noise on

		const auto notes = runWswan (stream, 22050);

		check (notes.size() == 1, "the noise generator makes one drum note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 38, "the slowest noise rate is the base drum key");
		check (notes[0].isDrum, "the noise channel is a drum");
		check (notes[0].channelKind == toybox::chips::ChannelKind::wsNoise,
			   "the note carries the noise family");

		Stream stopped;
		stopped.at (0, 0x86, 0xFF);			// 0xFFFF: the core stops the LFSR too
		stopped.at (0, 0x87, 0xFF);
		stopped.at (0, 0x8B, 0xFF);
		stopped.at (0, 0x90, 0x88);

		check (runWswan (stopped, 22050).empty(), "a stopped noise divider is silent");
	}

	void testWswanNoiseRatePicksTheDrumKey (void)
	{
		Stream slow;
		slow.at (0, 0x86, 0x00);
		slow.at (0, 0x87, 0x00);
		slow.at (0, 0x8B, 0xFF);
		slow.at (0, 0x90, 0x88);

		Stream fast = slow;
		fast.at (0, 0x86, 0xFF);			// channel 3 divider 2047: the fastest rate
		fast.at (0, 0x87, 0x07);

		const auto slowNotes = runWswan (slow, 22050);
		const auto fastNotes = runWswan (fast, 22050);

		check (slowNotes.size() == 1 && fastNotes.size() == 1, "one drum note each");
		if (slowNotes.empty() || fastNotes.empty())
		{
			return;
		}

		check (fastNotes[0].note > slowNotes[0].note + 12, "a faster generator lands on a higher key");
	}

	void testWswanSweepMovesThePitch (void)
	{
		Stream stream;
		stream.at (0, 0x84, 0x26);			// channel 2 divider 1830 = A4
		stream.at (0, 0x85, 0x07);
		stream.at (0, 0x8A, 0xFF);
		stream.at (0, 0x8C, 0xFF);			// sweep step -1
		stream.at (0, 0x8D, 0x00);			// one step every 8192 clocks (~118 samples)
		stream.at (0, 0x90, 0x44);			// channel 2 on, sweep on

		const auto notes = runWswan (stream, 22050);

		check (notes.size() > 2, "a running sweep walks the pitch down through several notes");
		if (notes.size() < 2)
		{
			return;
		}

		check (notes.back().note < notes.front().note - 6, "a negative step lowers the pitch");
	}

	void testWswanVoiceIsAOneShot (void)
	{
		Stream stream;
		stream.at (0, 0x94, 0xFF);			// PCM volume 12/12
		stream.at (0, 0x90, 0x22);			// channel 1 on, voice mode
		stream.at (441, 0x89, 0x80);		// a sound DMA byte

		const auto notes = runWswan (stream, 22050);

		check (notes.size() == 1, "the DMA stream is one trigger, not one note per byte");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 60, "the voice is a C4 marker");
		check (notes[0].endSample <= 4480, "the marker lasts about 100 ms");
		check (notes[0].channelKind == toybox::chips::ChannelKind::adpcmDrum, "the voice is a sample");
	}

	/** **A WonderSwan table lives in RAM, not in a register.** `0x8F` names the base in 64-byte
	units, the four tables sit sixteen bytes apart, and `0xC6` uploads one byte at a time. Two
	4-bit samples share a byte with the **low** nibble first, and a step is `(nibble - 8) / 8`. */
	void testWswanWaveTable (void)
	{
		toybox::chips::WswanDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3072000, 44100.0 });

		const auto memory = [] (uint16_t address, uint8_t value)
		{
			toybox::chips::RegisterWrite write;
			write.isMemory = true;			// a RAM byte, not a register with the same number
			write.port = (uint8_t) (address >> 8);
			write.reg = (uint8_t) (address & 0xFF);
			write.value = value;
			return write;
		};

		// Channel 0's table: low nibble 15, high nibble 0 - so step 0 is the top of the range and
		// step 1 the bottom, which is the pair that tells the nibble order apart.
		for (int i = 0; i < 16; ++i)
		{
			decoder.write (memory ((uint16_t) (0xC00 + i), (uint8_t) (15 | (i << 4))));
		}

		decoder.write (memory (0xC10, 0xFF));	// channel 1's first byte, for the +0x10 stride

		toybox::chips::RegisterWrite write;
		write.reg = 0x8F;
		write.value = 0x30;						// 0x30 << 6 = 0xC00
		decoder.write (write);

		write.reg = 0x80;						// channel 0 pitch: 2048 - 1024 clocks a step
		write.value = 0x00;
		decoder.write (write);
		write.reg = 0x81;
		write.value = 0x04;
		decoder.write (write);

		write.reg = 0x88;						// channel 0 volume, both sides
		write.value = 0x77;
		decoder.write (write);

		write.reg = 0x90;						// channel 0 on
		write.value = 0x01;
		decoder.write (write);

		const auto first = decoder.channelState (0);
		const auto second = decoder.channelState (1);

		check (first.wave != nullptr && first.wave->size () == 32,
			   "the row carries the channel's thirty-two steps");
		check (first.tableWave, "and says it is one cycle, not a recording");

		if (first.wave != nullptr && first.wave->size () == 32)
		{
			check (std::abs ((*first.wave)[0] - 0.875f) < 1e-6f,
				   "an even step takes the low nibble");
			check (std::abs ((*first.wave)[1] + 1.0f) < 1e-6f,
				   "an odd step takes the high one - the pair is what pins the order");
			check (std::abs ((*first.wave)[2] - 0.875f) < 1e-6f,
				   "and the next byte starts the pair over");
		}

		check (std::abs (first.sampleRate - 3000.0f) < 1.0f,
			   "the rate is clock / (2048 - f), the counter's own step rate");
		check (second.wave != nullptr && std::abs ((*second.wave)[0] - 0.875f) < 1e-6f,
			   "channel 1 reads its own sixteen bytes, 0x10 after channel 0's");
	}

	/** `0x0082` is a byte of RAM; `0x82` is channel 1's pitch low byte. The space flag is the only
		thing that tells them apart - without it, uploading a table at a low address would retune a
		channel instead of loading a shape. */
	void testWswanMemoryIsNotARegister (void)
	{
		toybox::chips::WswanDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3072000, 44100.0 });

		Stream stream;
		stream.at (0, 0x82, 0x00);
		stream.at (0, 0x83, 0x04);			// channel 1: 1024 clocks a step
		stream.at (0, 0x89, 0x77);			// channel 1 volume
		stream.at (0, 0x90, 0x02);			// channel 1 on

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		check (decoder.channelState (1).period == 1024, "the pitch is set");

		toybox::chips::RegisterWrite ram;
		ram.isMemory = true;
		ram.port = 0x00;
		ram.reg = 0x82;
		ram.value = 0xFF;
		decoder.write (ram);

		check (decoder.channelState (1).period == 1024,
			   "a RAM byte at 0x0082 is not the pitch register it shares a number with");
	}

	// ---- SN76489 ----

	std::vector<NoteEvent> runSn (const Stream& stream, uint32_t totalSamples,
								  uint32_t clock = 3579545)
	{
		toybox::chips::Sn76489Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** Channel 0, divider 254: 3579545 / (32 * 254) = 440 Hz. */
	void testSnToneNote (void)
	{
		Stream stream;
		stream.at (0, 0x8E, 0x00);			// latch: channel 0, tone, low nibble 0xE
		stream.at (0, 0x0F, 0x00);			// high six bits: divider 0x0FE
		stream.at (0, 0x90, 0x00);			// channel 0, volume: attenuation 0
		stream.at (22050, 0x9F, 0x00);		// attenuation 15 ends the note

		const auto notes = runSn (stream, 44100);

		check (notes.size() == 1, "one SN76489 tone in, one note out");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "SN76489 divider 254 decodes to A4");
		check (notes[0].logicalChannel == 0, "SN76489 channel 0 is its own track");
		check (distance (notes[0].endSample, 22050) <= 64, "attenuation 15 ends the note");
	}

	/** The divider is written in two bytes; a lone latch byte must not be read as a whole
		divider, or the second write would shorten the note by an octave instead. */
	void testSnDividerNeedsBothBytes (void)
	{
		Stream stream;
		stream.at (0, 0xAE, 0x00);			// channel 1, tone, low nibble 0xE
		stream.at (0, 0x0F, 0x00);			// high six bits: divider 0x0FE
		stream.at (0, 0xB0, 0x00);			// channel 1 volume

		const auto notes = runSn (stream, 22050);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "the high divider byte belongs to the latch channel");
		check (notes.size() == 1 && notes[0].logicalChannel == 1,
			   "SN76489 channel 1 is its own track");
	}

	/** The noise generator has no pitch: its mode picks a GM drum key. */
	void testSnNoiseIsADrum (void)
	{
		Stream stream;
		stream.at (0, 0xE4, 0x00);			// channel 3: noise, white, rate 0
		stream.at (0, 0xF0, 0x00);			// channel 3 volume

		const auto notes = runSn (stream, 22050);

		check (notes.size() == 1, "one SN76489 noise mode in, one drum note out");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].note >= 35 && notes[0].note <= 81, "the noise mode lands on a drum key");
		check (notes[0].isDrum, "SN76489 channel 3 is a drum track");
		check (notes[0].channelKind == toybox::chips::ChannelKind::sn76489Noise, "the noise has its own family");
	}

	/** Sega parts stop at divider 0 instead of folding it to 0x400, so it must be silence. */
	void testSnZeroDividerIsSilent (void)
	{
		Stream stream;
		stream.at (0, 0x80, 0x00);			// divider low nibble 0
		stream.at (0, 0x00, 0x00);			// divider high bits 0
		stream.at (0, 0x90, 0x00);			// volume

		check (runSn (stream, 22050).empty(), "SN76489 divider 0 is silent");
	}

	// ---- AY-3-8910 ----

	std::vector<NoteEvent> runAy (const Stream& stream, uint32_t totalSamples,
								  uint32_t clock = 1789773)
	{
		toybox::chips::Ay8910Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** Channel A, divider 254: 1789773 / (16 * 254) = 440 Hz. */
	void testAyToneNote (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFE);			// tone period low
		stream.at (0, 0x01, 0x00);			// tone period high, 12 bits
		stream.at (0, 0x07, 0x3E);			// tone A on, everything else off
		stream.at (0, 0x08, 0x0F);			// channel A amplitude 15

		const auto notes = runAy (stream, 22050);

		check (notes.size() == 1, "one AY tone in, one note out");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "AY divider 254 decodes to A4");
		check (notes[0].logicalChannel == 0, "AY channel A is its own track");
		check (notes[0].channelKind == toybox::chips::ChannelKind::aySquare, "the AY square has its own family");
	}

	/** A set mixer bit disables the tone: the register is an enable mask, not a volume. */
	void testAyMixerBitEndsTheNote (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFE);
		stream.at (0, 0x01, 0x00);
		stream.at (0, 0x07, 0x3E);
		stream.at (0, 0x08, 0x0F);
		stream.at (11025, 0x07, 0x3F);		// disable tone A

		const auto notes = runAy (stream, 22050);

		check (notes.size() == 1 && distance (notes[0].endSample, 11025) <= 64,
			   "setting the mixer bit ends the note");
	}

	void testAySilentAmplitude (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFE);
		stream.at (0, 0x01, 0x00);
		stream.at (0, 0x07, 0x3E);
		stream.at (0, 0x08, 0x00);			// amplitude 0

		check (runAy (stream, 22050).empty(), "AY amplitude 0 is silent");
	}
}

void runPsgTests (void)
{
	testC6280WaveNote ();
	testC6280SelectsOneChannel ();
	testC6280NoiseIsADrum ();
	testC6280NoiseOnlyOnTheLastTwoChannels ();
	testC6280WaveTable ();
	testC6280WaveIndex ();
	testC6280NoiseKind ();
	testSccWaveTable ();
	testSccSharedChannelFour ();
	testSccPlusKeepsChannelFourSeparate ();
	testSccWaveNote ();
	testSccKeyMaskEndsTheNote ();
	testSccLatchPicksTheChannel ();
	testSccSilentWithoutVolume ();
	testSaaSquareNote ();
	testSaaOctaveIsAnOctave ();
	testSaaNeedsTheChipEnable ();
	testSaaNoiseOnlyChannelIsADrum ();
	testSaaNoiseRatePicksTheDrumKey ();
	testPokeySquareNote ();
	testPokeyClockModeChangesThePitch ();
	testPokeyJoinedPairIsOneVoice ();
	testPokeyVolumeOnlyIsSilent ();
	testWswanWaveNote ();
	testWswanEnableBitEndsTheNote ();
	testWswanSilentWithoutVolume ();
	testWswanNoiseIsADrum ();
	testWswanNoiseRatePicksTheDrumKey ();
	testWswanSweepMovesThePitch ();
	testWswanVoiceIsAOneShot ();
	testWswanWaveTable ();
	testWswanMemoryIsNotARegister ();
	testSnToneNote ();
	testSnDividerNeedsBothBytes ();
	testSnNoiseIsADrum ();
	testSnZeroDividerIsSilent ();
	testAyToneNote ();
	testAyMixerBitEndsTheNote ();
	testAySilentAmplitude ();
}
