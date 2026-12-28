// S98 loader tests: header versions, device table mapping, command timing and the DCSG quirk.
// No libvgm here - the loader is pure format code, so it runs with the chip tests.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "backends/libvgm/OpnDeltaTSamples.h"
#include "chips/OpnAdpcmB.h"
#include "chips/OpnDecoder.h"
#include "formats/s98/S98CommandReader.h"
#include "formats/s98/S98SongLoader.h"
#include "midi/SongIr.h"

namespace
{
	using namespace toybox::chip_test;
	using toybox::midi::ChipKind;

	void put32 (std::vector<uint8_t>& image, std::size_t offset, uint32_t value)
	{
		if (image.size() < offset + 4)
		{
			image.resize (offset + 4, 0);
		}

		image[offset + 0] = (uint8_t) (value & 0xFF);
		image[offset + 1] = (uint8_t) ((value >> 8) & 0xFF);
		image[offset + 2] = (uint8_t) ((value >> 16) & 0xFF);
		image[offset + 3] = (uint8_t) ((value >> 24) & 0xFF);
	}

	void append (std::vector<uint8_t>& bytes, std::initializer_list<uint8_t> more)
	{
		bytes.insert (bytes.end(), more.begin(), more.end());
	}

	/** A header up to the start of the device table: magic, version, timing, tag/data offsets. */
	std::vector<uint8_t> makeHeader (char version, uint32_t tickMult, uint32_t tickDiv,
									 uint32_t dataOffset, uint32_t loopOffset = 0, uint32_t tagOffset = 0)
	{
		std::vector<uint8_t> image (0x20, 0);
		image[0] = 'S';
		image[1] = '9';
		image[2] = '8';
		image[3] = (uint8_t) version;
		put32 (image, 0x04, tickMult);
		put32 (image, 0x08, tickDiv);
		put32 (image, 0x10, tagOffset);
		put32 (image, 0x14, dataOffset);
		put32 (image, 0x18, loopOffset);
		return image;
	}

	void padTo (std::vector<uint8_t>& image, std::size_t offset)
	{
		if (image.size() < offset)
		{
			image.resize (offset, 0);
		}
	}

	void appendDevice (std::vector<uint8_t>& image, uint32_t devType, uint32_t clock, uint32_t pan = 0)
	{
		put32 (image, image.size(), devType);
		put32 (image, image.size(), clock);
		put32 (image, image.size(), pan);
		put32 (image, image.size(), 0);
	}

	bool load (const std::vector<uint8_t>& image, toybox::midi::SongIr& ir)
	{
		std::string error;
		toybox::formats::s98::S98SongLoader loader;
		return loader.load (image.data(), image.size(), ir, error);
	}

	/** A one-slot song with one Delta-T ROM block, so the collector's ROM path can be tested without
		a VGM container. */
	toybox::midi::SongIr makeOpnBlockSong (toybox::midi::ChipKind kind, uint8_t blockType,
										   const std::vector<uint8_t>& bytes)
	{
		toybox::midi::SongIr ir;
		ir.tickRate = 44100.0;
		ir.chips.push_back ({ kind, 0, 0, 0 });

		toybox::midi::RomBlock block;
		block.memoryType = blockType;
		block.romSize = (uint32_t) bytes.size ();
		block.data = bytes.data ();
		block.size = bytes.size ();
		ir.roms.push_back (block);
		return ir;
	}

	void addDeltaTWrite (toybox::midi::SongIr& ir, uint8_t port, uint8_t reg, uint8_t value)
	{
		toybox::chips::RegisterWrite write;
		write.deviceId = 0;
		write.port = port;
		write.reg = reg;
		write.value = value;
		write.streamOrder = (uint32_t) ir.writes.size ();
		ir.writes.push_back (write);
	}

	bool sameLevels (const std::vector<float>& actual, const std::vector<uint8_t>& range)
	{
		std::vector<float> expected;
		toybox::chips::opn::deltaT::decode (range.data (), range.size (), expected);

		if (actual.size () != expected.size ())
		{
			return false;
		}

		for (std::size_t i = 0; i < expected.size (); ++i)
		{
			if (std::abs (actual[i] - expected[i]) >= 1e-6f)
			{
				return false;
			}
		}

		return true;
	}

