#include "SongIrLoader.h"

#include <string>
#include <utility>

#include "player/droplayer.hpp"
#include "player/gymplayer.hpp"
#include "player/s98player.hpp"
#include "player/vgmplayer.hpp"

#include "formats/dro/DroSongLoader.h"
#include "formats/gym/GymSongLoader.h"
#include "formats/s98/S98SongLoader.h"
#include "formats/vgm/VgmSongLoader.h"

namespace toybox::backends::libvgm
{
namespace
{
	using LoadFn = bool (*) (const void*, std::size_t, midi::SongIr&, std::string&);

	template <typename Loader>
	bool loadWith (const void* data, std::size_t size, midi::SongIr& out, std::string& error)
	{
		Loader loader;
		return loader.load (data, size, out, error);
	}

	struct LoaderEntry
	{
		uint32_t playerType;
		LoadFn load;
	};

	// Keyed on libvgm's own player type, not on an extension or a second magic sniff: the
	// player that libvgm chose for playback is the authority on what format this image is.
	const LoaderEntry kLoaders[]
	{
		{ FCC_VGM, &loadWith<formats::vgm::VgmSongLoader> },
		{ FCC_S98, &loadWith<formats::s98::S98SongLoader> },
		{ FCC_DRO, &loadWith<formats::dro::DroSongLoader> },
		{ FCC_GYM, &loadWith<formats::gym::GymSongLoader> },
	};
}

std::shared_ptr<const midi::SongIr> loadSongIr (uint32_t playerType, const void* data,
												std::size_t size)
{
	for (const auto& entry : kLoaders)
	{
		if (entry.playerType != playerType)
		{
			continue;
		}

		midi::SongIr parsed;
		std::string error;
		if (! entry.load (data, size, parsed, error))
		{
			return nullptr;
		}

		return std::make_shared<const midi::SongIr> (std::move (parsed));
	}

	return nullptr;
}

} // namespace toybox::backends::libvgm
