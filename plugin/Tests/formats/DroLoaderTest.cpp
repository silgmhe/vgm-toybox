// DRO loader tests: header versions, hardware detection, the v0/v1 quirks and v2 stream rules.
// No libvgm here - the loader is pure format code, so it runs with the chip tests.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "formats/dro/DroCommandReader.h"
#include "formats/dro/DroSongLoader.h"
#include "midi/SongIr.h"

namespace
{
	using namespace toybox::chip_test;
	using toybox::formats::dro::DroCommand;
	using toybox::formats::dro::DroCommandReader;
	using toybox::formats::dro::DroSongLoader;
	using toybox::formats::dro::Hardware;
	using toybox::midi::ChipKind;
	using toybox::midi::SongIr;

	void put16 (std::vector<uint8_t>& image, std::size_t offset, uint16_t value)
	{
		if (image.size() < offset + 2)
		{
			image.resize (offset + 2, 0);
		}

		image[offset] = (uint8_t) (value & 0xFF);
		image[offset + 1] = (uint8_t) ((value >> 8) & 0xFF);
	}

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

	void writeMagic (std::vector<uint8_t>& image)
	{
		const char signature[] = "DBRAWOPL";
		for (int i = 0; i < 8; ++i)
		{
			image[(std::size_t) i] = (uint8_t) signature[i];
		}
	}

	void append (std::vector<uint8_t>& image, std::initializer_list<uint8_t> bytes)
	{
		image.insert (image.end(), bytes.begin(), bytes.end());
	}

	void appendAt (std::vector<uint8_t>& image, std::size_t offset, std::initializer_list<uint8_t> bytes)
	{
		if (image.size() < offset + bytes.size())
		{
			image.resize (offset + bytes.size(), 0);
		}

		std::size_t at = offset;
		for (const uint8_t byte : bytes)
		{
			image[at++] = byte;
		}
	}

	/** A v0 header (stream starts at 0x11). `lengthMs` doubles as the version heuristic's input:
		libvgm only recognises v0 when (le32(0x08) & 0xFF00FF00) is non-zero, so callers pass e.g.
		0x100. */
	std::vector<uint8_t> makeV0Header (uint32_t lengthMs, uint8_t hardware)
	{
		std::vector<uint8_t> image (0x11, 0);
		writeMagic (image);
		put32 (image, 0x08, lengthMs);
		image[0x10] = hardware;
		return image;
	}

	/** A v1 header (stream starts at 0x18): minor 0 / major 1 at 0x08/0x0A, length at 0x0C,
		hardware as a 32-bit field at 0x14 (droplayer.cpp:150-156). */
	std::vector<uint8_t> makeV1Header (uint32_t lengthMs, uint32_t hardware)
	{
		std::vector<uint8_t> image (0x18, 0);
		writeMagic (image);
		put16 (image, 0x08, 0);
		put16 (image, 0x0A, 1);
		put32 (image, 0x0C, lengthMs);
		put32 (image, 0x14, hardware);
		return image;
	}

	/** A v2 header plus its register map (stream follows the map). */
	std::vector<uint8_t> makeV2Header (uint8_t hardware, uint32_t lengthMs,
									   const std::vector<uint8_t>& map,
									   uint8_t delayShort = 0x7A, uint8_t delayLong = 0x7B)
	{
		std::vector<uint8_t> image (0x1A, 0);
		writeMagic (image);
		put16 (image, 0x08, 2);
		put16 (image, 0x0A, 0);
		put32 (image, 0x10, lengthMs);
		image[0x14] = hardware;
		image[0x17] = delayShort;
		image[0x18] = delayLong;
		image[0x19] = (uint8_t) map.size();
		image.insert (image.end(), map.begin(), map.end());
		return image;
	}

	bool load (const std::vector<uint8_t>& image, SongIr& ir, std::string* errorOut = nullptr)
	{
		std::string error;
		DroSongLoader loader;
		const bool ok = loader.load (image.data(), image.size(), ir, error);
		if (errorOut != nullptr)
		{
			*errorOut = error;
		}
		return ok;
	}