	void testS98DeviceTable (void)
	{
		using toybox::formats::s98::chipKindForS98Device;

		check (chipKindForS98Device (1) == ChipKind::ay8910, "S98 device 1 is the YM2149 PSG");
		check (chipKindForS98Device (2) == ChipKind::ym2203, "S98 device 2 is the YM2203");
		check (chipKindForS98Device (3) == ChipKind::ym2612, "S98 device 3 is the YM2612");
		check (chipKindForS98Device (4) == ChipKind::ym2608, "S98 device 4 is the YM2608");
		check (chipKindForS98Device (5) == ChipKind::ym2151, "S98 device 5 is the YM2151");
		check (chipKindForS98Device (6) == ChipKind::ym2413, "S98 device 6 is the YM2413");
		check (chipKindForS98Device (7) == ChipKind::ym3526, "S98 device 7 is the YM3526");
		check (chipKindForS98Device (8) == ChipKind::ym3812, "S98 device 8 is the YM3812");
		check (chipKindForS98Device (9) == ChipKind::ymf262, "S98 device 9 is the YMF262");
		check (chipKindForS98Device (15) == ChipKind::ay8910, "S98 device 15 is the AY-3-8910");
		check (chipKindForS98Device (16) == ChipKind::sn76489, "S98 device 16 is the SN76489");

		check (chipKindForS98Device (0) == ChipKind::unknown, "device 0 is the table terminator, not a chip");
		check (chipKindForS98Device (10) == ChipKind::unknown, "an unsupported device type maps to unknown");
		check (chipKindForS98Device (99) == ChipKind::unknown, "and so does a type beyond the table");
	}

	void testS98V1DefaultOpnaAndTiming (void)
	{
		// v1 has no device table: one OPNA at 7987200 Hz, and zero timing fields take the 10/1000
		// default - 100 Hz, 10 ms a tick.
		std::vector<uint8_t> image = makeHeader ('1', 0, 0, 0x40, 0x30, 0x30);
		padTo (image, 0x40);
		append (image, {
			0x00, 0x28, 0xF0,			// tick 0: device 0 port 0, YM2608 key-on register
			0xFF,						// tick 1
			0xFF,						// tick 2
			0xFE, 0x05,					// advanced 5 + 2 ticks -> tick 9
			0x01, 0x00, 0x80,			// tick 9: device 0 port 1
			0xFD
		});

		toybox::midi::SongIr ir;
		check (load (image, ir), "the v1 image loads");

		if (ir.chips.size() != 1 || ir.writes.size() != 2)
		{
			check (false, "the v1 image has one OPNA slot and two writes");
			return;
		}

		check (ir.chips[0].kind == ChipKind::ym2608, "v1's implicit device is the OPNA");
		check (ir.chips[0].instance == 0, "and it is instance zero");
		check (ir.tickRate == 100.0, "zero timing fields become the 10/1000 default (100 Hz)");
		check (ir.writes[0].sampleTime == 0, "the first write lands on tick 0");
		check (ir.writes[1].sampleTime == 9, "0xFF and 0xFE both advance the clock");
		check (ir.writes[0].port == 0 && ir.writes[1].port == 1, "the command's low bit is the port");
		check (ir.writes[1].reg == 0x00 && ir.writes[1].value == 0x80, "register and value survive");
		check (ir.writes[0].streamOrder < ir.writes[1].streamOrder, "writes keep stream order");
		check (ir.totalTicks == 9, "totalTicks is the clock at the end marker");
		check (ir.roms.empty() && ir.ramCopies.empty() && ir.dacSeeks.empty(),
			   "S98 has no data blocks, RAM copies or DAC seeks");
	}

