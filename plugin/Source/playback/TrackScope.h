#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "chips/ChipTypes.h"
#include "settings/SettingsDefaults.h"

namespace toybox::playback::scope
{

/** The windowing and display constants of the oscilloscope. They are not preferences (so they are
	not in `SettingsDefaults.h`): they define what the trigger search and the normaliser mean.

	- `kTriggerDecaySeconds`: the peak normaliser's falloff - a loud note should not shrink the
	  trace on the next frame, but must not keep a quiet passage tiny for long either.
	- `kAmplitudeFill`: the fraction of the tile the normalised waveform may use (leaves margin).
	- `kSilenceAcPeak`: below this AC peak the track is drawn as a flat line instead of magnifying
	  residual noise into a false waveform.
	- `kMinFullScalePeak`: the largest gain the normaliser applies - a near-silent signal is not
	  blown up further than this.
	- `kFixedScale`: fixed-scale mode maps full scale (+/-1.0) onto the tile at this scale.
	- `kMinHistorySeconds`: the shortest history a ring may hold, independent of the sample rate.
*/
constexpr double kTriggerDecaySeconds = 0.45;
constexpr double kAmplitudeFill = 0.86;
constexpr double kSilenceAcPeak = 0.0005;
constexpr double kMinFullScalePeak = 0.010;
constexpr double kFixedScale = 1.0;
constexpr double kMinHistorySeconds = 0.3;

/** Per-tile visual amplitude zoom bounds (D15/D18): the fixed-scale multiplier from Alt+wheel.
	The lower bound is a track constant; the upper bound is the user's `scope.maxAmplitudeZoom`
	(default `settings::scope::defaultMaxAmplitudeZoom`). */
constexpr double kMinAmplitudeZoom = 0.25;

/** How many theme colours the oscilloscope palette has (Theme::scopeColor wraps modulo this). */
constexpr int kScopeColorCount = 32;

/** How the trace is aligned in its tile. */
enum class TriggerMode
{
	peak,		// FamiStudio's PeakSpeedTrigger, the default
	rising,		// the first rising zero crossing
	off			// newest `windowSamples` samples, no alignment and no hold
};

/** Which source picks a track's colour. The slot itself is resolved by `colorSlot()`. */
enum class ColorMode
{
	family,		// the channel family's fixed slot (0..6)
	chip,		// the chip card entry the track belongs to
	single,		// slot 0 for every track
	track		// the track's own index
};

/** What a track tile draws while its track is muted or excluded by another track's solo (D14). */
enum class MutedDisplayMode
{
	zero,		// draw a centred flat line immediately
	freeze		// keep the last audible frame without updating its trace state
};

/** Per-track state that persists between frames: the normaliser's decayed peak and the held
	trigger position. Reset by the panel when the ring's generation changes. */
struct TraceState
{
	double smoothedPeak = 0.0;
	bool hasTrigger = false;
	uint64_t lastTriggerSample = 0;
};

/** The display preferences `computeTrace()` obeys. They come from SettingsStore in the panel and
	are passed by value so the pure function never reads a singleton. The defaults mirror the
	shipping prefs in `SettingsDefaults.h` so a default-constructed instance cannot disagree with
	the store. */
struct TraceOptions
{
	TriggerMode trigger = TriggerMode::peak;
	bool removeDc = true;
	bool normalise = false;
	/** Fixed-scale visual multiplier from Alt+wheel; ignored while `normalise` is on (D15). */
	double amplitudeZoom = 1.0;
	/** Upper clamp for `amplitudeZoom`, from `scope.maxAmplitudeZoom` (D18). */
	double maxAmplitudeZoom = (double) settings::scope::defaultMaxAmplitudeZoom;
};

/** What one frame's trace looks like: which slice of `history` to draw and how to map it to -1..1. */
struct Trace
{
	bool flat = false;		// draw a horizontal line at `flatY` instead of the samples
	float flatY = 0.0f;		// -1..1, vertical position of that line (0 = centre)
	int startIndex = 0;		// first sample of the window inside `history`
	int count = 0;			// samples in the window
	double mean = 0.0;		// window mean (the DC offset removed when `removeDc` is on)
	double scale = 1.0;		// multiplier applied to the samples (normalised or fixed)
};

/** Samples in a display window of `windowMs` milliseconds at `sampleRate` (clamped to the
	settings bounds, so the ring is always large enough). */
int windowSamplesFor (double sampleRate, int windowMs);

/** One Ctrl+wheel notch on a tile's time window (D15/D17), in milliseconds.

	`direction > 0` is the wheel pushed physically up: the window gets shorter (divide by
	`1 + stepPercent/100`); `direction < 0` lengthens it. Rounded to whole milliseconds and clamped
	to `settings::scope::minWindowMs..maxWindowMs`. Direction 0 returns the clamped input.
*/
int wheeledWindowMs (int currentMs, int direction, int stepPercent);

/** One Alt+wheel notch on a tile's visual amplitude (D15/D18): `direction > 0` (up) scales the
	trace up by `1 + stepPercent/100`, `direction < 0` scales it down, clamped to
	`kMinAmplitudeZoom..maxAmplitudeZoom`. `maxAmplitudeZoom` is `scope.maxAmplitudeZoom`;
	below `kMinAmplitudeZoom` it is treated as `kMinAmplitudeZoom`. Direction 0 returns the
	clamped input.
*/
double wheeledAmplitudeZoom (double currentZoom, int direction, int stepPercent,
							 double maxAmplitudeZoom = (double) settings::scope::defaultMaxAmplitudeZoom);

/** The number of samples one track's ring holds. Derived from the largest window the settings
	allow, not from an observed song: the ring has to hold three maximum windows for the trigger
	search plus one full audio block, and never fewer than `kMinHistorySeconds` of audio. Always a
	power of two so the write index wraps with a mask. */
std::size_t ringCapacityFor (double sampleRate, int maxBlockSize);

/** **One track's recent mono samples, written by the audio thread and read by the UI without a lock.**

	`written` counts every sample appended since the last reset() - it is the absolute index of the
	next sample to write. All samples of one block are stored before the count is published with
	release ordering; a reader takes the count with acquire, which publishes that block. Capacity
	holds three maximum windows plus one audio block, so a reader copying a window is not lapped by
	the next block (a slow reader may still see at most one frame's seam, which is display-only).

	The audio thread never locks, allocates or logs here; the ring is built and reset on the message
	thread under the engine lock.
*/
class ScopeRing
{
public:
	ScopeRing (void) = default;
	explicit ScopeRing (std::size_t ringCapacity);

