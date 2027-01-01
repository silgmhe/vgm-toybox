// GYM loader tests: GYMX/raw containers, zlib streams, frame timing, the A0-AF frequency patch,
// the 0x2A PCM spread and DAC-enable gating, and the DAC table built from stream bytes.
// No libvgm here - the loader is pure format code, so it runs with the chip tests.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include <zlib.h>

#include "ChipDecoderTestSupport.h"

#include "backends/libvgm/Ym2612DacSampler.h"
#include "backends/libvgm/Ym2612DacSamples.h"
#include "formats/gym/GymCommandReader.h"
#include "formats/gym/GymSongLoader.h"
#include "midi/SongIr.h"

namespace
{
	using namespace toybox::chip_test;
	using toybox::formats::gym::GymCommand;
	using toybox::formats::gym::GymCommandReader;
	using toybox::formats::gym::GymSongLoader;
	using toybox::midi::ChipKind;
	using toybox::midi::SongIr;

	constexpr std::size_t kGymxHeaderSize = 0x1AC;

	void put32 (std::vector<uint8_t>& image, std::size_t offset, uint32_t value)
	{
		if (image.size() < offset + 4)
		{
			image.resize (offset + 4, 0);
		}

		image[offset] = (uint8_t) (value & 0xFF);
		image[offset + 1] = (uint8_t) ((value >> 8) & 0xFF);
		image[offset + 2] = (uint8_t) ((value >> 16) & 0xFF);
		image[offset + 3] = (uint8_t) ((value >> 24) & 0xFF);
	}

	std::vector<uint8_t> gymxHeader (uint32_t uncompressedSize = 0)
	{
		std::vector<uint8_t> image (kGymxHeaderSize, 0);
		const char magic[] = "GYMX";
		std::memcpy (image.data(), magic, 4);
		put32 (image, 0x1A8, uncompressedSize);
		return image;
	}

	std::vector<uint8_t> gymx (std::initializer_list<uint8_t> commands)
	{
		std::vector<uint8_t> image = gymxHeader();
		image.insert (image.end(), commands.begin(), commands.end());
		return image;
	}

	struct Loaded
	{
		bool ok = false;
		SongIr ir;
		std::string error;
	};

	Loaded load (const std::vector<uint8_t>& image)
	{
		Loaded result;
		GymSongLoader loader;
		result.ok = loader.load (image.data(), image.size(), result.ir, result.error);
		return result;
	}

	/** The register writes in the order the loader emitted them, which is also their vector order
		and streamOrder order. */
	struct Emitted
	{
		uint32_t time = 0;
		uint32_t device = 0;
		uint8_t port = 0;
		uint8_t reg = 0;
		uint8_t value = 0;
		bool fromStream = false;
	};

	std::vector<Emitted> emitted (const SongIr& ir)
	{
		std::vector<Emitted> out;
		out.reserve (ir.writes.size());
		for (const auto& write : ir.writes)
		{
			out.push_back (Emitted { write.sampleTime, write.deviceId, write.port, write.reg,
									 (uint8_t) write.value, write.fromStream });
		}
		return out;
	}

	std::vector<Emitted> pcmWrites (const SongIr& ir)
	{
		std::vector<Emitted> out;
		for (const auto& write : emitted (ir))
		{
			if (write.device == 0 && write.port == 0 && write.reg == 0x2A)
			{
				out.push_back (write);
			}
		}
		return out;
	}

	// --- container / raw heuristic -------------------------------------------------------------

