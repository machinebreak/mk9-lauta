# MK9 nativo para PC con online rollback (rama `online`)

Fork de [mk9-nx](https://github.com/Thorhax/mk9-nx) (GPL-3.0): el Mortal Kombat Komplete Edition de Xbox 360
recompilado estáticamente a C++ con el SDK ReXGlue. Esta rama le suma lo nuestro: el build de Windows probado, las
herramientas de ingeniería inversa, y (por fases) el online con rollback y las opciones para PCs flojas.

- El plan completo, con fases, riesgos y fuentes: `OneDrive\Desktop\MK9Decomp\PLAN.md`.
- El mapa del motor (F1): [engine-map.md](engine-map.md).
- El remoto `upstream` es mk9-nx; esta rama no se publica en ningún lado. Nada del juego entra al repo: el código
  generado, los archivos del disco, los shaders y los builds están en carpetas ignoradas.

## Carpetas

| Carpeta | Qué hay |
|---|---|
| `C:\Users\Usuario\mk9\mk9-nx` | este repo (fuera de OneDrive: el build tiene decenas de miles de archivos) |
| `C:\Users\Usuario\mk9\_tools\llvm` | LLVM clang 20.1.8 (archivo oficial descomprimido, sin instalador) |
| `C:\Users\Usuario\mk9\_tools\dxc` | DXC 1.9.2609 (release oficial de Microsoft, con SPIR-V) |
| `assets\game_root` | el disco extraído (6,8 GB, 1.265 archivos) |
| `out\` | todo lo generado: `host` (el traductor), `pc` (el juego), shaders, logs |

## Compilar en Windows (probado 2026-11-07)

Requisitos: VS 2022 Build Tools con C++ (trae CMake, Ninja, MSVC y el SDK de Windows), LLVM clang 20 en
`..\_tools\llvm`, Python 3 con `xxhash` y `cryptography` (`python -m pip install --user xxhash cryptography`), Git, y
la ISO propia del MK9 Komplete Edition de Xbox 360 (title `575207FD`, `default.xex` 0.0.0.8, media `6579DAFA`; la
europea `(En,Fr,De,Es,It,Pt)` de 7.838.695.424 bytes sirve).

```powershell
# 1. fuentes de terceros del SDK (una vez)
python tools\fetch_thirdparty.py

# 2. el disco y su verificación (tamaño + SHA-256 de los 1.263 archivos contra app\mk9_game_files.txt)
python tools\extract_iso.py "C:\Users\Usuario\Downloads\Mortal Kombat - Komplete Edition (Europe) (En,Fr,De,Es,It,Pt).iso" -o assets\game_root
python tools\online\verify_game_files.py

# 3. los shaders del juego para Renut: imagen descifrada, escaneo de los paquetes UE3 y los de Direct3D
python tools\xex_image.py assets\game_root\default.xex out\default_image.bin
_tools\llvm\bin\clang++ -std=c++20 -O2 -w shaders\tools\ue3_shader_scan.cpp -o out\tools\ue3_shader_scan.exe
#    (desde assets\game_root\Asset)  ..\..\..\out\tools\ue3_shader_scan.exe <repo>\out\ue3scan *.xxx   -> 19.005
python tools\sa2_dump_shaders.py --image out\default_image.bin --assets assets\game_root --out out\image_shaders   # 87
#    out\renut_shader_dump = out\ue3scan\*.bin + out\image_shaders\*.bin   (19.092)

# 4. DXC para el traductor de shaders de Renut (el repo ignora los binarios)
#    copiar _tools\dxc\bin\x64\* y _tools\dxc\lib\x64\* a app\thirdparty\reblue-XenosRecomp\thirdparty\dxc-bin\{bin,lib}\x64

# 5. todo lo demás: traductor, código del juego (flavour optimised), glslang y el juego
bash tools\online\build_all.sh          # o por pasos: host, gen, glsl, pc
```

Tiempos en esta PC (Ryzen 5 8600G, 31 GB): traductor ~1 min, traducción del juego ~7 min (517 archivos, 274 MB de
C++), glslang 20 s; el juego: los 255 archivos generados ~4 s cada uno (~15 min con 3-4 en paralelo), la traducción
de los 19.092 shaders de Renut ~30 min con 6 hilos (sólo la primera vez o si cambia el traductor), el enlace ~1 min.
`out\pc\mk9.exe` pesa 120 MB (+146 MB de símbolos en `mk9.pdb`).

**Ojo con el traductor de shaders:** depende del ejecutable de XenosRecomp, que se recompila cada vez que cambia su
código (`BUILD_ALWAYS`): un cambio en `reblue-XenosRecomp` vuelve a traducir los 19.092 shaders (~30 min). Si sólo
fue un comentario: `touch out/pc/renut_gpu/shader_cache.cpp*` y `ninja -C out/pc -t restat` antes de compilar
(ninja compara la fecha que anotó en su registro, no la del archivo).

Lo que hubo que arreglar para Windows (todo en esta rama):

- `tools/codegen.ps1`, `tools/win/boot_test.ps1`, `tools/win/play.ps1`: todavía nombraban a USF4 (el proyecto del
  que salió mk9-nx). Ahora usan `mk9_manifest.toml`, `out\pc\mk9.exe`, las opciones `mk9_*` y corren
  `post_codegen.py` (el flavour optimised).
- El traductor de shaders de Renut (`app/thirdparty/reblue-XenosRecomp/XenosRecomp/main.cpp`):
  - escribía la caché comprimida (DXIL 16,6 MB + SPIR-V 14 MB de 19.092 shaders) como una lista de números en C++:
    110 MB de texto y 30 millones de elementos, que Clang guarda como un nodo cada uno (gigas de RAM para ese
    archivo). Ahora la escribe en `shader_cache.cpp.dxil.zst` / `.spirv.zst` y la incluye con `#embed`
    (`XENOS_RECOMP_BYTE_LISTS=1` vuelve al formato viejo);
  - usaba todos los núcleos, con un DXC por hilo (~7 GB con 12 hilos). `XENOS_RECOMP_JOBS=<n>` limita los hilos;
    `build_all.sh` pone 6.

## Enganchar funciones del juego

Como en mk9-nx: `extern "C" REX_FUNC(__imp__sub_X); REX_HOOK_RAW(sub_X) { ...; __imp__sub_X(ctx, base); }` en
`app/src` (ejemplo: `src/mk9_frame_counter.cpp` sobre el Swap `sub_82BF6D58`). Cada `sub_X` generado es un alias
débil de `__imp__sub_X` y el hook lo reemplaza al linkear.

**Ojo:** el paso de llamadas directas del flavour optimised (`tools/direct_calls.py`, dentro de
`post_codegen.py`) cambia `sub_X(ctx, base)` por `__imp__sub_X(ctx, base)` en todas las funciones que no tienen
hook, y para saber cuáles tienen toma cualquier dirección `82xxxxxx` que aparezca en el código de `app/src`, del SDK
y de los toml. Después de agregar un hook nuevo hay que correr
`set REXSDK_DIR=sdk && python tools\direct_calls.py --redo` (o la traducción completa); si no, los llamadores siguen
yendo directo al original y el hook no se ejecuta nunca.

## Correr

`tools\online\run_game.ps1` lanza el juego para una prueba y muestra los `[fps]` y el final del log:

```powershell
# Renut sobre Vulkan, 90 s, minimizado y sin sonido, con capturas a los 30/60/85 s
powershell -File tools\online\run_game.ps1 -Renderer renut -Backend vulkan -Seconds 90 -Snapshots "30,60,85"
# guion de mando hasta una pelea (mk9-notes: título -> menú -> Fight -> Ladder -> Scorpion -> pelea)
powershell -File tools\online\run_game.ps1 -Seconds 150 -Script "32 START;38 A;44 A;52 A;58 A;64 A;70 A;76 A;84 A"
# para jugar a mano: ventana visible y con sonido
powershell -File tools\online\run_game.ps1 -Visible -Sound -Seconds 3600
```

Controles (`mk9_controls.h`, `app/mk9_pc_defaults.toml`): el teclado viene activado con una distribución de pelea
(WASD o flechas = stick izquierdo, U/I/J/K = X/Y/A/B, O = RB agarre, L o Espacio = RT cubrirse, la tecla a la
derecha de la L = LT cambio de guardia, P = LB relevo, Enter o Esc = Start, Tab = Back) y se reasigna en F2 >
Controles. El SDK nombra las teclas por su lugar en un teclado inglés (lee códigos de escaneo): "Semicolon" es la Ñ de
un teclado español. Los mandos van por orden de conexión (el primero es el Jugador 1); el teclado juega con el
jugador de `mk9_keyboard_player` (2: Versus local con teclado y un mando). Online, todos los dispositivos de la PC
manejan al jugador local (`netplay.cpp` ReadLocalPad). Los menús del juego leen el stick, no la cruceta.

Opciones gráficas de Renut (`-Set` o `out\pc\mk9.toml`; para los jugadores, la ventana **Opciones** con F2,
`options_ui.h`: presets Baja / Consola / Alta / Ultra y cada opción en castellano, los controles, pantalla completa o
ventana (también F11 / Alt+Enter) y el idioma del juego (`user_language`: español por defecto, inglés, portugués,
francés, alemán, italiano), guardadas en mk9.toml sin tocar el resto del archivo): `renut_resolution` (480p, 720p, 1080p, 1440p, 4K; cambia en vivo),
`renut_shadow_resolution` (Resolution, 1x-4x), `renut_ambient_occlusion` (Half, Full),
`renut_anisotropic_filtering` (Game, 2x-16x), `renut_post_process_precision` (Game, High), `renut_vsync`,
`sa2_renut_msaa` (0, 2, 4, 8; al reiniciar). `renut_aspect_ratio` no está en este build (widescreen.cpp no se
compila).

## Medido (2026-11-07, Ryzen 5 8600G + Radeon 760M integrada)

Del arranque a una pelea del Arcade Ladder con el guion de arriba: logos, menús, selección, pelea con HUD, todo bien
dibujado. Sin errores en el log fuera de los esperados (`UPDATE:` no existe: no hay actualización de título).

| Renderer | Resolución | Pelea | Por cuadro |
|---|---|---|---|
| Renut + Vulkan | 720p | 60 fps | juego 3 ms, hilo de render 2,3 ms, GPU ~2,2 ms por envío (2 por cuadro) |
| Renut + D3D12 | 720p | 60 fps | hilo de render 1,7-2,4 ms, GPU ~4,4 ms |
| Renut + Vulkan | 1080p | 60 fps | GPU ~4,4 ms por envío (~9 ms por cuadro) |

Latencia medida por el propio renderer: mando -> pantalla ~24 ms. Tirones: algunos cuadros de 0,3-1 s en cargas y
en el primer uso de pipelines nuevos. Dos shaders que faltaban quedaron en `out\pc\shader_capture` y el próximo
build los suma solo.

### La memoria en sesiones largas (2026-11-11, tarea E4 del plan 0.4)

Medido con un solo juego (`tools/online/run_game.ps1`) y la línea `Memory: process ... private` del log, en esta PC
(Radeon 760M integrada: la memoria "local" de la GPU es la RAM):

- **Una pelea recién empezada**: 1236 MB privados en D3D12, 1446 MB en Vulkan (dos reservas de 128 MB propias de
  Vulkan). Los 740 pipelines precompilados de la lista casi no pesan (1473 MB sin precompilar ninguno).
- **El crecimiento**: el juego de un jugador (0.2.0, D3D12) pasó de 1,2 GB al arrancar a 2,4 GB en la primera hora, y
  20 minutos del modo demostración (peleas con luchadores y escenarios que cambian) lo reproducen: de 1154 a 2108 MB,
  de a 70-90 MB por pelea, sin estabilizarse. Lo que crece es la memoria de la GPU (de 229 a 1033 MB): Renut no suelta
  una textura hasta el 85 % del presupuesto que da el sistema, y con una GPU integrada ese presupuesto es la mitad de
  la RAM (15,6 GB acá): cada luchador y escenario que se vio quedaba. La caché de streams (6-15 MB) y los anillos de
  subida (64 MB) no crecían.
- **El tope** (`mk9_textures_cap_mb`, 512 por defecto; `textures.cpp` `EvictOverCapLocked`): pasadas esas texturas,
  se van las que no se usaron en los últimos 10 s, las más viejas primero, hasta el 85 % del tope; una textura que se
  vuelve a usar se hace de nuevo desde la memoria del juego, como la primera vez (nunca una que escribió la GPU). Los
  mismos 20 minutos: la memoria de la GPU se queda en ~830 MB desde el minuto 12 (435 MB de texturas al final, contra
  713) y el proceso en ~1,95 GB, quieto; las capturas de una pelea y del título después de liberar texturas, bien; sin
  más tirones.

### Los pipelines y los tirones (2026-11-11, tarea E3 del plan 0.4)

La lista que viaja con la release (`pipeline_list.bin`, 4272 registros: cada API toma los suyos, 1597 D3D12 y 3496
Vulkan) se construye por adelantado con 4 hilos de prioridad baja, cada pipeline cuando llegan sus shaders. Medido en
la misma pelea (`run_game.ps1`): con la lista, los cuadros lentos caen en el arranque (los primeros ~25 s: 691
pipelines, 34-51 fps en la intro y los menús) y en la pantalla de carga de la pelea; **la pelea va a 60 sin ningún
cuadro de más de 20 ms**. Sin la lista, los pipelines nuevos se crean en plena pelea: cuadros de hasta 167 ms. Una
barrida nueva de una Escalera (`out/f3/make_sweep.py`) sumó sólo 9 registros: la lista ya cubre casi todo lo que la
Escalera recorre. `mk9_async_pipelines` (dibujar sin el pipeline hasta que esté) es de deko3d: en PC los shaders ya
están compilados y no aplica.

### PCs con menos núcleos (2026-11-09)

Con el proceso limitado a pocos núcleos (`run_game.ps1 -Affinity`, `pair_test.ps1 -HostAffinity/-GuestAffinity`; el
reloj sigue siendo el del 8600G):

| Núcleos | Prueba | Resultado |
|---|---|---|
| 2 núcleos / 4 hilos (`0F`) | pelea contra la CPU | 60.0 fps, el cuadro más largo 17,6 ms; hilo del juego 2,4 ms por cuadro (lo más 4,2) |
| 1 núcleo / 2 hilos (`03`) | pelea contra la CPU | 60.0 fps; hilo del juego 2,6 ms, hilo de render 1,5 ms, GPU 2,1 ms (720p) |
| 2 núcleos / 4 hilos cada uno | online con rollback, 80 ms + jitter | 60.0 fps los dos; 176 rollbacks (hasta 4 cuadros), guardar un cuadro 1,7 ms, restaurar 1 ms, el cuadro más largo 18,7 ms |

El trabajo por cuadro es chico (código de la 360 corriendo nativo): lo que más pesa en una PC lenta es el reloj de la
CPU con rollbacks hondos (cada cuadro re-simulado cuesta ~2,5 ms acá) y la placa de video (F2 > Calidad "Baja").

### Los textos de la versión de PC (2026-11-09)

La opción "Xbox LIVE" del menú principal dice **ONLINE (F1)**, en los seis idiomas (`mk9_localization.h`,
`mk9_pc_texts`), y desde 2026-12-22 abre el menú del online en el momento: `sub_82510220` (el pedido de sesión de esa
opción) termina ahí y llama a `online_ui::Show()`, sin el aviso que tenía el juego. Al arrancar,
los `Coalesced.*` del jugador se reescriben con esos textos en `cache\localization` y esa carpeta se monta sobre
`Localization`: el sistema de archivos del SDK ahora toma el montaje más específico
(`virtual_file_system.cpp`). No se reparten archivos del juego.

### Modos probados (2026-11-09, en español)

Historia (la cinemática de apertura, videos por FFmpeg), Entrenamiento (Tutorial, Práctica), la selección con los 4
personajes de la Komplete (Skarlet, Kenshi, Rain, Freddy Krueger, en la fila extendida de abajo), Torre de los Retos
(el primer reto), la Kripta (menú EXTRAS, carga, entrada, bienvenida), Torneo (Ladder), Versus online. La Kripta va a
30 fps: es el ritmo que el juego pide ahí (el hilo del juego usa ~10 ms y el ritmo espera a 33), no falta de PC.
Los pipelines nuevos aparecen con lo que no se vio antes (la Kripta construyó 82, la Torre 32, la Historia 23, una
pelea ya vista 1): `pipeline_list.bin` los anota y los construye por adelantado en el próximo arranque.

### El arranque de la API gráfica y las notebooks con dos placas (2026-11-11)

`mk9_renderer_start.h`: cada arranque anota en `logs\renderer_start.txt` la API (`d3d12`/`vulkan`), los arranques
fallidos seguidos y cómo terminó (`pending` al crear el dispositivo, `ok` cuando la GPU terminó 120 cuadros, se vean o
no: un juego minimizado no presenta nada, `lost` si se perdió el dispositivo). La segunda vez seguida que una API no
llega a `ok` (el driver se cuelga o se cierra creando el dispositivo, sus primeros pipelines, la swap chain), el
arranque siguiente usa la otra, la guarda en `mk9.toml` y lo dice arriba de la pantalla 20 s. Un dispositivo perdido
lo dice en un mensaje (antes la imagen quedaba congelada) y cuenta como arranque fallido. Probado simulando la segunda
falla: pasa a Vulkan y lo muestra. La ejecutable exporta `NvOptimusEnablement` y `AmdPowerXpressRequestHighPerformance`
(los drivers de NVIDIA y AMD los buscan en el `.exe`; el DLL del SDK los tenía, sin efecto): una notebook con dos
placas usa la dedicada. plume ya elegía, en D3D12, el adaptador con más memoria dedicada y, en Vulkan, la discreta.

### DirectX 12 en placas estrictas (2026-11-11)

Un jugador con una PC de pocos recursos veía personajes y escenarios rotos con D3D12 (el piso en bandas
horizontales) y bien con Vulkan. Acá (Radeon 760M) D3D12 se veía bien, así que la prueba fue con **WARP**, el D3D12
por software de Windows, que cumple la API al pie de la letra: `renut_gpu_adapter="Microsoft Basic Render Driver"`
(plume ahora toma un adaptador por software si se lo pide por su nombre; a 480p, ~25 fps en los menús y ~3 en la
pelea). Con WARP el título y los escenarios se veían bien, pero en la pelea **no se dibujaban los luchadores, sí sus
sombras**: la geometría y el esqueleto andaban, fallaba el paso que los pinta.

El juego usa profundidad invertida, y 1086 de sus pipelines prueban "mayor o igual" sin escribir la profundidad: dibujan
encima de una profundidad que dejó otro paso. Eso exige que los dos shaders calculen la posición con los mismos bits,
como en la consola. Los shaders traducidos la calculaban sin `precise`, y cada compilador podía fusionar
multiplicaciones y sumas de un shader y no del otro: la profundidad cambia en el último bit, el dibujo de arriba
desaparece entero o a franjas (z-fighting, como el piso del jugador). Ahora la salida de posición de todos los
shaders de vértices es `out precise float4 oPos : SV_Position` (XenosRecomp): en DXIL esas operaciones van sin
`fast`, en SPIR-V con `NoContraction`; D3D12 y Vulkan en esta PC, bien. **Con WARP no alcanzó**: en otra pelea
tampoco se dibujaron los luchadores ni el puente del escenario (el cielo, la niebla y las partículas sí), así que lo de
WARP es otra cosa, todavía abierta (los pipelines se crean todos; la referencia de stencil de Direct3D 12, que quedaba en
0 hasta la 1.5.0, está arreglada y no se volvió a probar con WARP).

**La API por defecto** (`mk9_hardware.cpp`, cada arranque, si el jugador no eligió una: ni en mk9.toml, ni en la línea
de comandos, ni `REX_RENUT_GPU_BACKEND`): **Vulkan** en las integradas de Intel (no Arc), en las placas anteriores al
resource binding tier 3 de D3D12 y en las dedicadas de menos de 2 GB, si la PC tiene Vulkan; D3D12 en el resto. Es
donde el camino D3D12 de este renderer es más frágil, y el camino Vulkan es el más probado. Si Vulkan no arranca dos
veces seguidas, el vigía del arranque vuelve a D3D12 y lo guarda (`mk9_renderer_start.h`).

Para lo que falte: `renut_diag_depth_pass` (las pruebas "igual" y "menor o igual" pasan siempre: si un dibujo
reaparece, era su profundidad; con WARP a 1,5 fps las capturas fallan) y la línea `[hardware] Direct3D 12 there:
resource binding tier, resource heap tier, shader model, memory, driver` del log, que dice la placa y el driver de
quien reporta.

### La interfaz: fuentes propias y el primer arranque (2026-11-11, tareas F1 y F3 del plan 0.4)

- **Fuentes** (`overlay_ui.cpp`): Barlow (texto), Barlow SemiBold y Barlow Condensed Bold (títulos), dentro del
  ejecutable (`app/thirdparty/barlow`, SIL OFL 1.1, ~320 KB; la release copia su licencia a `licencias`). Antes se
  usaba la Segoe UI de Windows, y donde no está (Wine, la Steam Deck) la fuente de ImGui, sólo ASCII: sin acentos ni
  eñes. Segoe UI sigue, donde está, detrás de cada una para lo que Barlow no tiene (un nombre en otro alfabeto).
  `overlay::TitleFont()` / `StrongFont()` para los títulos; la paleta de ImGui completa en negro, rojo y dorado.
- **El primer arranque** (`first_run_ui.h`): bienvenida, idioma del juego, nombre online, calidad (la que eligió
  `mk9_hardware` para esta PC, con las otras para tocar) y el mando (los conectados y una prueba de sus botones), y al
  final qué hacen F1 y F2 (y "Reiniciar ahora" si cambió el idioma, que el juego lee al arrancar: `updater::Restart`).
  El primer arranque escribe `mk9_first_run_done = false` en mk9.toml y los pasos se muestran hasta terminarlos o
  saltarlos; los jugadores de versiones anteriores nunca los ven. Nunca en un juego de sesión ni con guion de mando.
  Mientras se muestran, el juego no recibe entradas y la ventana online espera. Prueba con capturas de cada paso:
  `run_game.ps1 -Set "mk9_first_run_done=false;mk9_first_run_test_cycle_s=6;renut_capture_overlay=true" -Snapshots
  "4,10,16,22,28,34"`.
- **Con el mando** (F2 del plan): LT / RT pasan de a una página las listas largas (`overlay_input::PageScroll`).
- **Las entradas en pantalla** (H2, `mk9_input_display.h`, F2 > Interfaz): las direcciones y botones del jugador en
  una pelea, lo último arriba, con los cuadros de cada uno, en notación MK (1-4, BL, TH, SS, TAG). Salen del
  `XINPUT_STATE` crudo que el juego lee por usuario (la interfaz de captura, tag `0x00FF0002` de **16 bytes**: el
  mismo tag trae también un bloque de 20 bytes de cada usuario que no es un mando, y el bloque "procesado"
  `0x00FF0001` tiene los botones a la manera del juego: la A es `0x20` en su cuarto byte). Probado con un guion de
  direcciones, diagonales, botones solos y juntos: cada uno con sus cuadros.
- **La marca de la versión** (2026-11-11, `mk9_brand.h`): el logo "MK9 BY LAUTA" y las redes de Lauta (Discord,
  WhatsApp, Instagram, Kick, YouTube, X) en la bienvenida, en F2 > Acerca de y abajo a la derecha del menú principal
  (`mk9_brand_menu`; sólo fuera de las sesiones y sin ventanas del overlay abiertas). Las imágenes van dentro del
  ejecutable (`app/src/brand`, hechas por `tools/brand/make_brand_assets.py` a partir del logo; los íconos son de
  Simple Icons, CC0), en varios tamaños porque las texturas del overlay no tienen mipmaps. El estado del juego
  (`netplay::GameState`) ahora se lee también fuera de las sesiones, cada 4 cuadros.
- **Fotos de perfil y perfiles** (2026-11-11, `avatars.h`, `profiles.h`, lobby.md): la foto viaja entre los juegos
  por el relay del lobby, una vez, y se guarda en `avatars\`; en la pelea va al lado del nombre y la bandera, debajo
  de la barra de vida (`mk9_plates_names`, `mk9_plates_avatars`, `mk9_avatars_others`; `mk9_plates_test` los dibuja en
  cualquier pelea para probarlos). En el chat global, tocar un nombre abre "Ver perfil" / "Silenciar". Probado con
  dos juegos en el lobby local: el perfil y la foto llegan (la foto se revisa: JPEG de 128x128 con su hash), y en una
  sala completa cada lado recibe la foto del otro y la muestra en la pelea con rollback, sin desync.
- **Discord** (2026-11-11): el logo por URL (`mk9_discord_image`: `docs/assets/discord_logo.png` en GitHub), "MK9
  Online by Lauta" sobre él y dos botones (descargar, la comunidad). El título "Jugando a ..." es el nombre de la
  aplicación de Discord: se cambia en el portal de desarrolladores, no desde el juego.

- **Arreglos de la prueba del 2026-11-11 (noche)**:
  - *La foto salía azul*: los escaladores de WIC dan su formato canónico (32bppPBGRA) y se leía como RGBA; ahora la
    conversión a BGRA es explícita (probado con una imagen de cuatro colores: cada uno en su lugar).
  - *Elegir Vulkan en F2 y que el juego no abra más*: el arranque se marca "pendiente" antes de crear el dispositivo
    (`mk9_renderer_start.cpp`), así cuenta también uno que muere antes; una API recién elegida que falla una vez vuelve
    sola a la que funcionaba y arregla mk9.toml. Probado con `mk9_renderer_test_fail=vulkan`.
  - *Sin conexión con el lobby*: el error de WinHTTP se toma en el momento (cerrar el handle lo podía pisar) y la
    ventana online dice la causa (DNS, conexión, certificado, servidor) con qué probar y "Copiar diagnóstico".
  - *El espectador que llega tarde*: mientras se pone al día muestra un cuadro cada 0,7 s (`mk9_watch_peek_ms`; le
    cuesta 6-13 % de velocidad) en vez de quedar quieto hasta 30 s, y el cartel dice cuánta partida falta y cuánto
    tarda; la lista de salas dice hace cuánto está abierta cada una. Un espectador que entró 120 s tarde alcanzó el
    vivo en ~40 s sin diferencias; un replay con los cuadros mostrados: 0 de 7800 cuadros distintos.
  - F1 > Perfil muestra el cartel de la pelea con tu foto ("Así te ven en la pelea"); `mk9_plates_test` acepta `me`.
    (Desde 2026-12-22 la muestra está en F2 > Interfaz.)

### La interfaz con el estilo del juego (2026-12-22)

F1 y F2 son un solo menú, con las letras, los marcos y los adornos de los menús de MK9, y lo que se dibuja arriba de la
pelea es poco, chico y se puede apagar cosa por cosa.

- **El arte sale de los archivos del jugador** (`ui/mk_art.h`): el programa no trae ninguno. Al arrancar, un hilo lee
  los paquetes de los menús (`ui_ps_ladder`, `ui_s_mainmenu`, `ui_i_tower_hud`, `ui_o_lan_chatroom`, `ui_c_buttonLib`,
  `ui_i_recorder`...) con `mk9_package.h`, que descomprime el paquete, busca el `Texture2D` y deshace el orden en mosaico
  de la Xbox 360. De ahí salen las letras (el atlas de "Birch Std", con el lugar de cada letra según la película de
  Scaleform), el marco dorado, el selector, los botones del mando, las caras de los luchadores y las ilustraciones de los
  escenarios. Si algo falta o todavía no cargó, se dibuja con formas simples y Barlow: nada depende de que estén.
- **El estilo** (`ui/mk_style.h`): los colores, las letras (`Words`), los botones, los interruptores, los selectores, los
  marcos. Todo se mide en "unidades" (`U(x)`: 1 píxel en 720p y 1080p con el tamaño automático) y por debajo de
  1120×600 unidades (un celular, una ventana chica) la disposición es la angosta (`NarrowScreen`).
- **El menú** (`ui/hub.h`): la columna de páginas, el recuadro del jugador siempre arriba a la derecha y los botones que
  se usan abajo. Las páginas las dibujan `online_ui.cpp` (jugar, sala, chat, perfil, replays) y `options_ui.cpp`
  (opciones, acerca de, apoyar). En una sesión es un panel a la derecha que deja ver la pelea.
- **Sobre la pelea** (`online/online_hud.h`): los nombres debajo de las barras, la conexión abajo al centro, los mensajes
  a la izquierda arriba de la barra de súper, el renglón para escribir (`mk9_chat_key`, T) y las frases del mando
  (BACK + la cruceta, `mk9_chat_phrases`). Las escenas quedan limpias: los nombres y la conexión entran con las barras del
  primer round (`fight_state::RoundStarted`) y se van en el FINISH HIM; hasta ahí y desde ahí, sólo los avisos de
  problemas. En Práctica, la frame data en un renglón debajo del reloj y la grabación en una barra abajo. Los avisos
  (versión nueva, API cambiada) están en `ui/notices.h` y sólo salen en los menús.
- **F2 > Interfaz** junta los interruptores: `mk9_online_badge`, `mk9_plates_names`, `mk9_plates_avatars`,
  `mk9_plates_record`, `mk9_chat_fight`, `mk9_chat_key`, `mk9_chat_phrases`, `mk9_notice_room`, `mk9_notice_focus`,
  `mk9_online_notify`, `mk9_frame_data`, `mk9_practice_panel`, `mk9_input_display`, `mk9_show_fps`, `mk9_menu_card` y
  `mk9_brand_menu`.
- **Verlo sin el juego** (`tools/ui_preview`): dibuja las pantallas de verdad en un PNG, con jugadores y salas
  inventados. `tools\ui_preview\build.ps1` lo compila (necesita `out\pc`); después
  `out\ui_preview\ui_preview.exe play salida.png --size 1920x1080` (`--list` da las escenas; `--size 2400x1080 --scale
  2.5` es un celular; `--lang 1` inglés y `9` portugués; `--back foto.png` pone una captura de fondo; `--press DOWN,RIGHT,A`
  aprieta botones y dice dónde quedó el foco).
- **Los textos**: la clave es el texto en español. `python tools\i18n_missing.py` dice cuáles no están en inglés y
  portugués.
- **En el juego con guion**: `UI:A` o `UI:BACK+Y` en `mk9_script` es un mando que sólo ven estas pantallas; el del juego
  va aparte (para las dos cosas, los dos: `46 A;46 UI:A`).

Tres arreglos que salieron de probarlo:

- **Los avisos con el juego esperando** (`Video::PresentOverlayOnly`): si el juego del rival se cerraba, el de acá esperaba
  sus botones 20 s sin presentar un solo cuadro. El aviso "Sin noticias de…", su "Salir ahora" y el menú se armaban pero
  no llegaban a la pantalla, en PC y en Android. Ahora, con el juego parado, se presenta el último cuadro con lo nuestro
  encima cada vez que cambia algo (`overlay::HasNews`); quieto, no se presenta nada. Y los mandos (y en el celular el
  botón del menú) se siguen leyendo durante la espera (`ScreensDuring` en `netplay.cpp`): se leían una vez por cuadro.
- **La imagen entera** (`FitFrame`): en una pantalla más ancha que 16:9 (los celulares, un monitor 21:9) se recortaba
  hasta un 15 % de alto, medias barras de vida y el reloj. Ahora no se recorta nada de alto y sobran bandas a los
  costados; en 16:10 se sigue llenando la pantalla como antes.
- **Por qué no pueden pelear** (`State::content_why`): si uno tiene a Kratos o los trajes de PS Vita y el otro no, el
  motivo queda a la vista en la sala de los dos; al host sólo se lo decía el chat.

Medido con esto puesto (build de Windows, D3D12): pareja de 150 s con 50 ms de lag y 40 de variación, 3.485 cuadros
comparados, 220 rollbacks (hasta 4 cuadros), 0 desincronizaciones y 60 fps; rey de la colina de tres, ~5.110 cuadros
comparados en cada uno, 0 desincronizaciones; una sala entre la PC y el emulador de Android jugada con el dedo, 836 cuadros
comparados, 85 rollbacks, 0 desincronizaciones.

## Estado

| Fase | Estado |
|---|---|
| F0 preparación | **hecha**: build de Windows reproducible, el juego corre nativo a 60 fps (Vulkan y D3D12, 720p y 1080p) |
| F1 mapa del motor | avanzado: bucle principal, lectura de mandos, interfaz de captura (Práctica y online), línea de comandos, fenceposts, GMalloc, rand, info de la partida (ver engine-map.md) |
| F2 determinismo | **logrado en lockstep**: dos instancias llegan a la pelea en el mismo cuadro y pelean sin desync (semillas, cargas, películas, "escena lista", barrera; netplay-design.md). Herramientas: grabar/reproducir mandos, hashes, registro de sorteos con pila, de nativas y de scripts |
| F3 online | **hecho**: lobby (WebSocket al lobby compartido), camino propio por ICE (libjuice), salas de dos con chat, partida rápida y chat global, la sesión que se vuelve a abrir ya unida, pantallas online (F1) y fin de sesión con motivo (lobby.md) |
| F4 instantáneas + SyncTest | **núcleo hecho**: línea de tiempo por store cards, SyncTest con 0 diferencias en 744 cuadros repetidos a 60 fps (netplay-design.md, "Rollback") |
| F5 rollback | **anda**: rollback en la pelea con lag y jitter sin desync, cuadros re-simulados sin dibujar, sonido y GPU afuera del rollback, sin sonidos duplicados; tres peleas seguidas con 116 ms de ida y vuelta y 3 % de pérdida sin desync; jugadores con idiomas distintos; el delay de los menús sigue al ping; los avisos de los sonidos al mismo cuadro en las dos (netplay-design.md). Falta: la desincronización rara de los menús, dos PCs reales, TURN |
| F6 pulido | en curso: ventana de Opciones (F2) con presets Baja / Consola / Alta / Ultra, controles (teclado de pelea reasignable, jugador del teclado, mandos conectados), pantalla completa (F11) e idioma (español por defecto); íconos de Xbox y configuración para jugar (`app/mk9.toml`, `app/mk9_pc_defaults.toml`) |
| F7 launcher/beta | empezado: `tools/release/make_release.ps1` arma la carpeta para repartir (exe, runtime de Visual C++, base de mandos, guía, aviso de no afiliación, licencias; sin archivos del juego); al arrancar se verifican los archivos del juego y se avisa en español; si la placa no tiene D3D12 se usa Vulkan. Pendiente: nombre del producto y distribución (decisiones del dueño), lista de pipelines completa, beta |

Para jugar a mano: abrir `out\pc\mk9.exe` (la configuración `out\pc\mk9.toml` ya trae Renut, sonido e íconos de
Xbox). Un mando de Xbox o el teclado.
