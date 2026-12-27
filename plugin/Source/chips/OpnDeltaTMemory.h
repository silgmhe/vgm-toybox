#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace toybox::chips::opn
{

/** The power-of-two mask the OPN cores wrap a ROM address with.
	Kept here because the decoder and the offline Delta-T collector read the same images. */
inline uint32_t pow2Mask (std::size_t size)
{
	if (size == 0)
	{
		return 0;
	}

	uint32_t mask = (uint32_t) (size - 1);
	mask |= mask >> 1;
	mask |= mask >> 2;
	mask |= mask >> 4;
	mask |= mask >> 8;
	mask |= mask >> 16;
	return mask;
}

/** The Delta-T (OPNA/OPNB ADPCM-B) register and external-memory addressing model.

	This is the subset of libs/libvgm/emu/cores/ymdeltat.c that decides where a byte written to
	the ADPCM data port lands and which addresses a later key-on reads: register 0x01 selects the
	port shift (DRAM x1 shifts 3 bits less than ROM/x8 DRAM - OPNA base 5, OPNB base 8), 0x02/0x03
	and 0x04/0x05 hold the start and end pages in that unit, and control 0x00's 0x40|0x20 mode
	makes data-port writes fill the image starting at `start`.

	Two readers share it: `OpnDecoder` (which fills its image from port writes and draws what a
	key-on plays) and `collectOpnDeltaTSamples` (which cuts recordings out of the same image). Two
	independent copies of this arithmetic would disagree exactly on the S98 drives that upload
	through port 0x08, where the default DRAM shift is 2 and a fixed shift 5 reads the wrong bytes.

	`write` returns true with `byteAddress` (the chip's own byte address, not yet masked by the
	image size) when the write placed a byte in external memory. */
struct DeltaTMemory
{
	uint8_t regs[16] = {};
	uint8_t portState = 0;
	uint8_t control2 = 0;
	uint8_t memRead = 0;
	uint8_t portShift = 0;
	uint8_t portShiftBase = 5;
	bool opnbMode = false;

	/** Byte address of the current start/end page, already shifted by the port shift. */
	uint32_t start = 0;
	uint32_t end = 0;
	uint32_t limit = 0;

	/** The core's `now_addr`, kept in half-byte units (byte address * 2). */
	uint32_t nowAddr = 0;

	void reset (bool isOpnb, int baseShift)
	{
		*this = DeltaTMemory {};

		opnbMode = isOpnb;
		portShiftBase = (uint8_t) std::max (0, baseShift);
		// ymdeltat.c: the OPNB starts in ROM mode (control2 = 1), the OPNA in control2 = 0.
		control2 = opnbMode ? 0x01 : 0x00;
		refreshShift();
	}

	int shift (void) const { return (int) portShift; }

	uint32_t address (uint16_t page) const
	{
		return (uint32_t) page << portShift;
	}

	/** Applies one Delta-T register write. The offset is relative to the chip's ADPCM-B block
		(0x00..0x0F on the OPNA port 1, 0x10..0x1F mapped down on the OPNB port 0). */
	bool write (int offset, uint8_t value, uint32_t& byteAddress, uint8_t& byte)
	{
		if (offset < 0 || offset >= 16)
		{
			return false;
		}

		regs[offset] = value;

		switch (offset)
		{
		case 0x00:
		{
			uint8_t v = value;
			if (opnbMode)
			{
				v |= 0x20;		// the OPNB has no external-memory bit; it is always external
			}

			portState = (uint8_t) (v & (0x80 | 0x40 | 0x20 | 0x10 | 0x01));

			if ((portState & 0x20) != 0)
			{
				nowAddr = start << 1;
				memRead = 2;
			}
			else
			{
				nowAddr = 0;
			}

			if ((portState & 0x01) != 0)
			{
				portState = 0;
			}
			break;
		}

		case 0x01:
		{
			uint8_t v = value;
			if (opnbMode)
			{
				v = (uint8_t) ((v & ~0x03u) | (control2 & 0x03u));
			}

			if ((control2 & 0x03u) != (v & 0x03u))
			{
				control2 = v;
				refreshShift();
				refreshAddresses();
			}
			else
			{
				control2 = v;
			}
			break;
		}

		case 0x02:
		case 0x03:
			start = (((uint32_t) regs[0x03] << 8) | (uint32_t) regs[0x02]) << portShift;
			break;

		case 0x04:
		case 0x05:
			end = ((((uint32_t) regs[0x05] << 8) | (uint32_t) regs[0x04]) << portShift)
				  | ((1u << portShift) - 1u);
			break;

		case 0x0C:
		case 0x0D:
			limit = (((uint32_t) regs[0x0D] << 8) | (uint32_t) regs[0x0C]) << portShift;
			break;

		case 0x08:
			if ((portState & 0xE0) == 0x60)
			{
				if (memRead != 0)
				{
					nowAddr = start << 1;
					memRead = 0;
				}

				if (nowAddr != (end << 1))
				{
					byteAddress = nowAddr >> 1;
					byte = value;
					nowAddr += 2;
					return true;
				}
			}
			break;

		default:
			break;
		}

		return false;
	}

private:
	void refreshShift (void)
	{
		static const uint8_t kDramRightShift[4] = { 3, 0, 0, 0 };
		portShift = (uint8_t) std::max (0, (int) portShiftBase - (int) kDramRightShift[control2 & 0x03u]);
	}

	void refreshAddresses (void)
	{
		start = (((uint32_t) regs[0x03] << 8) | (uint32_t) regs[0x02]) << portShift;
		end = ((((uint32_t) regs[0x05] << 8) | (uint32_t) regs[0x04]) << portShift)
			  | ((1u << portShift) - 1u);
		limit = (((uint32_t) regs[0x0D] << 8) | (uint32_t) regs[0x0C]) << portShift;
	}
};

} // namespace toybox::chips::opn