	void testS98V2DeviceTableAndInstances (void)
	{
		// v2's table is terminated by type 0. Types 1 and 15 both map to AY8910 and share its instance
		// counter, just as libvgm counts instances by the mapped device id.
		std::vector<uint8_t> image = makeHeader ('2', 1, 60, 0x80);	// 60 Hz, a non-default ratio
		appendDevice (image, 1, 1789773);
		appendDevice (image, 15, 2000000);
		appendDevice (image, 3, 7670453);
		appendDevice (image, 0, 0);		// terminator
		image.resize (0x80, 0);

		append (image, {
			0x00, 0x08, 0x0F,			// device 0 (YM2149) -> AY slot 0, instance 0
			0x02, 0x08, 0x0E,			// device 1 (AY-8910) -> AY slot 1, instance 1
			0x04, 0xA4, 0x22,			// device 2 (YM2612) -> slot 2, instance 0
			0xFD
		});

		toybox::midi::SongIr ir;
		check (load (image, ir), "the v2 image loads");

		if (ir.chips.size() != 3 || ir.writes.size() != 3)
		{
			check (false, "the v2 image has three mapped chips and three writes");
			return;
		}

		check (ir.tickRate == 60.0, "v2's explicit tickMult/tickDiv become the time base");
		check (ir.chips[0].kind == ChipKind::ay8910 && ir.chips[0].instance == 0, "device 0 is the first AY");
		check (ir.chips[1].kind == ChipKind::ay8910 && ir.chips[1].instance == 1,
			   "device 1 is the second AY, sharing the mapped kind's counter");
		check (ir.chips[2].kind == ChipKind::ym2612 && ir.chips[2].instance == 0, "device 2 is the OPN2");
		check (ir.writes[0].deviceId == 0 && ir.writes[1].deviceId == 1 && ir.writes[2].deviceId == 2,
			   "each write names its own slot");
		check (ir.writes[2].reg == 0xA4 && ir.writes[2].value == 0x22, "the OPN2 write keeps its bytes");
		check (ir.writes[0].sampleTime == 0, "all three writes share tick zero");
	}

	void testS98V3TableAndDcsgWrites (void)
	{
		// v3 gives the device count at 0x1C; an unknown device is skipped without consuming a slot.
		// DCSG (device 1 here is SN76489 type 16) carries its latch byte in `data`, and address 1 is
		// the Game Gear stereo switch, which is dropped like VGM's 0x4F.
		std::vector<uint8_t> image = makeHeader ('3', 1, 44100, 0xA0);
		put32 (image, 0x1C, 2);
		appendDevice (image, 10, 1000000);		// unsupported type: skipped
		appendDevice (image, 16, 3579545);		// SN76489 -> the only slot
		image.resize (0xA0, 0);

		append (image, {
			0x00, 0x01, 0x02,			// device 0 (unknown): ignored
			0x02, 0x00, 0x9F,			// device 1: latch byte 0x9F in data, address 0
			0x02, 0x01, 0x55,			// device 1: address 1 is GG stereo -> dropped
			0x03, 0x00, 0x8F,			// device 1 port 1: still an ordinary DCSG byte
			0xFD
		});

		toybox::midi::SongIr ir;
		check (load (image, ir), "the v3 image loads");

		if (ir.chips.size() != 1 || ir.writes.size() != 2)
		{
			check (false, "the unknown device takes no slot and the GG stereo write is dropped");
			return;
		}

		check (ir.tickRate == 44100.0, "v3's 1/44100 tick ratio is the time base");
		check (ir.chips[0].kind == ChipKind::sn76489, "device 1 maps to the SN76489");
		check (ir.writes[0].deviceId == 0, "the ignored device's write is not redirected to slot 0");
		check (ir.writes[0].reg == 0x9F && ir.writes[0].value == 0x9F,
			   "a DCSG write stores the data byte as both reg and value (Sn76489Decoder reads reg)");
		check (ir.writes[0].port == 0, "DCSG writes do not use a port");
		check (ir.writes[1].reg == 0x8F && ir.writes[1].value == 0x8F,
			   "and the port bit does not turn a DCSG write into something else");
	}

	void testS98V0DefaultsAndReaderDirect (void)
	{
		std::vector<uint8_t> image = makeHeader ('0', 999, 999, 0x40);
		padTo (image, 0x40);
		append (image, { 0xFD });

		toybox::midi::SongIr ir;
		check (load (image, ir), "a v0 image loads");

		check (ir.chips.size() == 1 && ir.chips[0].kind == ChipKind::ym2608, "v0 defaults to one OPNA");
		check (ir.tickRate == 100.0, "v0 clears both timing fields and takes the default");

		toybox::formats::s98::S98CommandReader reader (image.data(), image.size());
		check (reader.isValid(), "the reader accepts the same image");
		check (reader.version() == 0, "and reports version 0");
		check (reader.tickMult() == 10 && reader.tickDiv() == 1000, "with the effective timing defaults");
		check (reader.timeTicks() == 0, "and a clock that has not moved");

		toybox::formats::s98::S98Command command;
		check (reader.next (command) && command.kind == toybox::formats::s98::S98Command::Kind::end,
			   "0xFD is reported as the end marker");
		check (! reader.next (command), "and nothing follows it");
	}