	void testGymContainer (void)
	{
		{
			// GYMX header + a wait and one write; header layout is fixed at 0x1AC.
			const auto image = gymx ({ 0x00, 0x01, 0x2B, 0x80 });
			GymCommandReader reader (image.data(), image.size());
			check (reader.isValid(), "a GYMX image with a complete header is valid");
			check (reader.waitFrames() == 0u, "before reading, no waits have passed");

			GymCommand command;
			check (reader.next (command) && command.kind == GymCommand::Kind::wait
					   && command.frame == 0u,
				   "0x00 is a wait at frame 0");
			check (reader.next (command) && command.kind == GymCommand::Kind::ymWrite
					   && command.port == 0 && command.reg == 0x2B && command.data == 0x80
					   && command.frame == 1u,
				   "the command after a wait is on frame 1");
			check (! reader.next (command), "the stream ends after its last command");
			check (reader.isValid() && reader.waitFrames() == 1u, "one wait was counted");
		}

		{
			auto image = gymxHeader();
			image.resize (0x1AA);
			const auto result = load (image);
			check (! result.ok, "a GYMX header shorter than 0x1AC is rejected");
			check (result.error == "truncated GYMX header", "and names the short header");
		}

		{
			// Raw command streams have no header; libvgm accepts them through CheckRawGYMFile's
			// heuristic, so the same stream must load here.
			const std::vector<uint8_t> raw { 0x00, 0x01, 0x2B, 0x80, 0x00, 0x03, 0x9F };
			const auto result = load (raw);
			check (result.ok, "a raw GYM command stream passes CheckRawGYMFile's rules");
			check (result.ir.writes.size() == 2u, "and yields its YM and PSG writes");
		}

		{
			// Leading waits are legal in a raw stream (CheckRawGYMFile skips them first).
			const std::vector<uint8_t> raw { 0x00, 0x00, 0x01, 0x2B, 0x80 };
			const auto result = load (raw);
			check (result.ok && result.ir.totalTicks == 2u * 735u,
				   "leading 0x00 waits stay waits in a raw stream");
		}

		{
			const std::vector<uint8_t> mag { 'G', 'Y', 'M', 0x00, 0x01, 0x2B, 0x80 };
			const auto result = load (mag);
			check (! result.ok && result.error == "not a GYM stream",
				   "a GYM\\0 magic header is not a container libvgm opens");
		}

		{
			const std::vector<uint8_t> zeros (16, 0);
			check (! load (zeros).ok, "an all-zero raw stream is not a GYM");
		}

		{
			// PlayerCanLoadFile reads only the first 0x200 bytes before CheckRawGYMFile
			// (gymplayer.cpp:90-96; DataLoader_GetSize is the bytes loaded so far), so libvgm
			// accepts a raw stream whose tail lies outside that window even when the heuristic
			// would reject a byte there. DoCommand still parses the tail, so the loader must too.
			std::vector<uint8_t> raw (0x200, 0x00);
			raw[0] = 0x01;
			raw[1] = 0x2B;
			raw[2] = 0x80;
			raw.push_back (0x03);
			raw.push_back (0x3F);		// PSG data byte with no latch in front of it
			const auto result = load (raw);
			check (result.ok, "a raw stream is checked over libvgm's 0x200-byte heuristic window");
			const auto writes = emitted (result.ir);
			check (writes.size() == 2u && writes[1].device == 1 && writes[1].reg == 0x3F
					   && writes[1].value == 0x3F && writes[1].time == 509u * 735u,
				   "bytes past the window still parse as their DoCommand commands");
		}

		{
			const auto result = load ({ 0x01 });
			check (! result.ok && result.error == "truncated GYM header",
				   "an image shorter than four bytes is rejected as a truncated header");
		}

		{
			// YM port 0 registers start at 0x21 in the raw heuristic, port 1 at 0x30, and neither
			// reaches 0xB8 (gymplayer.cpp:137-145).
			const std::vector<uint8_t> lowPort0 { 0x01, 0x20, 0x00 };
			const std::vector<uint8_t> lowPort1 { 0x02, 0x2F, 0x00 };
			const std::vector<uint8_t> high { 0x01, 0xB8, 0x00 };
			check (! load (lowPort0).ok, "raw port-0 register below 0x21 is rejected");
			check (! load (lowPort1).ok, "raw port-1 register below 0x30 is rejected");
			check (! load (high).ok, "raw register 0xB8 or above is rejected");
		}

		{
			// A PSG frequency latch must be followed by a data byte below 0x40; a bare data byte
			// with no pending latch is invalid. Each PSG byte is its own 0x03 command.
			const std::vector<uint8_t> validPsg { 0x03, 0x8E, 0x03, 0x0F };
			const std::vector<uint8_t> badPsg { 0x03, 0x3F };
			check (load (validPsg).ok, "a raw PSG latch and its data byte pass the heuristic");
			check (! load (badPsg).ok, "a raw PSG data byte without a latch is rejected");
		}
	}

