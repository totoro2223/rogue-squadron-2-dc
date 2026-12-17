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
misión; en los demás niveles es lo que se supone). Sin implementar: condiciones de distancia y estado del jugador (`0x0f`,
`0x0b`...), y las acciones de voces, cámaras, textos y formaciones.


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
