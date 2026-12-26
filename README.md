# Belial 64 – Diablo para Nintendo 64

Port gratuito de **Diablo** para **Nintendo 64**, por **Vanar** ([VanarTechlab](https://www.youtube.com/@VanarTechlab)).
Basado en [DevilutionX](https://github.com/diasurgical/devilutionX) y hecho con [libdragon](https://github.com/DragonMinded/libdragon).

**Versión actual: 1.0.3** · [Descargar](https://github.com/VanarTechlab/Belial-64/releases)

> **Esta es una versión modificada de DevilutionX.** Ver [MODIFICACIONES.md](MODIFICACIONES.md).
> Proyecto no oficial hecho por un fan, sin relación con Blizzard Entertainment ni con Nintendo.

## Descargar y jugar

La versión lista para jugar está en **[Releases](https://github.com/VanarTechlab/Belial-64/releases)**.
Es gratis y de libre distribución, y lo será siempre. **No incluye archivos de Blizzard**: necesitas tu propio
`DIABDAT.MPQ` de una copia original de Diablo (por ejemplo, la de GOG).

Hay dos versiones:

- **Belial 64 Lite** (recomendada): una ROM de 64 MB con todo dentro, **sin tarjeta SD**. Sirve para cualquier
  flashcart y para cartuchos de reproducción de 64 MB. Guarda en el cartucho (FlashRAM o SRAM) o en el Controller Pak.
  Va algo recortada para caber (menos cinemáticas, armadura media siempre, muertes de monstruos más cortas).
- **Belial 64 Clásica**: para **EverDrive 64 / ED64 Plus** con tarjeta SD; el juego completo se lee de la SD.
  *Pendiente de probar en su última versión.*

Necesitas una Nintendo 64 con **Expansion Pak** (obligatorio) y un PC con Windows para el instalador.
El zip trae `Instalar Belial 64.exe`: eliges la versión, tu `DIABDAT.MPQ` y dónde dejar el resultado. La Lite crea
`belial64_lite.z64`; la Clásica crea la carpeta `devilutionx` (va en la raíz de la SD) y la ROM `belial64.z64`.

## Qué tiene

- Diablo completo con mando de N64, a 416x312 (o panorámica 488x274) reducido a la pantalla.
- HUD a la derecha y minimapa siempre visible; texto de la caja de información y barra de experiencia propias.
- Teclado en pantalla para el nombre del personaje; borrar personajes.
- Música y sonidos desde la SD, copiados a la memoria del cartucho para que carguen rápido.
- Cinemáticas convertidas a MPEG-1 (logo, intro, finales) y menú para volver a verlas.
- Idioma español / English.
- Oro que se recoge solo, en un **monedero aparte** (no ocupa casillas del inventario), y cinturón que se rellena solo
  (en el cinturón solo van pociones).
- **Todas las misiones** disponibles en cada partida de un jugador.
- Wirt en el centro del pueblo y Farnham en un sitio nuevo.
- Dos misiones nuevas traídas de **Hellspawn** (el port de Vanar para Nintendo DSi): la guarida del Carnicero y las Luces del Bosque.
- Vibración con **Rumble Pak**.

## Novedades de la 1.0.3 (arreglos)

- **Valor de Arkaine** (Piedras de Sangre, Lite): al volver al piso después de poner una o dos piedras, el pedestal
  salía vacío y la piedra siguiente ya no existía, así que la misión no se podía terminar. Ahora el juego apunta las
  piedras puestas, rehace el pedestal y vuelve a dejar la piedra que toca si nadie la lleva. Las partidas ya
  afectadas recuperan la primera piedra.
- **Guarida de Lazarus**: si vuelves a entrar después de matarlo, el portal rojo de salida vuelve a estar (antes
  quedabas encerrado).

## Novedades de la 1.0.2

- **Avisos de durabilidad** (casco, armadura, arma, escudo, arco, bastón...): ahora salen solo **encima del HUD
  clásico**, cuando a la pieza le queda poca durabilidad, y desaparecen junto con el HUD en el libro de hechizos,
  el inventario, el menú de START, las tiendas y el HUD de dos jugadores. Antes aparecían abajo en esos menús.
- **Instalador (Lite)**: nueva casilla para que la ROM pida **SRAM** en vez de FlashRAM (para cartuchos de
  reproducción o EverDrives que solo tienen SRAM). Sin marcarla, todo sigue igual (FlashRAM). En la línea de
  comandos: `preparar_sd --lite --sram`.

## Novedades de la 1.0.1 (arreglos)

- **Teclado del nombre del héroe**: las letras ya no salen con manchas de colores (Lite). Los colores de las teclas
  se buscaban en la paleta del momento y en la Lite salían gris claro; ahora fondo negro y bordes dorados.
- **Guardar partida**: ya no se queda en "Saving..." al volver al pueblo desde las catacumbas y guardar enseguida.
  Antes se pedían siempre 320 KiB y entraban en el bloque fijo con 2 KiB de margen (medido); ahora se cuenta lo que
  ocupa la partida (76 KiB en el pueblo) y se pide eso.
- **Multi Player**: al mover la cámara el jugador 2 ya no se ven los bordes del mundo sin dibujar.
- El **aviso de durabilidad** baja ya no tapa el cinturón con el inventario abierto.
- Gracias al jugador que encontró y explicó estos fallos en los comentarios de YouTube.

## Novedades de la 1.0

- **Belial 64 Lite**: todo en una ROM de 64 MB, sin SD, con guardado en el cartucho (FlashRAM o SRAM) o en el
  Controller Pak.
- **Multijugador local para 2** (Multi Player): cada uno con su mando y su héroe.
- Imagen de arranque que comprueba el Expansion Pak, el Controller Pak y el Rumble Pak.
- Paredes transparentes en damero, como el Diablo original (se dibujan más rápido).
- Más memoria libre: el español y los gráficos gastan menos.
- Logo de Blizzard al encender y la escena del Carnicero, también en el menú Cinemáticas.
- Mapa en C arriba y misiones en la cruceta arriba.
- **Más fluido** (medido en una consola real, en el piso 9): menús del pueblo de 5-6 a 18-20 fps, calabozo con el
  inventario abierto de 7 a 13 fps y peleas grandes de 3-5 a 5-8 fps.
- Gráficos de monstruos y del héroe en un formato nuevo (**B64V**): bloques de tamaño variable, una dirección de la
  animación por bloque, y una caché que en las peleas aprovecha 216 KiB.
- El mundo se congela mientras hay un menú abierto y el héroe está quieto.
- La N64 va al límite con Diablo: en peleas contra muchos enemigos a la vez el juego se pone más lento. Conviene
  atraerlos de a pocos (por ejemplo, en pasillos y puertas).
- Arreglos: ventana de los objetos únicos, congelado al guardar, pantalla azul al cargar en un jugador una partida de
  Multi Player, y otros.
- Probada (Lite): partida completa hasta derrotar a Diablo y ver el final, sin cuelgues. La Clásica está pendiente de
  probar en su última versión.

## Novedades de la 0.9.8

- **Cinturón a la izquierda (2x4)** al abrir el inventario, como en Hellspawn: con **A** mueves las pociones entre la
  mochila y el cinturón.
- **Menú Control** (en Ajustes): mover al personaje con la cruceta en vez de la palanca, y cambiar Z por L.
- **Resolución 416x312 por defecto** y **panorámica 488x274** para teles 16:9.
- **Frases del héroe al matar** (una cada 25 muertes). Letra más grande en los ajustes y en las estadísticas del héroe.
- **Interfaz más limpia**: sin el HUD de abajo en diálogos, tiendas y paneles; ventanas más grandes y centradas; fondo
  negro en el libro de hechizos y en la descripción de los objetos; el panel de los objetos únicos se ve completo.
- **Más fluido (unos 2–3 fps más)**: la búsqueda del enemigo al que apuntas ignora a los monstruos que no se pueden
  elegir, el suelo no se redibuja si estás quieto (15 → 7 ms en la catedral) y la luz de las paredes se aplica de 8 en 8
  píxeles.
- Problema conocido: tras volver al menú y cargar partida muchas veces seguidas, la escena del Carnicero puede quedarse
  sin memoria (pantalla azul). Apaga y enciende la consola antes de entrar en su guarida.

## Novedades de la 0.9.5

- **Misión de la guarida del Carnicero**, con su escena oculta (el instalador la saca de tu `DIABDAT.MPQ`: es un vídeo
  que el juego original guarda pero no usa) y frases de los héroes que nunca se usaron ("What was that?").
- **Misión de las Luces del Bosque**: entrada al oeste del pueblo (nivel 18), súcubos y Andariel ("Time to die").
  Al terminarla, el bosque queda vacío y en paz. Dos árboles nuevos junto a la entrada.
- **"!"** encima de los aldeanos que tienen una misión para ti.
- **Gillian guarda y devuelve tu oro** (Guardar oro / Sacar oro en su menú).
- Montones de oro de hasta **60000** en el monedero: ya no sale "inventario lleno" con casillas libres.
- **Vibración con Rumble Pak**: golpes según el daño, muerte y latido del corazón desde el 50 % de vida (más fuerte
  cuanto menos vida). No vibra al guardar.
- **Pueblo más ligero**: los aldeanos, la vaca y las ventanas del alijo y de la tienda se leen de la memoria del
  cartucho; más memoria libre y menos bajones de fps. La búsqueda de objetivo cuerpo a cuerpo cuesta un tercio.
- **Más estable**: arreglados los cuelgues (pantalla azul o negra) tras volver varias veces al menú (la lista de héroes
  leía el guardado entero, 213 KiB, solo para mirar 4 bytes), los números denormales de la FPU que paraban la consola y
  los límites del mezclador de sonido.
- Probado de principio a fin: se puede terminar el juego, con la pelea contra Diablo fluida y la cinemática final.

## Novedades de la 0.8.5

- **Más estable:** memoria reservada al arrancar para la caché de gráficos, la pantalla de carga, el panel y el cursor.
  Se acabaron los cuelgues al guardar, al cambiar de piso, al entrar en un portal o al crear un héroe tras jugar.
- **Más fluido:** las cuevas van más rápidas (el ciclo de colores de la lava ya no rehace una tabla de 128 KiB en cada
  cuadro); con una tienda, un diálogo o el menú de START abiertos el mundo de detrás se congela y el menú va fluido.
- **Sonido:** sin música en las pantallas de carga (se entrecortaba), música del menú sin cortes al cambiar de menú,
  4 efectos a la vez y sin repetir el mismo efecto casi a la vez.
- Sin registro de diagnóstico en segundo plano: solo si hay un error grave se guardan las últimas líneas en
  `devilutionx/n64_log.txt` de la SD.

## Controles

| Botón | Acción |
|---|---|
| Palanca | Mover al personaje (o la cruceta, en Ajustes > Control) |
| A | Aceptar / atacar (ataca aunque no haya enemigo) |
| B | Lanzar el hechizo elegido (con un panel abierto: cerrarlo) |
| Z / R | Poción de vida / poción de maná (Z y L se pueden intercambiar en Ajustes > Control) |
| L | Lista rápida de hechizos |
| Cruceta | Arriba mapa, abajo hechizos, izquierda personaje, derecha inventario (en un panel: moverse por él) |
| C arriba / C izquierda | Misiones / acción secundaria (cofres, puertas, recoger) |
| START | Menú de la partida |
| L + R + C arriba / C abajo | Panel más grande / más pequeño |

## Código

Rama `main` = DevilutionX + los cambios de Belial 64. Los cambios en el motor están marcados con `#ifdef __N64__`.

| Ruta | Qué es |
|---|---|
| `n64/sdl_n64.c` | Capa SDL 1.2 propia para la N64: vídeo con el RDP, mando, SD del cartucho (DMA), memoria del cartucho como caché, hilos, audio, música, cinemáticas |
| `n64/lite_n64.inc` | Lite: disco virtual `lite:/` sobre la ROM (archivos comprimidos y gráficos en bloques B64B/B64V con su caché) |
| `n64/flash_n64.inc`, `n64/mpk*.inc` | Guardado en el cartucho (FlashRAM/SRAM) y en el Controller Pak (comprimido) |
| `n64/splash_n64.inc`, `n64/belial.spl` | Imagen de arranque (comprueba Expansion Pak, Controller Pak y Rumble Pak) |
| `n64/hacer_lix.py` | Índice del español (`es.lix`) que va dentro de la ROM |
| `n64/sdl/include/` | Cabeceras de SDL 1.2 (LGPL-2.1) para compilar contra la capa propia |
| `CMake/platforms/n64.cmake` | Opciones de DevilutionX para la N64 |
| `n64/n64.toolchain.cmake` | Toolchain de CMake (libdragon) |
| `n64/compilar_sdl.sh`, `n64/configurar.sh`, `n64/compilar.sh` | Scripts de compilación |
| `n64/traduccion/` | Traducción al español (`es_n64.po` = la de DevilutionX + textos de Belial 64) y `msgfmt.py` |
| `n64/instalador/` | Instalador para Windows (Go): desempaqueta el MPQ y convierte gráficos, música, cinemáticas y la escena oculta del Carnicero; para la Lite arma además el disco de datos y la ROM de 64 MB |

## Compilar (Linux / WSL)

El enlazado envuelve varias funciones de la libc (`-Wl,--wrap=malloc,realloc,free,memalign,fread,fopen,...`, ver
`n64/n64.toolchain.cmake`): si rehaces `build-n64` a mano, comprueba que esas opciones siguen en `CMAKE_EXE_LINKER_FLAGS`.
Para una versión de pruebas con el registro de diagnóstico completo: `REL=0 n64/compilar_sdl.sh`.

1. Instala el toolchain de libdragon en `/opt/libdragon` (o pon la ruta en `N64_INST`) y libdragon rama
   **preview** (probado con el commit `39d0d60`): `make install tools-install`. La Lite usa cabeceras internas de
   libdragon: pon en `LIBDRAGON_SRC` la carpeta `src` de libdragon (por defecto `~/libdragon/src`).
2. `n64/compilar_sdl.sh`
3. `n64/configurar.sh` (solo la primera vez; crea `build-n64` para la Lite y `build-clasica` para la Clásica).
4. `n64/compilar.sh` → en `n64/salida`: `belial64.z64` (Clásica), `codigo.bin` (motor de la Lite: el instalador lo junta
   con los datos de tu `DIABDAT.MPQ`), `es.gmo` y `es.lix`.

Instalador (con Go 1.22 o más nuevo, desde `n64/instalador`):

    GOOS=windows GOARCH=amd64 go build -tags gui -ldflags "-s -w -H windowsgui" -o "Instalar Belial 64.exe" .
    GOOS=windows GOARCH=amd64 go build -ldflags "-s -w" -o preparar_sd.exe .

El zip del Release lleva además `ffmpeg.exe` y `unpack_and_minify_mpq.exe` (de
[devilutionx-mpq-tools](https://github.com/diasurgical/devilutionx-mpq-tools)) y las herramientas de libdragon
(`mkasset`, `mkdfs`, `audioconv64`, `n64tool`, `ed64romconfig`) en `herramientas\`; los assets de DevilutionX en
`datos\devilutionx\assets` y `datos\lite\assets`; la ROM de la Clásica en `datos\belial64.z64`; y para la Lite
`datos\lite\codigo.bin`, `belial.spl` y `es.lix`.

## Licencias

- DevilutionX: **Sustainable Use License 1.0** ([LICENSE.md](LICENSE.md)): uso y reparto **gratis y sin fines comerciales**. Belial 64 mantiene esa licencia.
- libdragon: dominio público (Unlicense). Cabeceras de SDL 1.2: LGPL-2.1. Lua: MIT.
- Diablo y sus datos son de Blizzard Entertainment y **no** están en este repositorio.

## Créditos

- **Vanar**: port a Nintendo 64 (y las misiones nuevas, de su port Hellspawn para DSi).
- **DevilutionX Team**: el motor.
- **libdragon** (Giovanni Bajo, Rasky y colaboradores): el SDK de N64.
- **Blizzard North**: creadores de Diablo.

Las donaciones son voluntarias y no desbloquean nada: <https://vanar-techlab-shop.fourthwall.com>

---

*English:* Free, non-commercial port of Diablo (DevilutionX) to Nintendo 64 (Expansion Pak required).
Bring your own `DIABDAT.MPQ`. v1.0.3 fixes the Arkaine's Valor quest in the Lite (blood stones lost after
leaving the level) and the missing red portal when re-entering Lazarus' lair. v1.0.2 shows the durability warnings only above the classic HUD (hidden with it in
menus) and adds an SRAM option to the Lite installer. v1.0.1 fixes the name keyboard colors (Lite), a possible freeze on "Saving...",
undrawn world edges in Multi Player and the durability warning covering the belt. v1.0 adds **Belial 64 Lite** (everything in a 64 MB ROM, no SD card, saves on the
cartridge or the Controller Pak), local 2-player Multi Player, a boot screen, checkerboard transparent walls, faster
menus and smoother fights (town menus 5-6 → 18-20 fps, big fights 3-5 → 5-8 fps, measured on real hardware). The Lite
version was tested with a full playthrough; the Classic version is not yet tested in its latest version. The Classic version still runs from the EverDrive 64 SD card. This is a modified version of DevilutionX; see `MODIFICACIONES.md`.
Unofficial fan project, not affiliated with or endorsed by Blizzard Entertainment or Nintendo.