	void rejects (const std::vector<uint8_t>& image, const char* what,
				  const char* expectedError = nullptr)
	{
		SongIr ir;
		std::string error;
		DroSongLoader loader;
		const bool ok = loader.load (image.data(), image.size(), ir, error);
		check (! ok, what);
		check (! error.empty(), "and the rejection explains itself");
		if (expectedError != nullptr)
		{
			check (error == expectedError, "with the format layer's reason");
		}
		check (ir.chips.empty() && ir.writes.empty(), "a rejected image leaves no partial SongIr");
	}

	void checkWrite (const SongIr& ir, std::size_t index, uint32_t deviceId, uint8_t port, uint8_t reg,
					 uint16_t value, uint32_t time, const char* what)
	{
		if (index >= ir.writes.size())
		{
			check (false, what);
			return;
		}

		const auto& write = ir.writes[index];
		check (write.deviceId == deviceId && write.port == port && write.reg == reg
				   && write.value == value && write.sampleTime == time,
			   what);
	}

	/** Header offsets, version detection and the basic v0/v1/v2 shapes. */
	void testDroHeadersAndTiming (void)
	{
		{
			// v0: header fields at 0x08/0x0C/0x10, stream at 0x11 (the offsets libvgm's code
			// uses, not the ones in droplayer.hpp's comment).
			auto image = makeV0Header (0x00000100, 0);		// OPL2
			append (image, { 0xA0, 0x44, 0xB0, 0x32 });

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid(), "a v0 image is recognised from its length word");
			check (reader.versionMajor() == 0 && reader.versionMinor() == 0, "v0 reports no version");
			check (reader.hardware() == Hardware::opl2, "v0 hardware 0 is OPL2");

			DroCommand command;
			check (reader.next (command) && command.reg == 0xA0 && command.data == 0x44
					   && command.tick == 0 && command.streamOrder == 0,
				   "the first v0 write is at 0x11 with tick 0");
			check (reader.next (command) && command.reg == 0xB0 && command.data == 0x32
					   && command.tick == 0 && command.streamOrder == 1,
				   "the second v0 write keeps its order");
			check (! reader.next (command) && reader.isValid() && reader.timeTicks() == 0,
				   "a v0 stream ends cleanly at EOF");

			SongIr ir;
			check (load (image, ir), "the v0 image loads");
			check (ir.tickRate == 1000.0, "DRO declares its 1000 Hz (1 ms) time base");
			check (ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ym3812
					   && ir.chips[0].instance == 0 && ir.chips[0].clockHz == 0
					   && ir.chips[0].flags == 0,
				   "OPL2 is one YM3812 slot, with the clock left to the runtime");
			check (ir.writes.size() == 2, "both v0 writes become RegisterWrites");
			checkWrite (ir, 0, 0, 0, 0xA0, 0x44, 0, "v0 write 0");
			checkWrite (ir, 1, 0, 0, 0xB0, 0x32, 0, "v0 write 1");
			check (ir.roms.empty() && ir.ramCopies.empty() && ir.dacSeeks.empty(),
				   "DRO carries no memory blocks");
		}

		{
			// v1: minor at 0x08, major at 0x0A, stream at 0x18. Hardware byte 1 is OPL3 on v1.
			auto image = makeV1Header (1234, 1);
			append (image, { 0xA0, 0x44, 0xB0, 0x32, 0x03, 0xA0, 0x55 });

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid(), "a v1 image is recognised from its version word");
			check (reader.versionMajor() == 1 && reader.versionMinor() == 0, "v1 reports 1.0");
			check (reader.hardware() == Hardware::opl3, "v1 hardware 1 is OPL3 (the v0/v1 swap)");