	void testS98RejectsDamagedImages (void)
	{
		using toybox::formats::s98::S98SongLoader;

		const auto rejects = [&] (const std::vector<uint8_t>& image, const char* message)
		{
			toybox::midi::SongIr ir;
			std::string error;
			S98SongLoader loader;
			check (! loader.load (image.data(), image.size(), ir, error), message);
			check (! error.empty(), "and the loader names the failure");
		};

		rejects ({ 'S', '9', '8' }, "a short image is rejected");
		rejects ({ 'V', 'g', 'm', ' ', 0, 0, 0, 0 }, "a non-S98 signature is rejected");

		{
			std::vector<uint8_t> badVersion = makeHeader ('4', 10, 1000, 0x40);
			padTo (badVersion, 0x40);
			append (badVersion, { 0xFD });
			rejects (badVersion, "an unsupported version is rejected");
		}

		{
			std::vector<uint8_t> badOffset = makeHeader ('1', 0, 0, 0x10);
			rejects (badOffset, "a data offset inside the header is rejected");
		}

		{
			std::vector<uint8_t> pastEnd = makeHeader ('1', 0, 0, 0x100);
			pastEnd.resize (0x40, 0);
			rejects (pastEnd, "a data offset past the image is rejected");
		}

		{
			// One device at 0x20 fills the whole header area up to dataOfs; the terminator entry has no
			// room left, so the v2 table scan itself has to reject it (not the earlier dataOfs check).
			std::vector<uint8_t> noTerminator = makeHeader ('2', 10, 1000, 0x30);
			appendDevice (noTerminator, 4, 7987200);
			rejects (noTerminator, "a v2 device table without its terminator is rejected");
		}

		{
			std::vector<uint8_t> tooMany = makeHeader ('3', 10, 1000, 0x50);
			put32 (tooMany, 0x1C, 4);		// four entries need 0x20 + 0x40 > dataOfs
			padTo (tooMany, 0x50);			// keep the image large enough that the count check is reached
			rejects (tooMany, "a v3 device count that overruns the header is rejected");
		}

		{
			std::vector<uint8_t> truncatedWrite = makeHeader ('1', 0, 0, 0x40);
			padTo (truncatedWrite, 0x40);
			append (truncatedWrite, { 0x00, 0x28 });	// a write with its value missing
			rejects (truncatedWrite, "a write cut off by EOF is rejected");
		}

		{
			std::vector<uint8_t> truncatedVarint = makeHeader ('1', 0, 0, 0x40);
			padTo (truncatedVarint, 0x40);
			append (truncatedVarint, { 0xFE, 0x81 });	// continuation bit set, no next byte
			rejects (truncatedVarint, "a 0xFE wait cut off inside its varint is rejected");
		}

		{
			std::vector<uint8_t> overflowVarint = makeHeader ('1', 0, 0, 0x40);
			padTo (overflowVarint, 0x40);
			append (overflowVarint, { 0xFE, 0x80, 0x80, 0x80, 0x80, 0x10 });
			rejects (overflowVarint, "a varint wider than 32 bits is rejected");
		}
	}

	void testS98OpnaDeltaTUploadBecomesASample (void)
	{
		// An OPNA S98 file uploads its Delta-T sample through port 1 register 0x08 at tick zero, then
		// keys it with 0xA0. The collector has no 0x81 block to read, so it must rebuild the 256 KB
		// image from the same register stream - with the x1 DRAM shift 2, not the fixed ROM shift 5.
		std::vector<uint8_t> image = makeHeader ('1', 0, 0, 0x40);
		padTo (image, 0x40);

		const auto port1 = [&image] (uint8_t reg, uint8_t value)
		{
			append (image, { 0x01, reg, value });		// device 0, port 1
		};

		port1 (0x00, 0x68);			// external-memory write mode
		port1 (0x01, 0x00);			// DRAM x1: page shift 2
		port1 (0x02, 0x01);			// start page 1 -> byte 4
		port1 (0x03, 0x00);
		port1 (0x04, 0x04);			// end page 4 -> last byte 19
		port1 (0x05, 0x00);

		const uint8_t payload[12] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
									  0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC };

		for (const uint8_t byte : payload)
		{
			port1 (0x08, byte);
		}

