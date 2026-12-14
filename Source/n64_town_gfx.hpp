#pragma once
// v0.8.6 prueba 6 (Belial 64): graficos del pueblo en la memoria del cartucho (ver monster.cpp).
#ifdef __N64__
#include "engine/clx_sprite.hpp"

namespace devilution {
/** Lista CLX en el cartucho; si no cabe se carga en 'fallback' (RAM) y se devuelve esa. */
OptionalClxSpriteList N64TownList(const char *path, OptionalOwnedClxSpriteList &fallback);
OptionalClxSpriteSheet N64TownSheet(const char *path, OptionalOwnedClxSpriteSheet &fallback);
/** Se llama al soltar los graficos del pueblo. */
void N64TownGfxFree();
/** Lite prueba AC: misil en la ROM (cabeceras en una zona fija); nullopt si no se pudo. */
OptionalClxSpriteListOrSheet N64MissileGfx(const char *path);
/** Se llama al soltar los graficos de misiles (al cambiar de nivel). */
void N64MissileGfxFree();
/** Lite prueba AL: fuente (lista CLX) en la ROM; la tabla va a una zona fija; nullopt si no se pudo. */
OptionalClxSpriteList N64FontGfx(const char *path);
/** Se llama al soltar las fuentes (UnloadFonts). */
void N64FontGfxFree();
} // namespace devilution
#endif
