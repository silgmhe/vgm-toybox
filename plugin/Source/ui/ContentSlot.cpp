#include "ContentSlot.h"

#include "ButtonPaint.h"
#include "ExportOptionsOverlay.h"
#include "ExportReportOverlay.h"
#include "MixerPanel.h"
#include "KeyboardLayout.h"
#include "KeyboardRowLayout.h"
#include "KeyboardRowPaint.h"
#include "OscilloscopePanel.h"
#include "Theme.h"
#include "i18n/LanguageManager.h"
#include "playback/ChannelColors.h"
#include "playback/PlaybackEngine.h"
#include "playback/NoteWaveform.h"
#include "playback/WaveExport.h"
#include "settings/SettingsStore.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <ctime>
#include <functional>

using namespace toybox::ui;

namespace
{
	constexpr int kInset = 20;
	constexpr int kHeader = 44;

	/** How far a single column's paint can reach outside its own rectangle.

		Only the lit key's note disc casts anything (blur 2, offset 1), and the row's card shadow is
		painted by the whole-row path, so this is small - three pixels of slack, not twenty-four.
	*/
	constexpr int kColumnReach = 6;

	/** How far the pointer travels before a press on a waveform becomes a drag.

		JUCE applies a threshold of its own before mouseDrag arrives, but it counts from the press
		and this one is about intent: the waveform is 88x26, so a couple of pixels is a shaky hand
		rather than a decision to carry something out of the window.
	*/
	constexpr int kWaveDragThreshold = 5;

	// The row's own measurements live in KeyboardRowLayout: thirteen columns that have to fit
	// a card are arithmetic, and arithmetic belongs where a test can call it.
	keyboard::RowMetrics metrics;

	// The card's own scrollbar, at its right edge - the mixer's width, for the same reason: it is
	// the same gesture in the same kind of card.
	constexpr int kScrollBarWidth = 12;
	constexpr int kScrollBarGap = 6;		// between the bar and the card's edge

	// How tall the "there is more below" fade is, at the card's bottom edge.
	constexpr int kBottomFade = 18;

	/** The shift comes from the setting; the table itself lives in KeyboardLayout so the settings
		page, the note column and the octave labels all name a note the same way. */
	int octaveShiftForNaming (void)
	{
		return octaveShiftForMiddleC (
			toybox::settings::SettingsStore::getInstance ().getKeyboardMiddleCOctave ());
	}

	juce::String noteName (int note, int octaveShift)
	{
		return midiNoteName (note, octaveShift);
	}

	/** One keyboard row's resolved colour (D3): a palette slot, or -1 when no family is known. */
	struct ResolvedChannelColour
	{
		int slot = -1;
		juce::Colour colour;
	};

	/** Maps one keyboard row (one channel, one track in the snapshot) to its shared palette
		slot and colour. The family fallback and the slot choice live in
		`playback::channelColorSlotForChannel()`; `chipIndex` comes from the same `TrackInfo`
		the oscilloscope reads, never from a name. The caller owns both lists (message thread
		only, like `getTracks()`). */
	ResolvedChannelColour resolveChannelColour (toybox::playback::ColorMode mode,
												const toybox::playback::ChannelState& channel,
												const std::vector<toybox::playback::TrackInfo>& tracks)
	{
		const bool hasTrack = channel.trackIndex >= 0
						   && (std::size_t) channel.trackIndex < tracks.size ();
		const auto trackKind = hasTrack ? tracks[(std::size_t) channel.trackIndex].channelKind
										: toybox::chips::ChannelKind::unknown;
		const int chipIndex = hasTrack ? tracks[(std::size_t) channel.trackIndex].chipIndex : -1;
		const int slot = toybox::playback::channelColorSlotForChannel (
			mode, channel.channelKind, trackKind, chipIndex, channel.trackIndex);

		return { slot, slot >= 0 ? theme::channelColor (slot) : theme::secondaryText () };
	}
} // namespace

//==============================================================================
namespace
{
	const std::vector<ContentViewInfo> viewTable
	{
		{ ContentView::mixer,			"mixer",		"view.mixer" },
		{ ContentView::keyboard,		"keyboard",		"view.keyboard" },
		{ ContentView::oscilloscope,	"oscilloscope",	"view.oscilloscope" }
	};
}

namespace toybox::ui
{

const std::vector<ContentViewInfo>& contentViews (void)
{
	return viewTable;
}

int contentViewCount (void)
{
	return (int) viewTable.size ();
}

ContentView contentViewAt (int index)
{
	return viewTable[(size_t) juce::jlimit (0, contentViewCount () - 1, index)].view;
}

int contentViewIndex (ContentView view)
{
	for (size_t i = 0; i < viewTable.size (); ++i)
	{
		if (viewTable[i].view == view)
		{
			return (int) i;
		}
	}

	return 0;
}

} // namespace toybox::ui