	// --- commands / unknown bytes / truncation -------------------------------------------------

	void testGymCommands (void)
	{
		{
			// Stage Clear.gym's shape: unknown bytes are consumed one at a time and the stream
			// continues with the command that follows them.
			const auto image = gymx ({ 0x2A, 0x80, 0x01, 0x2B, 0x80, 0x00 });
			GymCommandReader reader (image.data(), image.size());
			check (reader.isValid(), "unknown command bytes do not invalidate a GYMX stream");

			GymCommand command;
			check (reader.next (command) && command.kind == GymCommand::Kind::ignored
					   && command.data == 0x2A,
				   "the first unknown byte is reported as ignored");
			check (reader.next (command) && command.kind == GymCommand::Kind::ignored
					   && command.data == 0x80,
				   "the second unknown byte is also one ignored command");
			check (reader.next (command) && command.kind == GymCommand::Kind::ymWrite
					   && command.reg == 0x2B && command.data == 0x80,
				   "the next known command parses normally");

			const auto result = load (image);
			check (result.ok && result.ir.writes.size() == 1u,
				   "the loader emits only the known write for that stream");
		}

		{
			const auto image = gymx ({ 0x01, 0x2A });
			Loaded result;
			GymSongLoader loader;
			result.ok = loader.load (image.data(), image.size(), result.ir, result.error);
			check (! result.ok, "a YM write with its data byte missing is rejected");
			check (result.error == "truncated GYM command", "and names the truncated command");
			check (result.ir.chips.empty() && result.ir.writes.empty(),
				   "a rejected image leaves no partial SongIr");
		}

		{
			const auto image = gymx ({ 0x03 });
			const auto result = load (image);
			check (! result.ok && result.error == "truncated GYM command",
				   "a PSG command with its byte missing is rejected as a truncated command");
		}
	}

	// --- zlib GYMX payloads --------------------------------------------------------------------

	void testGymCompression (void)
	{
		const std::vector<uint8_t> commands { 0x01, 0x2B, 0x80, 0x00, 0x01, 0x2A, 0x30, 0x01, 0x2A,
											  0xD0, 0x00, 0x03, 0x9F };

		std::vector<uint8_t> compressed (compressBound ((uLong) commands.size()));
		uLongf compressedSize = (uLongf) compressed.size();
		const int zret = compress2 (compressed.data(), &compressedSize, commands.data(),
									(uLong) commands.size(), Z_BEST_COMPRESSION);
		compressed.resize ((std::size_t) compressedSize);

		check (zret == Z_OK, "the test can compress its own payload");

		auto image = gymxHeader ((uint32_t) commands.size());
		image.insert (image.end(), compressed.begin(), compressed.end());

		auto plainImage = gymxHeader();
		plainImage.insert (plainImage.end(), commands.begin(), commands.end());
		const auto plain = load (plainImage);
		const auto unpacked = load (image);
		check (unpacked.ok, "a GYMX with an uncomprSize payload inflates");
		check (unpacked.ok && unpacked.ir.writes.size() == plain.ir.writes.size()
				   && unpacked.ir.totalTicks == plain.ir.totalTicks,
			   "and produces the same writes as the uncompressed image");

		if (unpacked.ok && unpacked.ir.writes.size() == plain.ir.writes.size())
		{
			bool same = true;
			for (std::size_t i = 0; i < plain.ir.writes.size(); ++i)
			{
				same = same && unpacked.ir.writes[i].sampleTime == plain.ir.writes[i].sampleTime
					   && unpacked.ir.writes[i].reg == plain.ir.writes[i].reg
					   && unpacked.ir.writes[i].value == plain.ir.writes[i].value;
			}
			check (same, "byte for byte on every write");
		}

		{
			auto bad = gymxHeader (16);
			bad.insert (bad.end(), { 0x00, 0x01, 0x02, 0x03 });
			const auto result = load (bad);
			check (! result.ok && result.error == "GYM data decompression failed",
				   "a corrupt compressed payload is rejected");
		}

		{
			auto tooSmall = gymxHeader ((uint32_t) commands.size() - 1);
			tooSmall.insert (tooSmall.end(), compressed.begin(), compressed.end());
			check (! load (tooSmall).ok, "a decompressed length shorter than the declared size is rejected");
		}

		{
			auto tooLarge = gymxHeader ((uint32_t) commands.size() + 1);
			tooLarge.insert (tooLarge.end(), compressed.begin(), compressed.end());
			check (! load (tooLarge).ok, "a decompressed length longer than the declared size is rejected");
		}

		{
			auto huge = gymxHeader (64u * 1024u * 1024u + 1u);
			huge.insert (huge.end(), { 0x78, 0x9C, 0x03, 0x00 });
			const auto result = load (huge);
			check (! result.ok && result.error == "GYM payload is too large",
				   "an uncomprSize above the cap is refused before allocating");
		}
	}

