// Chip-level tests: register writes in, notes out - no libvgm, no JUCE, no audio device.
//
// This is the layer the rest of the MIDI path trusts: if the 2A03 decoder says A4 lasts one
// second, the encoder will emit exactly that. Nothing here listens to a chip; every expectation
// is a number that follows from the register values.
//
// The tests are split by chip family under Tests/chips/ and by format loader under
// Tests/formats/, one translation unit each: a new chip or format gets its tests there and one
// runner call below, without recompiling every other family. The shared plumbing (check, Stream,
// absoluteNote, distance, runChip) lives in Tests/chips/ChipDecoderTestSupport.h.
//
//   cmake --build <build dir> --target vgm_chip_test
//   <build dir>/plugin/vgm_chip_test

#include <cstdio>

#include "TestSettings.h"
#include "chips/ChipDecoderTestSupport.h"

void runCrossTests (void);
void runExportTests (void);
void runNesTests (void);
void runOpnTests (void);
void runOplTests (void);
void runOpmTests (void);
void runOpxTests (void);
void runGbTests (void);
void runPsgTests (void);
void runSampledPcmTests (void);
void runC140Tests (void);
void runC352Tests (void);
void runK053260Tests (void);
void runK054539Tests (void);
void runQSoundTests (void);
void runSegaPcmTests (void);
void runSampledMiscTests (void);
void runS98Tests (void);
void runDroTests (void);
void runGymTests (void);

int main (void)
{
	std::printf ("chip decoder test\n");

	// Isolated settings: a decoder test reads none, but the store must never open this machine's
	// own file from a test either (see TestSettings.h for the failure that taught us).
	const toybox::test::ScopedSettingsDirectory settings;

	runCrossTests ();
	runExportTests ();

	runNesTests ();
	runOpnTests ();
	runOplTests ();
	runOpmTests ();
	runOpxTests ();
	runGbTests ();
	runPsgTests ();
	runSampledPcmTests ();
	runC140Tests ();
	runC352Tests ();
	runK053260Tests ();
	runK054539Tests ();
	runQSoundTests ();
	runSegaPcmTests ();
	runSampledMiscTests ();
	runS98Tests ();
	runDroTests ();
	runGymTests ();

	std::printf ("Result    : %s\n",
				 toybox::chip_test::failures () == 0 ? "PASS" : "FAILURES");
	return toybox::chip_test::failures () == 0 ? 0 : 1;
}
