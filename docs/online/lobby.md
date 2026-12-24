# El online de punta a punta: lobby, salas, sesión y pantallas

Cómo se encuentran dos jugadores y llegan a pelear con rollback. El netcode en sí (lockstep en menús, rollback en la
pelea, el borde en reposo, el sonido afuera) está en `netplay-design.md`.

## Piezas

| Pieza | Archivo | Qué hace |
|---|---|---|
| Lobby | `app/src/online/lobby.h` | WebSocket (WinHTTP) al lobby compartido: nombre, jugadores en línea, salas abiertas, chat global, partida rápida, relay de mensajes entre los dos de una sala |
| Camino propio | `ice_link.h` (libjuice 1.7.4) | ICE entre las dos PCs: directo, por los NAT, o por el TURN del lobby; el apretón de manos va por el relay de la sala |
| Sala | `room.h` | Una sala de dos: crear (pública o privada), unirse (lista, código o partida rápida), chat de la sala, listos, arranque |
| Sesión | `session.h` | Al arrancar la sala, cada juego se vuelve a abrir ya unido, con un perfil nuevo |
| Pantallas online | `online_ui.h` (F1) | Las páginas del menú: jugar, sala, chat, perfil, replays; el fin de la sesión |
| Sobre la pelea | `online_hud.h` | Los nombres, la conexión, los mensajes, el renglón para escribir y las frases del mando |
| Opciones | `../../app/src/options_ui.h` (F2) | Presets gráficos y opciones en castellano; el retraso de entrada de las peleas |
| Perfil del P2 | `../../app/src/mk9_profile_prompt.cpp` | El jugador sin perfil de Xbox sigue sin guardar, sin la pregunta del juego |

## El lobby

El servidor es el que comparten los juegos web (`scripts/lobby_server.py` de ps2-web-recomp; en el VPS,
`wss://107-172-143-35.sslip.io/lobby?game=mk9pc`), con un lobby por juego (`game=mk9pc`). Mensajes JSON:

- cliente → servidor: `hello {v:2, sub, name}`, `name`, `chat`, `host {room, title, open, mode, status}`, `unhost`,
  `join {room, id}`, `sig {room, to: "host" | "guest" + id, data}`, `quick {mode}`, `sub`, `ping` (cada 25 s);
- servidor → cliente: `welcome`, `me`, `rooms`, `online`, `chat`, `sys`, `notice`, `del`, `error`, `match`, `sig`,
  `pong`; `GET /ice` da los servidores STUN/TURN.

El cliente se reconecta solo (con espera creciente) y vuelve a saludar con su nombre. El nombre "lauta" está
reservado al staff en el servidor (las pruebas usan Prueba1 / Prueba2).

**Las pruebas nunca usan el lobby real** (es compartido): `tools/online/room_test.ps1` y `pair_test.ps1 -Room` apuntan
a una copia local (`python lobby_server.py 8791 --host 127.0.0.1`), y `run_game.ps1` y `pair_test.ps1` sin sala pasan
`--mk9_lobby_url=off`. Un valor vacío en la línea de comandos **no** apaga el lobby (queda el de fábrica): para
apagarlo, `off`. Publicar o tocar el servidor del VPS necesita el permiso del dueño.

### La conexión que se corta (1.5.0, 2026-12-23)

Un jugador conectado directo a su proveedor, sin router, veía "Sin conexión con el lobby: reintentando" cada 20 o 30 s, y
a la segunda vez su sala desaparecía de la lista. El cliente hablaba cada 25 s y hay redes que olvidan antes una conexión
callada; la que moría sin avisar recién se notaba cuando el sistema se rendía, y la nueva decía el nombre pero no la sala.

- A los 10 s de silencio (4 en una sala) el cliente pregunta (`ping`). Si no le contestan, se conecta de nuevo enseguida.
- La sala propia se anuncia otra vez en cada conexión, y también si falta en la lista que manda el servidor. Si el
  servidor todavía tiene la conexión vieja (la suelta a los 90 s de silencio), la lista muestra la sala una sola vez.
- Un corte de menos de 6 s no se muestra. En una sala se espera al otro 20 s (antes 12).
- Con la conexión cortándose seguido (`lobby::Fragile()`) la foto propia no se manda por ahí.
- El log dice por qué se cayó y cuánto duró cada conexión (`[lobby]`).
- Se prueba con `tools/online/lobby_cut.py`: un intermediario entre el juego y el lobby local que calla las conexiones.