	ScopeRing (ScopeRing&& other) noexcept;
	ScopeRing& operator= (ScopeRing&& other) noexcept;
	ScopeRing (const ScopeRing&) = delete;
	ScopeRing& operator= (const ScopeRing&) = delete;

	std::size_t capacity (void) const { return ringSize; }

	/** Audio thread: appends `count` mono samples - the average of left and right, scaled by
		`gain` (the track's gain with mute/solo applied, before pan). */
	void writeMixed (const float* left, const float* right, float gain, int count);

	/** Audio thread: appends `count` samples taken as given. */
	void write (const float* samples, std::size_t count);

	/** Audio thread: appends `count` zero samples, so a track that produced no audio this block
		does not keep showing its previous waveform. */
	void writeSilence (std::size_t count);

	/** Message thread, under the engine lock: hides everything written so far. */
	void reset (void);

	/** UI thread: copies up to `maxSamples` of the newest samples into `dest`, oldest first.
		Returns the count copied. `endSample`, when given, receives the absolute sample index one
		past the newest copied sample (the write count). */
	int readLatest (float* dest, int maxSamples, uint64_t* endSample = nullptr) const;

private:
	std::unique_ptr<std::atomic<float>[]> samples;
	std::size_t ringSize = 0;
	std::size_t indexMask = 0;		// ringSize - 1; ringSize is always a power of two
	std::atomic<uint64_t> written { 0 };
};

/** **FamiStudio's PeakSpeedTrigger**, ported as a pure function over `samples[begin, end)`.

	Finds the rising crossing that starts the positive half-cycle with the largest peak; ties go
	to the crossing whose peak comes soonest after it. Returns the crossing's index, or -1 when
	the range holds no positive half-cycle. (`reference/FamiStudio/FamiStudio/Source/Utils/OscilloscopeTriggers.cs:85-127`.)
*/
int detectPeakSpeedTrigger (const float* samples, int begin, int end);

/** The first rising zero crossing (from <= 0 to > 0) in `samples[begin, end)`, or -1. */
int detectRisingEdgeTrigger (const float* samples, int begin, int end);

/** **One frame of the display pipeline** - pure, callable from tests without a window.

	`history` holds `historyCount` mono samples, oldest first; `historyEndSample` is the absolute
	index one past the newest of them (the ring's `written` count), used to keep a held trigger
	anchored while it is still inside `history`. `windowSamples` is W; the panel reads 3W samples
	for the trigger search. `dtSeconds` is the time since the previous frame (for the peak decay).

	Rules (design doc §2.2):
	- fewer than W samples, or an AC peak under `kSilenceAcPeak` -> a flat line (`flatY` is 0 when
	  `removeDc` is on, otherwise the clamped window mean);
	- trigger search in the newest half-window `[historyCount - W, historyCount - W/2)`; a found
	  trigger re-centres the window and is held while its window still fits in `history`; if
	  neither applies, the newest W samples are shown; with `TriggerMode::off` the newest W samples
	  are shown directly and the hold is ignored;
	- the mean is always the window mean; with `normalise` on, `scale = kAmplitudeFill /
	  max(smoothedPeak, kMinFullScalePeak)` and `smoothedPeak` decays with `kTriggerDecaySeconds`
	  every frame (even while flat, so switching normalisation does not jump); off -> `kFixedScale`
	  times `options.amplitudeZoom`, clamped to `kMinAmplitudeZoom..options.maxAmplitudeZoom`.
*/
Trace computeTrace (const float* history, int historyCount, uint64_t historyEndSample,
					int windowSamples, double dtSeconds, TraceState& state,
					const TraceOptions& options);

/** Maps one sample of the window to the tile's -1..1 vertical range. */
float traceValue (const Trace& trace, float sample, bool removeDc);

/** **The palette slot for a track**, or -1 for "no slot" (`ChannelFamily::none` in `family` mode,
	where the panel falls back to the theme's secondary text colour). `chipIndex` is the track's
	`TrackInfo::chipIndex` / the chip card entry; a negative value falls back to slot 0. All slots
	wrap modulo `kScopeColorCount` (32), so groups and tracks beyond 32 recycle the theme colours.
*/
int colorSlot (ColorMode mode, chips::ChannelFamily family, int chipIndex, int trackIndex);

} // namespace toybox::playback::scope