	// --- time base, slots and plain write mapping ----------------------------------------------

	void testGymBaseMapping (void)
	{
		// Frame 0 has all three command kinds; frame 1 has one more YM write.
		const auto image = gymx ({ 0x01, 0x40, 0x20, 0x02, 0x30, 0x05, 0x03, 0x9F, 0x00, 0x01, 0x28,
								   0xF0, 0x00 });
		const auto result = load (image);
		check (result.ok, "a two-frame GYMX loads");

		const SongIr& ir = result.ir;
		check (ir.tickRate == 44100.0, "tickRate is 44100 Hz (735 ticks per 60 Hz frame)");
		check (ir.totalTicks == 2u * 735u, "totalTicks is the wait count times 735");
		check (ir.chips.size() == 2u, "GYM always has two chip slots");
		if (ir.chips.size() == 2u)
		{
			check (ir.chips[0].kind == ChipKind::ym2612 && ir.chips[0].instance == 0
					   && ir.chips[0].clockHz == 0,
				   "slot 0 is YM2612 instance 0 with the clock left to the runtime");
			check (ir.chips[1].kind == ChipKind::sn76489 && ir.chips[1].instance == 0
					   && ir.chips[1].clockHz == 0,
				   "slot 1 is SN76489 instance 0 with the clock left to the runtime");
		}
		check (ir.roms.empty() && ir.ramCopies.empty() && ir.dacSeeks.empty(),
			   "GYM carries no memory blocks and no DAC seeks");

		const auto writes = emitted (ir);
		check (writes.size() == 4u, "four writes are emitted");
		if (writes.size() == 4u)
		{
			check (writes[0].device == 0 && writes[0].port == 0 && writes[0].reg == 0x40
					   && writes[0].value == 0x20 && writes[0].time == 0u,
				   "0x01 writes YM port 0 at frame 0");
			check (writes[1].device == 0 && writes[1].port == 1 && writes[1].reg == 0x30
					   && writes[1].value == 0x05 && writes[1].time == 0u,
				   "0x02 writes YM port 1 at frame 0");
			check (writes[2].device == 1 && writes[2].port == 0 && writes[2].reg == 0x9F
					   && writes[2].value == 0x9F && writes[2].time == 0u,
				   "0x03 writes the PSG byte as reg = value = byte");
			check (writes[3].device == 0 && writes[3].port == 0 && writes[3].reg == 0x28
					   && writes[3].value == 0xF0 && writes[3].time == 735u,
				   "frame 1 writes land at tick 735");
		}

		bool ordered = true;
		for (std::size_t i = 0; i < ir.writes.size(); ++i)
		{
			ordered = ordered && ir.writes[i].streamOrder == (uint32_t) i;
		}
		check (ordered, "streamOrder counts emitted writes from zero");
	}

	// --- frequency latch completion ------------------------------------------------------------