//==============================================================================
/**
	The keyboard: one row per channel, grouped by the chip that plays it.

	Each row carries the channel's name, mute and solo, its note, one cycle of its shape, a
	keyboard with the sounding key lit, and a level meter. Chips that read a table show it; chips
	that generate their shape get a drawn one, because a pulse is a duty setting rather than bytes
	in memory and leaving that column empty would suggest the chip had nothing to show.

	The mute and solo buttons are not this panel's state: they call into the engine's own track
	mute, so the mixer and this view cannot disagree about what is silent.
*/
class ContentSlot::KeyboardPanel : public juce::Component,
								   public juce::TooltipClient,
								   private juce::ScrollBar::Listener
{
public:
	explicit KeyboardPanel (toybox::PlaybackEngine& engineToUse)
		: engine (engineToUse)
	{
		// No colours set here on purpose: the button is drawn by the application's look and feel,
		// which asks the palette. Overriding them once in the constructor is why this button kept
		// its old colours after a theme change.
		exportButton.setComponentID ("view.keyboard.export");
		exportButton.setButtonText (toybox::i18n::tr ("visualiser.export"));
		exportButton.onClick = [this] { if (onExport) { onExport (); } };
		setComponentID ("view.keyboard");

		// **Not opaque, because paint() draws a rounded rectangle.** An opaque component promises
		// that the parent has nothing to draw behind it, and the four corners outside the arc would
		// then keep whatever was there last frame - a card-coloured square nub poking out of each
		// round corner, which is what the keyboard page showed. The parent's backdrop is a cached
		// gradient image, so letting it through costs almost nothing.
		//
		// The panel inside is inset by three; see resized() for why that number.
		setOpaque (false);

		// The real thing, so its hover and drag behaviour come from the same look and feel the
		// mixer's bar uses. An earlier attempt at this did not paint, and the reason was not the
		// component: it was being shown and hidden from inside paint(), and toggling a child's
		// visibility during a paint callback cancels that child's paint for the frame. Everything
		// that touches the bar now happens outside paint - see syncScrollBar().
		verticalBar.setAutoHide (false);
		verticalBar.addListener (this);

		addAndMakeVisible (exportButton);
		addAndMakeVisible (verticalBar);
	}

	~KeyboardPanel (void) override
	{
		verticalBar.removeListener (this);
	}

	/** Back to the default window: a new song has its own range and no manual shift. */
	void resetRange (void)
	{
		observedMin = -1;
		observedMax = -1;
		manualBase = -1;
	}

	void setSnapshot (const toybox::playback::ChipStateSnapshot& snapshotToUse)
	{
		snapshot = snapshotToUse;
		afterSnapshot ();
	}

	/** The same, for a snapshot the caller is finished with.

		The engine already copies the shared state once under its lock; copying it a second time here,
		thirty times a second, meant two deep copies of every channel's name and cycle per frame.
		The panel keeps it from here on, so the caller's copy is dead weight.
	*/
	void setSnapshot (toybox::playback::ChipStateSnapshot&& snapshotToUse)
	{
		snapshot = std::move (snapshotToUse);
		afterSnapshot ();
	}

	/** The snapshot this panel is drawing.

		The slot moves its own copy in here every frame - that is what the rvalue overload above
		bought - so by the time a FileChooser comes back, the slot's copy is empty. The exporter
		used to read the slot's, and reported "nothing to export" over a screen full of waveforms.
	*/
	const toybox::playback::ChipStateSnapshot& drawnSnapshot (void) const { return snapshot; }

	/** **The palette slot the keyboard gives track `trackIndex`**, or -1 when that row has no
		family colour, or -2 when no row carries that track. Read by the harness so a settings
		change can be asserted against the panel's own resolution instead of a second copy.

		The snapshot holds one row per track (libvgm collapses per-track channels; NSF adds one
		row per channel track), so a track index names exactly the row `paint()` resolves. */
	int colourSlotForTrack (int trackIndex) const
	{
		const auto mode = toybox::settings::SettingsStore::getInstance ().getKeyboardColorMode ();
		const auto& tracks = engine.getTracks ();

		for (const auto& channel : snapshot.channels)
		{
			if (channel.trackIndex == trackIndex)
			{
				return resolveChannelColour (mode, channel, tracks).slot;
			}
		}

		return -2;
	}

	/** The visible window this panel paints with. Exposed for the harness, which asserts a range
		change reached the same value every row reads. */
	const keyboard::KeyboardWindow& currentWindow (void) const { return window; }

	/** Everything both setSnapshot overloads do once the copy is in place. */
	void afterSnapshot (void)
	{

		// A chip's period register holds its last value, and a fast passage has gaps between notes
		// shorter than a display frame. Holding the last note for a configurable moment keeps a row
		// from blinking; it is what the note-off delay in the settings page changes.
		//
		// This is the only place that decides how long a note stays visible. A backend that also
		// held one - by answering `released` for a drum, say - would be a second answer to the same
		// question, and the setting would stop meaning anything for that channel.
		const int holdMs = toybox::settings::SettingsStore::getInstance ().getKeyboardNoteHoldMs ();
		const double now = juce::Time::getMillisecondCounterHiRes ();

		if (held.size () != snapshot.channels.size ())
		{
			held.assign (snapshot.channels.size (), Held {});
		}

		for (std::size_t i = 0; i < snapshot.channels.size (); ++i)
		{
			auto& channel = snapshot.channels[i];

			if (channel.active)
			{
				held[i] = { channel.note, channel.volume, now };
			}
			else if (holdMs > 0 && held[i].at > 0.0 && (now - held[i].at) <= (double) holdMs)
			{
				channel.note = held[i].note;
				channel.volume = held[i].volume;
				channel.active = true;
			}
		}

		for (const auto& channel : snapshot.channels)
		{
			if (channel.note < 0)
			{
				continue;
			}

			observedMin = observedMin < 0 ? channel.note : juce::jmin (observedMin, channel.note);
			observedMax = observedMax < 0 ? channel.note : juce::jmax (observedMax, channel.note);
		}
		// A new snapshot can bring a channel the last one did not have, which changes how tall the
		// content is. Rebuilt here rather than in paint(), which only draws what it is given.
		relayout ();
		syncScrollBar ();

		// The visible window may have moved because this snapshot held a new extreme note.
		// refreshWindow() queues the whole-panel repaint itself; the per-row signatures only
		// know channel-local changes, but are still updated so the next snapshot does not repeat
		// them.
		const bool windowMoved = refreshWindow ();

		repaintChangedRows (windowMoved);
	}

	/** Repaints only the rows whose appearance changed since the last snapshot.

		The panel used to be repainted whole, whatever had moved. A note held for a second changes
		nothing at all, and a chord changes two or three rows out of thirteen - but all thirteen
		were redrawn, keys, text, gradients and all.

		`painted` is indexed by channel rather than by row. It used to be parallel to `rows`, which
		was only true as long as nothing moved them: scrolling rebuilds `rows` from a different
		offset, so row i becomes a different channel afterwards and the comparison would have been
		against the wrong row's past. A channel's index does not move when the view does.

		The decision itself is keyboard::compareRow(), out in KeyboardRowLayout, where a test can
		call it with two values and no window at all.

		With `updateOnly`, changed rows are recorded in `painted` without asking for their own
		repaints: the caller has already queued a whole-panel repaint (a moved window covers every
		row).
	*/
	void repaintChangedRows (bool updateOnly = false)
	{
		const auto count = snapshot.channels.size ();

		if (painted.size () != count)
		{
			painted.assign (count, keyboard::RowSignature {});
			if (! updateOnly)
			{
				repaint ();
			}
			return;
		}

		for (const auto& row : rows)
		{
			if (row.header || row.channel < 0 || (std::size_t) row.channel >= count)
			{
				continue;
			}

			const auto& channel = snapshot.channels[(std::size_t) row.channel];

			keyboard::RowSignature now;
			now.active = channel.active;
			now.analysing = channel.analysing;
			now.muted = channel.trackIndex >= 0
					 && engine.isTrackMuted ((std::size_t) channel.trackIndex);
			now.soloed = channel.trackIndex >= 0
					  && engine.isTrackSoloed ((std::size_t) channel.trackIndex);
			now.note = channel.note;
			now.volumeStep = keyboard::volumeSteps (channel.volume);
			now.waveKind = channel.waveKind;
			now.dutyStep = keyboard::dutySteps (channel.duty);
			now.shapeParameter = channel.shapeParameter;
			now.waveSize = channel.waveValues ().size ();

			auto& before = painted[(std::size_t) row.channel];
			const auto change = keyboard::compareRow (before, now, ! channel.waveValues ().empty ());

			if (! change.any ())
			{
				continue;
			}

			before = now;

			if (updateOnly)
			{
				continue;
			}

			if (change.wholeRow)
			{
				repaint (row.area.expanded (keyboard::rowPaintReach));
				continue;
			}

			// Column by column, not row by row: the note cell and the keys are where a note shows
			// up, and the other four columns of this row have not moved.
			if (change.note)
			{
				repaint (row.note.expanded (kColumnReach));
				repaint (row.keys.expanded (kColumnReach));
			}

			if (change.wave)
			{
				repaint (row.wave.expanded (kColumnReach));
			}

			if (change.meter)
			{
				repaint (row.meter.expanded (kColumnReach));
			}
		}
	}

	void refreshLanguage (void)
	{
		exportButton.setButtonText (toybox::i18n::tr ("visualiser.export"));
		repaint ();
	}

	void lookAndFeelChanged (void) override
	{
		// The header is drawn with palette colours, so it has to be redrawn when the palette does.
		repaint ();
	}

	void paint (juce::Graphics& g) override
	{
		// Opaque, so this is the panel's own background rather than something showing through it.
		// It used to draw nothing here and let ContentSlot's rounded card be the backdrop, which
		// meant every repaint of this panel repainted the card underneath it as well - a rounded
		// fill across the whole slot, with its antialiased corners, thirty times a second.
		g.fillAll (theme::card ());

		auto header = getLocalBounds ().reduced (kInset, 0).removeFromTop (kHeader);

		g.setColour (theme::primaryText ());
		g.setFont (juce::Font (juce::FontOptions (14.0f, juce::Font::bold)));
		g.drawText (toybox::i18n::tr ("visualiser.keyboard"), header.removeFromLeft (200).withTrimmedTop (10),
					juce::Justification::centredLeft, false);

		// The window controls live in the header so they never scroll away, and to the left of the
		// export button so they sit where this page keeps its other actions.
		paintShiftControls (g, shiftControlsArea (), window);

		// No relayout() here. It is already called by resized() and by setSnapshot(), which are the
		// two things that can change what the rows are; calling it again on every paint meant the
		// whole row rectangle list was rebuilt twice per frame - once into `rows` for this paint, and
		// once more sixty milliseconds later. Drawing also had the side effect of changing what it
		// would draw next.
		if (snapshot.channels.empty ())
		{
			paintEmptyState (g);
			return;
		}

		// Clip to the viewport: a row scrolled past the header must not paint over it.
		juce::Graphics::ScopedSaveState clip (g);
		g.reduceClipRegion (getLocalBounds ().withTrimmedTop (kHeader));

		const int octaveShift = octaveShiftForNaming ();
		const auto colorMode
			= toybox::settings::SettingsStore::getInstance ().getKeyboardColorMode ();
		const auto& tracks = engine.getTracks ();

		if (rowCaches.size () < snapshot.channels.size ())
		{
			rowCaches.resize (snapshot.channels.size ());
		}

		for (const auto& row : rows)
		{
			if (row.area.getBottom () < kHeader || row.area.getY () > getHeight ())
			{
				continue;
			}

			// A row's shadows reach past its own rectangle, so a clip that merely touches the margin
			// still needs the row drawn; one that misses it entirely does not. Without this, a
			// repaint of one row would walk all thirteen and let the Graphics clip discard the rest.
			if (! row.area.expanded (keyboard::rowPaintReach).intersects (g.getClipBounds ()))
			{
				continue;
			}

			// Keep this row's paint inside its own reach, so it can never draw into a neighbour's
			// keyboard even when the dirty region spans both rows.
			juce::Graphics::ScopedSaveState rowClip (g);
			g.reduceClipRegion (row.area.expanded (keyboard::rowPaintReach));

			if (row.header)
			{
				// row.chipCount was counted when the rows were built. This used to run a count_if
				// over every channel, per header, per frame - and built a juce::String per
				// comparison to do it.
				keyboard::paintGroupHeader (g, row, row.chipCount);
			}
			else
			{
				const auto& channel = snapshot.channels[(std::size_t) row.channel];
				const bool muted = channel.trackIndex >= 0
								   && engine.isTrackMuted ((std::size_t) channel.trackIndex);
				const bool soloed = channel.trackIndex >= 0
									&& engine.isTrackSoloed ((std::size_t) channel.trackIndex);

				keyboard::RowHover hover;
				hover.mute = (hoveredRowChannel == row.channel && hoveredRowMute);
				hover.solo = (hoveredRowChannel == row.channel && ! hoveredRowMute);

				// One cache per channel, sized to the snapshot below: the derived waveform, the
				// row's shadow and its keyboard bed's shadow, none of which change while the song
				// plays at a steady level.
				keyboard::RowPaintCache& cache = rowCaches[(std::size_t) row.channel];
				const auto resolved = resolveChannelColour (colorMode, channel, tracks);

				keyboard::paintChannelRow (g, row, channel, muted, soloed, octaveShift, hover,
										   hoveredWaveChannel == row.channel, resolved.colour,
										   [this, &cache] (juce::Graphics& graphics, juce::Rectangle<int> area,
														   int note, juce::Colour channelColour)
										   { paintKeyboard (graphics, area, window, note, cache.bedShadow,
															channelColour); },
										   cache);
			}
		}

		// A fade along the bottom when there is more to scroll: without it the last row is cut in
		// half by the card's edge, which reads as a layout fault rather than as "keep going".
		const int visible = juce::jmax (0, getHeight () - kHeader);

		if (contentHeight > visible)
		{
			auto bottom = getLocalBounds ().removeFromBottom (kBottomFade).toFloat ();

			juce::ColourGradient fade (theme::card ().withAlpha (0.0f), bottom.getX (), bottom.getY (),
									   theme::card (), bottom.getX (), bottom.getBottom (), false);
			g.setGradientFill (fade);
			g.fillRect (bottom);
		}
	}

	void resized (void) override
	{
		exportButton.setBounds (getWidth () - kInset - 112, 10, 112, 24);

		// Tail to tail with the card, above the fade at the bottom: a thumb that ran into the fade
		// would look like part of it.
		// Inside the card's right edge, in the column every row reserves for it.
		clampScroll ();
		relayout ();
		refreshWindow ();
		verticalBar.setBounds (scrollBarTrack ());
		syncScrollBar ();
		repaint ();
	}

	/** Everything that changes the bar. Called from the load path and from user input, never from
		paint(): a child whose visibility is toggled during a paint callback has that paint
		cancelled for the frame, which is what made the first attempt at this bar invisible while
		the component tree said it was there.
	*/
	void syncScrollBar (void)
	{
		const int visible = juce::jmax (1, getHeight () - kHeader);

		verticalBar.setVisible (contentHeight > visible);

		if (contentHeight > visible)
		{
			verticalBar.setRangeLimits (0.0, (double) contentHeight, juce::dontSendNotification);
			verticalBar.setCurrentRange ((double) scrollOffset, (double) visible,
										 juce::dontSendNotification);
		}
	}

	void scrollBarMoved (juce::ScrollBar* bar, double newRangeStart) override
	{
		if (bar != &verticalBar)
		{
			return;
		}

		scrollOffset = (int) std::lround (newRangeStart);
		clampScroll ();
		relayout ();
		repaint ();
	}


	void mouseDown (const juce::MouseEvent& event) override
	{
		// A press begins a gesture, so whatever the last one produced is behind us.
		dragHandled = false;

		const auto point = event.getPosition ();
		const auto controls = shiftControlLayout (shiftControlsArea ());

		if (controls.left.contains (point)) { shiftOctaves (-1); return; }
		if (controls.right.contains (point)) { shiftOctaves (1); return; }

		if (controls.autoButton.contains (point))
		{
			// Back to following the song, and back to the setting's answer if it named a note.
			manualBase = -1;
			refreshWindow ();
			// The header's automatic colour can change even when the base note it lands on is the
			// same, and refreshWindow() only repaints on a window change.
			repaint ();
			return;
		}

		for (const auto& row : rows)
		{
			if (row.header || row.channel < 0 || ! row.area.contains (point))
			{
				continue;
			}

			const auto& channel = snapshot.channels[(std::size_t) row.channel];

			if (channel.trackIndex < 0)
			{
				return;
			}

			// The arrow is a button: it already says which way the note went, so going there
			// costs nothing and needs no second control.
			if (row.keys.contains (point))
			{
				const bool left = point.x < row.keys.getX () + 14;
				const bool right = point.x > row.keys.getRight () - 14;

				if (left || right)
				{
					shiftOctaves (left ? -1 : 1);
					return;
				}
			}

			if (row.mute.contains (point))
			{
				engine.setTrackMute ((std::size_t) channel.trackIndex,
									 ! engine.isTrackMuted ((std::size_t) channel.trackIndex));
				repaint ();
			}
			else if (row.solo.contains (point))
			{
				engine.setTrackSolo ((std::size_t) channel.trackIndex,
									 ! engine.isTrackSoloed ((std::size_t) channel.trackIndex));
				repaint ();
			}

			return;
		}
	}

	void mouseMove (const juce::MouseEvent& event) override
	{
		// The rows are built in relayout, which runs when the panel paints. A pointer that arrives
		// before the first paint - a script, a restored window - would be hit-tested against an
		// empty list.
		if (rows.empty ())
		{
			relayout ();
		}

		const auto point = event.getPosition ();
		const auto controls = shiftControlLayout (shiftControlsArea ());
		const int hovered = ! manualShiftAllowed () ? -1
						  : (controls.left.contains (point) ? 0
						  : (controls.right.contains (point) ? 1 : -1));

		int rowChannel = -1;
		bool rowMute = false;
		int waveChannel = -1;

		if (hovered < 0)
		{
			for (const auto& row : rows)
			{
				if (row.header)
				{
					continue;
				}

				if (row.mute.contains (point)) { rowChannel = row.channel; rowMute = true;  break; }
				if (row.solo.contains (point)) { rowChannel = row.channel; rowMute = false; break; }

				// The waveform is a drag source only when it has something to write. Asking here
				// rather than at the drop is what keeps the cursor and the highlight honest: a
				// channel with no shape looks inert because it is.
				if (row.wave.contains (point))
				{
					const bool hasData = row.channel >= 0
										 && (std::size_t) row.channel < snapshot.channels.size ()
										 && toybox::playback::hasSomethingToWrite (
												snapshot.channels[(std::size_t) row.channel]);

					if (hasData)
					{
						waveChannel = row.channel;
					}

					break;
				}
			}
		}


		const bool pointer = hovered >= 0 || rowChannel >= 0 || waveChannel >= 0;

		if (pointer != lastPointerWasOverControl)
		{
			lastPointerWasOverControl = pointer;

			// A hand that is mid-drag rather than a pointing finger: the waveform is something you
			// carry out of the window, not something you click.
			setMouseCursor (waveChannel >= 0 ? juce::MouseCursor::DraggingHandCursor
											 : (pointer ? juce::MouseCursor::PointingHandCursor
														: juce::MouseCursor::NormalCursor));
		}

		if (hovered != hoveredControl)
		{
			hoveredControl = hovered;
			repaint (getLocalBounds ().withHeight (kHeader));
		}

		if (rowChannel != hoveredRowChannel || rowMute != hoveredRowMute)
		{
			// Only the two rows involved: repainting thirteen of them at every mouse move is how a
			// hover effect becomes a fan.
			const auto repaintRow = [this] (int channel)
			{
				for (const auto& row : rows)
				{
					if (! row.header && row.channel == channel)
					{
						repaint (row.mute.getUnion (row.solo).expanded (2));
					}
				}
			};

			if (hoveredRowChannel >= 0) { repaintRow (hoveredRowChannel); }

			hoveredRowChannel = rowChannel;
			hoveredRowMute = rowMute;

			if (hoveredRowChannel >= 0) { repaintRow (hoveredRowChannel); }
		}

		if (waveChannel != hoveredWaveChannel)
		{
			// Two rows only, and expanded: the hover ring is drawn outside the window's own
			// rectangle, so repainting the rectangle alone would leave half of it behind.
			const auto repaintWave = [this] (int channel)
			{
				for (const auto& row : rows)
				{
					if (! row.header && row.channel == channel)
					{
						repaint (row.wave.expanded (kColumnReach));
					}
				}
			};

			if (hoveredWaveChannel >= 0) { repaintWave (hoveredWaveChannel); }

			hoveredWaveChannel = waveChannel;

			if (hoveredWaveChannel >= 0) { repaintWave (hoveredWaveChannel); }
		}
	}

	void mouseExit (const juce::MouseEvent&) override
	{
		if (hoveredRowChannel >= 0 || hoveredWaveChannel >= 0)
		{
			hoveredRowChannel = -1;
			hoveredWaveChannel = -1;
			repaint ();

			lastPointerWasOverControl = false;
			setMouseCursor (juce::MouseCursor::NormalCursor);
		}

		if (hoveredControl != -1)
		{
			hoveredControl = -1;
			repaint (getLocalBounds ().withHeight (kHeader));
		}
	}

	/** Carries the waveform under the pointer out of the window.

		The gesture only: how far a press has to travel before it counts as one. Making the file and
		handing it over belong to startWaveDrag, which is also where the reason that order matters is
		written down once.
	*/
	void mouseDrag (const juce::MouseEvent& event) override
	{
		if (dragHandled || hoveredWaveChannel < 0 || event.getDistanceFromDragStart () < kWaveDragThreshold)
		{
			return;
		}

		startWaveDrag (hoveredWaveChannel);
	}

	/** What the pointer is over, for TooltipWindow - which asks this before it asks for a tooltip
		at all, so an empty answer costs nothing. */
	juce::String getTooltip (void) override
	{
		if (hoveredWaveChannel < 0 || (std::size_t) hoveredWaveChannel >= snapshot.channels.size ())
		{
			return {};
		}

		// **Two destinations, two sentences.** A recorded sample goes into a sampler; a stored table
		// or a synthesised period goes into a wavetable synth. `isSampledChannel` is the same test
		// the export uses, so the hint cannot promise a drop that would be refused.
		const bool sampled = playback::isSampledChannel (
			snapshot.channels[(std::size_t) hoveredWaveChannel]);

		return i18n::tr (sampled ? "visualiser.dragHint.sample" : "visualiser.dragHint.wave");
	}

	void mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
	{
		if (event.mods.isCtrlDown ())
		{
			if (std::abs (wheel.deltaY) > 0.01f)
			{
				shiftOctaves (wheel.deltaY > 0.0f ? 1 : -1);
			}

			return;
		}

		// Scrolling by hand rather than through a Viewport: the panel draws only the rows that are
		// on screen, so it already knows where everything is and a viewport would be a second
		// authority on the same geometry.
		scrollOffset -= (int) std::lround (wheel.deltaY * (float) metrics.rowHeight * 3.0f);
		clampScroll ();
		relayout ();
		syncScrollBar ();
		repaint ();
	}

	std::function<void ()> onExport;

	/** A drag that could not produce a file: nowhere to write, or the write failed. */
	std::function<void ()> onDragFailed;

private:
	using Row = keyboard::Row;

	/** Rebuilds the rows and the content height from the width, the snapshot and the scroll.

		Kept out of paint(): it shows and hides the scroll bar, and toggling a child's visibility
		from inside a paint callback cancels that child's paint for the frame - the bar was visible
		according to the component tree and drew nothing at all.
	*/
	void relayout (void)
	{
		// The column is the card's width minus the bar, always: a bar that appeared and vanished
		// with the content would reflow every key each time a song gained a channel.
		metrics.reservedRight = kScrollBarWidth + 2 * kScrollBarGap;

		const auto layout = keyboard::layoutRows (chipNamesFor (snapshot), getWidth (),
												 scrollOffset, kHeader, metrics);

		rows = std::move (layout.rows);
		contentHeight = layout.contentHeight;
		keyboardWidth = keyboard::keyboardColumnWidth (getWidth (), metrics);
	}

	/** **Recomputes the visible window from the current inputs, repainting the panel if it moved.**

		The single place that resolves the window (start-note setting > manual shift > the song's
		observed range) and the single writer of `paintedWindow`: when the resolved window differs
		from the one last fully painted, it records the new value and queues the whole-panel
		repaint, because every row's keyboard and the header move together (the per-row
		signatures only know channel-local changes). Returns whether the window moved.
	*/
	bool refreshWindow (void)
	{
		const auto& store = toybox::settings::SettingsStore::getInstance ();

		keyboard::KeyboardRangeRequest request;
		request.startNoteSetting = store.getKeyboardStartNote ();
		request.manualBase = manualBase;
		request.observedMin = observedMin;
		request.observedMax = observedMax;

		const auto resolved = keyboard::windowFor (keyboardWidth, request);
		const bool moved = resolved != paintedWindow;

		window = resolved;

		if (moved)
		{
			paintedWindow = window;
			repaint ();
		}

		return moved;
	}

	/** Pushes the content height into the bar without the bar pushing it back. */

	/** The card's scroll bar, drawn rather than built.

		A juce::ScrollBar is a child component, and as a child of this panel it could not be made to
		paint: visible in the component tree, bounds inside the card, and not one coloured pixel on
		screen. Ten lines of drawing take the palette's colours like everything else and cannot end
		up behind the rows.
	*/
	juce::Rectangle<int> scrollBarTrack (void) const
	{
		return { getWidth () - metrics.cardInset - kScrollBarGap - kScrollBarWidth,
				 kHeader + kScrollBarGap,
				 kScrollBarWidth,
				 juce::jmax (0, getHeight () - kHeader - kBottomFade) };
	}

	void clampScroll (void)
	{
		scrollOffset = keyboard::clampScroll (scrollOffset, contentHeight,
											  juce::jmax (0, getHeight () - kHeader));
	}

	/** The chips in snapshot order - everything layoutRows needs to know about grouping. */
	static std::vector<std::string> chipNamesFor (const toybox::playback::ChipStateSnapshot& from)
	{
		std::vector<std::string> names;
		names.reserve (from.channels.size ());

		for (const auto& channel : from.channels)
		{
			names.push_back (channel.chipName);
		}

		return names;
	}

	void paintEmptyState (juce::Graphics& g)
	{
		auto area = getLocalBounds ().reduced (kInset, 0).withTrimmedTop (kHeader);

		juce::String chips;

		for (const auto& name : snapshot.chips)
		{
			if (chips.isNotEmpty ()) { chips << " / "; }
			chips << name;
		}

		if (chips.isNotEmpty ())
		{
			g.setColour (theme::primaryText ());
			g.setFont (juce::Font (juce::FontOptions (13.0f)));
			g.drawText (chips, area.removeFromTop (26), juce::Justification::centredTop, false);
		}

		g.setColour (theme::secondaryText ());
		g.setFont (juce::Font (juce::FontOptions (12.5f)));
		g.drawText (toybox::i18n::tr (chips.isNotEmpty () ? "visualiser.keyboardUnsupported"
														  : "visualiser.keyboardUnavailable"),
					area.removeFromTop (24), juce::Justification::centredTop, false);
	}

	/** The header strip the shift controls live in, in local coordinates. The title owns the
		first 200 px of the header, so the strip begins after it - and the extra 200 px is why
		the controls disappear below a 540 px panel. */
	juce::Rectangle<int> shiftControlsArea (void) const
	{
		auto header = getLocalBounds ().reduced (kInset, 0).removeFromTop (kHeader);
		header.removeFromLeft (200);

		return header.withTrimmedTop (8).withHeight (26);
	}

	/** Where the left/right arrows and the start-note button sit inside that strip. Computed
		instead of stored so a hit test never depends on whether paint() has run. */
	struct ShiftControlLayout
	{
		juce::Rectangle<int> left, right, autoButton;
	};

	static ShiftControlLayout shiftControlLayout (juce::Rectangle<int> area)
	{
		ShiftControlLayout controls;

		if (area.getWidth () < 300)
		{
			return controls;
		}

		auto strip = area.withTrimmedRight (124 + 6);

		controls.autoButton = strip.removeFromRight (54);
		strip.removeFromRight (4);
		controls.right = strip.removeFromRight (26);
		strip.removeFromRight (4);
		controls.left = strip.removeFromRight (26);

		return controls;
	}

	/** Whether the window can be moved by hand. A fixed start-note setting wins over manual
		shifts (KeyboardRangeRequest), so the arrow controls, the wheel and the out-of-range
		arrows stay inert while one is active - and no hidden manual base is recorded for a click
		that cannot move the window. */
	static bool manualShiftAllowed (void)
	{
		return toybox::settings::SettingsStore::getInstance ().getKeyboardStartNote () < 0;
	}

	/** The octave shift, and the note the window currently starts at. Reads `window` - the same
		value the rows paint - never a value written during an earlier paint. */
	void paintShiftControls (juce::Graphics& g, juce::Rectangle<int> area,
							 const keyboard::KeyboardWindow& window)
	{
		const auto controls = shiftControlLayout (area);

		if (controls.left.isEmpty ())
		{
			return;
		}

		const bool shiftable = manualShiftAllowed ();
		const bool canGoDown = shiftable && keyboard::canShift (window, -1);
		const bool canGoUp = shiftable && keyboard::canShift (window, 1);

		const auto drawShift = [&] (juce::Rectangle<int> bounds, const juce::String& glyph,
									bool enabled, int index)
		{
			ButtonFace face;
			face.level = ButtonLevel::material;
			face.enabled = enabled;
			face.hovered = (hoveredControl == index);

			drawButtonFace (g, bounds.toFloat (), face);

			g.setColour (enabled ? theme::primaryText () : theme::secondaryText ().withAlpha (0.35f));
			g.setFont (juce::Font (juce::FontOptions (10.0f)));
			g.drawText (glyph, bounds, juce::Justification::centred, false);
		};

		drawShift (controls.left, juce::String::charToString ((juce::juce_wchar) 0x25C0), canGoDown, 0);
		drawShift (controls.right, juce::String::charToString ((juce::juce_wchar) 0x25B6), canGoUp, 1);

		// The starting note doubles as the way back to automatic: it is the state a manual shift
		// replaced, so showing it there costs no extra control and answers "why did it stop
		// following the song?".
		const bool automatic = toybox::settings::SettingsStore::getInstance ().getKeyboardStartNote () < 0
							   && manualBase < 0;

		g.setColour (automatic ? theme::secondaryText () : theme::accent ());
		g.setFont (juce::Font (juce::FontOptions (11.0f)));
		g.drawText (noteName (window.base, octaveShiftForNaming ()), controls.autoButton,
					juce::Justification::centred, false);
	}

	/** A fixed-width keyboard: the slice `window` names of the fixed 128-note instrument, with
		the sounding key lit.

		`bedShadow` is the row's cache for the bed's drop shadow - the keys themselves are rebuilt
		every frame (the lit one moves), the shadow behind them is not.
	*/
	void paintKeyboard (juce::Graphics& g, juce::Rectangle<int> area,
						const keyboard::KeyboardWindow& window, int note,
						ShadowImage& bedShadow, juce::Colour channelColour)
	{
		if (area.getWidth () < 60 || area.getHeight () < 12)
		{
			return;
		}

		const int octaveShift = octaveShiftForNaming ();

		const float whiteWidth = (float) window.keyWidth;
		const float blackWidth = whiteWidth * 0.62f;
		const float blackHeight = (float) area.getHeight () * 0.62f;

		// The bed is exactly as wide as the keys that are drawn, and centred in the column. A bed
		// that filled the column left a bare strip on the right whenever the keys stopped at B8 -
		// pale, empty, and the first thing the eye went to.
		const float keysWidth = (float) window.whiteKeys * whiteWidth;
		const float offsetX = (float) area.getX ()
							  + juce::jmax (0.0f, ((float) area.getWidth () - keysWidth) * 0.5f);
		const juce::Rectangle<float> bed (offsetX, (float) area.getY (),
										  juce::jmin (keysWidth, (float) area.getWidth ()),
										  (float) area.getHeight ());

		drawCachedShadow (g, bedShadow, bed, 5.0f, theme::cardKeyShadow (), 5, juce::Point<int> (0, 1));

		g.setColour (theme::keyBed ());
		g.fillRoundedRectangle (bed, 5.0f);

		{
			juce::Graphics::ScopedSaveState inner (g);
			g.reduceClipRegion (bed.toNearestInt ());

			juce::ColourGradient shade (theme::shadowTint ().withAlpha (0.10f), bed.getX (), bed.getY (),
										juce::Colours::transparentBlack, bed.getX (), bed.getY () + 5.0f, false);
			g.setGradientFill (shade);
			g.fillRoundedRectangle (bed, 5.0f);
		}

		g.setColour (theme::cardBorder ().withAlpha (0.7f));
		g.drawRoundedRectangle (bed.reduced (0.5f), 5.0f, 1.0f);

		// The keys take their colours from the palette; nothing here mixes card and text, because a
		// ratio that reads well on the light card is mud on the dark one. Pressed white and black
		// keys both carry the row's channel colour, lifted to a 3:1 floor against the white key
		// bed (D5); the note ink on the keyWhite disc needs 4.5:1 because it is small text.
		//
		// The black key used to use a darkened channel colour contrasted against keyBlack. In the
		// dark theme keyBlack is the *lighter* key face, so that rule pushed bright palette
		// colours towards onAccent and turned pressed black keys into near-background blocks.
		// Shape, the 1 px press offset, the top inner shadow, the bottom line and the note disc
		// already say "black key, pressed", so the fill itself can stay the channel's colour.
		const juce::Colour whiteKey = theme::keyWhite ();
		const juce::Colour blackKey = theme::keyBlack ();
		const juce::Colour litKey = theme::readableColor (channelColour, whiteKey,
														  theme::kGraphicContrastFloor);
		const juce::Colour keyInk = theme::readableColor (channelColour, whiteKey,
														  theme::kTextContrastFloor);

		const auto drawKey = [&] (int keyNote, juce::Rectangle<float> key, bool black)
		{
			const bool lit = keyNote == note;

			// A press moves the key down a pixel and darkens it, so the finger has somewhere to
			// have gone. The key is drawn one pixel taller to keep its top edge where it was.
			const juce::Rectangle<float> face = lit ? key.translated (0.0f, 1.0f) : key;

			g.setColour (lit ? litKey : (black ? blackKey : whiteKey));
			g.fillRoundedRectangle (face, 1.5f);

			if (lit)
			{
				// an inner shadow along the top: what makes it read as pressed rather than tinted
				juce::Graphics::ScopedSaveState clipped (g);
				g.reduceClipRegion (face.toNearestInt ());

				juce::ColourGradient shade (theme::shadowTint ().withAlpha (0.30f), face.getX (), face.getY (),
											juce::Colours::transparentBlack, face.getX (), face.getY () + 5.0f, false);
				g.setGradientFill (shade);
				g.fillRoundedRectangle (face, 1.5f);

				g.setColour (theme::onAccent ().withAlpha (0.55f));
				g.fillRect (juce::Rectangle<float> (face.getX () + 1.0f, face.getBottom () - 1.5f,
													face.getWidth () - 2.0f, 1.0f));
			}

			if (lit)
			{
				// The note this key is playing sits on a disc of its own rather than being painted
				// straight onto the key. The key is already the channel colour, so the label cannot
				// be - a disc in the key-white colour with readable channel ink keeps the two
				// apart on the light and the dark palette alike. It used to carry a drop shadow to
				// lift it off the key; the hairline below does that job for nothing, and the shadow
				// was the last gaussian blur in a repaint that runs at the view's own rate.
				//
				// White keys get the disc in the lower third (the black key above covers the top),
				// black keys in the middle. Both are sized to the key, so a narrow black key gets a
				// smaller disc and a squeezed font rather than a label spilling onto its neighbours.
				const float diameter = juce::jmin (face.getWidth () - 1.0f, black ? 11.0f : 15.0f);

				if (diameter >= 8.0f)
				{
					const auto centre = juce::Point<float> (face.getCentreX (),
															black ? face.getCentreY ()
																  : face.getY () + face.getHeight () * 0.68f);
					const auto disc = juce::Rectangle<float> (diameter, diameter).withCentre (centre);

					// No drop shadow - see the note above. The hairline is what separates the disc
					// from the key now, and it costs one stroke instead of a blur.
					// Same disc as the off-keyboard label, and for the same reason: white on the
					// light palette, a mid grey on the dark one, never the on-accent black.
					g.setColour (theme::keyWhite ());
					g.fillEllipse (disc);

					g.setColour (theme::cardBorder ().withAlpha (0.45f));
					g.drawEllipse (disc.reduced (0.5f), 1.0f);

					const float size = juce::jlimit (7.0f, 11.0f, diameter * 0.74f);
					juce::Font font (juce::FontOptions (size, juce::Font::bold));
					font.setHorizontalScale (black ? 0.82f : 1.0f);

					g.setColour (keyInk);
					g.setFont (font);
					g.drawText (noteName (keyNote, octaveShift), disc.toNearestInt (),
								juce::Justification::centred, false);
				}
			}
		};

		// The gap between two white keys, drawn rather than left to the bed showing through: at
		// twenty pixels wide and one pixel of gap, the bed was too thin to read as a separation,
		// so the keys ran together into one pale strip.
		const auto drawKeyGap = [&] (juce::Rectangle<float> key)
		{
			g.setColour (theme::track ());
			g.fillRect (juce::Rectangle<float> (key.getRight (), key.getY () + 1.0f,
												1.0f, key.getHeight () - 2.0f));
		};

		// White keys first, then the blacks on top of them.
		for (int k = 0; k < window.whiteKeys; ++k)
		{
			const int keyNote = keyboard::noteForWhite (window.base, k);
			const juce::Rectangle<float> key (offsetX + whiteWidth * (float) k,
											  (float) area.getY (), whiteWidth - 1.0f,
											  (float) area.getHeight ());
			drawKey (keyNote, key, false);
			drawKeyGap (key);
		}

		for (int k = 0; k < window.whiteKeys; ++k)
		{
			const int pc = k % 7;

			// E and B have no black key above them; the rest do.
			if (pc == 2 || pc == 6) { continue; }

			const int keyNote = keyboard::noteForWhite (window.base, k) + 1;

			// Still needed at the top: G8 is a white key, and its G#8 (128) does not exist.
			if (keyNote > keyboard::lastMusicalNote) { continue; }

			const juce::Rectangle<float> key (offsetX + whiteWidth * (float) (k + 1) - blackWidth * 0.5f,
											  (float) area.getY (), blackWidth, blackHeight);
			drawKey (keyNote, key, true);
		}

		// The octave names, on the C keys. Fewer of them as the keys get small, because a label
		// that collides with its neighbour is worse than no label at all.
		const int everyNth = whiteWidth >= 15.0f ? 1 : (whiteWidth >= 10.0f ? 2 : 0);

		if (everyNth > 0)
		{
			g.setFont (juce::Font (juce::FontOptions (8.5f)));
			int nth = 0;

			for (int k = 0; k < window.whiteKeys; ++k)
			{
				const int keyNote = keyboard::noteForWhite (window.base, k);

				if (keyNote % 12 != 0)
				{
					continue;
				}

				if (keyNote == note)
				{
					continue;		// the row's own note label already names this key
				}

				if ((nth++ % everyNth) != 0)
				{
					continue;
				}

				const juce::Rectangle<float> key (offsetX + whiteWidth * (float) k + 1.0f,
												  (float) area.getY (), whiteWidth - 2.0f,
												  (float) area.getHeight ());

				g.setColour (theme::secondaryText ().withAlpha (0.75f));
				g.drawText (noteName (keyNote, octaveShift), key.toNearestInt ().withTrimmedBottom (1),
							juce::Justification::centredBottom, false);
			}
		}

		// A fade at an end that still has keys beyond it. The range stops at B8 by arithmetic, and
		// the window can be narrower than the music; either way the edge is the only place that can
		// say "there is more this way" without moving anything. Drawn inside the bed.
		{
			juce::Graphics::ScopedSaveState clipped (g);
			g.reduceClipRegion (bed.toNearestInt ());

			if (window.base > keyboard::firstMusicalNote)
			{
				juce::ColourGradient fade (theme::edgeFade (), bed.getX (), bed.getY (),
										   juce::Colours::transparentBlack, bed.getX () + 12.0f, bed.getY (), false);
				g.setGradientFill (fade);
				g.fillRect (bed.withWidth (12.0f));
			}

			if (window.lastNote < keyboard::lastMusicalNote - 12)
			{
				juce::ColourGradient fade (juce::Colours::transparentBlack, bed.getRight () - 12.0f, bed.getY (),
										   theme::edgeFade (), bed.getRight (), bed.getY (), false);
				g.setGradientFill (fade);
				g.fillRect (bed.withTrimmedLeft (bed.getWidth () - 12.0f));
			}
		}

		// Out of range: the note is further along the keyboard than the keys on screen. The arrow
		// points that way and, when clicked, moves the window there.
		if (note >= 0 && (note < window.base || note > window.lastNote)
			&& manualShiftAllowed ()
			&& toybox::settings::SettingsStore::getInstance ().getKeyboardRangeHints ())
		{
			const bool above = note > window.lastNote;
			const float size = 4.0f;
			const float cx = above ? (float) area.getRight () - 6.0f : (float) area.getX () + 6.0f;
			const float cy = (float) area.getCentreY ();

			juce::Path arrow;

			if (above)
			{
				arrow.addTriangle (cx + size, cy, cx - size, cy - size, cx - size, cy + size);
			}
			else
			{
				arrow.addTriangle (cx - size, cy, cx + size, cy - size, cx + size, cy + size);
			}

			// A blurred halo behind the arrow: it sits on top of the keys, and a hard triangle on a
			// keyboard reads as a stray mark. The blur is the same helper the cards use.
			const juce::Colour arrowColour = theme::readableColor (channelColour, theme::keyWhite (),
																   theme::kGraphicContrastFloor,
																   keyboard::kActiveFillAlpha);

			drawSoftShadow (g, juce::Rectangle<float> (cx - 7.0f, cy - 7.0f, 14.0f, 14.0f), 7.0f,
							arrowColour.withAlpha (keyboard::kHaloAlpha), 6, juce::Point<int> (0, 0));

			g.setColour (arrowColour.withAlpha (keyboard::kActiveFillAlpha));
			g.fillPath (arrow);

			// The note that is off the edge, named on a disc in the middle of the keyboard. It is
			// the one thing in this row that is not a key, and painting it straight onto the keys
			// read as small print on whichever key happened to be under it - the coloured disc says
			// "this note is somewhere else" the same way the arrows do.
			const auto label = noteName (note, octaveShift);
			const float diameter = juce::jmax (20.0f, (float) label.length () * 6.6f + 9.0f);

			const auto disc = juce::Rectangle<float> (diameter, diameter)
								  .withCentre ({ (float) area.getCentreX (), (float) area.getCentreY () });

			// The same halo the arrows use: both sit on top of the keys, and a hard shape there
			// reads as a stray mark rather than as something floating above them.
			drawSoftShadow (g, disc.expanded (1.0f), 6.0f, arrowColour.withAlpha (keyboard::kHaloAlpha),
							6, juce::Point<int> (0, 0));

			// White on the light palette, the white key's own colour, and a mid grey on the dark
			// one. The on-accent colour this replaces is pure black there, which reads as a hole
			// punched through the keys; a hairline border below keeps the disc's edge where it
			// lands on a same-coloured key.
			g.setColour (theme::keyWhite ());
			g.fillEllipse (disc);

			g.setColour (theme::cardBorder ().withAlpha (0.45f));
			g.drawEllipse (disc.reduced (0.5f), 1.0f);

			g.setColour (keyInk);
			g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
			g.drawText (label, disc.toNearestInt (), juce::Justification::centred, false);
		}
	}

	/** Moves the window by whole octaves. The song's observed range yields to it until the next
		song; a fixed start-note setting wins over both (KeyboardRangeRequest), so the controls
		are inert while one is set. Returning before touching manualBase is the point: recording
		an octave that cannot move is how "automatic" later jumped to a hidden base. */
	void shiftOctaves (int direction)
	{
		if (! manualShiftAllowed () || ! keyboard::canShift (window, direction))
		{
			return;
		}

		const int step = direction > 0 ? 12 : -12;
		manualBase = juce::jlimit (keyboard::firstMusicalNote,
								   keyboard::lastMusicalNote - 12,
								   window.base + step);
		refreshWindow ();
		// The header's automatic/manual colour changes on the first manual shift even if the
		// resolved window had not; refreshWindow() only repaints when the window moves.
		repaint ();
	}

	/** The note's own level - velocity, not loudness.

		This is a different quantity from the mixer's meters, which show what is coming out of the
		speakers and turn amber and red as it approaches full scale. A channel's velocity says how
		hard the note is played, and a pulse played at full volume is the normal case rather than a
		warning - so it gets the row's channel colour (readable against the track), the same one
		the lit key uses, and no threshold. Painting it red at the top of the scale made every
		square-wave song look like it was about to clip.
	*/
	toybox::PlaybackEngine& engine;
	toybox::playback::ChipStateSnapshot snapshot;
	std::vector<Row> rows;

	/** One per channel, kept across frames: the derived waveform, the row's card shadow and its
		keyboard bed's shadow. Grown to the channel count when a snapshot arrives, never shrunk.
		See RowPaintCache - and docs/issue/2026-10-26-keyboard-view-gpu-cost.md for why. */
	std::vector<keyboard::RowPaintCache> rowCaches;

	/** What each channel looked like the last time it was painted.

		Indexed by channel, not by row - see the note in repaintChangedRows(). The type itself is
		keyboard::RowSignature, out in KeyboardRowLayout with the comparison that reads it, so the
		decision can be tested without a window.
	*/
	std::vector<keyboard::RowSignature> painted;


	int scrollOffset = 0;
	int contentHeight = 0;

	/** The real thing, so its hover and drag come from the same look and feel the mixer's bar
		uses. Its bounds are set in resized(); its visibility and range in syncScrollBar() - both
		outside paint(), and that is the whole of the difference from the version that refused to
		appear. */
	juce::ScrollBar verticalBar { true };

	// What each channel last played, and when - the note-off delay reads from here.
	struct Held
	{
		int note = -1;
		float volume = 0.0f;
		double at = 0.0;
	};

	std::vector<Held> held;

	// The range this song has played so far. It only ever grows: a window that shrank whenever a
	// bass note passed would move the whole page, and thirteen rows moving at once is unreadable.
	int observedMin = -1;
	int observedMax = -1;

	// Set when the user moves the window by hand; -1 means "follow the setting or the song".
	int manualBase = -1;

	/** **The visible window onto the 128-note instrument** - the one value every row and the
		header paint from, resolved outside paint by refreshWindow() (see
		docs/issue/2027-01-02-the-keyboard-that-tore-when-its-range-moved.md). */
	keyboard::KeyboardWindow window;

	/** The window the panel was last fully repainted for. Written only by refreshWindow(),
		which also queues that whole-panel repaint when `window` differs from this value: a moved
		window shifts every row's keyboard and the header together, which per-row signatures
		cannot express. */
	keyboard::KeyboardWindow paintedWindow;

	/** Width of the keyboard column, recomputed with the layout so refreshWindow() has it even
		before a snapshot has produced any rows. */
	int keyboardWidth = 0;

	// The header's shift controls. Drawn rather than built as child buttons, so they sit in the
	// same material as everything else without a child's clipping deciding where their shadow ends.
	int hoveredControl = -1;

	// Which row's mute or solo the pointer is over: -1 for none. The two are one member because
	// only one of them can be under the pointer at a time.
	int hoveredRowChannel = -1;
	bool hoveredRowMute = false;
	bool lastPointerWasOverControl = false;

	/** Writes one channel's shape into the drag cache and hands the file to the operating system.

		The write comes first and its result is checked: a drag that starts with a missing file is
		one the drop target cannot report usefully, and the user would see a synthesiser complain
		about a path instead of this window saying what went wrong.
	*/
	void startWaveDrag (int channel)
	{
		if (channel < 0 || (std::size_t) channel >= snapshot.channels.size ())
		{
			return;
		}

		// **A copy, because the shape is re-rendered below.** The panel's copy is 8 kHz, at the fixed
		// note its settings ask for. A file is a timbre: it has to be sampled at the chip's own rate
		// and at the pitch the row is playing, or the same gesture produces a different sound than
		// File > Export does for the same row.
		//
		// `Export snapshot` does this on a pool. A drag cannot wait for one - the drop target needs a
		// path before the pointer is released - so it pays the render inline: one channel, once per
		// gesture.
		auto state = snapshot.channels[(std::size_t) channel];

		// **A sampled row is written from its own bytes**, so a re-render for it would be work the
		// writer ignores - and on the OPM that is 89 489 samples thrown away per gesture. This is
		// the same test `writeChannelShape` makes one call later, so the two cannot disagree about
		// which rows are recordings: the YM2612's DAC row is one, and so is every ADPCM voice.
		if (state.voicePatch != nullptr && state.trackIndex >= 0
			&& ! playback::isSampledChannel (state))
		{
			const auto& dragSettings = settings::SettingsStore::getInstance ();
			const double hz = dragSettings.getFmExportAtPlayedPitch ()
								  ? (double) state.frequency
								  : playback::noteWave::frequencyOf (dragSettings.getFmFixedNote ());

			// The note's length, read here for the same reason the pitch is: this is the message
			// thread, and `renderNoteAt` is where it would otherwise be read.
			//
			// **No normalisation** - see the batch path for why: the gain is chosen from the note's
			// own peak, so a quiet patch scales up along with whatever else is in the buffer.
			const chips::NoteRenderShape shape {
				(double) juce::jmax (1, dragSettings.getFmSustainMs ()) / 1000.0,
				(double) juce::jmax (1, dragSettings.getFmReleaseMs ()) / 1000.0,
				false,
				// The same rate the file below is written at, so the core runs there directly.
				dragSettings.getExportSampleRateHz (engine.outputSampleRate ())
			};

			// A row with no pitch keeps the shape it was drawn with.
			if (hz > 0.0)
			{
				if (auto rendered = engine.renderNoteAt (state.trackIndex, hz,
														 state.voicePatch.get (), shape);
					rendered.wave != nullptr)
				{
					state.noteWaveform = std::move (rendered.wave);
					state.noteWaveformRate = (float) rendered.rate;
				}
			}
		}

		const auto folder = toybox::playback::dragExportFolder ();

		// Made on demand: a start-up that created it would leave an empty folder for everyone who
		// never drags anything, and the first drag has to make it anyway.
		if (folder.empty () || ! juce::File (folder).createDirectory ().wasOk ())
		{
			if (onDragFailed != nullptr) { onDragFailed (); }
			return;
		}

		const auto stem = toybox::playback::legalFileName (state.chipName) + "_"
						+ toybox::playback::legalFileName (state.name);

		const auto now = juce::Time::getCurrentTime ();

		// std::tm counts years from 1900 and months from zero; juce::Time returns both from one.
		std::tm local = {};
		local.tm_year = now.getYear () - 1900;
		local.tm_mon = now.getMonth () - 1;
		local.tm_mday = now.getDayOfMonth ();
		local.tm_hour = now.getHours ();
		local.tm_min = now.getMinutes ();
		local.tm_sec = now.getSeconds ();

		const auto name = toybox::playback::dragExportName (stem, local,
			[&folder] (const std::string& candidate)
			{
				return juce::File (folder).getChildFile (candidate).existsAsFile ();
			});

		// An empty name means every candidate it tried was taken. Writing to "folder/" would be
		// writing to the directory itself, and the gesture has failed either way.
		if (name.empty ())
		{
			if (onDragFailed != nullptr) { onDragFailed (); }
			return;
		}

		const auto path = folder + "/" + name;

		// **The same rate the batch export writes at**, resolved from the setting and the host: a
		// drag that produced a different file from File > Export (same bytes, different header) would
		// be a bug the user could hear rather than see.
		const auto targetRate = toybox::settings::SettingsStore::getInstance ()
									.getExportSampleRateHz (engine.outputSampleRate ());

		if (toybox::playback::writeChannelShape (state, path, toybox::playback::ExportMode::single,
												 2.0, toybox::playback::kNativeBits, targetRate)
			!= toybox::playback::ShapeWrite::written)
		{
			if (onDragFailed != nullptr) { onDragFailed (); }
			return;
		}

		// Marked before the handover rather than after: this call blocks for the length of the drag,
		// so the usual case never reaches the next line. A platform that refuses returns at once -
		// and then every further mouse move would write another file for the same gesture.
		dragHandled = true;

		if (! juce::DragAndDropContainer::performExternalDragDropOfFiles (
				juce::StringArray (juce::String (path)), false, this))
		{
			if (onDragFailed != nullptr) { onDragFailed (); }
		}
	}

	/** Which row's waveform the pointer is over, or -1.

		Separate from `hoveredRowChannel` rather than folded into it: the two are never both set -
		the buttons and the waveform do not overlap - but they mean different things, and the hover
		here decides whether a drag can start.
	*/
	int hoveredWaveChannel = -1;

	/** Set once this press has produced whatever it was going to produce. A platform that refuses
		an external drag returns from it immediately, and without this every mouse move after that
		would write a file of its own until the button came up. */
	bool dragHandled = false;

	juce::TextButton exportButton { "export" };
};

