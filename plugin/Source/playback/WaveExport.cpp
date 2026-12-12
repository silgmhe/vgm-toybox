#include "WaveExport.h"

#include "WaveShape.h"
#include "WaveformSource.h"
#include "chips/VoicePatch.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <system_error>
#include <vector>

namespace toybox::playback
{
namespace
{
	void put32 (std::vector<uint8_t>& out, uint32_t value)
	{
		out.push_back ((uint8_t) (value & 0xFF));
		out.push_back ((uint8_t) ((value >> 8) & 0xFF));
		out.push_back ((uint8_t) ((value >> 16) & 0xFF));
		out.push_back ((uint8_t) ((value >> 24) & 0xFF));
	}

	void put16 (std::vector<uint8_t>& out, uint16_t value)
	{
		out.push_back ((uint8_t) (value & 0xFF));
		out.push_back ((uint8_t) ((value >> 8) & 0xFF));
	}

	/** `cycle` stretched to `samples` by repeating each source sample.

		Nearest-neighbour rather than linear, and that is the whole point: the chip quantises, the
		panel draws those quantisation steps, and a wavetable is meant to be the shape that was
		seen. Interpolation has been tried here twice - once from the start, and once only above
		eight bits - and both times it turned a thirty-two-step staircase into a smooth ramp, which
		is a shape the hardware never produced. Depth belongs to the vertical axis; holding a sample
		belongs to the horizontal one, and neither decides the other.

		Integer division keeps this exact for every length that divides 2048, and still lands on a
		step boundary for the ones that do not.
	*/
	std::vector<float> nearest (const std::vector<float>& cycle, std::size_t samples)
	{
		std::vector<float> out;
		out.reserve (samples);

		const auto size = cycle.size ();

		for (std::size_t i = 0; i < samples; ++i)
		{
			out.push_back (cycle[(i * size) / samples]);
		}

		return out;
	}

	/** `cycle` repeated `periods` times, unchanged - a loop for a sampler, not a shape. */
	std::vector<float> repeated (const std::vector<float>& cycle, int periods)
	{
		std::vector<float> out;
		out.reserve (cycle.size () * (std::size_t) std::max (1, periods));

		for (int period = 0; period < periods; ++period)
		{
			out.insert (out.end (), cycle.begin (), cycle.end ());
		}

		return out;
	}

	/** **`values` held at `targetRate` - the same rule as `nearest`, on the other axis.**

		A recording arrives at the rate the chip read its bytes: 8 to 23 kHz on a YM2612, 16 kHz on an
		ADPCM unit. Written at that rate and dropped into a 44.1 or 48 kHz project, the host resamples
		it on import, and that resampling is band-limited to the file's own Nyquist - which is exactly
		where a zero-order hold puts its images. An 8-bit DAC's "grit" *is* those images, so a
		rate-converted sample comes out smoother than the hardware was, and no bit depth brings it back.

		Holding each level for a whole number of output samples keeps the edges inside the file, and a
		file already at the project rate is played without conversion at all. Nearest neighbour, never
		linear: `values[(i * n) / count]` repeats a level and never invents one between two.

		**Two limits worth knowing.** The step count is an integer, so an 8 kHz sample at 44.1 kHz holds
		5.5 points per byte and the code alternates 5 and 6 - a 0.5-sample (11 us) jitter, inaudible but
		not an exact zero-order hold. And this only helps when the target is the rate the file will be
		played at: a project at another rate converts again and smooths the steps anyway, which is why
		the setting defaults to "follow the host" rather than to a fixed rate.
	*/
	std::vector<float> heldAt (const std::vector<float>& values, double rate, double targetRate)
	{
		if (values.size () < 2 || rate <= 0.0 || targetRate <= 0.0
			|| std::abs (targetRate - rate) < 0.5)
		{
			return values;
		}

		const auto count = (std::size_t) std::llround ((double) values.size () * targetRate / rate);

		if (count < 2)
		{
			return values;
		}

		std::vector<float> out;
		out.reserve (count);

		for (std::size_t i = 0; i < count; ++i)
		{
			out.push_back (values[(i * values.size ()) / count]);
		}

		return out;
	}