	void testGymFrequencyLatch (void)
	{
		{
			// Paired high/low writes: nothing is added.
			const auto result = load (gymx ({ 0x01, 0xA4, 0x22, 0x01, 0xA0, 0x1D, 0x00 }));
			const auto writes = emitted (result.ir);
			check (result.ok && writes.size() == 2u, "a paired A4/A0 sequence emits exactly two writes");
			if (writes.size() == 2u)
			{
				check (writes[0].reg == 0xA4 && writes[0].value == 0x22
						   && writes[1].reg == 0xA0 && writes[1].value == 0x1D,
					   "in file order, without a companion");
			}
		}

		{
			// An unpaired high write is followed by the cached low byte.
			const auto result = load (gymx ({ 0x01, 0xA4, 0x22, 0x00 }));
			const auto writes = emitted (result.ir);
			check (writes.size() == 2u, "an unpaired A4 emits the write and its companion");
			if (writes.size() == 2u)
			{
				check (writes[0].reg == 0xA4 && writes[0].value == 0x22 && writes[0].time == 0u,
					   "the original high write comes first");
				check (writes[1].reg == 0xA0 && writes[1].value == 0x00 && writes[1].time == 0u,
					   "the companion carries the cached low byte at the same tick");
			}
		}

		{
			// After A4=22/A0=1D, an unpaired A5=33 moves the shared latch to 33 and emits A1=0;
			// the next A0 low sees the latch disagree with A4's cache and restores A4 first.
			const auto result = load (gymx ({ 0x01, 0xA4, 0x22, 0x01, 0xA0, 0x1D, 0x00,
											  0x01, 0xA5, 0x33, 0x00,
											  0x01, 0xA0, 0x1D, 0x00 }));
			const auto writes = emitted (result.ir);
			check (writes.size() == 6u, "the low-write mismatch adds a high companion");
			if (writes.size() == 6u)
			{
				check (writes[0].reg == 0xA4 && writes[1].reg == 0xA0 && writes[0].time == 0u,
					   "frame 0 is the paired writes");
				check (writes[2].reg == 0xA5 && writes[2].value == 0x33 && writes[2].time == 735u
						   && writes[3].reg == 0xA1 && writes[3].value == 0x00 && writes[3].time == 735u,
					   "frame 1's unpaired high gets the cached A1");
				check (writes[4].reg == 0xA4 && writes[4].value == 0x22 && writes[4].time == 1470u
						   && writes[5].reg == 0xA0 && writes[5].value == 0x1D && writes[5].time == 1470u,
					   "frame 2 restores A4 before writing A0");
			}
		}

		{
			// A8-AF has its own latch group (latchID 1); port 1 shares the latch ID with port 0 but
			// keeps its own byte cache, exactly as GYMPlayer's _ymLatch and _ymFreqRegs do.
			const auto result = load (gymx ({ 0x01, 0xA4, 0x22, 0x01, 0xA0, 0x1D, 0x00,
											  0x01, 0xAC, 0x44, 0x00,
											  0x01, 0xA0, 0x1D, 0x00,
											  0x02, 0xA4, 0x33, 0x00,
											  0x01, 0xA0, 0x1E, 0x00 }));
			const auto writes = emitted (result.ir);
			// frame0: A4/A0 (2); frame1: AC=44, A8=0 (2); frame2: A0 only (1);
			// frame3: port1 A4=33, A0=0 (2); frame4: A4=22, A0=1E (2) -> 9 total.
			check (writes.size() == 9u, "two latch groups and two ports follow GYMPlayer's state");
			if (writes.size() == 9u)
			{
				check (writes[2].reg == 0xAC && writes[2].value == 0x44
						   && writes[3].reg == 0xA8 && writes[3].value == 0x00,
					   "the A8-AF group completes AC with A8");
				check (writes[4].reg == 0xA0 && writes[4].value == 0x1D && writes[4].time == 1470u,
					   "a later A0 is not patched by the A8-AF group");
				check (writes[5].port == 1 && writes[5].reg == 0xA4 && writes[5].value == 0x33
						   && writes[6].port == 1 && writes[6].reg == 0xA0 && writes[6].value == 0x00,
					   "port 1 completes from its own cache, not port 0's A4=22");
				check (writes[7].reg == 0xA4 && writes[7].value == 0x22 && writes[7].time == 2940u
						   && writes[8].reg == 0xA0 && writes[8].value == 0x1E,
					   "the port-1 high write moved the shared latch group, so port 0 restores A4");
			}
		}
	}

