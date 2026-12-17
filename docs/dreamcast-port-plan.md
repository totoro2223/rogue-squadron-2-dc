# Port/demake de red_two a Dreamcast

## Decisión: demake, no recompilación estática

Medido con el disco del usuario (GSWP64, DOL de 2,4 MB): 7.693 funciones,
41,6 MB de C++ generado y unos 7 MB de código SH4 (`-Os -m4-single`,
extrapolado de 5 de 96 archivos). El juego usa además 24 MB de MEM1 y 16 MB de
ARAM; el Dreamcast tiene 16 MB, más 8 de video y 2 de audio. El SH4 también es
little-endian y mucho más lento que el PPC original.

**Camino:** motor nativo KOS/PVR (como `trx2-dc`) que usa los datos del disco
propio del usuario, convertidos en la PC. El disco no se redistribuye y el arte
y los niveles salen del conversor.

## Reglas

- Pruebas con Flycast oculto y capturas con F12: adaptar
  `D:\car2\tools\dreamcast\run_flycast.ps1` (`-Hidden -Shots`).
- El parseo pesado se hace en la PC; el Dreamcast carga formatos ya listos.
- Cada conversor lleva su autotest.

## Fases

Cada fase termina con algo comprobable. No se empieza la siguiente sin eso.

| Fase | Trabajo | Terminado cuando |
|---|---|---|
| 0. Extracción | `tools/dreamcast/extract.py` | **Hecho**: 8 paquetes, autotest pasa |
| 1. Base DC | `tools/dreamcast/make-cdi.ps1` y `run_flycast.ps1` | **Hecho**: triángulo capturado con F12 |
| 2. Modelos | Descifrar el contenedor con `data/plCraft/*_wm`: secciones, vértices, índices, texturas GX | **Hecho**: 13 naves con texturas (sin comparar lado a lado con el juego) |
| 3. Visor DC | Cargar la nave en PVR, textura twiddled/VQ, cámara y mando | **Hecho**: las 13 naves con texturas a 60 fps en Flycast |
| 4. Terreno | Geometría de un nivel de `lvlPack00`, troceada y recortada por distancia | **Hecho**: Tatooine, 33 a 38 fps de promedio en Flycast |
| 5. Juego | Vuelo, disparo, enemigos, colisión, objetivos de una misión | Una misión se gana y se pierde |
| 6. Presentación | HUD, menús, audio en AICA, voz recortada | Misión completa con sonido |
| 7. Resto | Más niveles y naves, CD final, prueba en consola real | El CD entra en 700 MB y arranca en hardware |

Las fases 1 y 2 son independientes y pueden avanzar a la vez.

## Fase 2: estado

`tools/dreamcast/mesh.py <recurso> <salida.obj> [vista.png]` (`--test`) convierte
las 13 naves `data/plCraft/*_wm`; la vista previa sale con texturas.

### Formato (leído del código recompilado, GSWP64)

- Archivo: termina con un índice de secciones de 48 bytes por entrada (nombre de
  32, offset, tamaño); el último u32 del archivo es el largo del índice. `_ge`
  geometría (punteros relativos a su comienzo), `_si` materiales, `_tpi` índice
  de texturas, `_tpd` sus datos. La primera de cada tipo es la nave; las
  siguientes son piezas rotas.
- `_si`: `ABME`, u32 cantidad, registros de 0x110: `+0x18` color RGBA, `+0x34`
  ancho y alto (u16), `+0x39` formato GX (todas CMPR), `+0x48` id de 20 bytes.
- `_tpi`: `SMMJ`, u32 cantidad, entradas de id (20) y offset u32 en `_tpd`.
- Bloque: `+4` y `+8` son dos listas de grupos.
- Grupo: `+0` siguiente, `+4` secciones, `+11` cantidad de formatos, `+12`
  palabras de formato.
- Sección: `+0` siguiente, `+4` u16 material, `+8` nodos.
- Nodo: `+0` siguiente, `+4` malla, `+8` u16 matriz.
- Malla: `+4` flags, `+16` posiciones, `+20` normales, `+24` colores, `+28` UV,
  `+32` esfera envolvente (centro y radio), `+36` lista GX, `+40` su tamaño.
- Flags: `0x2000` índice de matriz, `0x0001` posición con índice de 16 bits,
  `0x1000` NBT (3 índices de normal), `0x0002` normal de 16 bits, `0x4000` color
  (`0x0004` 16 bits), `0x8000` UV (`0x0008` 16 bits).