//==============================================================================
ContentSlot::ContentSlot (toybox::PlaybackEngine& engineToUse)
	: engine (engineToUse)
{
	setComponentID ("content.slot");
	mixer = std::make_unique<MixerPanel> (engine);

	keyboardPanel = std::make_unique<KeyboardPanel> (engine);
	keyboardPanel->onExport = [this]
	{
		// Two steps now: ask what to write, then choose where. The window that asks belongs to the
		// editor, so all this does is request it - beginExport() is called back with the answer.
		if (keyboardPanel->drawnSnapshot ().channels.empty ())
		{
			if (onExportReport != nullptr)
			{
				onExportReport (ExportReport {});
			}

			return;
		}

		if (onExportOptions != nullptr)
		{
			onExportOptions ();
		}
	};

	keyboardPanel->onDragFailed = [this]
	{
		if (onSampleDragFailed != nullptr)
		{
			onSampleDragFailed ();
		}
	};

	scopePanel = std::make_unique<OscilloscopePanel> (engine);
	scopePanel->onOpenSettings = [this]
	{
		if (onOpenSettings != nullptr)
		{
			onOpenSettings();
		}
	};

	addAndMakeVisible (*mixer);
	addChildComponent (*keyboardPanel);
	addChildComponent (*scopePanel);

	// The rate is a setting now (keyboard.refreshHz for the mixer/keyboard pages, scope.refreshHz
	// for the oscilloscope): every refresh repaints what changed on this page, and at 4K that is
	// work worth letting the user trade against smoothness.
	refreshHz = wantedRefreshHz ();
	startTimerHz (refreshHz);
}

