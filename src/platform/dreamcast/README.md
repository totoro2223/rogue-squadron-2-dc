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
última entrada es el visor de naves. Sin tocar el mando los niveles se juegan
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

Interfaz (`ui.cpp`: atlas de glifos del BIOS en la lista translúcida): menú principal (jugar, selector, visor, opciones), HUD con escudos, velocidad, radar y contadores, y un medidor de depuración como el de Carmageddon 2 (FPS, CPU, RAM/VRAM, posición, tiempos por sección, reglas vivas); se oculta con L+R+B. `quick-test.ps1 -Picks -1 -Shots 18` captura el título; `-Shots` saca F12 a esos segundos. El suelo lleva una textura de detalle generada (arena, nieve, hierba, roca), no la del juego. Condiciones sin implementar: 0x0c, 0x02, 0x03 (comparan el campo +872 de un objeto global) y 0x07.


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

`level.py` simplifica el X-wing y el TIE juntando vértices (`EXTRAS`, tamaño en
metros). El TIE tiene tres niveles: hasta 60 m, hasta 180 m y más lejos.

Autotest de las reglas en PC:

    g++ -DSCRIPT_TEST src/platform/dreamcast/script.cpp -o scripttest && ./scripttest

**Arte propio del juego.** `tools/dreamcast/ui_assets.py` convierte, del disco que extrajiste, la imagen del t�tulo, los botones START/OPTIONS y los sprites del HUD (mira, marcas de blanco, anillo de escudos, d�gitos, anillo del radar) a `ui.r2u` y `title.r2b`, y la tipograf�a Franklin Gothic de los men�s a `font.r2f` (el medidor de debug sigue con la fuente de la BIOS). Sin esos archivos el HUD y los men�s usan las cajas y el texto de la fuente BIOS. Siguen siendo propios: los textos del selector, las opciones y los r�tulos, y la disposici�n del HUD, que es una aproximaci�n porque a�n no leo los layouts originales.

**Front end en 3D.** Los men�s del juego original son escenas 3D (`data/frontend`: s�mbolo rebelde, casco, medallas, transiciones, y por pantalla un nodo `_su` y una animaci�n `_an`). `tools/dreamcast/frontend.py` corta el s�mbolo, el casco y las cuatro medallas como modelos del visor. El men� principal gira el s�mbolo detr�s de las opciones y el t�tulo es la imagen del juego con START. `frontend.py` tambi�n escribe `menu.txt`: los textos del juego en espa�ol (`text/Spanish`, claves `FrntEnd/...`) y las posiciones de cada pantalla le�das de sus nodos `_su` (traslaci�n en la palabra 22 de cada nodo de 104 bytes; se toma como p�xeles con el origen en el centro, una suposici�n). Con eso la pantalla de t�tulo pone START y OPTIONS donde las pone el juego, y OPCIONES muestra sus siete entradas con sus textos y posiciones. De OPCIONES solo "opciones de juego" hace algo (la info de debug). Falta leer las animaciones `_an` (c�mara, transiciones), las medallas en la pantalla de resultados y las cortinas (`calWipe`, `dsWipe`).

La sala de briefing del selector (`briefing`: `rbr_table`, `rbr_center`) y los modelos de hangar de cada nave
(`plCraft/*_ha`, reducidos a ~4500 vértices y texturas de 128) salen de tu disco en `frontend.py`. La cámara de la
sala y la caída de los ítems de OPCIONES usan las curvas de `_rbr_cam0_an` y `options_an`, decodificadas
(pistas de polinomios cúbicos por tramos; los valores finales coinciden con las posiciones de `_su`) y muestreadas
a `anim.txt`. Sin decodificar: el resto de las `_an` (título, cortinas, subpantallas) y el giro de la mesa (pista 0).
Sin música todavía: el juego usa MusyX (no iMUSE) y sus canciones no están decodificadas.

## M�sica (en curso)

El juego no usa iMUSE sino MusyX (Factor 5). `tools/dreamcast/musyx.py` lista lo ya decodificado de `audio/data`:
39 grupos (cada uno con su pool de macros, su directorio de muestras y sus muestras DSP-ADPCM); los grupos 20 a 38
son de canciones (19 grupos, 1 a 26 canciones cada uno, de 400 B a 33 KB, de 2 a 41 pistas). Cada pista parece una
lista de eventos de 6 bytes (nota, velocidad, delta u16, duraci�n u16). Falta decodificar qu� muestra suena para cada
programa (macros, keymaps y layers del pool), los controladores y los bucles.

Alternativa pensada para la consola, en vez de portar el sintetizador MusyX: convertir cada canci�n a una lista
compacta de eventos propia y sus instrumentos a ADPCM de AICA (`wav2adpcm` de KOS, 22 kHz mono, s�lo las muestras
que usa la canci�n; un grupo suele pesar 0,5 a 1 MB, entra en los 2 MB de la AICA), y reproducirla con un secuenciador
de 60 Hz sobre canales de la AICA. No hay m�sica en esta versi�n.

## Texturas VQ

Las texturas de niveles y naves se guardan en VQ (un libro de 2 KB y un byte por cada 2x2 texels, torcidas, con
`pvrtex` de KOS y una cach� en `%TEMP%\r2dc_vq`): un octavo del tama�o de RGB565. Con eso los niveles pasan de
64 a 128 de lado en menos memoria que antes. El ancho lleva 0x8000 si la textura es VQ. Sin mipmaps todav�a.