## La sala

Mensajes por el relay (`sig`, campo `room`): `hi {name, id}` (el invitado, cada segundo hasta que lo reciben;
10 s sin respuesta: la sala no responde), `welcome {name}` o `full`, `chat {text}`, `ready {on}`, `start` (el host),
`bye`, `ping` cada 3 s (20 s sin noticias: el otro se fue; en la sesión no cuenta, manda el camino propio). Códigos
de 6 caracteres sin I, O, 0 ni 1. Partida rápida: el lobby da la sala que más espera, o abre una nueva.

Cuando los dos están listos, el host manda `start`: el invitado se vuelve a abrir a los 300 ms y el host a los
1200 ms (que el invitado reciba el arranque antes).

### La sala de cuatro (1.4.0, 2026-11-17)

Para el dos contra dos con cada uno en su PC (o mezclado: dos en una PC y dos en otras): hasta cuatro personas y
cuatro máquinas. Sin cambios en el servidor: el relay ya deja que cualquiera le mande a cualquier invitado por su id.

- La crea el host con "Sala de 2 contra 2" (`CreateRoom(open, 4)`); su título empieza con `2v2 · ` (`kFourTitle`): así
  la distinguen las partidas rápidas (la de siempre la saltea; **Partida rápida 2 contra 2** entra sólo a esas, o abre
  una). Mientras no está llena se anuncia esperando; llena, jugando (no aparece para entrar).
- El host tiene la palabra de la sala: los invitados le hablan sólo a él (`hi`, `ready`, `chat`, `ping`, `bye`, con su
  `id`), y él les manda a todos la lista (`members` {cap, list: [{id, name, cc, won, lost, av, mods, pl, ready}]}) y les
  pasa el chat de cada uno con su nombre. El `hi` dice el protocolo de la sesión (`proto`, 12) y qué busca (`want`: 2
  una partida rápida uno contra uno, 4 una de dos contra dos): una sala de cuatro sólo toma una versión que la juega, y
  a un "uno contra uno" le dice `full`.
- Las fotos que un invitado no tiene se las pide al host (que guarda las de todos).
- Arranca el host con **Empezar la pelea** cuando todos los que están se marcaron listos (dos máquinas o más): su
  `start` dice el id de cada máquina en el orden de la sala (`machines`; el del host vacío), y cada juego se vuelve a
  abrir con `--mk9_net_peers` y su `--mk9_net_id` (una sesión de dos máquinas sigue siendo la de siempre). Ya en la
  sesión, el host vuelve a recibir a esos invitados en la sala por su id (el chat sigue) y les pasa la partida a los
  espectadores (`watching` con los nombres de todos).
- Si un invitado se va o deja de responder 20 s (12 hasta la 1.4.8), sale de la lista y los demás dejan de estar listos; en la sesión, se
  termina para todos.

Prueba: `tools/online/room4_test.ps1` (cuatro juegos por un lobby local: `mk9_online_test=host4` y `quick4`,
`mk9_online_test_start`).

### Rey de la colina (2026-11-17)

La sala de cuatro con `koth` (`CreateRoom(open, 4, true)`): de tres a cuatro personas, una por PC. Su título empieza
con `KOTH · ` (`kKothTitle`; la lista lo muestra como "Rey de la colina · " en el idioma de cada uno) y ninguna partida
rápida entra (se elige de la lista o con el código). El `welcome`, los `members` y el `start` dicen `koth`; sólo toma
un `hi` con el protocolo 13 o más (`kKothProto`; la 1.4.2 manda 14, que las salas de cuatro también aceptan). Con tres o
cuatro máquinas, el `start` lleva `koth: true` y cada juego se abre con `--mk9_net_koth=true` (la sesión en
`netplay-design.md`); con dos es un uno contra uno de siempre. En la sesión, la lista de la sala dice quién pelea, la
fila y el rey (`SessionInfo`: `koth_seat`, `koth_line`, `koth_king`, `machine_ids`); las placas de la pelea son las de
los dos que pelean, y el récord cuenta sólo las peleas que jugó cada uno (el rival, el del otro asiento de esa pelea).