			SongIr ir;
			check (load (image, ir), "the v1 image loads");
			check (ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ymf262,
				   "OPL3 is one YMF262 slot");
			check (ir.writes.size() == 3, "three v1 writes survive");
			checkWrite (ir, 0, 0, 0, 0xA0, 0x44, 0, "v1 port 0 write");
			checkWrite (ir, 1, 0, 0, 0xB0, 0x32, 0, "v1 second port 0 write");
			checkWrite (ir, 2, 0, 1, 0xA0, 0x55, 0, "0x03 selects OPL3 register bank 1");
		}

		{
			// v2: major at 0x08, minor at 0x0A, map at 0x1A, stream after the map.
			auto image = makeV2Header (2, 999, { 0x08, 0xBD });		// OPL3
			append (image, { 0x00, 0x00, 0x7A, 0x02, 0x01, 0x30, 0x7B, 0x01, 0x80, 0x40 });

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid(), "a v2 image is recognised from its major/minor word");
			check (reader.versionMajor() == 2 && reader.versionMinor() == 0, "v2 reports 2.0");
			check (reader.hardware() == Hardware::opl3, "v2 hardware 2 is OPL3");

			SongIr ir;
			check (load (image, ir), "the v2 image loads");
			check (ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ymf262,
				   "v2 OPL3 maps to YMF262");
			check (ir.writes.size() == 3, "v2 delays are not writes");
			checkWrite (ir, 0, 0, 0, 0x08, 0x00, 0, "the initialization write is at tick 0");
			checkWrite (ir, 1, 0, 0, 0xBD, 0x30, 3, "short delay 0x7A/2 advances by 1 + 2 ticks");
			checkWrite (ir, 2, 0, 1, 0x08, 0x40, 515,
						"long delay 0x7B/1 advances by (1 + 1) << 8 ticks, port bit 7 selects bank 1");
			check (ir.totalTicks == 515, "totalTicks is the parsed stream end, not headerLengthMs=999");
		}

		{
			// v2 minor is kept (major 2, minor 1).
			auto image = makeV2Header (0, 0, {});
			put16 (image, 0x0A, 1);
			append (image, { 0x7A, 0x00 });

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid() && reader.versionMajor() == 2 && reader.versionMinor() == 1,
				   "v2 keeps its minor version");
		}

		{
			// Minor 0 and major 3 is v2, but unsupported.
			auto image = makeV2Header (0, 0, {});
			put16 (image, 0x08, 3);
			rejects (image, "a DRO major version above 2 is rejected");
		}

		{
			// A v1 major of 3 is rejected too.
			auto image = makeV1Header (0, 0);
			put16 (image, 0x0A, 3);
			rejects (image, "an unsupported v1 major version is rejected");
		}
	}

	/** Hardware bytes, v0/v1 swap, unknown defaults and the v2 DualOPL2 fix-up. */
	void testDroHardwareMapping (void)
	{
		{
			auto image = makeV0Header (0x00000100, 1);		// v0: 1 is OPL3
			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ymf262,
				   "v0 hardware 1 is OPL3");
		}

		{
			auto image = makeV0Header (0x00000100, 2);		// v0: 2 is DualOPL2
			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 2
					   && ir.chips[0].kind == ChipKind::ym3812 && ir.chips[0].instance == 0
					   && ir.chips[1].kind == ChipKind::ym3812 && ir.chips[1].instance == 1,
				   "v0 hardware 2 is two YM3812 instances 0 and 1");
		}

		{
			auto image = makeV0Header (0x00000100, 0);		// v0: 0 is OPL2
			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 1
					   && ir.chips[0].kind == ChipKind::ym3812,
				   "v0 hardware 0 is OPL2");
		}

		{
			auto image = makeV1Header (0, 2);				// v1: 2 is DualOPL2
			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 2,
				   "v1 hardware 2 is DualOPL2");
		}

		{
			auto image = makeV1Header (0, 3);				// unknown value falls to OPL3
			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 1
					   && ir.chips[0].kind == ChipKind::ymf262,
				   "an unknown v0/v1 hardware byte falls to OPL3 like DROPlayer's default");
		}

		{
			auto image = makeV2Header (0, 0, {});
			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 1
					   && ir.chips[0].kind == ChipKind::ym3812,
				   "v2 hardware 0 is OPL2");
		}

		{
			auto image = makeV2Header (2, 0, {});
			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 1
					   && ir.chips[0].kind == ChipKind::ymf262,
				   "v2 hardware 2 is OPL3");
		}

		{
			auto image = makeV2Header (7, 0, {});
			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 1
					   && ir.chips[0].kind == ChipKind::ymf262,
				   "an unknown v2 hardware byte falls to OPL3");
		}

		{
			// v2 hardware 1 is DualOPL2 until the initialization block writes 0x105 bit 0.
			auto image = makeV2Header (1, 0, { 0x05, 0x20 });
			append (image, { 0x80, 0x00 });			// port 1, map[0] = reg 5 -> 0x105 = 0

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid() && reader.hardware() == Hardware::dualOpl2,
				   "v2 hardware 1 with 0x105 bit 0 clear stays DualOPL2");

			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 2,
				   "an undetected DualOPL2 maps to two YM3812 slots");
		}

		{
			auto image = makeV2Header (1, 0, { 0x05, 0x20 });
			append (image, { 0x80, 0x01 });			// 0x105 = 1 in the initialization block

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid() && reader.hardware() == Hardware::opl3,
				   "v2 hardware 1 with 0x105 bit 0 set is promoted to OPL3");

			SongIr ir;
			check (load (image, ir) && ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ymf262,
				   "the promoted file maps to one YMF262 slot");
			checkWrite (ir, 0, 0, 1, 0x05, 0x01, 0, "the detection write reaches OPL3 port 1");
		}

		{
			// The scan stops at the first delay: a later 0x105 write is not initialization.
			auto image = makeV2Header (1, 0, { 0x05, 0x20 });
			append (image, { 0x7A, 0x01, 0x80, 0x01 });

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid() && reader.hardware() == Hardware::dualOpl2,
				   "a 0x105 write after a delay does not promote DualOPL2");
		}

		{
			// The last initialization write to 0x105 is what counts.
			auto image = makeV2Header (1, 0, { 0x05, 0x20 });
			append (image, { 0x80, 0x01, 0x80, 0x00 });

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid() && reader.hardware() == Hardware::dualOpl2,
				   "the last initialization value of 0x105 decides the hardware");
		}
	}

	/** v0/v1 command decoding, including the missing-escape quirks that real v1 files use. */
	void testDroV1CommandsAndQuirks (void)
	{
		{
			// Initialization dump: 0x01 and 0x04 inside it are direct register writes even
			// though those bytes would be delays/escapes after it.
			auto image = makeV1Header (1, 0);		// OPL2
			append (image, { 0x01, 0x20, 0x08, 0xAA, 0x20, 0x10, 0x00, 0x04,
							 0x01, 0x20, 0x08, 0x42,
							 0x01, 0x10, 0x00,
							 0x04, 0x00, 0x55,
							 0x04, 0x20, 0x11, 0x22,
							 0x04, 0x07, 0x66 });

			SongIr ir;
			check (load (image, ir), "the synthetic v1 image loads");
			check (ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ym3812,
				   "the v1 image is one YM3812");
			check (ir.writes.size() == 9, "all nine v1 writes are parsed");
			checkWrite (ir, 0, 0, 0, 0x01, 0x20, 0,
						"0x01 in the initialization block is a register write, not a delay");
			checkWrite (ir, 1, 0, 0, 0x08, 0xAA, 0, "the init dump's 0x08 write");
			checkWrite (ir, 2, 0, 0, 0x20, 0x10, 0, "the init dump's 0x20 write");
			checkWrite (ir, 3, 0, 0, 0x01, 0x20, 5,
						"an unescaped 0x01/0x20/0x08 shape after init is a write, not a delay");
			checkWrite (ir, 4, 0, 0, 0x08, 0x42, 5, "and the following byte is the next write");
			checkWrite (ir, 5, 0, 0, 0x00, 0x55, 22,
						"a real 0x01 two-byte delay advances 1 + 0x0010 ticks before the escape write");
			checkWrite (ir, 6, 0, 0, 0x04, 0x20, 22,
						"0x04 followed by >= 8 is a direct write to register 4");
			checkWrite (ir, 7, 0, 0, 0x11, 0x22, 22, "the direct 0x04 write consumes one byte");
			checkWrite (ir, 8, 0, 0, 0x07, 0x66, 22,
						"0x04 followed by < 8 escapes to a low register");
			check (ir.totalTicks == 22, "the stream ends at tick 22");
		}

		{
			// 0x04 inside the initialization block is a direct write even with a value below 8.
			auto image = makeV1Header (0, 0);
			append (image, { 0x04, 0x05, 0x08, 0x00, 0x00, 0x01 });

			SongIr ir;
			check (load (image, ir), "the v1 init-block 0x04 image loads");
			check (ir.writes.size() == 2, "the 0x04 inside init and the 0x08 write");
			checkWrite (ir, 0, 0, 0, 0x04, 0x05, 0,
						"0x04 inside the initialization block is a direct register-4 write");
			checkWrite (ir, 1, 0, 0, 0x08, 0x00, 0, "the next init write");
			check (ir.totalTicks == 2, "the trailing 0x00/0x01 short delay is 2 ticks");
		}

		{
			// DualOPL2: 0x03 selects chip 1, 0x02 selects chip 0 again.
			auto image = makeV1Header (0, 2);
			append (image, { 0x20, 0x10, 0x00, 0x00, 0x03, 0x20, 0x11, 0x02, 0x20, 0x12 });

			SongIr ir;
			check (load (image, ir), "the DualOPL2 v1 image loads");
			check (ir.chips.size() == 2, "DualOPL2 has two chip slots");
			check (ir.writes.size() == 3, "three selector-routed writes");
			checkWrite (ir, 0, 0, 0, 0x20, 0x10, 0, "chip 0 before any selector");
			checkWrite (ir, 1, 1, 0, 0x20, 0x11, 1, "0x03 routes to chip 1 on port 0");
			checkWrite (ir, 2, 0, 0, 0x20, 0x12, 1, "0x02 routes back to chip 0");
		}

		{
			// A single OPL2 has no second chip: libvgm's WriteReg drops selector 1 writes.
			auto image = makeV1Header (0, 0);
			append (image, { 0x20, 0x10, 0x00, 0x00, 0x03, 0x20, 0x11, 0x02, 0x20, 0x12 });

			SongIr ir;
			check (load (image, ir), "the single-OPL2 selector image loads");
			check (ir.writes.size() == 2, "the selector-1 write on a single OPL2 is dropped");
			checkWrite (ir, 0, 0, 0, 0x20, 0x10, 0, "chip 0's first write");
			checkWrite (ir, 1, 0, 0, 0x20, 0x12, 1, "and chip 0's later write, skipping the dropped one");
		}
	}

	/** v2 commands: arbitrary delay codes, map lookup, port bit, invalid indexes and timing. */
	void testDroV2Commands (void)
	{
		{
			auto image = makeV2Header (2, 999, { 0x08, 0x20, 0x05 });
			append (image, {
				0x00, 0x11,			// map[0] = reg 0x08, port 0, tick 0
				0x01, 0x22,			// map[1] = reg 0x20, port 0, tick 0
				0x7A, 0x05,			// short delay: +6 = tick 6
				0x00, 0x33,			// reg 0x08 = 0x33 at tick 6
				0x82, 0x01,			// port 1, map[2] = reg 0x05, at tick 6
				0x7B, 0x01,			// long delay: +(1+1)<<8 = 512 -> tick 518
				0x03, 0x99,			// map index 3 is past the map: ignored
				0x01, 0x44,			// reg 0x20 = 0x44 at tick 518
				0x7A, 0x00,			// short delay: +1 -> tick 519
				0x80, 0x55			// port 1, map[0] = reg 0x08, at tick 519
			});

			SongIr ir;
			check (load (image, ir), "the v2 command image loads");
			check (ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ymf262,
				   "v2 OPL3 is one YMF262");
			check (ir.writes.size() == 6, "the invalid map index produces no write");
			checkWrite (ir, 0, 0, 0, 0x08, 0x11, 0, "map entry 0 at tick 0");
			checkWrite (ir, 1, 0, 0, 0x20, 0x22, 0, "map entry 1 at tick 0");
			checkWrite (ir, 2, 0, 0, 0x08, 0x33, 6, "write after the short delay");
			checkWrite (ir, 3, 0, 1, 0x05, 0x01, 6, "map entry 2 on port 1");
			checkWrite (ir, 4, 0, 0, 0x20, 0x44, 518, "write after the long delay and ignored index");
			checkWrite (ir, 5, 0, 1, 0x08, 0x55, 519, "write after the final short delay");
			check (ir.totalTicks == 519, "totalTicks is the final stream tick");

			bool ordered = ir.writes.size() == 6;
			for (std::size_t i = 0; ordered && i < ir.writes.size(); ++i)
			{
				ordered = ir.writes[i].streamOrder == (uint32_t) i;
			}
			check (ordered, "streamOrder increments per emitted write");
		}

		{
			// Delay codes 0x00 and 0x01: they win over the map entries with the same index.
			auto image = makeV2Header (2, 0, { 0x05, 0x20, 0x08 }, 0x00, 0x01);
			append (image, { 0x00, 0x02, 0x01, 0x00, 0x02, 0x44 });

			SongIr ir;
			check (load (image, ir), "the delay-code image loads");
			check (ir.writes.size() == 1, "only the write after the delays is emitted");
			checkWrite (ir, 0, 0, 0, 0x08, 0x44, 259,
						"0x00 short delay (+3) then 0x01 long delay (+256) precede the write");
			check (ir.totalTicks == 259, "the delay codes still count as time");
		}

		{
			// regCmdCnt above 0x80: dataOfs uses the raw count while the map is clamped to 128.
			std::vector<uint8_t> image (0x9F, 0);
			writeMagic (image);
			put16 (image, 0x08, 2);
			put32 (image, 0x10, 0);
			image[0x14] = 0;			// OPL2
			image[0x17] = 0x7A;
			image[0x18] = 0x7B;
			image[0x19] = 0x81;			// 129 declared map bytes
			image[0x1A] = 0x08;			// map[0] = reg 0x08
			image[0x1A + 127] = 0x20;	// map[127] = reg 0x20
			image[0x1A + 128] = 0x00;	// the 129th byte is skipped: dataOfs is 0x9B
			appendAt (image, 0x9B, { 0x00, 0x66, 0x7F, 0x77 });

			SongIr ir;
			check (load (image, ir), "a regCmdCnt above 0x80 loads with libvgm's dataOfs rule");
			check (ir.writes.size() == 2, "both commands after the skipped byte are read");
			checkWrite (ir, 0, 0, 0, 0x08, 0x66, 0, "map entry 0 is still usable");
			checkWrite (ir, 1, 0, 0, 0x20, 0x77, 0, "map entry 127 is the last usable one");
		}

		{
			// dirtyold.dro's shape: a single-OPL2 v2 file whose stream carries port-1 (bit 7)
			// writes. There is no second chip to route them to, so WriteReg drops them.
			auto image = makeV2Header (0, 0, { 0x08 });
			append (image, { 0x00, 0x55, 0x80, 0x66 });

			SongIr ir;
			check (load (image, ir), "the v2 single-OPL2 image with a port-1 write loads");
			check (ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ym3812,
				   "v2 hardware 0 is one YM3812");
			check (ir.writes.size() == 1, "the port-1 write on a single OPL2 is dropped");
			checkWrite (ir, 0, 0, 0, 0x08, 0x55, 0, "only the port-0 write remains");
		}
	}

	/** The SongIr contract: parsed stream end vs header length, empty streams and no blocks. */
	void testDroContract (void)
	{
		{
			// The header says 1 ms; the parsed stream lasts 15 ticks. totalTicks must be 15.
			auto image = makeV1Header (1, 0);
			append (image, { 0x20, 0x00, 0x00, 0x04, 0x20, 0x01, 0x00, 0x09 });

			SongIr ir;
			check (load (image, ir), "a stream longer than its header length loads");
			check (ir.writes.size() == 2, "both writes are present");
			check (ir.totalTicks == 15, "totalTicks follows the stream, not the header length");
			check (ir.tickRate == 1000.0, "tickRate is 1000 Hz");
		}

		{
			// A header with no commands is still a song with the chip its header names.
			auto image = makeV1Header (0, 0);

			SongIr ir;
			check (load (image, ir), "a header-only DRO loads");
			check (ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ym3812,
				   "and keeps its one OPL2 slot");
			check (ir.writes.empty() && ir.totalTicks == 0, "with no writes and zero ticks");
		}

		{
			// dataSize fields are advisory: libvgm reads to EOF regardless.
			auto image = makeV2Header (2, 0, { 0x08 });
			append (image, { 0x00, 0x12 });
			put32 (image, 0x0C, 999);		// header pair count says 999, far more than the file

			SongIr ir;
			check (load (image, ir) && ir.writes.size() == 1,
				   "the header data size does not truncate or reject the stream");
		}
	}

	/** Damaged headers and truncated streams are rejected, not read past the image. */
	void testDroRejectsDamagedImages (void)
	{
		{
			SongIr ir;
			std::string error;
			DroSongLoader loader;
			check (! loader.load (nullptr, 0, ir, error) && ! error.empty(),
				   "a null image is rejected");

			const std::vector<uint8_t> empty;
			check (! load (empty, ir) && ir.chips.empty() && ir.writes.empty(),
				   "an empty image is rejected without a SongIr");
		}

		{
			std::vector<uint8_t> wrong (0x40, 0);
			append (wrong, { 0x01, 0x02, 0x03, 0x04 });
			rejects (wrong, "a non-DRO image is rejected", "not a DRO stream");
		}

		{
			auto image = makeV0Header (0x00000100, 0);
			image.resize (8);
			rejects (image, "an image shorter than the common header is rejected",
					 "truncated DRO header");
		}

		{
			auto image = makeV0Header (0x00000100, 0);
			image.resize (0x10);
			rejects (image, "a truncated v0 header is rejected");
		}

		{
			auto image = makeV1Header (0, 0);
			image.resize (0x17);
			rejects (image, "a truncated v1 header is rejected");
		}

		{
			auto image = makeV2Header (0, 0, {});
			image.resize (0x19);
			rejects (image, "a truncated v2 header is rejected");
		}

		{
			auto image = makeV2Header (0, 0, { 0x08, 0x20, 0x05, 0xBD });
			image.resize (0x1C);		// dataOfs is 0x1E
			rejects (image, "a v2 register map cut off by the image is rejected");
		}

		{
			std::vector<uint8_t> image (0x30, 0);
			writeMagic (image);
			put16 (image, 0x08, 2);
			image[0x14] = 0;
			image[0x17] = 0x7A;
			image[0x18] = 0x7B;
			image[0x19] = 0x81;		// dataOfs 0x9B, past this 0x30-byte image
			rejects (image, "a v2 map count past the image is rejected");
		}

		{
			// The initialization block ends cleanly at the delay code, so the lone trailing
			// byte belongs to the command stream: the constructor must accept the image and
			// nextV2 must be the one that rejects it, not the initialization scan.
			auto image = makeV2Header (0, 0, { 0x08 });
			append (image, { 0x00, 0x11, 0x7A, 0x00, 0x00 });		// write, delay, half pair

			DroCommandReader reader (image.data(), image.size());
			check (reader.isValid(), "a v2 stream with a trailing half pair still constructs");
			DroCommand command;
			check (reader.next (command) && reader.isValid(), "the complete write is emitted first");
			check (! reader.next (command) && ! reader.isValid(),
				   "the trailing half pair is rejected by the v2 command reader");
			check (reader.error() == "truncated DRO command",
				   "with the v2 command truncation reason");

			SongIr ir;
			std::string error;
			check (! load (image, ir, &error), "the loader rejects the half pair");
			check (error == "truncated DRO command",
				   "passing the reader's truncation reason through");
			check (ir.chips.empty() && ir.writes.empty(),
				   "a rejected half-pair stream leaves no partial SongIr");
		}

		{
			auto image = makeV2Header (0, 0, { 0x05 });
			append (image, { 0x00 });		// init block command with no value byte
			rejects (image, "a v2 initialization write cut off is rejected");
		}

		{
			// v1 init block valid, then a write whose value is missing.
			auto image = makeV1Header (0, 0);
			append (image, { 0x20, 0x00, 0x00, 0x01, 0x20 });
			rejects (image, "a v1 register write without its value is rejected");
		}

		{
			auto image = makeV1Header (0, 0);
			append (image, { 0x20, 0x00, 0x00, 0x01, 0x00 });
			rejects (image, "a v1 short delay without its data byte is rejected");
		}

		{
			auto image = makeV1Header (0, 0);
			append (image, { 0x20, 0x00, 0x00, 0x01, 0x01, 0x10 });
			rejects (image, "a v1 two-byte delay cut off is rejected");
		}

		{
			auto image = makeV1Header (0, 0);
			append (image, { 0x20, 0x00, 0x00, 0x01, 0x04, 0x00 });
			rejects (image, "a v1 escape write without its value is rejected");
		}

		{
			auto image = makeV1Header (0, 0);
			append (image, { 0x20 });		// init dump cut off
			rejects (image, "a v1 initialization dump cut off is rejected");
		}
	}
}

void runDroTests (void)
{
	testDroHeadersAndTiming ();
	testDroHardwareMapping ();
	testDroV1CommandsAndQuirks ();
	testDroV2Commands ();
	testDroContract ();
	testDroRejectsDamagedImages ();
}