ContentSlot::~ContentSlot (void)
{
	// **Before the timer and before `exportPool` is destroyed.** A pending export checks this and
	// drops its report; without the store it read `true` forever, so the early return it guarded
	// was dead code while its comment claimed otherwise. `exportPool`'s destructor still waits for
	// the job, but the job now sees `false` and stops before reaching `callAsync`.
	exportAlive->store (false);

	stopTimer ();
	engine.setStateCaptureWanted (false);
	engine.setTrackScopeWanted (false);
}

void ContentSlot::setView (ContentView view)
{
	if (view == current && (mixer->isVisible () || keyboardPanel->isVisible () || scopePanel->isVisible ()))
	{
		return;
	}

	current = view;

	mixer->setVisible (view == ContentView::mixer);
	keyboardPanel->setVisible (view == ContentView::keyboard);
	scopePanel->setVisible (view == ContentView::oscilloscope);

	// The capture is only worth running for the panel that is showing.
	engine.setStateCaptureWanted (view == ContentView::keyboard);
	engine.setTrackScopeWanted (view == ContentView::oscilloscope);

	// The oscilloscope has a redraw rate of its own; the one timer follows the view.
	const int wanted = wantedRefreshHz();

	if (wanted != refreshHz)
	{
		refreshHz = wanted;
		startTimerHz (refreshHz);
	}

	if (view == ContentView::keyboard)
	{
		lastChannelCount = -1;		// force a relayout of the panel on the next tick
	}

	resized ();
	repaint ();
}