	/** **A low-pass for computed notes, run before the decimation above.**

		`heldAt` is nearest-neighbour on purpose - for a recording, the code values *are* the truth and
		interpolating between them invents levels the hardware never produced. **A chip simulation is
		the opposite case**: its samples are a dense description of a continuous waveform, and dropping
		every handler of them without filtering folds everything above the new Nyquist back into the
		audible band. Rendered at 55 556 Hz and written at 48 000, that is 24 - 27.8 kHz landing on top
		of the note: a hiss, reported as one on every FM export.

		A windowed sinc rather than a moving average: the aliasing band is narrow (about 3.8 kHz), and a
		box filter wide enough to reach it would also take the top two octaves of the timbre with it.
		Forty percent of the target rate is the cut-off - below the 24 kHz Nyquist of a 48 kHz file, and
		above anything an FM patch puts real energy in.

		**Only the note path uses this.** `writeSampleWav` keeps `heldAt` alone, which is the whole
		reason the two paths exist apart.
	*/
}

std::vector<float> cycleOf (const ChannelState& channel)
{
	// **One function, two callers** - see WaveformSource.h. The window and this exporter must never
	// disagree about what the channel's waveform is, and the way to guarantee that is to ask the
	// same question in the same place rather than to keep two answers in step.
	return waveformOf (channel);
}

bool hasPeriodicShape (const ChannelState& channel)
{
	return channel.waveKind != (int) waveform::Kind::delta
		   && cycleOf (channel).size () >= 2;
}

int nativeBits (int waveKind)
{
	switch ((waveform::Kind) waveKind)
	{
	case waveform::Kind::pulse:		return 1;	// two levels, and no more
	case waveform::Kind::noise:		return 1;
	case waveform::Kind::triangle:	return 4;	// the counter runs to thirty-two, so sixteen steps
	case waveform::Kind::saw:		return 4;	// the VRC6's ramp is a four-bit counter
	case waveform::Kind::stored:	return 6;	// FDS is six bits, N163 four - six loses nothing
	case waveform::Kind::delta:		return 16;	// a mark, not a sample; nothing to snap
	case waveform::Kind::fm:		return 16;	// an analogue sum, which has no steps at all
	default:						return 16;
	}
}

namespace
{
	/** A RIFF file of thirty-two-bit floats.

		`marker` is written as the `clm ` chunk when it is not empty, and it is the only thing that
		separates the two destinations: a wavetable carries it so a synth can read the file as one
		cycle, and a sample carries none so the same synth reads it as audio.

		Four bytes per sample, because these are floats. The first version wrote sixteen-bit PCM,
		which is a legal wav and the wrong container: a reference wavetable from a wavetable synth
		is float32 - its fmt chunk carries format tag 3 - and quantising to seventeen levels only
		reads as steps if the values are the levels. Rounded into an integer scale they are the same
		shape with a different ruler, and the synth rescales what it is handed.
	*/
	bool writeFloat32Wav (const std::string& path, const std::vector<float>& samples,
						  uint32_t sampleRate, const std::string& marker)
	{
		const auto dataBytes = (uint32_t) samples.size () * 4u;

		std::vector<uint8_t> fmtChunk;
		{
			put32 (fmtChunk, 16u);				// chunk size
			put16 (fmtChunk, 3u);				// IEEE float
			put16 (fmtChunk, 1u);				// mono
			put32 (fmtChunk, sampleRate);
			put32 (fmtChunk, sampleRate * 4u);	// byte rate
			put16 (fmtChunk, 4u);				// block align
			put16 (fmtChunk, 32u);				// bits per sample
		}

		std::vector<uint8_t> clmChunk;

		if (! marker.empty ())
		{
			put32 (clmChunk, (uint32_t) marker.size ());
			clmChunk.insert (clmChunk.end (), marker.begin (), marker.end ());
		}

		std::vector<uint8_t> header;
		header.reserve (44 + clmChunk.size ());

		// "WAVE", then each chunk's eight-byte header plus its body: fmt always, clm only when
		// there is a marker, data always.
		const auto bodyBytes = 4u
							   + 8u + (uint32_t) fmtChunk.size ()
							   + (clmChunk.empty () ? 0u : 8u + (uint32_t) clmChunk.size ())
							   + 8u + dataBytes;

		header.insert (header.end (), { 'R', 'I', 'F', 'F' });
		put32 (header, bodyBytes);
		header.insert (header.end (), { 'W', 'A', 'V', 'E' });

		header.insert (header.end (), { 'f', 'm', 't', ' ' });
		header.insert (header.end (), fmtChunk.begin (), fmtChunk.end ());

		if (! clmChunk.empty ())
		{
			header.insert (header.end (), { 'c', 'l', 'm', ' ' });
			header.insert (header.end (), clmChunk.begin (), clmChunk.end ());
		}

		header.insert (header.end (), { 'd', 'a', 't', 'a' });
		put32 (header, dataBytes);

		std::ofstream file (path, std::ios::binary | std::ios::trunc);

		if (! file)
		{
			return false;
		}

		std::vector<uint8_t> fileBytes = header;
		fileBytes.reserve (header.size () + dataBytes);

		for (const float sample : samples)
		{
			// The value goes straight out: a float wav has no scale to lose the levels on, and the
			// reference file's levels sit exactly on -1, -0.875, ... 1.0.
			uint32_t bits = 0;
			static_assert (sizeof (float) == sizeof (uint32_t), "a float is four bytes here");

			std::memcpy (&bits, &sample, sizeof (bits));
			put32 (fileBytes, bits);
		}

		file.write (reinterpret_cast<const char*> (fileBytes.data ()),
					(std::streamsize) fileBytes.size ());

		return file.good ();
	}
} // namespace

float quantiseSample (float value, int bits)
{
	const auto clamped = std::clamp (bits, 1, kMaxBits);

	// `steps` is the number of intervals, so a one-bit shape has one and lands on two levels.
	// Scaling through 0..1 rather than -1..1 keeps the rounding symmetric at both rails: a value
	// that is already at +1 stays there instead of being rounded past it.
	//
	// ldexp rather than `1 << clamped`: at thirty-two bits that shift is undefined, and a double
	// has the fifty-three bits of mantissa this needs to land exactly on 2^32 - 1.
	const auto steps = std::ldexp (1.0, clamped) - 1.0;

	const auto scaled = (double) (std::clamp) (value, -1.0f, 1.0f) * 0.5 + 0.5;
	const auto snapped = std::round (scaled * steps) / steps;

	return (float) (snapped * 2.0 - 1.0);
}

namespace
{
	/** **The one place a cycle becomes a file.** Both the snapshot button (`writeCycleWav`, from a
		`ChannelState`) and the whole-song export (`writeCycleSamples`, from a `DecodedSample`) land
		here, so the depth, the repeat and the one-period marker cannot drift apart between them.

		`depth <= 0` means "take the levels as they are": the collectors already decoded the chip's
		own scale, and quantising again would turn a five-bit table into a coarser one.
	*/
	bool writeCycleFile (const std::string& path, const std::vector<float>& cycle,
						 ExportMode mode, double seconds, int depth)
	{
		if (path.empty () || cycle.size () < 2)
		{
			return false;
		}

		std::vector<float> samples;
		auto sampleRate = (uint32_t) kWavetableRate;

		if (mode == ExportMode::single)
		{
			// Every source sample is held, at every depth: a thirty-two-point cycle becomes thirty-two
			// platforms however many levels sit on them. That is the shape the chip's counter produces
			// and the shape the panel draws, and a reference wavetable of the same wave contains.
			//
			// Depth is a vertical property only. An earlier version interpolated above eight bits, on
			// the argument that a thirty-two-step platform is an artefact once the levels are fine -
			// but that replaced the shape with a ramp the hardware never produced, which is a larger
			// change than the one it was trying to fix.
			samples = nearest (cycle, kWavetableSamples);
		}
		else
		{
			// One period is 1 / kReferenceHz of a second, so the rate follows from the cycle's own
			// length and the requested duration decides how many periods fit. 256 samples - the
			// longest table any backend here produces - works out to 112 kHz, inside what a sampler
			// will take; nothing longer exists to push it over.
			sampleRate = (uint32_t) std::lround (kReferenceHz * (double) cycle.size ());

			const auto duration = (std::clamp) (seconds, 0.1, 10.0);
			const auto periods = std::max (1, (int) std::lround (duration * kReferenceHz));

			samples = repeated (cycle, periods);
		}

		// Depth is applied here rather than inside the writer: the writer's job is the container, and a
		// sample file wants the same bytes whatever depth produced them.
		if (depth > 0)
		{
			for (auto& sample : samples)
			{
				sample = quantiseSample (sample, depth);
			}
		}

		// The one-period marker, for the destination that reads one period. Its format is plain ASCII
		// and was read off a reference file - "<!>" followed by the samples per cycle - and without it
		// a wavetable synth treats the file as an ordinary short recording and refuses to import it
		// onto the oscillator. A looped file is audio and gets none.
		const auto marker = (mode == ExportMode::single)
							  ? "<!>" + std::to_string (kWavetableSamples)
									+ " 00000000 wavetable (www.xferrecords.com)"
							  : std::string ();

		return writeFloat32Wav (path, samples, sampleRate, marker);
	}
}

/** **A note is neither a cycle nor a recording.**

	A cycle is repeated to fill the requested duration and its sample rate is *derived* from its
	length. A recording carries the rate the chip read it at. A note already has its own duration -
	one pass of the envelope - so both rules are wrong for it: repeating it plays the attack over
	and over, and deriving a rate from three thousand samples puts it somewhere near 140 MHz, which
	is a very short sound at a very high pitch. That was the first version's output.

	So it is written once, at the rate it was computed.
*/
bool writeNoteFile (const ChannelState& channel, const std::string& path, int bits,
					double targetRate)
{
	if (channel.noteWaveform == nullptr || channel.noteWaveform->empty ())
	{
		return false;
	}

	const auto depth = (bits == kNativeBits) ? 16 : std::clamp (bits, 1, kMaxBits);
	auto values = *channel.noteWaveform;

	// **The rate the note was actually rendered at**, and if nobody recorded one, the rate its chip
	// produces - not a guess. The fallback used to be a constant 8 000, which is the panel's rate and
	// therefore exactly the lie the comment on this line warns about: a file declaring 8 kHz about
	// samples made at 53 267 is not a small mistake, and the chip's own rate is knowable from the
	// patch standing right there.
	const auto source = (channel.noteWaveformRate > 0.0f) ? (double) channel.noteWaveformRate
		: (channel.voicePatch != nullptr ? chips::noteRateFor (channel.voicePatch->model) : 0.0);

	// Nothing to declare: writing it anyway would put a number in the header that no one chose.
	if (source <= 0.0)
	{
		return false;
	}
	const auto target = (targetRate > 0.0) ? targetRate : source;

	// **Filtered before it is thinned, and this is where a note differs from a recording.** A chip
	// simulation at 55 556 Hz carries harmonics up to 27.8 kHz; dropping two thirds of the samples
	// to reach 48 000 folds everything above 24 kHz back into the audible band, which is the hiss
	// every FM export had. `writeSampleWav` keeps the nearest-neighbour rule - for a recording the
	// code values are the truth.
	//
	// **Before quantisation**, because the filter works on the continuous values: rounding first and
	// filtering after would round twice, and the second rounding is not the one the depth asked for.
	values = lowPassedForDecimation (values, source, target);

	// **A mono chip sounds twice as loud as one channel of it.** The YM2203 has a single output; the
	// player fans it out to both channels, so the same patch measured in a mixer reads 6 dB above a
	// file that holds one channel - reported as "playback is louder than the export", and confirmed by
	// comparing two exports: a YM2203 and a YM2151 of the same kind both peaked at 0.175, and only the
	// mono one sounded quiet.
	//
	// **A fixed gain, not normalisation.** It does not follow the note's peak, so a quiet patch stays
	// quiet relative to a loud one - the reason normalisation was removed from this path.
	//
	// The OPL2 family is mono as well and will need this when it can export a computed note at all;
	// it is listed by model rather than by "channels == 1" because the engine has no such field.
	const bool monoChip = channel.voicePatch != nullptr
						  && channel.voicePatch->model == chips::ChipModel::ym2203;

	if (monoChip)
	{
		// **Not clamped, and that is deliberate.** These files are 32-bit float, which carries values
		// past full scale exactly; a patch that already peaked above half therefore writes above
		// 0 dBFS and comes back with one fader move in the DAW. Clamping would instead bake in
		// saturation distortion, which nothing downstream can undo - a loss traded for a gain that
		// was never lost.
		for (auto& sample : values)
		{
			sample *= 2.0f;
		}
	}

	if (depth > 0)
	{
		for (auto& sample : values)
		{
			sample = quantiseSample (sample, depth);
		}
	}

	// Still held rather than interpolated on the way down - the filter above has already removed what
	// would alias, and inventing points between the survivors would soften the attack for nothing.
	const auto held = heldAt (values, source, target);

	return writeFloat32Wav (path, held, (uint32_t) std::lround (target), std::string ());
}

bool writeCycleWav (const ChannelState& channel, const std::string& path,
					ExportMode mode, double seconds, int bits, double targetRate)
{
	// A computed note goes out as itself - see writeNoteFile for why the cycle rules do not apply.
	if (channel.noteWaveform != nullptr && ! channel.noteWaveform->empty ())
	{
		return writeNoteFile (channel, path, bits, targetRate);
	}

	const auto cycle = cycleOf (channel);

	if (cycle.size () < 2)
	{
		return false;
	}

	// Whatever the chip produced is what gets written unless the user asked for a depth.
	const auto depth = (bits == kNativeBits) ? nativeBits (channel.waveKind)
											 : std::clamp (bits, 1, kMaxBits);

	return writeCycleFile (path, cycle, mode, seconds, depth);
}

bool isSampledChannel (const ChannelState& channel)
{
	// **A declared rate is not enough to call something a sample.** A wavetable channel walks its
	// table at one too, and treating it as a recording skipped the depth, the one-period marker and
	// the repeat - the table went out as raw floats with the user's bit-depth setting ignored.
	return channel.sampleRate > 0.0f && ! channel.tableWave
		   && channel.waveValues ().size () >= 2;
}

bool writeSampleWav (const ChannelState& channel, const std::string& path, double targetRate)
{
	// **A table must never reach this function.** Everything below writes the bytes as they are:
	// no depth, no one-period marker, no repeat - correct for a recording, and the exact opposite
	// of what a wavetable needs. The guard is `isSampledChannel`, which excludes `tableWave`; this
	// note is here because the failure is invisible in the output (a legal wav of the right length)
	// and shows up only as "the depth setting does nothing".
	if (path.empty () || ! isSampledChannel (channel))
	{
		return false;
	}

	// The rate the chip reads the bytes at, not a wavetable's fixed 44100: a drum sampled at
	// 11 kHz and written as 44 kHz is the same drum three octaves down and four times too long.
	//
	// `targetRate` says where the file will be played. Holding the levels at the project's rate is
	// what keeps the staircase: a file at its own 8..23 kHz is resampled on import and the images
	// that make an 8-bit DAC sound like one are filtered away (see `heldAt`).
	const auto source = (double) std::lround (channel.sampleRate);
	const auto target = (targetRate > 0.0) ? targetRate : source;
	const auto values = heldAt (channel.waveValues (), source, target);

	return writeFloat32Wav (path, values, (uint32_t) std::lround (target), std::string ());
}

std::string legalFileName (const std::string& name)
{
	std::string out;
	out.reserve (name.size ());

	for (const char c : name)
	{
		switch (c)
		{
		// A space is legal everywhere and awkward everywhere: it survives a copy into a shell, a
		// URL and a sampler's file list only if the reader remembers to quote it.
		case ' ':
			out.push_back ('-');
			break;

		case '/': case '\\': case ':': case '*': case '?':
		case '"': case '<': case '>': case '|':
			out.push_back ('_');
			break;

		default:
			out.push_back (c);
			break;
		}
	}

	// Windows refuses a name ending in a space or a dot, and leading spaces read as an accident.
	// The hyphen is in both sets because a space became one a few lines up: without it, a name
	// that started as "  Wave 8  " keeps the two hyphens its leading spaces turned into.
	const auto first = out.find_first_not_of (" .-");
	const auto last = out.find_last_not_of (" .-");

	out = (first == std::string::npos) ? std::string () : out.substr (first, last - first + 1);

	return out.empty () ? std::string ("unnamed") : out;
}

bool hasSomethingToWrite (const ChannelState& channel)
{
	// **A row that cannot be heard has nothing to write.** On the YMF271 a row is a slot, and an
	// operator whose output only modulates another one still has a pitch, a key and a synthesised
	// cycle - `hasPeriodicShape` below would happily hand one over. Nothing plays it, so a drag
	// would produce a file the song never contains. `audible` is true for every other chip's
	// channels, which is why this costs them nothing.
	if (! channel.audible)
	{
		return false;
	}

	// A sample is one thing and a period is another, and a channel has one or the other. Neither
	// means no file: MMC5's PCM before anything was captured is the case that reaches here most.
	return isSampledChannel (channel) || hasPeriodicShape (channel);
}

std::string dragExportFolder (void)
{
	namespace fs = std::filesystem;

	std::error_code ec;
	const auto root = fs::temp_directory_path (ec);

	// An empty string rather than a guess: a caller with nowhere to write says so, instead of
	// writing into the working directory - which for a plugin build is the host's, not ours.
	if (ec || root.empty ())
	{
		return {};
	}

	return (root / "VGMToybox" / "drag-export").string ();
}

int clearDragCache (const std::string& folder, double retentionSeconds)
{
	namespace fs = std::filesystem;

	if (folder.empty ())
	{
		return 0;
	}

	std::error_code ec;

	if (! fs::is_directory (folder, ec))
	{
		return 0;
	}

	const auto retention = std::chrono::duration_cast<fs::file_time_type::duration> (
		std::chrono::duration<double> (std::max (0.0, retentionSeconds)));

	const auto now = fs::file_time_type::clock::now ();

	// Collected first, removed after: removing while a directory iterator is walking it is safe on
	// both platforms this ships to, but it is the kind of safe that depends on a paragraph of the
	// standard rather than on the code saying what it means.
	std::vector<fs::path> doomed;

	for (fs::directory_iterator it (folder, ec), end; ! ec && it != end; it.increment (ec))
	{
		std::error_code entryError;

		if (! it->is_regular_file (entryError) || entryError)
		{
			continue;
		}

		if (it->path ().extension () != ".wav")
		{
			continue;
		}

		const auto written = fs::last_write_time (it->path (), entryError);

		if (entryError)
		{
			continue;
		}

		// A file stamped in the future is one copied in with its timestamps kept; counting that as
		// infinitely old would delete something that arrived a moment ago.
		if (written <= now && now - written > retention)
		{
			doomed.push_back (it->path ());
		}
	}

	int removed = 0;

	for (const auto& path : doomed)
	{
		std::error_code removeError;

		if (fs::remove (path, removeError))
		{
			++removed;
		}
	}

	return removed;
}

std::string dragExportName (const std::string& stem, const std::tm& local,
							const std::function<bool (const std::string&)>& exists)
{
	// Seconds, not milliseconds: a name a person can read and a file a person can find. Two drags
	// inside one second are handled by the suffix, not by more digits.
	char stamp[32] = {};
	std::snprintf (stamp, sizeof (stamp), "%04d_%02d%02d_%02d%02d%02d",
				   local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
				   local.tm_hour, local.tm_min, local.tm_sec);

	const auto base = stem + "_" + stamp;

	auto candidate = base + ".wav";

	// Every pass makes a name that did not exist a moment ago, so this ends as soon as the
	// filesystem agrees. The bound is there because `exists` is a caller's function and could answer
	// about something else entirely - but reaching it means no name was free, and returning one that
	// was not would overwrite a file the user still has. An empty answer says so instead.
	for (int n = 2; exists (candidate); ++n)
	{
		if (n > 999)
		{
			return {};
		}

		candidate = base + "-" + std::to_string (n) + ".wav";
	}

	return candidate;
}

ShapeWrite writeChannelShape (const ChannelState& channel, const std::string& path,
							  ExportMode mode, double seconds, int bits, double targetRate)
{
	if (! hasSomethingToWrite (channel))
	{
		return ShapeWrite::nothingToWrite;
	}

	// A channel that carries a sample is a recording, not a shape, and it goes out as audio at the
	// rate the chip reads it - in both modes, because repeating a drum hit is not a wavetable and a
	// period of one is not a period either.
	//
	// **"Carries a sample" is not "has a rate".** A wavetable reports one too (it walks its table
	// per second), so the decision belongs to `isSampledChannel` and its `tableWave` exclusion - a
	// table that reaches the branch below loses the depth and the marker, and looks merely smooth.
	if (isSampledChannel (channel))
	{
		return writeSampleWav (channel, path, targetRate) ? ShapeWrite::written
														 : ShapeWrite::failed;
	}

	return writeCycleWav (channel, path, mode, seconds, bits, targetRate) ? ShapeWrite::written
																		 : ShapeWrite::failed;
}

ExportOutcome exportWavetables (const ChipStateSnapshot& snapshot, const std::string& folder,
								 ExportMode mode, double seconds, int bits, double targetRate)
{
	ExportOutcome outcome;
	outcome.channelsSeen = (int) snapshot.channels.size ();

	const auto base = folder.empty () ? std::string (".") : folder;

	// A name that repeats gets a suffix rather than overwriting its neighbour. The row number this
	// used to append guaranteed uniqueness, and it cost every name a second digit that meant
	// nothing to a reader - "2A03_Pulse 1_1.wav".
	std::map<std::string, int> used;

	for (std::size_t i = 0; i < snapshot.channels.size (); ++i)
	{
		const auto& channel = snapshot.channels[(std::size_t) i];

		// Before the name, not after: a channel that writes nothing must not take a number and push
		// the file behind it to `_2`.
		if (! hasSomethingToWrite (channel))
		{
			++outcome.skippedSample;
			continue;
		}

		auto stem = legalFileName (channel.chipName) + "_" + legalFileName (channel.name);

		if (stem.size () > 180)
		{
			// Most filesystems stop at 255 bytes for the whole name; the suffix and extension
			// need room to land.
			stem.resize (180);
		}

		const auto seen = ++used[stem];
		const auto name = stem + (seen > 1 ? "_" + std::to_string (seen) : "") + ".wav";

		const auto path = base + "/" + name;

		// `nothingToWrite` cannot happen here: the check above already took that branch, which is
		// what keeps it from taking a name on the way out.
		//
		// **The same `targetRate` the drag path passes.** Without it this wrote at whatever rate the
		// samples happened to be made at, so a YM2151 row exported at 55 930 from here and 48 000
		// from a drag - and the drag's own comment claimed the two could not differ.
		if (writeChannelShape (channel, path, mode, seconds, bits, targetRate) == ShapeWrite::written)
		{
			++outcome.written;
		}
		else
		{
			++outcome.failed;
		}
	}

	return outcome;
}

bool writeWavFile (const std::string& path, const std::vector<float>& values, double rate)
{
	// A rate that rounds to zero would make a file no decoder can place on a timeline. It cannot
	// happen from a backend that fills `rate` correctly, and it is cheaper to refuse than to write
	// a WAV whose fmt chunk says 0 Hz.
	if (rate < 0.5)
	{
		return false;
	}

	return writeFloat32Wav (path, values, (uint32_t) std::lround (rate), std::string ());
}

int writeSamples (const std::vector<DecodedSample>& samples, const std::string& folder,
				  double maxSeconds, int* truncated, double targetRate)
{
	int written = 0;

	for (const auto& sample : samples)
	{
		// **This is the recording path.** A wavetable cycle has levels rather than a duration, and
		// holding it at the host's rate would write a short tone instead of a table - wrong shape
		// for a wavetable synth, wrong length for a sampler. Cycles go to `writeCycleSamples`.
		if (sample.isCycle)
		{
			continue;
		}

		if (sample.values.empty ())
		{
			continue;
		}

		// **A sample that is a whole bank has to stop somewhere.** The driver's `end` register can
		// point at the end of the ROM, and a minute-long "sample" is not a sample. Truncating here
		// rather than in each collector gives every chip one rule, and changing the limit needs no
		// reload: the levels are already decoded.
		std::vector<float> values;

		const double limit = (maxSeconds > 0.0 && sample.rate > 0.0) ? maxSeconds * sample.rate : 0.0;

		if (limit >= 1.0 && (double) sample.values.size () > limit)
		{
			values.assign (sample.values.begin (), sample.values.begin () + (std::size_t) limit);

			if (truncated != nullptr)
			{
				++*truncated;
			}
		}
		else
		{
			values = sample.values;
		}

		const auto path = folder + "/" + legalFileName (sample.name) + ".wav";

		// **The file may be written for a different rate than the chip read it at.** Holding the
		// levels at the target keeps the staircase that a project's own resampling would smooth away.
		const auto target = (targetRate > 0.0) ? targetRate : sample.rate;
		const auto held = heldAt (values, sample.rate, target);

		if (writeWavFile (path, held, target))
		{
			++written;
		}
	}

	return written;
}

std::vector<DecodedSample> recordsOnly (const std::vector<DecodedSample>& samples)
{
	std::vector<DecodedSample> out;
	out.reserve (samples.size ());

	for (const auto& sample : samples)
	{
		if (! sample.isCycle)
		{
			out.push_back (sample);
		}
	}

	return out;
}

std::vector<DecodedSample> cyclesOnly (const std::vector<DecodedSample>& samples)
{
	std::vector<DecodedSample> out;
	out.reserve (samples.size ());

	for (const auto& sample : samples)
	{
		if (sample.isCycle)
		{
			out.push_back (sample);
		}
	}

	return out;
}

ExportOutcome writeCycleSamples (const std::vector<DecodedSample>& samples, const std::string& folder,
								 ExportMode mode, double seconds, int bits)
{
	ExportOutcome outcome;
	outcome.channelsSeen = (int) samples.size ();

	const auto base = folder.empty () ? std::string (".") : folder;

	// `kNativeBits` means the chip's own depth. These levels already are the chip's own depth - the
	// collector decoded them - so the file carries them unchanged rather than snapping them again.
	const auto depth = (bits == kNativeBits) ? 0 : (std::clamp) (bits, 1, kMaxBits);

	for (const auto& sample : samples)
	{
		if (! sample.isCycle || sample.values.size () < 2)
		{
			++outcome.skippedSample;
			continue;
		}

		const auto path = base + "/" + legalFileName (sample.name) + ".wav";

		if (writeCycleFile (path, sample.values, mode, seconds, depth))
		{
			++outcome.written;
		}
		else
		{
			++outcome.failed;
		}
	}

	return outcome;
}

} // namespace toybox::playback
