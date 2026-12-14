#include "engine/sound_position.hpp"

#include "engine/sound_defs.hpp"
#include "player.h"

namespace devilution {

bool CalculateSoundPosition(Point soundPosition, int *plVolume, int *plPan)
{
#ifdef __N64__
	// MJ20: con dos jugadores el sonido se oye desde el centro de la camara (entre los dos), o desde el jugador 2 si
	// el 1 esta muerto. Antes era siempre el jugador 1 y el 2 se oia cada vez menos al alejarse de el.
	Point playerPosition { MyPlayer->position.tile };
	if (N64P1DeadP2Alive())
		playerPosition = Players[1].position.tile;
	else if (N64Local2PBoth())
		playerPosition = { (Players[0].position.tile.x + Players[1].position.tile.x) / 2, (Players[0].position.tile.y + Players[1].position.tile.y) / 2 };
#else
	const Point playerPosition { MyPlayer->position.tile };
#endif
	const Displacement delta = soundPosition - playerPosition;

	const int pan = (delta.deltaX - delta.deltaY) * 256;
	*plPan = std::clamp(pan, PAN_MIN, PAN_MAX);

	const int volume = playerPosition.ApproxDistance(soundPosition) * -64;

	if (volume <= ATTENUATION_MIN)
		return false;

	*plVolume = volume;

	return true;
}

} // namespace devilution