void ContentSlot::beginExport (const ExportOptions& options)
{
	waveChooser = std::make_unique<juce::FileChooser> (toybox::i18n::tr ("visualiser.export"),
													   juce::File::getSpecialLocation (juce::File::userDesktopDirectory),
													   juce::String (), true);

	waveChooser->launchAsync (juce::FileBrowserComponent::openMode
							  | juce::FileBrowserComponent::canSelectDirectories,
							  [this, options] (const juce::FileChooser& chooser)
	{
		const auto parent = chooser.getResult ();

		if (parent == juce::File () || ! parent.isDirectory ())
		{
			return;
		}

		// One folder per song. Exporting two songs into one directory interleaved their files, and
		// a name like "Pulse 1.wav" says nothing about which song it came from.
		//
		// A plugin instance may have been handed its song through the host rather than a file the
		// engine knows, so the name can be empty; the folder still needs one.
		const auto songName = engine.getFile ().getFileNameWithoutExtension ();
		const auto folderName = songName.isNotEmpty () ? songName : juce::String ("wavetables");

		ExportReport report;
		report.folder = parent.getChildFile (juce::File::createLegalFileName (folderName));

		// A copy, because a pinned pitch means rendering every FM channel again at that note - the
		// snapshot itself belongs to the panel and is rebuilt on the next frame. Taking it here, on
		// the message thread, is what lets the job below touch nothing else of this slot.
		auto drawn = keyboardPanel->drawnSnapshot ();

		report.channelsSeen = (int) drawn.channels.size ();

		// **Nothing below runs on the message thread.** At the chip's own rate one note is 89 489
		// samples and there are as many notes as there are rows, so an inline export froze the
		// window for its whole duration - the audio kept playing, the picture did not move.
		//
		// The shape is `PlaybackEngine::loadFileAsync`: snapshot here, work on the pool, come back
		// through `callAsync` with the report.
		if (exporting.exchange (true))
		{
			return;		// one at a time: `exportDriver` is shared and mutable
		}

		const auto lifetime = exportAlive;
		auto* const enginePtr = &engine;
		const ExportOptions chosen = options;
		juce::Component::SafePointer<ContentSlot> safe (this);

		// **Read here, on the message thread**, because the job may not touch the settings store - and
		// because these are needed by every row it renders.
		const auto& exportSettings = settings::SettingsStore::getInstance ();
		const bool atPlayedPitch = exportSettings.getFmExportAtPlayedPitch ();
		const double fixedNoteHz
			= playback::noteWave::frequencyOf (exportSettings.getFmFixedNote ());

		// The note's length, read once for the whole job. `renderNoteAt` used to read them itself,
		// which made the store a second source of the same three values - and a file-backed read from
		// a worker while the message thread may be writing it.
		//
		// **Normalisation off for an export, on for the panel.** The gain is one number and cannot
		// distort anything, but it is chosen from the note's own peak - so a quiet patch is scaled up
		// by whatever it takes, and everything else in the buffer comes up with it: residual aliasing,
		// quantisation noise, the lot. A file should carry the level the chip produced; a row at
		// ninety pixels needs the shape to reach the edges or there is nothing to see.
		const chips::NoteRenderShape shape {
			(double) juce::jmax (1, exportSettings.getFmSustainMs ()) / 1000.0,
			(double) juce::jmax (1, exportSettings.getFmReleaseMs ()) / 1000.0,
			false,
			// **The rate the file will be written at**, so the core can run there and no resampling
			// is needed afterwards. Zero means "at the chip's own rate", which is what the setting
			// asks for when it is set to `sampleRateChip`.
			exportSettings.getExportSampleRateHz (engine.outputSampleRate ())
		};

		exportPool.addJob ([lifetime, enginePtr, drawn = std::move (drawn), chosen, report, safe,
							atPlayedPitch, fixedNoteHz, shape] () mutable
		{
			// **Every row that carries a patch is rendered again, not only a pinned one.**
			//
			// `Export snapshot` is named for what it takes from the panel - which rows, at which
			// pitches - but a row's *samples* are not what the panel shows: the panel's copy is 8 kHz
			// because a row is ninety pixels wide, and a file is a timbre whose corners live above
			// 4 kHz. So the snapshot decides the shape and this decides how finely it is sampled.
			//
			// It runs on `exportDriver`, which was created with `exportQuality`, so the rate that
			// comes back is the chip's own.
			for (auto& channel : drawn.channels)
			{
				// Only the rows that carry a patch, and only the ones the writer will not read from
				// their own bytes: a sampled or wavetable channel has a waveform of its own, and
				// `writeChannelShape` decides that with `isSampledChannel` - the same test here, so
				// the render and the write cannot disagree about which rows are recordings.
				if (channel.voicePatch == nullptr || channel.trackIndex < 0
					|| playback::isSampledChannel (channel))
				{
					continue;
				}

				// **Three answers, in order of who asked for it.** A pinned note wins; otherwise the
				// setting decides between the pitch the row is playing and the panel's fixed note.
				const double hz = (chosen.fixedNote >= 0)
									  ? playback::noteWave::frequencyOf (chosen.fixedNote)
									  : (atPlayedPitch ? (double) channel.frequency : fixedNoteHz);

				// A row resting with no pitch keeps the shape it was drawn with, which is the honest
				// answer - there is nothing to re-render it at.
				if (hz <= 0.0)
				{
					continue;
				}

				// **The backend owns the chip driver**, so it does the render - `ui/` may not include
				// an engine header. A backend that computes no notes answers null, and the channel
				// keeps the waveform it was drawn with rather than losing it.
				// **The patch is passed, not looked up.** This row's `voicePatch` is right here;
				// letting the backend find it again is what produced an empty note and a staircase
				// file for a dragged YM2610 voice.
				if (auto rendered = enginePtr->renderNoteAt (channel.trackIndex, hz,
															 channel.voicePatch.get (), shape);
					rendered.wave != nullptr)
				{
					channel.noteWaveform = std::move (rendered.wave);

					// **The rate came back with the samples**, from the driver that made them.
					channel.noteWaveformRate = (float) rendered.rate;
				}
			}

			if (report.folder.createDirectory ().wasOk ())
			{
				const auto mode = chosen.looped ? playback::ExportMode::looped
												: playback::ExportMode::single;

				// **The rate the drag path uses**, resolved the same way and from the same setting, so
				// the two gestures cannot produce files that differ only in their header.
				const auto outcome = playback::exportWavetables (drawn,
																 report.folder.getFullPathName ().toStdString (),
																 mode, (double) chosen.seconds,
																 chosen.bits, shape.rate);

				report.written = outcome.written;
				report.skippedSample = outcome.skippedSample;
				report.failed = outcome.failed;
			}
			else
			{
				report.failed = report.channelsSeen;
			}

			if (! lifetime->load ())
			{
				return;		// the slot is gone; the report has nowhere to go
			}

			juce::MessageManager::getInstance ()->callAsync ([safe, report] () mutable
			{
				if (safe == nullptr)
				{
					return;
				}

				safe->exporting.store (false);

				if (safe->onExportReport != nullptr)
				{
					safe->onExportReport (report);
				}
			});
		});
	});
}