	// --- 0x2A frame spread ---------------------------------------------------------------------

	void testGymPcmSpread (void)
	{
		const auto pcmTimesFor = [] (std::size_t byteCount)
		{
			std::vector<uint8_t> commands { 0x01, 0x2B, 0x80 };
			for (std::size_t i = 0; i < byteCount; ++i)
			{
				commands.push_back (0x01);
				commands.push_back (0x2A);
				commands.push_back ((uint8_t) (i + 1));
			}
			commands.push_back (0x00);

			std::vector<uint8_t> image = gymxHeader();
			image.insert (image.end(), commands.begin(), commands.end());
			Loaded loaded;
			GymSongLoader loader;
			loaded.ok = loader.load (image.data(), image.size(), loaded.ir, loaded.error);
			check (loaded.ok, "the PCM spread test image loads");
			return pcmWrites (loaded.ir);
		};

		{
			const auto pcm = pcmTimesFor (1);
			check (pcm.size() == 1u && pcm[0].time == 0u && pcm[0].value == 1,
				   "N=1 writes its single byte at offset 0");
		}

		{
			const auto pcm = pcmTimesFor (3);
			check (pcm.size() == 3u, "N=3 emits three PCM writes");
			if (pcm.size() == 3u)
			{
				check (pcm[0].time == 0u && pcm[1].time == 245u && pcm[2].time == 490u,
					   "N=3 spreads across offsets 0, 245 and 490 (first off with floor(off * N / "
					   "735) == i, i.e. ceil(i * 735 / N))");
				check (pcm[0].value == 1 && pcm[1].value == 2 && pcm[2].value == 3,
					   "with the bytes in order");
			}
		}

		{
			const auto pcm = pcmTimesFor (4);
			check (pcm.size() == 4u, "N=4 emits four PCM writes");
			if (pcm.size() == 4u)
			{
				check (pcm[0].time == 0u && pcm[1].time == 184u && pcm[2].time == 368u
						   && pcm[3].time == 552u,
					   "N=4 spreads across offsets 0, 184, 368 and 552");
			}
		}

		{
			const auto pcm = pcmTimesFor (735);
			check (pcm.size() == 735u, "N=735 emits one byte per sample");
			if (pcm.size() == 735u)
			{
				check (pcm.front().time == 0u && pcm.back().time == 734u && pcm[1].time == 1u,
					   "at every offset 0..734");
			}
		}

		{
			// N = 2 * 735: libvgm's floor(off * N / 735) only ever hits even indices, so every
			// odd byte is never streamed to the chip.
			const auto pcm = pcmTimesFor (1470);
			check (pcm.size() == 735u, "N=1470 emits 735 writes, not 1470");
			if (pcm.size() == 735u)
			{
				check (pcm[0].value == 1 && pcm[1].value == 3
						   && pcm[734].value == (uint8_t) (1468 + 1),
					   "only the indices 2*off are sent, at offsets 0..734");
				check (pcm[1].time == 1u && pcm[734].time == 734u, "one write on each sample");
			}
		}

		{
			// Frame offsets: frame 1's single byte lands at 735, not 0; and non-PCM writes at the
			// frame boundary precede the PCM byte at the same tick.
			const auto result = load (gymx ({ 0x01, 0x2B, 0x80, 0x01, 0x28, 0xF0, 0x01, 0x2A, 0x55,
											  0x00, 0x01, 0x2A, 0x66, 0x00 }));
			const auto writes = emitted (result.ir);
			check (writes.size() == 4u, "two frames with one PCM byte each plus two register writes");
			if (writes.size() == 4u)
			{
				check (writes[0].reg == 0x2B && writes[0].time == 0u, "0x2B at frame 0");
				check (writes[1].reg == 0x28 && writes[1].time == 0u, "FM key-on at frame 0");
				check (writes[2].reg == 0x2A && writes[2].time == 0u && writes[2].fromStream,
					   "PCM byte 0 comes after the frame's register writes at tick 0");
				check (writes[3].reg == 0x2A && writes[3].value == 0x66 && writes[3].time == 735u,
					   "frame 1's PCM byte lands at tick 735");
			}
		}
	}