## Fotos de perfil y perfiles (2026-11-11)

Sin servidores nuevos ni nada guardado en el lobby: el lobby sólo reenvía, como los mensajes de una sala.

- **La foto** (`avatars.h`): un JPEG de 128×128 de pocos KB (20 KB como máximo), con nombre = FNV-1a 64 de sus bytes.
  La propia es `online_avatar.jpg` junto al ejecutable (F1 > Perfil: cualquier imagen que abra Windows, recortada al
  cuadrado del medio y achicada, o la de Discord bajada de los servidores de Discord); las ajenas quedan en `avatars\`
  (las 300 más nuevas). Las lee y escribe WIC (el de Windows) en un hilo propio; la de otro jugador se revisa (hash,
  JPEG de 128×128) antes de guardarla o mostrarla. La textura (64 KB) se hace antes de la pelea; dibujarla es un quad.
- **En la sala**: `hi`, `welcome` y `ping` llevan `av` (el hash). El que no lo tiene pide `av?` {h} y recibe `av`
  {h, d: base64}, una vez (cada uno a lo sumo cada 15 s). El espectador recibe `av1`/`av2` con `watching` y le pide
  las fotos al host (`av?` con su `id`). Silenciados: ni se piden ni se muestran.
- **Ver perfil desde el chat** (`profiles.h`): cada juego es además el invitado `pf` de una sala propia cuyo código
  sale de su nombre (`profiles::RoomOf`: 8 letras/dígitos; los códigos de sala reales tienen 6), mientras no sea
  invitado de una sala real (`lobby.cpp` la vuelve a unir al reconectarse y al salir de una sala). El que pregunta
  manda `{pf: "ask", back, from, n}` a esa sala; la respuesta es `{pf: "card"}` (récord, 3 personajes, 8 partidas,
  hash de la foto, versión) a la sala `back`; la foto sólo si falta (`av?` / `av`). Cada juego contesta a cada uno a
  lo sumo cada 10 s y 20 por minuto, y manda su foto a cada uno a lo sumo una vez por minuto. Un jugador que es
  invitado de una sala (o de una sesión) no contesta mientras tanto: el que pregunta lo dice a los 6 s.

## La sesión

`session::Launch` vuelve a abrir el mismo ejecutable con sus opciones (menos las de una sesión anterior y las de
prueba) más `--mk9_net_room`, `--mk9_net_role`, `--mk9_online_name` y `--user_data_root=online_session_host|guest`
(junto al ejecutable, borrado y creado de nuevo: los dos juegos arrancan del mismo estado y corren en lockstep desde
el primer cuadro). Los menús del juego llevan a los dos a VERSUS → ONE VS ONE → selección de luchador → pelea con
rollback (cualquiera de los dos puede manejar los menús; el que no los maneja se suma con START en la pantalla de 2
jugadores).

El jugador 2 no tiene perfil de Xbox (el SDK firma sólo al usuario 0): al manejar un menú, el juego le preguntaba
"¿continuar sin perfil?" (`XamShowMessageBoxUI` en una tarea del pool) y el menú quedaba con el dragón girando para
siempre (nadie contesta un cartel en una sesión, y cada máquina lo vería terminar en otro momento).
`mk9_profile_prompt.cpp` contesta "continuar sin guardar" en el hilo del juego, el mismo cuadro en las dos.

### El fin de la sesión

`netplay::EndReason`: el jugador se fue (`Leave`), el otro se fue (su `BYE`, que dice por qué, o el `bye` de la
sala), sin noticias del otro por `mk9_net_timeout_s` (20 s), las dos partidas se desincronizaron
(`mk9_net_end_on_desync`, encendido: terminan las dos) o no pudo arrancar. La pantalla lo dice y vuelve sola al lobby
a los 10 s (o con su botón): `session::Back` abre el juego de nuevo sin la sesión y con `--mk9_online_show=true`
(las pantallas online abiertas).

## Las pantallas (F1)

Son páginas del menú del overlay (`ui/hub.h`; README.md, "La interfaz con el estilo del juego"). Sin nombre guardado se
abre solo: el nombre es obligatorio para jugar online (`online_name.txt` junto al ejecutable; `mk9_online_name` lo pisa).
**Jugar online** (partida rápida, 2 contra 2, Rey de la colina, crear sala, entrar con un código, salas abiertas), **Sala**
(código y "Copiar", los dos frente a frente, listo, salir, chat de la sala), **Chat** (el global: hora, nombre, insignia de
staff, errores del servidor: lento, links, silenciado), **Perfil** y **Replays**. En la sesión, `online_hud.h` dibuja la
conexión abajo al centro (y "Esperando a Rival... N s" si el juego espera sus entradas), los nombres debajo de las barras
y los mensajes a la izquierda; F1 abre un panel a la derecha con el ping, el chat y "Terminar la sesión".

El overlay se queda con el teclado mientras un campo de texto lo tiene (no llega al juego; los mandos siguen).

## Pruebas

```powershell
# el lobby local (una vez, en otra consola)
python lobby_server.py 8791 --host 127.0.0.1
# el flujo entero: el host abre sala pública, el invitado usa partida rápida, los dos se vuelven a abrir y pelean
powershell -File tools\online\room_test.ps1 -Seconds 150
# con lag emulado, el host se va a los 118 s, y el invitado saca capturas con el overlay
powershell -File tools\online\room_test.ps1 -Seconds 150 -Extra "--mk9_net_lag_ms=40 --mk9_net_jitter_ms=10" `
    -HostExtra "--mk9_online_test_leave_s=118" -GuestExtra "--renut_capture_overlay=true --mk9_snapshot_s=100,122"
# una sesión de sala sin el relanzamiento, con perfiles nuevos
powershell -File tools\online\pair_test.ps1 -Room PRUEBA -Profiles fresh1 -HostScript out\f3\host_fight.txt `
    -GuestScript out\f3\guest_fight.txt
