# Dreamcast

Native KOS/PVR engine; see `docs/dreamcast-port-plan.md`.

    powershell -File tools\dreamcast\make-cdi.ps1     # build + build-dc\red_two_dc.cdi
    powershell -File tools\dreamcast\run_flycast.ps1 -Shots 12    # hidden run, F12

Run `tools\dreamcast\extract.py <disc> ..\extracted` once first: the build packs
the ships and the levels from there.

## Selector de niveles

El disco arranca en el selector: arriba y abajo eligen, izquierda y derecha
saltan una página, A o START entra. Sin tocar nada arranca la primera misión a
los 30 s. En vuelo: stick, A dispara, X torpedo, gatillos aceleran y frenan,
START pausa o reintenta, Y vuelve al selector (en pausa o al terminar). La
última entrada es el hangar de Yavin. Sin tocar el mando los niveles se juegan
solos y no hay daño.

Para probar: `make-cdi.ps1 -Pick tour` recorre todas las entradas (7 s cada una)
y `-Pick N` entra directo en la entrada N.

## Los demás niveles (versión básica)

`world.py` arma cada nivel: relieve o mosaicos, los modelos que nombra la ficha
de cada objeto, las naves con sus trayectorias y la decoración. Qué es enemigo,
arma o decoración se decide por la clase del objeto (y por el nombre `nme...` que
le da el propio nivel). Los nombres del menú son nuestros.
El relieve no está alineado con los objetos en el origen: el corrimiento de cada
nivel (`RELIEF`) se ajustó con las alturas de lo que está apoyado en el suelo, y
el campo se repite. Color plano por nivel, sin texturas de suelo. Los niveles
13, 14 y 18 a 26 no tienen naves ni objetivo y no están.

### Guion de cada nivel

Cada objeto lleva sus reglas (`si condiciones, entonces acciones`) y `world.py`
las empaqueta con su dueño: las del jugador son la misión, las de un blanco, un
cañón o un vuelo corren cuando lo derriban, las de cada nave del vuelo corren por
cada una que cae. `script.cpp` las ejecuta igual que en la primera misión:
contadores, bits, temporizadores, victoria y derrota, y la acción `0x41` que
arranca un vuelo por su número. Un vuelo que una regla arranca más tarde empieza
dormido y aparece cuando la regla lo dice.

Solo se empaqueta una regla si todas sus condiciones se pueden decidir: de un
tipo que `script.cpp` entiende y sobre bits, contadores y temporizadores que
alguna otra regla del nivel escribe (los demás los maneja el motor del juego y
aquí valdrían siempre 0, con lo que daría derrotas falsas). Se repite hasta que
no cambia, porque un bit que solo escribe una regla descartada tampoco cuenta.
Un nivel cuyo guion tiene una regla de victoria decidible se gana por su guion;
los otros ocho (`l02_01`, `l05_01`, `l06_01`, `l07_01`, `l10_01`, `l10_02`,
`l12_01`, `l17_01`) siguen pidiendo derribar hasta 20 enemigos. En una regla,
`2f` con 0 es victoria y con otro valor derrota (se verificó con la primera
misión; en los demás niveles es lo que se supone). Implementadas además tres condiciones de objeto: `0x0b` (distancia entre
dos objetos), `0x0d` (un vuelo está destruido) y `0x0f` (porcentaje de vida
restante); los aliados reciben daño y su muerte dispara las reglas. Sin
implementar: `0x0c`, `0x02`, `0x03`, `0x07` y las acciones de voces, cámaras,
textos y formaciones. Pruebas rápidas sobre un disco ya armado:
`tools/dreamcast/quick-test.ps1 -Picks 3,15,6 -Seconds 40`.

Interfaz (`ui.cpp`: atlas de glifos del BIOS en la lista translúcida): menú principal (jugar, selector, hangar, opciones), HUD con escudos, velocidad, radar y contadores, y un medidor de depuración como el de Carmageddon 2 (FPS, CPU, RAM/VRAM, posición, tiempos por sección, reglas vivas); se oculta con L+R+B. `quick-test.ps1 -Picks -1 -Shots 18` captura el título; `-Shots` saca F12 a esos segundos. El suelo lleva una textura de detalle generada (arena, nieve, hierba, roca), no la del juego. Condiciones sin implementar: 0x0c, 0x02, 0x03 (comparan el campo +872 de un objeto global) y 0x07.


## Primera misión

La superficie (destruir las torres), cazas y trinchera (torpedo al final), tres
entradas del selector. `tools/dreamcast/level.py` la arma desde
`extracted/lvlPack00/l01`.

Del disco salen el mapa de mosaicos, los modelos, las posiciones y las reglas
de la misión: contadores, temporizadores, bits de evento, condiciones "y"/"o",
lo que pasa al destruir cada torreta, torre o escuadrilla, y cuándo se gana o se
pierde cada tramo. Las ejecuta `script.cpp`; los códigos salen del intérprete
del juego (`7FC94808` en el ejecutable PAL).