		port1 (0x09, 0x00);			// DELTA-N 0x4000
		port1 (0x0A, 0x40);
		port1 (0x0B, 0xFF);
		port1 (0x00, 0xA0);			// key on from external memory
		append (image, { 0xFD });

		toybox::midi::SongIr ir;
		check (load (image, ir), "the OPNA upload song loads as SongIr");
		if (ir.chips.size () != 1)
		{
			check (false, "the upload song has one OPNA chip");
			return;
		}

		const auto samples
			= toybox::backends::libvgm::collectOpnDeltaTSamples (ir, 7987200);

		check (samples.size () == 1, "the uploaded Delta-T range is exported as one recording");
		if (samples.empty ())
		{
			return;
		}

		const auto& sample = samples[0];
		check (! sample.isCycle, "a Delta-T recording is a sample, not a wavetable cycle");
		check (sample.values.size () == 32, "16 bytes from byte 4 through 19 decode to 32 levels");
		check (sample.name.find ("opndeltat_") == 0, "its name is the Delta-T sample naming rule");

		const float expectedRate = (float) (0x4000 * 7987200.0 / (144.0 * 65536.0));
		check (std::abs ((float) sample.rate - expectedRate) < 1.0f,
			   "the recording rate is the reference DELTA-N rate, not the playback rate");

		std::vector<uint8_t> range (16, 0);
		for (int i = 0; i < 12; ++i)
		{
			range[(std::size_t) i] = payload[i];
		}

		std::vector<float> expected;
		toybox::chips::opn::deltaT::decode (range.data (), range.size (), expected);

		bool same = sample.values.size () == expected.size ();
		for (std::size_t i = 0; same && i < expected.size (); ++i)
		{
			same = std::abs (sample.values[i] - expected[i]) < 1e-6f;
		}