```

Opciones de prueba: `mk9_online_test=host|quick` (crea sala pública o busca partida, y se pone listo),
`mk9_online_test_leave_s` (se va de la sesión), `mk9_options_test_preset` (elige un preset al arrancar: escribe
mk9.toml), `renut_capture_overlay` (las capturas de `mk9_snapshot_s` con el overlay encima).

Resultado (2026-11-08, todo en esta PC, lobby local): sala → relanzamiento → pelea con rollback en las dos; con 40 ms
de lag + 10 ms de jitter, 178 y 54 rollbacks (hasta 4 cuadros), sin desync, 102 y 12 sonidos que antes se
duplicaban sonando una sola vez; el host se va a mitad de la pelea y el invitado ve "Prueba1 se fue de la sesión" y
vuelve al lobby.

## Lo que se probó en sesión (2026-11-08)

Todo en esta PC, con 30-40 ms de lag + jitter emulados (`mk9_net_lag_ms`, `mk9_net_jitter_ms`):

- **ONE VS ONE** hasta el final: rounds, FINISH HIM, la victoria, la pantalla CONTINUE? (la maneja el que perdió) y
  sus tres salidas: **REMATCH**, **SELECT A NEW FIGHTER** (otra selección y otra pelea) y QUIT TO THE MAIN MENU;
  tres peleas seguidas sin cuelgues ni desync, también con retraso de entrada 0.
- **TWO VS TWO** (tag, dos luchadores por jugador): pelea con rollback, ~480 rollbacks del lado del invitado.
- El jugador 2 manejando los menús (START en el título, VERSUS, ONE VS ONE): su perfil se contesta solo.
- La pausa: START no pausa una pelea con rollback (`mk9_net_pause_in_fights`, apagado): el menú de pausa pasaría el
  resto de la pelea a lockstep y un jugador podría tener al otro esperando. En los menús START anda.

El final de cada pelea (desde el FINISH HIM) va en lockstep, como en los otros juegos con rollback: ahí el juego
carga, guarda el perfil y desarma los sonidos, nada de eso se puede deshacer (`netplay-design.md`, "Partidas
enteras").

## Falta

- Probar contra el lobby del VPS (con permiso): que el servidor tenga el juego `mk9pc` y su TURN para los NAT
  difíciles.
- Pruebas entre dos PCs en redes distintas (NAT reales, pérdida, jitter de verdad).
- El canal de chat de la sala durante la sesión depende del lobby: si se cae, la pelea sigue (va por el camino
  propio) pero el chat no.