- Los 3 bits bajos del comando de dibujo eligen la palabra de formato: bits 0-1
  tipo de posición (s8, s16, f32), 6-10 su fracción; normal y UV en 2-3/11-15 y
  4-5/16-20.

Falta: transparencias (vidrios opacos; se descarta el alfa de CMPR), los otros
mapas del material si los hay, y las matrices de los nodos para animar piezas.

Funciones útiles: `0x7FD28CB0` formatos, `0x7FD29040` arreglos, `0x7FD29120`
dibujo, `0x8002ED10` = `GXSetArray`.

## Fase 3: visor

`make-cdi.ps1` corre `tools/dreamcast/pack.py` (`--test`), que deja
`build-dc/disc/ships/*.r2m` (tiras con luz fija horneada y texturas RGB565).
`dc_main.cpp` las dibuja: stick gira, gatillos acercan, cruceta cambia de nave,
START sale; sin tocar el mando rota y cambia sola.

Medido en Flycast: 60 fps de promedio en las 13; quedan libres 3 a 4,4 MB de
video con las texturas de una nave. Para el juego conviene VQ, que las reduce a
la cuarta parte. Sin probar: el mando (la corrida oculta no lo usa) y consola
real. `build-dc/` tiene datos del
disco: está en `.gitignore`.

## Fase 4: terreno

`tools/dreamcast/terrain.py <archivo de nivel> <relieve.png>` (`--pack`, `--test`).

- Archivos `lvlPackNN/lMM/01..` (no el `00`): sección `dat`, `+0x44` offset del
  encabezado de terreno; en él `+0x24` escalas f32 (x, altura, z), `+0x30` ancho
  y largo (u16), `+0x90` offset de las alturas, un s8 por punto.
- Tatooine (`lvlPack00/l00/01`): 801×801, 16 m por celda, -205 a 200 m.
- El mismo conversor lee terreno en `l00`, `l03`, `l04/02`, `l06`, `l07`,
  `l08/02`, `l12/02` y `l17`. El resto da "not a terrain header": sin ver si son
  niveles espaciales u otro formato.
- La escala sale del encabezado; **no está verificada** contra la posición de los
  objetos del nivel, ni la orientación contra el juego.

`terrain.cpp` dibuja bloques de 16×16 celdas, con 4 niveles de detalle según la
distancia, faldones en las uniones, niebla y recorte contra la cámara: unos 8.000
triángulos por cuadro. Color de arena único con la luz horneada; faltan las
texturas de suelo (`mixmaps`), el cielo (`sky00`), los edificios (mismo formato
de malla que las naves, en el archivo `00`) y las colisiones.

El proyecto se compila con `-m4-single`, el ABI de la biblioteca de KOS 2.2: con
`-m4-single-only` los `float` le llegaban en otros registros.

## Riesgos

1. **Formatos de malla y terreno sin documentar** (fases 2 y 4). Plan B: usar los
   nombres de `config/GSWE64` para ubicar los cargadores, o compilar `red_two`
   en PC y volcar la geometría que manda a GX.
2. **Lógica de misiones** (fase 5): está en el código PPC; habrá que
   reescribirla y va a ser una aproximación. Es la parte más grande.
3. **Memoria y rendimiento**: medir desde la fase 3 (RAM, VRAM, polígonos por
   cuadro) antes de fijar el nivel de detalle.
4. **Video y voz** (`*.movie` ~900 MB, `r2voice.vdy` 154 MB): recomprimir u omitir.

## Datos del disco

`tools/dreamcast/extract.py <disco> D:\rs2dc\extracted`: `data` 441 archivos /
145 MB; `lvlPack00..06` 212 archivos / 342 MB. Todo big-endian.

- `*.dir`: índice de texto (`resname offset length attrib depth`).
- `data/plCraft/<nave>_{base,ckp,crft,ha,wm}`: recursos por nave.
- `*_wm`, `lvlPack*/l*/NN` y `NNcNN`: contenedor con cabecera de offsets y
  nombres. Sufijos `_ge`, `_si`, `_su`, `_an`, texturas `_tpd`/`_tpi`
  (hipótesis: `_ge` = geometría).
- `*_crft`: magic `SMMJ`, sin identificar.
- `NNcNN` referencian `cutNNNNN`: parecen las cinemáticas del nivel.

## Para rehacer la medición

`src/runtime/ctx.h` no compila con sh-elf-g++ 13.2 (`__builtin_rotateleft32`,
`double` de 32 bits con `-m4-single-only`). Se midió con una copia parcheada.