		check (same, "the exported levels match the bytes uploaded through port 0x08");
	}

	void testS98AcceptsEofWithoutEndMarker (void)
	{
		// libvgm's DoCommand treats EOF as an early end with a warning; the loader accepts what the
		// player would play rather than rejecting a file that plays.
		std::vector<uint8_t> image = makeHeader ('1', 0, 0, 0x40);
		padTo (image, 0x40);
		append (image, { 0xFF, 0x00, 0x28, 0xF0 });

		toybox::midi::SongIr ir;
		check (load (image, ir), "an S98 ending at a command boundary without 0xFD still loads");
		check (ir.writes.size() == 1 && ir.writes[0].sampleTime == 1, "the write before EOF survives");
		check (ir.totalTicks == 1, "and the clock stops at the last wait");
	}

	void testS98V1KeepsTickMultAndReadsMultiByteWait (void)
	{
		// v1 clears only tickDiv (to the 1000 default); a non-zero header tickMult survives, and a
		// 0xFE wait may carry a multi-byte varint.
		std::vector<uint8_t> image = makeHeader ('1', 1, 999, 0x40);
		padTo (image, 0x40);
		append (image, {
			0xFF,						// tick 1
			0xFE, 0x80, 0x01,			// 128 + 2 ticks -> tick 131
			0x00, 0x28, 0xF0,			// write at tick 131
			0xFD
		});

		toybox::formats::s98::S98CommandReader reader (image.data(), image.size());
		check (reader.isValid(), "the v1 header with a non-zero tickMult is valid");
		check (reader.tickMult() == 1 && reader.tickDiv() == 1000,
			   "v1 keeps the header tickMult and takes the default tickDiv");

		toybox::midi::SongIr ir;
		check (load (image, ir), "the image loads");
		check (ir.tickRate == 1000.0, "tickRate is tickDiv / kept tickMult (1000 Hz)");
		check (ir.writes.size() == 1 && ir.writes[0].sampleTime == 131,
			   "a two-byte 0xFE varint advances 2 + 128 ticks before the write");
		check (ir.totalTicks == 131, "totalTicks includes the multi-byte wait");
	}

	void testS98V3InstancesIgnoreUnknownTypes (void)
	{
		// Instances are counted per mapped chip, not per header index: an unknown entry before two
		// YM2612s does not consume an instance number.
		std::vector<uint8_t> image = makeHeader ('3', 10, 1000, 0x90);
		put32 (image, 0x1C, 3);
		appendDevice (image, 10, 1000000);		// unknown
		appendDevice (image, 3, 7670453);		// YM2612 #0
		appendDevice (image, 3, 8000000);		// YM2612 #1
		image.resize (0x90, 0);

		append (image, {
			0x02, 0xA4, 0x22,			// device 1 (first YM2612)
			0x04, 0xA4, 0x23,			// device 2 (second YM2612)
			0xFD
		});

		toybox::midi::SongIr ir;
		check (load (image, ir), "the v3 mixed table loads");
		check (ir.chips.size() == 2, "the unknown device takes no slot");
		if (ir.chips.size() == 2)
		{
			check (ir.chips[0].kind == ChipKind::ym2612 && ir.chips[0].instance == 0,
				   "the first YM2612 is instance 0");
			check (ir.chips[1].kind == ChipKind::ym2612 && ir.chips[1].instance == 1,
				   "the second YM2612 is instance 1");
		}
		check (ir.writes.size() == 2 && ir.writes[0].deviceId == 0 && ir.writes[1].deviceId == 1,
			   "writes target the two mapped slots, not the raw header indices");
	}

	void testOpnDeltaTBlockPathsFollowControl2 (void)
	{
		using Kind = toybox::midi::ChipKind;
		using Variant = toybox::chips::OpnDecoder::Variant;

		// ROM block path, OPNA with no control2 write: the core defaults to x1 DRAM (shift 2), so a
		// start/end pair of pages 1..4 covers bytes 4..19 - not the old fixed shift-5 range.
		{
			std::vector<uint8_t> bytes (0x100);
			for (std::size_t i = 0; i < bytes.size (); ++i)
			{
				bytes[i] = (uint8_t) ((i * 37 + 11) & 0xFF);
			}

			auto ir = makeOpnBlockSong (Kind::ym2608, toybox::chips::OpnDecoder::kOpnaDeltaTBlock, bytes);
			addDeltaTWrite (ir, 1, 0x02, 0x01);
			addDeltaTWrite (ir, 1, 0x03, 0x00);
			addDeltaTWrite (ir, 1, 0x04, 0x04);
			addDeltaTWrite (ir, 1, 0x05, 0x00);
			addDeltaTWrite (ir, 1, 0x09, 0x00);
			addDeltaTWrite (ir, 1, 0x0A, 0x40);
			addDeltaTWrite (ir, 1, 0x00, 0xA0);

			const auto samples = toybox::backends::libvgm::collectOpnDeltaTSamples (ir, 7987200);
			check (samples.size () == 1, "an OPNA block path yields one Delta-T recording");
			if (samples.size () == 1)
			{
				check (samples[0].name == "opndeltat_000004_00010",
					   "without control2 the OPNA block uses the core's x1 DRAM shift 2 (start 4, len 16)");
				const std::vector<uint8_t> range (bytes.begin () + 4, bytes.begin () + 20);
				check (sameLevels (samples[0].values, range),
					   "and decodes the bytes at that shifted range");
			}
		}

		// Same block, control2 = 0x01 (ROM mode) selects shift 5 again.
		{
			std::vector<uint8_t> bytes (0x100);
			for (std::size_t i = 0; i < bytes.size (); ++i)
			{
				bytes[i] = (uint8_t) ((i * 13 + 7) & 0xFF);
			}

			auto ir = makeOpnBlockSong (Kind::ym2608, toybox::chips::OpnDecoder::kOpnaDeltaTBlock, bytes);
			addDeltaTWrite (ir, 1, 0x01, 0x01);		// ROM mode -> shift 5
			addDeltaTWrite (ir, 1, 0x02, 0x01);
			addDeltaTWrite (ir, 1, 0x03, 0x00);
			addDeltaTWrite (ir, 1, 0x04, 0x02);
			addDeltaTWrite (ir, 1, 0x05, 0x00);
			addDeltaTWrite (ir, 1, 0x09, 0x00);
			addDeltaTWrite (ir, 1, 0x0A, 0x40);
			addDeltaTWrite (ir, 1, 0x00, 0xA0);

			const auto samples = toybox::backends::libvgm::collectOpnDeltaTSamples (ir, 7987200);
			check (samples.size () == 1, "control2 ROM mode still yields one recording");
			if (samples.size () == 1)
			{
				check (samples[0].name == "opndeltat_000020_00040",
					   "control2 = 0x01 shifts pages by 5 (start 0x20, len 0x40)");
				const std::vector<uint8_t> range (bytes.begin () + 0x20, bytes.begin () + 0x60);
				check (sameLevels (samples[0].values, range),
					   "and decodes the bytes at the ROM-mode range");
			}
		}

		// OPNB block (0x83): base shift 8, always ROM mode (control2 starts at 0x01).
		{
			std::vector<uint8_t> bytes (0x400);
			for (std::size_t i = 0; i < bytes.size (); ++i)
			{
				bytes[i] = (uint8_t) ((i * 5 + 3) & 0xFF);
			}

			auto ir = makeOpnBlockSong (Kind::ym2610, toybox::chips::OpnDecoder::kOpnbDeltaTBlock, bytes);
			addDeltaTWrite (ir, 0, 0x12, 0x02);		// start page 2 -> 0x200
			addDeltaTWrite (ir, 0, 0x13, 0x00);
			addDeltaTWrite (ir, 0, 0x14, 0x02);		// end page 2 -> 0x2FF
			addDeltaTWrite (ir, 0, 0x15, 0x00);
			addDeltaTWrite (ir, 0, 0x19, 0x00);		// DELTA-N 0x4000 at offset 0x09
			addDeltaTWrite (ir, 0, 0x1A, 0x40);
			addDeltaTWrite (ir, 0, 0x10, 0xA0);		// control at offset 0x00

			const auto samples = toybox::backends::libvgm::collectOpnDeltaTSamples (ir, 8000000);
			check (samples.size () == 1, "an OPNB block path yields one recording");
			if (samples.size () == 1)
			{
				check (samples[0].name == "opndeltat_000200_00100",
					   "the OPNB uses its base shift 8 (start 0x200, len 0x100)");
				const std::vector<uint8_t> range (bytes.begin () + 0x200, bytes.begin () + 0x300);
				check (sameLevels (samples[0].values, range),
					   "and decodes the bytes at the shifted range");
			}
		}

		// A block image that also receives port 0x08 bytes exports the patched bytes, matching what
		// the decoder draws after storeAdpcmBMemory().
		{
			std::vector<uint8_t> block (0x100, 0xA5);
			auto ir = makeOpnBlockSong (Kind::ym2608, toybox::chips::OpnDecoder::kOpnaDeltaTBlock, block);
			addDeltaTWrite (ir, 1, 0x00, 0x68);		// external memory write
			addDeltaTWrite (ir, 1, 0x01, 0x00);		// DRAM x1 -> shift 2
			addDeltaTWrite (ir, 1, 0x02, 0x01);		// start page 1 -> 4
			addDeltaTWrite (ir, 1, 0x03, 0x00);
			addDeltaTWrite (ir, 1, 0x04, 0x04);		// end page 4 -> last byte 19
			addDeltaTWrite (ir, 1, 0x05, 0x00);

			const uint8_t payload[12] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
										  0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC };
			for (const uint8_t byte : payload)
			{
				addDeltaTWrite (ir, 1, 0x08, byte);
			}

			addDeltaTWrite (ir, 1, 0x09, 0x00);
			addDeltaTWrite (ir, 1, 0x0A, 0x40);
			addDeltaTWrite (ir, 1, 0x00, 0xA0);

			const auto samples = toybox::backends::libvgm::collectOpnDeltaTSamples (ir, 7987200);
			check (samples.size () == 1, "a block plus upload still yields one recording");
			if (samples.size () == 1)
			{
				std::vector<uint8_t> expected (16, 0xA5);
				for (int i = 0; i < 12; ++i)
				{
					expected[(std::size_t) i] = payload[i];
				}

				check (samples[0].name == "opndeltat_000004_00010",
					   "the range comes from the DRAM shift the port writes selected");
				check (sameLevels (samples[0].values, expected),
					   "uploaded bytes patch the block copy for export, as the decoder does for the panel");
			}
		}
	}
}

void runS98Tests (void)
{
	testS98DeviceTable ();
	testS98V1DefaultOpnaAndTiming ();
	testS98V2DeviceTableAndInstances ();
	testS98V3TableAndDcsgWrites ();
	testS98V0DefaultsAndReaderDirect ();
	testS98RejectsDamagedImages ();
	testS98OpnaDeltaTUploadBecomesASample ();
	testS98AcceptsEofWithoutEndMarker ();
	testS98V1KeepsTickMultAndReadsMultiByteWait ();
	testS98V3InstancesIgnoreUnknownTypes ();
	testOpnDeltaTBlockPathsFollowControl2 ();
}