	// --- DAC-enable gating ---------------------------------------------------------------------

	void testGymDacGating (void)
	{
		{
			// Frame 0: DAC off. Frame 1: enabled before its byte. Frame 2: disabled again.
			const auto result = load (gymx ({ 0x01, 0x2A, 0x11, 0x00,
											  0x01, 0x2B, 0x80, 0x01, 0x2A, 0x22, 0x00,
											  0x01, 0x2B, 0x00, 0x01, 0x2A, 0x33, 0x00 }));
			check (result.ok, "the gating image loads");
			const auto writes = emitted (result.ir);
			check (writes.size() == 5u, "all three 0x2A writes and both 0x2B writes are kept");
			if (writes.size() == 5u)
			{
				check (writes[0].reg == 0x2A && writes[0].time == 0u && ! writes[0].fromStream,
					   "a 0x2A write with the DAC off is kept but not a stream byte");
				check (writes[1].reg == 0x2B && writes[1].time == 735u, "0x2B enable at frame 1");
				check (writes[2].reg == 0x2A && writes[2].time == 735u && writes[2].fromStream,
					   "0x2A after an enabled 0x2B is a stream byte");
				check (writes[3].reg == 0x2B && writes[4].reg == 0x2A && ! writes[4].fromStream
						   && writes[4].time == 1470u,
					   "a frame whose last 0x2B clears bit 7 has non-stream PCM");
			}
		}

		{
			// 0x2A before 0x2B in the same frame: GYMPlayer::ParseFile applies the whole frame's
			// register writes before Render streams its PCM, so the frame's last 0x2B decides.
			const auto result = load (gymx ({ 0x01, 0x2A, 0x11, 0x01, 0x2B, 0x80, 0x00 }));
			const auto writes = emitted (result.ir);
			check (writes.size() == 2u, "one 0x2B and one 0x2A write");
			if (writes.size() == 2u)
			{
				check (writes[0].reg == 0x2B && writes[0].time == 0u,
					   "the frame's register write is emitted first");
				check (writes[1].reg == 0x2A && writes[1].time == 0u && writes[1].fromStream,
					   "and the 0x2A written before it in the file is gated as enabled");
			}
		}

		{
			// Two 0x2B writes in one frame: the last one decides the whole frame.
			const auto result = load (gymx ({ 0x01, 0x2B, 0x80, 0x01, 0x2B, 0x00, 0x01, 0x2A, 0x11,
											  0x00 }));
			const auto pcm = pcmWrites (result.ir);
			check (pcm.size() == 1u && ! pcm[0].fromStream,
				   "enable then disable in one frame leaves its PCM non-stream");
		}

		{
			// Port 1 has no DAC enable bit; only port 0 register 0x2B gates.
			const auto result = load (gymx ({ 0x02, 0x2B, 0x80, 0x01, 0x2A, 0x11, 0x00 }));
			const auto pcm = pcmWrites (result.ir);
			check (pcm.size() == 1u && ! pcm[0].fromStream,
				   "port 1 register 0x2B does not enable the port-0 DAC stream");
		}

		{
			// Port 1 register 0x2A is an ordinary YM write, not part of the stream (GYMPlayer only
			// buffers port 0 0x2A, gymplayer.cpp:999).
			const auto result = load (gymx ({ 0x01, 0x2B, 0x80, 0x02, 0x2A, 0x55, 0x00 }));
			const auto writes = emitted (result.ir);
			check (writes.size() == 2u && writes[1].port == 1 && writes[1].reg == 0x2A
					   && ! writes[1].fromStream,
				   "port 1 0x2A is not buffered as PCM");
		}
	}

	// --- trailing frame ------------------------------------------------------------------------