int ContentSlot::channelRowCount (void) const
{
	if (current != ContentView::keyboard)
	{
		return -1;
	}

	// **Not `snapshot.channels`**, which is what `refreshChipState` hands the panel *by move* -
	// by the time anyone asks, that member is empty. This is the number the panel was given, read
	// the same way the call site reads it: before the move, into `lastChannelCount`.
	//
	// The first version of this query returned `snapshot.channels.size ()` and answered zero for a
	// page showing eight rows, which is the same moved-from mistake §11 of the rules describes.
	return lastChannelCount < 0 ? 0 : lastChannelCount;
}

int ContentSlot::keyboardColourSlotForTrack (int trackIndex) const
{
	if (current != ContentView::keyboard || keyboardPanel == nullptr)
	{
		return -2;
	}

	return keyboardPanel->colourSlotForTrack (trackIndex);
}

int ContentSlot::mixerColourSlotForTrack (int trackIndex) const
{
	if (current != ContentView::mixer || mixer == nullptr)
	{
		return -2;
	}

	return mixer->colourSlotForTrack (trackIndex);
}

float ContentSlot::mixerPeakHold (int trackIndex) const
{
	if (current != ContentView::mixer || mixer == nullptr)
	{
		return 0.0f;
	}

	return mixer->peakHoldFor (trackIndex);
}

