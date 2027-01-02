#include "playback/TrackScope.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace toybox::playback::scope
{

namespace
{
	std::size_t nextPowerOfTwo (std::size_t value)
	{
		std::size_t result = 1;

		while (result < value)
		{
			result <<= 1;
		}

		return result;
	}

	int wrapSlot (int value)
	{
		const int slot = value % kScopeColorCount;
		return slot < 0 ? slot + kScopeColorCount : slot;
	}
}

int windowSamplesFor (double sampleRate, int windowMs)
{
	const double rate = sampleRate > 0.0 ? sampleRate : 44100.0;
	const int clampedMs = std::clamp (windowMs, settings::scope::minWindowMs, settings::scope::maxWindowMs);
	const long long samples = std::llround (rate * (double) clampedMs / 1000.0);
	return (int) std::max (1LL, samples);
}

int wheeledWindowMs (int currentMs, int direction, int stepPercent)
{
	const int clamped = std::clamp (currentMs, settings::scope::minWindowMs, settings::scope::maxWindowMs);

	if (direction == 0)
	{
		return clamped;
	}

	const double factor = 1.0 + (double) std::max (1, stepPercent) / 100.0;
	const double scaled = direction > 0 ? (double) clamped / factor : (double) clamped * factor;

	return std::clamp ((int) std::lround (scaled), settings::scope::minWindowMs,
					   settings::scope::maxWindowMs);
}

double wheeledAmplitudeZoom (double currentZoom, int direction, int stepPercent,
							 double maxAmplitudeZoom)
{
	const double upper = std::max (kMinAmplitudeZoom, maxAmplitudeZoom);
	const double clamped = std::clamp (currentZoom, kMinAmplitudeZoom, upper);

	if (direction == 0)
	{
		return clamped;
	}

	const double factor = 1.0 + (double) std::max (1, stepPercent) / 100.0;
	const double scaled = direction > 0 ? clamped * factor : clamped / factor;

	return std::clamp (scaled, kMinAmplitudeZoom, upper);
}

std::size_t ringCapacityFor (double sampleRate, int maxBlockSize)
{
	const double rate = sampleRate > 0.0 ? sampleRate : 44100.0;
	const int block = std::max (1, maxBlockSize);

	// The reader copies up to three windows (the trigger search looks at 3W) while the audio thread
	// may append one full block; both have to fit before the write wraps onto the read range.
	const std::size_t maxWindow = (std::size_t) std::ceil (rate * (double) settings::scope::maxWindowMs / 1000.0);
	const std::size_t needed = (std::size_t) block + 3 * maxWindow + 1;
	const std::size_t minimum = (std::size_t) std::ceil (rate * kMinHistorySeconds);

	return nextPowerOfTwo (std::max (needed, minimum));
}

//==============================================================================
ScopeRing::ScopeRing (std::size_t ringCapacity)
	: ringSize (nextPowerOfTwo (std::max<std::size_t> (1, ringCapacity))),
	  indexMask (ringSize - 1)
{
	samples = std::make_unique<std::atomic<float>[]> (ringSize);

	for (std::size_t i = 0; i < ringSize; ++i)
	{
		samples[i].store (0.0f, std::memory_order_relaxed);
	}
}

ScopeRing::ScopeRing (ScopeRing&& other) noexcept
	: samples (std::move (other.samples)),
	  ringSize (other.ringSize),
	  indexMask (other.indexMask),
	  written (other.written.load (std::memory_order_relaxed))
{
	// A moved-from ring must answer "empty", not keep a capacity it can no longer address.
	other.ringSize = 0;
	other.indexMask = 0;
	other.written.store (0, std::memory_order_relaxed);
}

ScopeRing& ScopeRing::operator= (ScopeRing&& other) noexcept
{
	if (this != &other)
	{
		samples = std::move (other.samples);
		ringSize = other.ringSize;
		indexMask = other.indexMask;
		written.store (other.written.load (std::memory_order_relaxed), std::memory_order_relaxed);
		other.ringSize = 0;
		other.indexMask = 0;
		other.written.store (0, std::memory_order_relaxed);
	}

	return *this;
}

void ScopeRing::write (const float* source, std::size_t count)
{
	if (source == nullptr || count == 0 || ringSize == 0)
	{
		return;
	}

	const uint64_t end = written.load (std::memory_order_relaxed);

	for (std::size_t i = 0; i < count; ++i)
	{
		const std::size_t slot = (std::size_t) ((end + i) & (uint64_t) indexMask);
		samples[slot].store (source[i], std::memory_order_relaxed);
	}

	written.store (end + (uint64_t) count, std::memory_order_release);
}

void ScopeRing::writeMixed (const float* left, const float* right, float gain, int count)
{
	if (left == nullptr || right == nullptr || count <= 0 || ringSize == 0)
	{
		return;
	}

	const uint64_t end = written.load (std::memory_order_relaxed);

	for (int i = 0; i < count; ++i)
	{
		const float mono = (left[i] + right[i]) * 0.5f * gain;
		const std::size_t slot = (std::size_t) ((end + (uint64_t) i) & (uint64_t) indexMask);
		samples[slot].store (mono, std::memory_order_relaxed);
	}

	written.store (end + (uint64_t) count, std::memory_order_release);
}

void ScopeRing::writeSilence (std::size_t count)
{
	if (count == 0 || ringSize == 0)
	{
		return;
	}

	const uint64_t end = written.load (std::memory_order_relaxed);

	for (std::size_t i = 0; i < count; ++i)
	{
		const std::size_t slot = (std::size_t) ((end + i) & (uint64_t) indexMask);
		samples[slot].store (0.0f, std::memory_order_relaxed);
	}

	written.store (end + (uint64_t) count, std::memory_order_release);
}

void ScopeRing::reset (void)
{
	written.store (0, std::memory_order_release);
}

int ScopeRing::readLatest (float* dest, int maxSamples, uint64_t* endSample) const
{
	if (dest == nullptr || maxSamples <= 0 || ringSize == 0)
	{
		return 0;
	}

	const uint64_t end = written.load (std::memory_order_acquire);
	const uint64_t visible = std::min<uint64_t> (end, (uint64_t) ringSize);
	const int count = (int) std::min<uint64_t> ((uint64_t) maxSamples, visible);
	const uint64_t first = end - (uint64_t) count;

	for (int i = 0; i < count; ++i)
	{
		const std::size_t slot = (std::size_t) ((first + (uint64_t) i) & (uint64_t) indexMask);
		dest[i] = samples[slot].load (std::memory_order_relaxed);
	}

	if (endSample != nullptr)
	{
		*endSample = end;
	}

	return count;
}

//==============================================================================
int detectRisingEdgeTrigger (const float* samples, int begin, int end)
{
	if (samples == nullptr || end <= begin)
	{
		return -1;
	}

	int index = begin;

	while (index < end && samples[index] > 0.0f)
	{
		++index;
	}

	while (index < end && samples[index] <= 0.0f)
	{
		++index;
	}

	return index < end ? index : -1;
}

int detectPeakSpeedTrigger (const float* samples, int begin, int end)
{
	if (samples == nullptr || end <= begin)
	{
		return -1;
	}

	int index = begin;
	int result = -1;
	float peak = -std::numeric_limits<float>::infinity();
	int minDistance = std::numeric_limits<int>::max();

	while (index < end)
	{
		// Skip the tail of a positive half-cycle and the non-positive stretch before the crossing.
		while (index < end && samples[index] > 0.0f)
		{
			++index;
		}

		while (index < end && samples[index] <= 0.0f)
		{
			++index;
		}

		if (index >= end)
		{
			break;
		}

		// `result` is the crossing, not the peak: the window is aligned on where the half-cycle
		// starts (FamiStudio's MeasureDistance is taken from the crossing too).
		const int crossing = index;

		while (index < end && samples[index] > 0.0f)
		{
			const float value = samples[index];
			const int distance = index - crossing;

			if (value > peak)
			{
				peak = value;
				result = crossing;
				minDistance = distance;
			}
			else if (value == peak && distance < minDistance)
			{
				result = crossing;
				minDistance = distance;
			}

			++index;
		}
	}

	return result;
}

Trace computeTrace (const float* history, int historyCount, uint64_t historyEndSample,
					int windowSamples, double dtSeconds, TraceState& state,
					const TraceOptions& options)
{
	Trace trace;

	if (history == nullptr || windowSamples <= 0 || historyCount < windowSamples)
	{
		trace.flat = true;
		return trace;
	}

	trace.count = windowSamples;

	if (options.trigger == TriggerMode::off)
	{
		trace.startIndex = historyCount - windowSamples;
	}
	else
	{
		// The display window is centred on the trigger, so the trigger must sit at least W/2 from
		// both ends of the history. Searching the newest half-window [H - W, H - W/2) keeps the
		// shown data within W/2 of the newest sample while the centre stays fully inside the 3W
		// history (design doc §2.2).
		const int searchBegin = historyCount - windowSamples;
		const int searchEnd = historyCount - windowSamples / 2;

		const int triggerIndex = (options.trigger == TriggerMode::rising)
									 ? detectRisingEdgeTrigger (history, searchBegin, searchEnd)
									 : detectPeakSpeedTrigger (history, searchBegin, searchEnd);

		const uint64_t historyStart = historyEndSample > (uint64_t) historyCount
										  ? historyEndSample - (uint64_t) historyCount : 0;
		int center = -1;

		if (triggerIndex >= 0)
		{
			center = triggerIndex;
			state.hasTrigger = true;
			state.lastTriggerSample = historyStart + (uint64_t) triggerIndex;
		}
		else if (state.hasTrigger && state.lastTriggerSample >= historyStart)
		{
			const uint64_t offset = state.lastTriggerSample - historyStart;
			const uint64_t half = (uint64_t) (windowSamples / 2);

			if (offset >= half && offset <= (uint64_t) (historyCount - 1) - half)
			{
				center = (int) offset;
			}
		}

		if (center < 0)
		{
			// No trigger and no usable held one: show the newest window unaligned.
			center = historyCount - 1 - (windowSamples - 1) / 2;
		}

		const int unclampedStart = center - (windowSamples - 1) / 2;
		trace.startIndex = std::clamp (unclampedStart, 0, historyCount - windowSamples);
	}

	double sum = 0.0;

	for (int i = 0; i < windowSamples; ++i)
	{
		sum += (double) history[trace.startIndex + i];
	}

	const double mean = sum / (double) windowSamples;
	double acPeak = 0.0;

	for (int i = 0; i < windowSamples; ++i)
	{
		acPeak = std::max (acPeak, std::abs ((double) history[trace.startIndex + i] - mean));
	}

	const double decay = std::exp (-std::max (0.0, dtSeconds) / kTriggerDecaySeconds);
	state.smoothedPeak = std::max (acPeak, state.smoothedPeak * decay);

	trace.mean = mean;

	if (acPeak < kSilenceAcPeak)
	{
		trace.flat = true;
		trace.flatY = options.removeDc
						  ? 0.0f
						  : (float) std::clamp (mean, -kFixedScale, kFixedScale);
		trace.scale = kFixedScale;
	}
	else
	{
		trace.flat = false;
		trace.flatY = 0.0f;
		const double maxZoom = std::max (kMinAmplitudeZoom, options.maxAmplitudeZoom);
		const double amplitudeZoom = std::clamp (options.amplitudeZoom, kMinAmplitudeZoom, maxZoom);
		trace.scale = options.normalise
						  ? kAmplitudeFill / std::max (state.smoothedPeak, kMinFullScalePeak)
						  : kFixedScale * amplitudeZoom;
	}

	return trace;
}

float traceValue (const Trace& trace, float sample, bool removeDc)
{
	const double drawn = removeDc ? (double) sample - trace.mean : (double) sample;
	return (float) std::clamp (drawn * trace.scale, -1.0, 1.0);
}

int colorSlot (ColorMode mode, chips::ChannelFamily family, int chipIndex, int trackIndex)
{
	switch (mode)
	{
		case ColorMode::family:
		{
			// `ChannelFamily` is ordered none, pulse, ..., pcm: the seven drawable families map
			// onto slots 0..6 in that order. `none` has no colour of its own.
			if (family == chips::ChannelFamily::none)
			{
				return -1;
			}

			return (int) family - (int) chips::ChannelFamily::pulse;
		}

		case ColorMode::chip:
			return wrapSlot (chipIndex < 0 ? 0 : chipIndex);

		case ColorMode::single:
			return 0;

		case ColorMode::track:
			return wrapSlot (trackIndex < 0 ? 0 : trackIndex);
	}

	return -1;
}

} // namespace toybox::playback::scope