También salen del disco el conducto de escape, cuántas naves trae cada
escuadrilla y los puntos de reaparición (se usa en la trinchera al fallar el
torpedo).

Siguen siendo propios: la física de vuelo, las armas y la inteligencia de los
enemigos. El bit que marca el impacto del torpedo lo activa el motor. No están
implementadas las condiciones de distancia y de estado del jugador (ningún
objetivo depende de ellas), ni las voces, cámaras, formaciones ni escenas.

## Sonido y explosiones

`effects.py` saca de `audio/data` (bancos MusyX, DSP ADPCM) ocho efectos y de
`sfx/explo` la animación de explosión; `effects.cpp` los reproduce. Qué muestra
hace cada cosa (`SOUNDS`) se eligió por duración y espectro, no de oído ni de
las tablas del juego: si alguno suena mal, se cambia el número.

## Compañeros y Vader

El tipo de nave de cada escuadrilla sale de su ficha: X-wings e Y-wings aliados,
el Halcón, Darth Vader y sus escoltas. Siguen sus trayectorias; el punto donde
cambian de velocidad y donde salen de escena (la orden con la acción `0x31`)
son los del nivel. Los disparos aliados son decorativos y a Vader no se lo puede
derribar.

## Trayectorias

Los TIE siguen la trayectoria de su escuadrilla (id en `+0x86` de su ficha). Son
B-splines cúbicas uniformes: los puntos de control están en la sección `spl`
(108 bytes por segmento) y el origen y la cantidad de cada una en la tabla de
`dat` (palabras 6 y 7). `spline.h` las evalúa. En los cazas el circuito es
cerrado y el TIE lo deja para atacar cuando el jugador está a menos de 500 m;
en la trinchera es abierto, arranca cuando el jugador se acerca y al terminar
el TIE queda libre. La velocidad, los disparos y la formación son
propios.

## Niveles de detalle

El disco trae un solo detalle por modelo, así que `world.py` genera tres: lejos,
cerca y completo. `game.cpp` elige por el tamaño en pantalla: las naves que pasan
de 70 px esperan y, de mayor a menor, toman el modelo completo mientras entre en
el presupuesto de vértices del cuadro. `level.py` cose los triángulos en tiras.
En la primera misión, el X-wing y el TIE se simplifican juntando vértices
(`EXTRAS`, tamaño en metros).

**Alas del X-wing.** Las mallas de las alas van marcadas en los archivos (dos bits
altos de la cantidad de vértices) y la consola abre cada pareja diagonal 10° (vienen cerradas), como
`XWing_wm_an`. Se cierran con el impulso (gatillo derecho) y se abren al soltarlo;
al empezar un nivel salen cerradas y se abren. En el hangar las estacionadas están
cerradas y la elegida se abre cuando llega la cámara. Las demás animaciones de
naves (`_an`) no están.

**Partículas** (`particles.cpp`): chispas y humo en explosiones e impactos, brillo
en los motores del X-wing, los láseres y el torpedo, estela del torpedo y humo de
la nave dañada. El brillo y el humo son las texturas del disco (`sfx/glw`,
`sfx/smoke`); cómo se usan es propio.

**Luces, restos, sombra y destello.** Explosiones, láseres y torpedo alumbran el
suelo (por vértice) y los modelos (color de desplazamiento) (`lights.h`); las
explosiones grandes tiran los restos del disco (`sfx/miscDebris`); la nave deja en
el suelo una sombra hecha de su silueta, y el sol produce destellos de lente. La
posición del sol es supuesta.

**Rendimiento.** En la consola el juego va bastante más lento que en el emulador,
así que los bucles calientes van en ensamblador SH4 (`sh4.h`: `ftrv`, `fsrra` y
las store queues). Las tiras que quedan enteras delante de la cámara van por ahí;
solo las que cruzan el plano cercano se cortan en C.

Autotest de las reglas en PC:

    g++ -DSCRIPT_TEST src/platform/dreamcast/script.cpp -o scripttest && ./scripttest

**Arte propio del juego.** `tools/dreamcast/ui_assets.py` convierte, del disco que extrajiste, la imagen del título, los botones START/OPTIONS y los sprites del HUD (mira, marcas de blanco, anillo de escudos, dígitos, anillo del radar) a `ui.r2u` y `title.r2b`, y la tipografía Franklin Gothic de los menús a `font.r2f` (el medidor de debug sigue con la fuente de la BIOS). Sin esos archivos el HUD y los menús usan las cajas y el texto de la fuente BIOS. Siguen siendo propios: los textos del selector, las opciones y los rótulos, y la disposición del HUD, que es una aproximación porque aún no leo los layouts originales.