bool ContentSlot::mixerPeakLineShown (int trackIndex) const
{
	return current == ContentView::mixer && mixer != nullptr
		&& mixer->peakLineShownFor (trackIndex);
}

keyboard::KeyboardWindow ContentSlot::keyboardWindow (void) const
{
	if (current != ContentView::keyboard || keyboardPanel == nullptr)
	{
		// A sentinel, not the default window (whose base 36 is also a real C2): the harness has
		// to tell "not on the keyboard view" from a real window, the same way
		// keyboardColourSlotForTrack() returns -2.
		keyboard::KeyboardWindow none;
		none.base = -1;
		none.whiteKeys = -1;
		none.lastNote = -1;
		none.keyWidth = 0.0f;
		return none;
	}

	return keyboardPanel->currentWindow ();
}

void ContentSlot::refresh (void)
{
	if (mixer != nullptr)
	{
		mixer->refresh ();
	}

	// **The keyboard's frame comes from here too**, not only from the timer: the headless harness
	// has no message loop to run a `Timer`, and a harness that cannot see a channel cannot be used
	// to check one. Idempotent - a second capture in the same frame replaces the same snapshot.
	refreshChipState();

	// The same split for the oscilloscope: refresh() is what the headless `tick` reaches.
	refreshScope();
}

