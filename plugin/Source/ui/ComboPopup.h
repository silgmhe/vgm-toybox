#pragma once

#include <juce_core/juce_core.h>

namespace toybox::ui
{

/** **The standard popup-menu item height for a ComboBox of `comboHeight`**: 6 px shorter than
	the control so the list sits compactly under it, with an 18 px floor for the small selectors.

	This is the one rule for every dropdown. `ToyboxLookAndFeel::getOptionsForComboBoxPopupMenu()`
	applies it to plain `juce::ComboBox`es (the Settings pages), and `SyncedComboBox::showPopup()`
	applies it to the engine-mirrored selectors (mixer strips, song selector, transport); the rule
	lived only in `SyncedComboBox` once, which left the Settings menus 30 px tall on a 32 px box.
*/
inline int comboPopupItemHeight (int comboHeight)
{
	return juce::jmax (18, comboHeight - 6);
}

} // namespace toybox::ui