**Front end en 3D.** Los menús del juego original son escenas 3D (`data/frontend`: símbolo rebelde, casco, medallas, transiciones, y por pantalla un nodo `_su` y una animación `_an`). `tools/dreamcast/frontend.py` corta el símbolo, el casco y las cuatro medallas como modelos del visor. El menú principal gira el símbolo detrás de las opciones y el título es la imagen del juego con START. `frontend.py` también escribe `menu.txt`: los textos del juego en español (`text/Spanish`, claves `FrntEnd/...`) y las posiciones de cada pantalla leídas de sus nodos `_su` (traslación en la palabra 22 de cada nodo de 104 bytes; se toma como píxeles con el origen en el centro, una suposición). Con eso la pantalla de título pone START y OPTIONS donde las pone el juego, y OPCIONES muestra sus siete entradas con sus textos y posiciones. De OPCIONES solo "opciones de juego" hace algo (la info de debug). Falta leer las animaciones `_an` (cámara, transiciones), las medallas en la pantalla de resultados y las cortinas (`calWipe`, `dsWipe`).

**Hangar.** `hangar.py` arma el selector de naves con los datos del disco
(`lvlPack05/l20`, el hangar de Yavin): la sala, las naves estacionadas y las
curvas de cámara y despegue de cada una; solo el paso de una vista a otra es
propio. Se entra desde el menú y antes de cada misión; izquierda y derecha cambian
de nave, A despega, B vuelve. No se dibujan lámparas ni pilotos, y el Y-wing vuela
con el mismo manejo y armas que el X-wing. La sala va cortada en bloques y solo se
dibuja lo que ve la cámara.

Entre pantallas hay un fundido a negro; la barra de carga queda para los niveles.

**Transparencias.** Las texturas con huecos (la Estrella de la Muerte) van en
ARGB1555 por la lista punch-through.

## Música (en curso)

El juego no usa iMUSE sino MusyX (Factor 5). `tools/dreamcast/musyx.py` lee `audio/data`: 39 grupos (los 20 a 38 son de
canciones). De cada grupo ya se leen:

- **Muestras** (`entries`, `pcm`): directorio de 32 bytes por muestra (id, desplazamiento, tono, frecuencia, formato,
  cantidad, bucle, parámetros) y datos DSP-ADPCM de GameCube (formatos 0, 1 y 5, todos con 8 bytes por 14 muestras).
  `python musyx.py <data> <grupo> <salida.r2s> [Hz máx]` las baja a 22 kHz o menos y las codifica a ADPCM de la AICA
  con `wav2adpcm` de KOS (banco: u32 cantidad; por muestra u16 id, u16 frecuencia, u32 inicio y fin de bucle, u32 bytes, datos).
- **Macros** (`macros`): segundo pool, cabecera con los desplazamientos de macros, tablas, keymaps y layers; cada objeto es
  u32 tamaño, u16 id, u16 0, y comandos de 8 bytes. El comando 0x10 (byte bajo de la primera palabra) es START_SAMPLE
  y lleva el id de la muestra.
- **Canciones**: el primer id de cada entrada es el objeto de preparación (programas por canal) del primer pool; el
  segundo, el id de la canción. Para 9 canciones del grupo 20 (setup 0x58) se obtienen sus 35 muestras (755 KB a 22 kHz).

Lo que todavía no se decodificó es la cadena programa -> layer -> keymap -> macro de las otras canciones, los
controladores y los bucles de los eventos. Tamaños en ADPCM de la AICA a 22 kHz: todos los grupos de canciones caben
en los 2 MB de la AICA (de 13 a 522 KB) salvo el 20, de 3,5 MB (26 canciones); ahí hará falta el subconjunto por canción
o bajar a 11 kHz (1,9 MB).

Pensado para la consola, sin portar el sintetizador MusyX: cada canción pasa a una lista compacta de eventos propia, sus
instrumentos a ADPCM de la AICA, y un secuenciador los toca por canales de la AICA (`music.cpp`).

**Hecho (aproximado):** `tools/dreamcast/music.py` escribe `mus/*.r2b` (menú y 11 temas: las 26 canciones del grupo 20 son
la música, 9 a 19 los temas; el nivel N toca el tema N mod 11, orden supuesto). Las notas y el ritmo son los del juego
(eventos de 6 bytes: nota, velocidad, duración, espera; el resto de eventos se salta). Los timbres NO: no se sabe qué
instrumento pide cada pista, así que cada una usa la muestra del grupo con la nota raíz más cercana a su nota mediana
(las pistas de 3 notas o menos, un golpe corto). Falta decodificar programas, controladores y bucles; no se ha oído en
una consola.

## Texturas VQ

Las texturas de niveles y naves se guardan en VQ (un libro de 2 KB y un byte por cada 2x2 texels, torcidas, con
`pvrtex` de KOS y una caché en `%TEMP%\r2dc_vq`): un octavo del tamaño de RGB565. Con eso los niveles pasan de
64 a 128 de lado en menos memoria que antes. El ancho lleva 0x8000 si la textura es VQ. Cada textura lleva su cadena de mipmaps (bit 0x4000 del ancho), la PowerVR elige el nivel según la distancia.