void ContentSlot::refreshLanguage (void)
{
	if (mixer != nullptr) { mixer->refreshLanguage (); }
	if (keyboardPanel != nullptr) { keyboardPanel->refreshLanguage (); }
	if (scopePanel != nullptr) { scopePanel->refreshLanguage (); }
}

void ContentSlot::songChanged (void)
{
	if (mixer != nullptr) { mixer->refresh (); }

	snapshot.chips.clear ();
	snapshot.channels.clear ();
	snapshot.valid = false;
	lastChannelCount = -1;

	if (keyboardPanel != nullptr)
	{
		// The panel paints its own copy; clearing only the slot's left the previous song's
		// channels on screen, which is exactly the bug this line fixes.
		keyboardPanel->resetRange ();
		keyboardPanel->setSnapshot (snapshot);
		keyboardPanel->repaint ();
	}

	if (scopePanel != nullptr) { scopePanel->songChanged (); }
}

void ContentSlot::paint (juce::Graphics& g)
{
	// The mixer is a CardComponent and paints its own rounded card, border and shadow included.
	// Drawing one here as well put a card inside a card, which reads as a doubled outline.
	if (current == ContentView::mixer)
	{
		return;
	}

	// The other two are contents only, so the slot provides the card they sit in.
	//
	// **The four corners outside the arc are the window's, and this component is not opaque** so the
	// parent can draw them. Filling them here was the first attempt and it cannot work: the window
	// behind is a vertical gradient, and any single colour chosen for the corners matches it at one
	// height and not at the other three. Letting the parent through costs one paint of a cached
	// backdrop image, and is the only way the corners match the surface the card sits on.
	g.setColour (theme::card ());
	g.fillRoundedRectangle (getLocalBounds ().toFloat (), theme::cardRadius);
	g.setColour (theme::cardBorder ());
	g.drawRoundedRectangle (getLocalBounds ().toFloat ().reduced (0.5f), theme::cardRadius, 1.0f);
}

void ContentSlot::resized (void)
{
	// The panels sit inside the card's rounded corners; the mixer brings its own card, so it takes
	// the whole slot rather than an inset copy of it.
	//
	// **Three, not two.** A square corner stays inside a radius-r arc only when the rectangle is
	// inset by at least `r * (1 - 1/sqrt(2))`, which at `cardRadius == 10` is 2.93 px. Two left
	// 0.93 px of every corner outside the arc, drawn as a straight edge across the round one.
	const auto inner = getLocalBounds ().reduced (3);

	if (mixer != nullptr) { mixer->setBounds (getLocalBounds ()); }
	if (keyboardPanel != nullptr) { keyboardPanel->setBounds (inner); }
	if (scopePanel != nullptr) { scopePanel->setBounds (inner); }
}

void ContentSlot::timerCallback (void)
{
	// Before the early return: the setting can change while another page is on screen, and a rate
	// that only took effect on the next visit would look like the setting had not worked.
	{
		const int wanted = wantedRefreshHz();

		if (wanted != refreshHz)
		{
			refreshHz = wanted;
			startTimerHz (refreshHz);
		}
	}

	if (current == ContentView::oscilloscope)
	{
		refreshScope();
	}
	else
	{
		refreshChipState();
	}
}

int ContentSlot::wantedRefreshHz (void) const
{
	const auto& store = settings::SettingsStore::getInstance();
	return refreshHzForView (current, store.getKeyboardRefreshHz(), store.getScopeRefreshHz());
}

void ContentSlot::refreshScope (void)
{
	if (current != ContentView::oscilloscope || scopePanel == nullptr || ! scopePanel->isVisible ())
	{
		return;
	}

	// The same visibility rule as refreshChipState(): the headless harness has no peer, so
	// isShowing() is always false there; isVisible() is the flag that matters.
	if (! isVisible ())
	{
		engine.setTrackScopeWanted (false);
		return;
	}

	engine.setTrackScopeWanted (true);
	scopePanel->refresh ();
}

void ContentSlot::refreshChipState (void)
{
	if (current != ContentView::keyboard || ! keyboardPanel->isVisible ())
	{
		return;
	}

	// isVisible(), not isShowing(): a component in a window has both, but the headless harness
	// builds the editor without a peer - showing is then false forever, and the panel stayed empty
	// in every screenshot the harness took. Being invisible still closes the gate, which is the
	// case that matters (the view is not the one on screen).
	if (! isVisible ())
	{
		engine.setStateCaptureWanted (false);
		return;
	}

	engine.setStateCaptureWanted (true);

	// Three outcomes, and the panel needs two of them. A capture that arrives is drawn; a frame
	// that lost the lock leaves the last one alone, because a dropped frame is not a change of
	// song; and a song with no chip state at all arrives as a snapshot whose valid flag is off -
	// which has to be handed on, or the keyboard keeps painting the song before it.
	const bool captured = engine.captureChipState (snapshot);

	if (! captured && snapshot.valid)
	{
		return;
	}

	// Read before the move - it is this copy that is being handed over, and after the move it is
	// empty. The panel does not need the number handed to it: it has the channels.
	const int rows = (int) snapshot.channels.size ();

	keyboardPanel->setSnapshot (std::move (snapshot));

	if (rows != lastChannelCount)
	{
		lastChannelCount = rows;
		keyboardPanel->resized ();
	}

	// No blanket repaint() here any more - setSnapshot() asked for the rows that changed and
	// nothing else. A frame in which no row moved now draws nothing at all, which is the state
	// most frames are in: a sustained note does not redraw thirteen keyboards thirty times a
	// second. resized() above still repaints everything, but only when the channel count moved.
}