	void testGymTrailingFrame (void)
	{
		{
			// A register write after the last wait sits at frame == waitFrames, i.e. tick totalTicks.
			const auto result = load (gymx ({ 0x01, 0x28, 0xF0, 0x00, 0x01, 0x2B, 0x80 }));
			check (result.ok && result.ir.totalTicks == 735u, "one wait gives 735 total ticks");
			const auto writes = emitted (result.ir);
			check (writes.size() == 2u && writes[0].time == 0u && writes[1].reg == 0x2B
					   && writes[1].time == 735u,
				   "the trailing register write lands at totalTicks");
		}

		{
			// Trailing PCM bytes are never rendered as a sample by libvgm; they stay ordinary writes.
			const auto result = load (gymx ({ 0x01, 0x2B, 0x80, 0x00, 0x01, 0x2A, 0x55 }));
			check (result.ok && result.ir.totalTicks == 735u, "the trailing frame does not add ticks");
			const auto pcm = pcmWrites (result.ir);
			check (pcm.size() == 1u && pcm[0].time == 735u && pcm[0].value == 0x55
					   && ! pcm[0].fromStream,
				   "trailing PCM is written at totalTicks without becoming a stream byte");
		}
	}

	// --- loader output into the DAC table ------------------------------------------------------

	void testGymDacTableEndToEnd (void)
	{
		// Frame 0: two bytes before the DAC is enabled (excluded from the bank).
		// Frame 1: enable, three bytes at offsets 0/245/490.
		// Frame 2: a silent frame (a gap > 512 ticks after frame 1's last byte).
		// Frame 3: two bytes at offsets 0/368, splitting the second run.
		const auto result = load (gymx ({ 0x01, 0x2A, 0x99, 0x01, 0x2A, 0x88, 0x00,
										  0x01, 0x2B, 0x80, 0x01, 0x2A, 0x10, 0x01, 0x2A, 0x20,
										  0x01, 0x2A, 0x30, 0x00,
										  0x00,
										  0x01, 0x2A, 0x40, 0x01, 0x2A, 0x50, 0x00 }));
		check (result.ok, "the end-to-end image loads");
		check (result.ir.totalTicks == 4u * 735u, "four waits, including the silent frame");

		const auto table = toybox::backends::libvgm::dac::buildTable (result.ir, 4u << 20);
		const std::vector<uint8_t> expectedBank { 0x10, 0x20, 0x30, 0x40, 0x50 };
		check (table->bank == expectedBank,
			   "only DAC-enabled bytes enter the bank, in stream order");

		check (table->runs.size() == 2u, "the gap between frames 1 and 3 splits two runs");
		if (table->runs.size() == 2u)
		{
			const auto& first = table->runs[0];
			const auto& second = table->runs[1];
			check (first.start == 0 && first.length == 3 && first.duration == 490,
				   "run 1 is the three bytes of frame 1, duration 490 ticks");
			check (second.start == 3 && second.length == 2 && second.duration == 368,
				   "run 2 starts at bank index 3 and lasts 368 ticks");
			check (first.sample == 0 && second.sample == 1, "sample numbers are 0 and 1");
		}

		const auto samples = toybox::backends::libvgm::collectYm2612DacSamples (result.ir, table.get ());
		check (samples.size() == 2u, "both runs export as samples");
		if (samples.size() == 2u)
		{
			check (samples[0].name == "ym2612dac_00_000000_00003",
				   "sample 0 is named from its stream offset and length");
			check (samples[1].name == "ym2612dac_01_000003_00002",
				   "sample 1 starts after sample 0's bytes");
			check (samples[0].rate == 270.0 && samples[1].rate == 239.0,
				   "rates use the 44100 tick base and integer duration");
			check (samples[0].values.size() == 3u && samples[0].values[0] == -0.875f
					   && samples[0].values[1] == -0.75f && samples[0].values[2] == -0.625f,
				   "sample 0 carries the signed bytes of the frame-1 burst");
		}
	}
}

void runGymTests (void)
{
	testGymContainer ();
	testGymCommands ();
	testGymCompression ();
	testGymBaseMapping ();
	testGymFrequencyLatch ();
	testGymPcmSpread ();
	testGymDacGating ();
	testGymTrailingFrame ();
	testGymDacTableEndToEnd ();
}
