#pragma once

#include <cmath>

namespace toybox::ui
{

/** The angular span one rotary slider's coloured arc covers (radians). `from == to` means no arc. */
struct RotaryArcSpan
{
	float from = 0.0f;
	float to = 0.0f;
};

/** **Where a rotary slider's arc starts and ends.**

	`fromCentre` is the pan knob's mode: the arc is drawn from the centre (straight up) to the
	pointer, so a centred pan shows no arc at all and turning left or right grows the arc from the
	middle. Without it the arc runs from the start of the travel to the pointer, which is what
	every other knob (the sync offset) has always done. Kept as a free function so the geometry
	can be asserted without a window (design doc D10).
*/
inline RotaryArcSpan rotaryArcSpan (float proportional, float startAngle, float endAngle,
									bool fromCentre)
{
	if (! fromCentre)
	{
		return { startAngle, startAngle + proportional * (endAngle - startAngle) };
	}

	const float centre = (startAngle + endAngle) * 0.5f;
	const float angle = startAngle + proportional * (endAngle - startAngle);

	if (std::abs (angle - centre) < 1.0e-4f)
	{
		return { centre, centre };
	}

	return angle < centre ? RotaryArcSpan { angle, centre }
						  : RotaryArcSpan { centre, angle };
}

} // namespace toybox::ui
