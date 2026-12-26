# MK9 by Lauta en Android: plan

> El plan del 2026-12-15, la guía del port: cada fase termina con algo que se puede mostrar (un log, una captura, un
> número). Estado al 2026-12-23: el código de todas las fases está hecho y probado en el emulador, contra la PC y con la
> PC haciéndose pasar por 17 celulares (`gpus.md`). Falta todo lo que pide celulares de verdad: que arranque y se vea
> igual en cada familia de GPU, los fps, el calor, las 200 peleas cruzadas y la semana de beta. Cómo reportarlo está en
> `probadores.md`.

## 1. Qué vamos a hacer

Un APK **nativo ARM64** armado con el mismo código que la versión de PC: el código del juego traducido a C++
(`app/generated`), el SDK ReXGlue y el renderer Renut sobre Vulkan. Sin emulador y sin capa de Windows. El mismo online
con rollback y **crossplay con Windows y Linux** en el mismo lobby.

| Camino | Qué pasa |
|---|---|
| Emulador de Xbox 360 (aX360e, XenDroid, X360 Mobile) | traduce el código mientras corre y emula la GPU: lento, en Mali casi no anda, sin nuestro online |
| La versión de PC con Winlator/Box64 + Wine | emula un procesador x86 y traduce Direct3D: pesado, y no se puede afinar para Mali |
| **Nativo (este plan)** | el código del juego corre directo en el procesador del celular: es lo que les da 60 fps a los ports de ReXGlue, y deja el mismo rollback que en PC |

## 2. De dónde partimos

El proyecto **nació como port de Switch** (Tegra X1: 4 núcleos A57 a ~1,8 GHz) y las peleas llegaron a **56-60 fps** en
la consola (docs/mk9-notes.md: "Optimised codegen", "Single-sample host targets", "CPU on the heavy stages"). El código
del juego ya compiló y rindió en ARM64, con optimizaciones que sirven igual en un celular: codegen optimizado (registros
como variables locales, sin el lock global), store cards (las páginas escritas se marcan por software, sin `mprotect`),
pipelines en segundo plano, mezclador de sonido nativo y videos decodificados con FFmpeg.

| Pieza | Ya tenemos | Falta para Android |
|---|---|---|
| Código del juego (`app/generated`) | C++ independiente de la plataforma; ya corrió en ARM64 (Switch) | compilarlo con el NDK. No hay que regenerarlo ni tocar `app/mk9_manifest.toml` |
| SDK ReXGlue (`sdk/`) | capa POSIX con ramas de Android heredadas de Xenia (`REX_PLATFORM_ANDROID`: memoria compartida con ASharedMemory, hilos sin `pthread_cancel`, archivos `content://`) y ramas ARM64 (FPCR, `fctiwz`, barreras de punto flotante) | target de CMake para Android, completar los "TODO" de Android, páginas de 16 KB |
| Renderer Renut + plume Vulkan | Vulkan en Windows y Linux; plume ya crea la superficie desde un `ANativeWindow` | los límites de las GPUs de celular (§5) |
| Ventana, mandos, sonido | SDL3 3.5: trae el proyecto Android (SDLActivity), el selector de archivos de Android, lectura de `content://` y mandos virtuales (`SDL_AttachVirtualJoystick`) | una Activity propia encima de SDLActivity |
| Online | libjuice (ICE/UDP, portable); lobby por WebSocket sobre libcurl | Android no trae libcurl: compilarla con TLS adentro del APK |
| Determinismo entre procesadores | todo con `-ffp-contract=off`; `fctiwz` da lo mismo en x86 y ARM; `vrefp`/`fres`/`frsqrte` por división exacta; `vexptefp` por polinomio; `std::fma` (21.871 usos) redondea igual en los dos | medir NaN y flush-to-zero (§7.3) |
| Lo que es sólo de Linux en la app | ~30 lugares con `#if` (superficie X11, portapapeles, ventanas propias, pila en cierres) | su variante de Android al lado, sin tocar las otras |

Lo que **no** hay en esta PC: Android SDK/NDK, adb, JDK 17. El disco C tiene **6,8 GB libres** y hacen falta ~40 GB (F0).

## 3. Qué aprendimos de los otros ports

Hay unos 50 juegos de Xbox 360 con port nativo a Android (lista de droidports). Varios usan **nuestro mismo renderer
(Renut)**, y dos son del mismo autor que documentó cómo hacerlo andar en Mali.

| Port | Base | Lo que nos sirve |
|---|---|---|
| **DBZ3: Dragon Fury** (dfdx047) | Renut, juego de pelea | 60 fps en peleas en un RG Cube (Mali-G57) y 720p60 fijos en Snapdragon 865. Pide direcciones de buffer e indexado de descriptores como extensiones de Vulkan 1.1 (un chequeo de Vulkan 1.2 rechazaba Mali-G57/Helio G96 sin motivo). D24S8 en Mali y en el driver de Qualcomm (la mitad del ancho de banda de profundidad). Modo "30 fps de imagen" con la lógica a 60. `Surface.setFrameRate(60, FIXED_SOURCE)` en pantallas de 120 Hz. Hilos del juego y del render en núcleos grandes. Caché de pipelines del driver guardado en disco |
| **MGR: Zandatsu** (dfdx047) | Renut | Mali desde G57 con el driver del sistema. Texturas BC1 → ASTC 4×4 por compute en Mali (4 veces menos memoria que descomprimirlas). Salidas del vertex shader compactadas a ≤ 56 componentes (Mali permite 64). Sin el geometry shader de point sprites en Mali (se cae dentro de libGLES_mali). Pipelines creados de a uno en Mali y en PowerVR (en paralelo se caían). `VK_EXT_pipeline_robustness` en Mali. Preset elegido por GPU al primer arranque (el mínimo: 540p, sin sombras ni bloom, a 30). SGSR1 cuesta 3,9 ms contra 7,2 de FSR1 en Mali-G57. ADPF para los hilos del juego. Turnip descargable |
| **NieR Gestalt** | Renut | Números reales: Mali-G52 MC2 (Helio G81) ~10 fps a 720p; Mali-G57 MP1 ~35 fps a 360p; Adreno 619 59-65 fps a 360p; Mali-G68 MP5 29-35 a 720p; Xclipse 540 35-41 a 1080p |
| **Banjo N&B** (Renut-Android) | Renut | Mali-G52 arranca "sin garantías"; arreglos para Mali-G68, Xclipse 530 y Adreno 619; el driver de Qualcomm de fábrica además de Turnip; los workers a los núcleos lentos; ADPF con el tiempo de GPU |
| Unleashed Recomp Android, GTA V, Dante's Inferno, GTA IV (Liberty) | ReXGlue | **Turnip vía libadrenotools** en Adreno (Adreno 830: 12 ms de GPU por cuadro contra 26 con el driver de fábrica; los drivers de fábrica viejos sólo dan Vulkan 1.1 y sin `shaderInt64`). La ISO elegida con el selector de Android y leída en el lugar (`/proc/self/fd/N`), sin copiar 7,8 GB. memfd + `MAP_FIXED_NOREPLACE` para la memoria del juego. `-z max-page-size=16384`. Sonido a estéreo y AAudio con más buffer (en Mali se entrecortaba). Trampas: "Pointer tag was truncated" (Galaxy S22), `VK_ERROR_SURFACE_LOST` al volver a la app, `vkWaitForFences` que vuelve antes de tiempo, `vkGetBufferDeviceAddress` del core nulo (usar el KHR), Snapdragon 835 sin atómicos LSE |
| Forks del SDK para Android (naubasurq, GenryTheFox0) | ReXGlue | Recetas de NDK r29 / `android-30`, fibras propias (bionic no tiene `swapcontext`), afinidad a núcleos grandes, recuperación de SIGBUS. Probados sólo en Mali-G720 |
| El MK9 que ya circula en Android | otro proyecto | según los sitios de APK viene con los archivos del juego en un OBB de ~6,45 GB (eso no lo vamos a hacer: el jugador pone su ISO). No tiene código público; nos sirve de referencia para el estilo de los controles |

Conclusiones:
1. **Adreno**: el driver de fábrica si alcanza; si no, **Turnip incluido** (libadrenotools), que da Vulkan 1.3 en Adreno 6xx/7xx.
2. **Mali**: anda con el driver del sistema desde Valhall (G57, G68, G610 en adelante). Bifrost (G52) arranca, lento. Hay
   que convertir las texturas BC (Mali no las tiene), evitar geometry shaders, compactar las salidas del vertex shader,
   crear los pipelines de a uno y usar D24S8.
3. **Rendimiento**: preset automático por GPU, escala de resolución con un upscaler barato, "30 de imagen con la lógica a
   60", hilos pesados en núcleos grandes, ADPF, pantalla fija a 60 Hz.
4. **Instalación**: elegir la ISO desde el celular y leerla donde está, o copiar sólo lo que usa el juego.

## 4. Metas

La **lógica de la pelea va siempre a 60 cuadros por segundo**: MK9 cuenta la pelea en cuadros (a 30 iría en cámara
lenta) y el online necesita 60. Lo que baja en un celular flojo es la **imagen**: resolución, efectos, 30 de imagen.

| Nivel | Ejemplos | Meta |
|---|---|---|
| Alta | Snapdragon 8 Gen 1 a 8 Elite (Adreno 730-830), Dimensity 8200-9400 (Mali-G610/G615/G720, Immortalis), Exynos 2200/2400 (Xclipse 920/940), Tensor | 60 fps de imagen a 720p-1080p, todo prendido, online sin tirones |
| Media | Snapdragon 778G, 7 Gen 1-3, 865/870 (Adreno 642L-650), Dimensity 1080/7050 (Mali-G68), Exynos 1280/1380 (Mali-G68), Exynos 1480/1580 (Xclipse 530/540) | 60 fps a 540p-720p |
| Baja | Helio G85/G88/G96/G99 (Mali-G52/G57), Snapdragon 680/695 (Adreno 610/619), Unisoc T6xx (Mali-G57 MP1) | lógica a 60; imagen de 30 a 60 a 360-480p sin efectos caros; online con más retraso |
| No soportado | Android de 32 bits, Android < 10, GPU sin lo de §5.1 (y sin Turnip posible), PowerVR GE8xxx, menos de 4 GB de RAM (3 GB: "experimental") | aviso claro al abrir |

Crossplay: **0 desincronizaciones** en sesiones largas PC↔Android (§7.3) y rollback sin tirones en celulares medios.

## 5. Gráficos (Renut en Android)

### 5.1 Qué tiene que tener la GPU
Renut lee las constantes y los vértices del juego por dirección (`vk::RawBufferLoad`), usa tablas de texturas de tamaño
variable y SPIR-V 1.5 (`VulkanCanDraw` en `renut_engine/gpu/backend/backend.cpp`). Necesita:
- `VK_KHR_buffer_device_address`, indexado de descriptores (partially bound, variable count, runtime arrays) y
  `shaderInt64`;
- Vulkan 1.2, **o** Vulkan 1.1 con esas extensiones (DBZ3 aceptó así a Mali-G57/Helio G96). Si un driver 1.1 no acepta
  SPIR-V 1.5, una variante del caché para 1.1.

Un celular que no llega: aviso claro, y en Adreno ofrecer Turnip.

### 5.2 Drivers
- **Adreno**: el del sistema si pasa §5.1 y rinde; si no, **Turnip incluido** y cargado con libadrenotools. F2 >
  Gráficos > Driver: Automático / Sistema / Turnip / Importar .zip. El caché de pipelines va aparte por driver.
- **Mali, Xclipse, PowerVR**: el del sistema (no hay Turnip para ellos).

### 5.3 Mali (y cualquier GPU sin texturas BC)
- Texturas BC1-BC5 convertidas en la GPU al subirlas: BC1/BC2/BC3 → ASTC 4×4, BC4/BC5 → EAC R11/RG11 (primero R8/RG8
  y RGBA8, más simple, con presupuesto de memoria).
- Point sprites sin geometry shader: expandirlos en el vertex shader (hoy, sin geometry shader, Renut los dibuja como
  puntos de un píxel: `video.cpp`).
- Salidas del vertex shader ≤ 64 componentes: compactar las que el pixel shader no lee.
- Pipelines de a uno, `VK_EXT_pipeline_robustness`, y `VK_EXT_device_fault` en el log cuando hay DEVICE_LOST.
- D24S8 (D32S8 en Xclipse).

### 5.4 Todas las GPUs de celular dibujan por bloques
Lo caro es leer y escribir la imagen entera entre pasadas: no cargar lo que se va a borrar, no guardar la profundidad
que nadie lee (como el `depth_drop` de Zandatsu), menos cortes de pasada en los resolves de Renut. Se mide con Android
GPU Inspector, Arm Performance Studio y Snapdragon Profiler.

### 5.5 Calidad y escalado
Escala interna de 33 a 100 % con SGSR1 o FSR1 + CAS; apagar sombras, bloom y profundidad de campo donde el juego lo
permite; presupuesto de texturas según la RAM (`VK_EXT_memory_budget`); presets Muy baja / Baja / Media / Alta elegidos
solos al primer arranque (por GPU, RAM y una prueba corta), cambiables en F2.

### 5.6 Shaders y pipelines sin tirones
- El SPIR-V va adentro del APK: el mismo de Windows, como en el build de Linux (`tools/renut_linux_shader_cache.py`).
- `VkPipelineCache` guardado por driver.
- El APK lleva una lista de las combinaciones de shaders con que dibuja el juego (`pipeline_list.bin`). Cada una se arma
  en segundo plano apenas el juego carga sus dos shaders, durante las cargas, y el comienzo de una pelea espera a las que
  falten (hasta 15 s; en línea, 8), con un cartel. Las más pedidas van primero. Lo que el celular dibuja y la lista no
  tiene se agrega a su propio archivo.
- La lista es la de la versión de PC sin lo que ninguna de 14 corridas de Arcade (tres peleas al azar cada una) pidió:
  2.661 de 5.380 (`tools/android/pipeline_list.py`), más 55 que el emulador pidió en Historia, Kripta, torre y salas. Al
  arrancar se arman 453 en vez de 1.074, y unas 82 por pelea en vez de 160; una corrida usa unas 230 y le faltan 3.
- De a una en todos los celulares (`mk9_pipeline_workers`), detrás de los hilos del juego: hay drivers de Mali, PowerVR y
  Adreno que se cierran armando varias a la vez (`gpus.md`).
- En un celular de 4 GB no quedan vivas: se sueltan apenas compiladas y el caché del driver las devuelve cuando un dibujo
  las pide (`mk9_prebuild_keep`).
- Omitir un dibujo mientras se arma su pipeline (`mk9_async_pipelines`) se probó en la Switch y quedó apagado: competía
  con el juego y la pelea andaba peor que con todo preparado en la carga.

### 5.7 Presentación
FIFO con 3 imágenes; pre-rotación de la swapchain (que Android no tenga que rotar la imagen aparte); pantalla fija a
60 Hz (`Surface.setFrameRate` / modo de pantalla); Swappy (AGDK) si el ritmo de cuadros lo necesita; rearmar la
swapchain al volver a la app o al rotar.

## 6. CPU, memoria y calor
- **Compilación**: `arm64-v8a`, `-march=armv8-a` con atómicos "outline" (no deja afuera procesadores ARMv8.0 como el
  Snapdragon 835), `-ffp-contract=off` como hoy, ThinLTO para la app y el SDK. Probar LTO + PGO del código del juego,
  entrenado con una pelea grabada (en Switch el LTO del juego sumó).
- **Memoria del juego**: memfd/ASharedMemory para la memoria física y sus espejos, los 4 GB reservados con
  `MAP_FIXED_NOREPLACE`. **Páginas de 16 KB** (Android 15+): `-Wl,-z,max-page-size=16384` y revisar lo que el SDK supone
  de 4 KB. El timeline del rollback y las store cards ya usan páginas de 4 KB por software: no dependen del sistema.
- **Señales**: el manejador de SIGSEGV/SIGBUS del SDK convive con el de ART (sigchain);
  `android:allowNativeHeapPointerTagging="false"`; un cierre deja la pila en el log (como `[crash]` en PC) y el tombstone.
- **Hilos**: un cuadro pasa por tres, uno detrás del otro: el del juego, el de render de UE3 y el de Renut. Android 13 o
  más nuevo sabe cuáles son y cuánto trabajó el más cargado en cada cuadro (ADPF, `mk9_frame_hint.cpp`; objetivo 11 ms,
  8 en una sala, que tiene que poder repetir cuadros) y sube la velocidad del procesador cuando hace falta. En qué núcleo
  corre cada uno lo decide él; la línea `[perf]` de cada minuto dice cuánto trabajó cada uno y si estuvo en los rápidos.
- **El hilo que espera los eventos no dormía nunca** (betas 1 a 3): un error de SDL le hacía usar un núcleo entero todo
  el tiempo, en un celular con dos núcleos grandes uno de los dos. Arreglado como en SDL (`SDL_events.c`, marcado
  `mk9-lauta`).
- **Errores entre hilos**: un ARM reordena accesos a la memoria que una PC no, y un dato leído sin candado que en una PC
  no falla nunca ahí cierra el juego cada tanto, sin dejar nada en común entre un cierre y otro. El emulador corre sobre
  la PC y tampoco los muestra. Se buscan con ThreadSanitizer en la versión de Linux (`docs/building.md`): el 2026-12-26
  encontró, entre otros, el registro (podía cerrar el juego al abrir y durante la instalación) y el orden de los botones
  de un mando. Desde entonces, 0 lugares sin revisar en el arranque, los menús, una pelea y una sala con rollbacks.
- **Pila**: Android le da 1 MB a cada hilo, y el driver compila los sombreadores en el hilo que se los pide; los que
  dibujan y el principal piden 8, como en Linux (una precaución: no hay un cierre que se le pueda atribuir).
- **SDL**: nuestra copia es de marzo de 2026. De lo que SDL arregló después para Android se pasó a mano lo que nos toca,
  marcado igual: un cierre al arrancar en algunos Mali (`getenv` desde el driver), mandos y USB, y el sonido cuando
  Android lo corta y no se puede volver a abrir (antes el juego se cerraba).
- **Calor**: si el celular se frena, los cuadros tardan más y la imagen pasa sola a 30 o a menos resolución. Bajarla
  **antes**, con la API térmica (Android 11+), cuando los probadores digan cuánto calienta.
- **RAM**: presupuestos para 4, 6 y 8 GB; `onTrimMemory`. El timeline del rollback ocupa ~70 MB (medido en PC).
- **Puntos calientes**: simpleperf en peleas; reemplazos nativos con NEON donde haga falta (como `mk9_native_mix`).

## 7. Online y crossplay

### 7.1 Red
- libcurl estática con TLS (mbedTLS u OpenSSL) y `cacert.pem` adentro del APK (Android no trae libcurl); libjuice tal
  cual.
- mbedTLS se compila con `MBEDTLS_THREADING_C`: sin eso (todas las versiones hasta la 1.5.1-android.4) las claves de
  TLS 1.3 y los números al azar eran los mismos para todas las conexiones y sin candado. Al abrir hay varias a la vez
  (lobby, novedades, trajes): podía cortar una o cerrar el juego. En `tools/android/tls_test/run.sh`, un programa aparte
  que abre muchas juntas, se cerraban 191 de 300 arranques y ahora ninguno; en el juego, en el emulador, se vieron 3
  conexiones cortadas en 19 arranques y ningún cierre.
- Permisos: INTERNET, ACCESS_NETWORK_STATE, ACCESS_WIFI_STATE, WAKE_LOCK.
- **Wi-Fi de baja latencia** (`WIFI_MODE_FULL_LOW_LATENCY`, Android 10+) durante la sesión: apaga el ahorro de energía
  del Wi-Fi, que mete picos de latencia.
- Datos móviles (NAT del operador): ICE cae al TURN del VPS; el tráfico de una pelea es chico.
- Pantalla siempre prendida durante la sesión.

### 7.2 Lobby y salas
Un celular entra al mismo lobby que una PC. Ícono de plataforma en la sala: un campo en el "hi" del lobby, sin tocar el
protocolo de la pelea.

### 7.3 Determinismo x86 ↔ ARM (lo más delicado)
Hoy PC con PC da los mismos hashes cuadro a cuadro. La referencia es la PC: donde un ARM calculaba otra cosa, se
corrigió del lado de ARM (`sdk/include/rex/ppc/same_results.h`) y el código de la PC quedó igual byte por byte.

**Medido (2026-12-23)** con `tools/android/fp_check`, que corre el código recompilado para los dos procesadores con los
mismos datos (ARM con QEMU, sin celular):
- Las 1.242 formas de instrucción con decimales del juego, 3.600 datos cada una (comunes, enormes, denormales, ceros con
  signo, infinitos, NaN): **ninguna da otro valor**. Antes eran 45: `fnmsub` daba +0 donde la PC da −0 (con eso `sin(0)`
  del juego salía distinto), `fctid` redondeaba 12,5 a 13 y no a 12, y `vmaxfp`/`vminfp` no aplastaban los denormales.
- Las 67.736 funciones del juego que se pueden llamar solas, enteras y con los mismos objetos de Linux y del APK
  (498.783 llamadas): en 18 cambia un valor, y las 18 hicieron antes una operación inválida (el NaN de abajo).
  **Ninguna diferencia tiene otra causa.** Otras 183 llamadas sólo terminan en la PC: las 39 que se miraron una por una
  cortan en el mismo lugar, un contador atómico en una dirección inventada sin alinear (las del juego están alineadas).
- **NaN**: una operación inválida (0×∞, 0÷0) da en x86 un NaN negativo y en ARM uno positivo. Es la única diferencia que
  queda, y se deja: el juego hace unas 60 por cuadro, casi todas en lugares de un vector que nadie lee, y con
  `--mk9_nan_trace=true` (Windows; anota cada una y mira lo que las dos máquinas comparan) ninguna llegó a lo comparado
  en 27.000 cuadros de pelea con mandos al azar. Corregir el signo en cada cuenta costaría CPU en el celular.
- **Flush-to-zero** (el modo de los vectores de Xbox): ARM decide si un resultado es "demasiado chico" antes de
  redondear y x86 después. Con los datos de la prueba, que buscan ese borde, no apareció ninguna diferencia en las
  instrucciones que el juego usa en ese modo.

`log2f` de la libm aparece en una sola función, en la zona de Direct3D (`sub_82BEE5B0`), no en la pelea.

Cómo se prueba y se arregla:
1. **Repeticiones**: las mismas grabaciones `.mk9net` corridas en PC y en el celular, con el hash de cada cuadro: tienen
   que dar idénticas (todos los escenarios y personajes, tag, rey de la colina, 2v2). Desde F1.
2. **Sesiones cruzadas** por lobby: red local e internet, Wi-Fi y datos.
3. Si algo difiere: `tools/online/desync_report.py` dice el primer campo; se normaliza esa operación en las dos
   arquitecturas (si cambia lo que calcula la PC, sube el protocolo).
4. Red de seguridad (después): resincronizar copiando el estado del otro en vez de cortar la pelea.

### 7.4 Retraso automático con el costo del rollback
Un celular flojo puede no tener tiempo de re-simular 3-4 cuadros dentro de uno. Se mide cuánto tarda cada cuadro
re-simulado en cada celular y va en el saludo de la sesión: el retraso automático sube si el lado lento no alcanza
(menos rollbacks). Es protocolo nuevo: sale junto con una versión de PC (las dos 1.5.0; el actualizador las iguala).

### 7.5 Llamadas y cambio de app
Con la app fuera de la pantalla el juego se detiene entero (`mk9_background.cpp`): en una pelea contra la CPU abre antes
su propio menú de pausa, el mismo que abre la consola cuando se apaga el mando, y sus demás hilos quedan estacionados
como en un rollback (`guest_park.h`), sin sonido. Hasta la beta 3 seguía andando y sonando de fondo.

Sigue lo que otros esperan o lo que tarda: una sala abierta (hasta 15 minutos: su código se manda por otra app), una
pelea online (en silencio; el rival ve las reglas de siempre), la copia de la ISO y las descargas del comienzo. Para eso
hace falta un servicio con una notificación (`AwayService.java`): sin él, Android congela la app a los pocos segundos.
Otra notificación, con sonido, dice quién entró a la sala, quién está listo, qué escribe y que empieza la pelea (se apaga
en Opciones > Online). Se prueba en la PC con `--mk9_test_away=<segundos>,<cuántos>`. Falta una llamada de verdad.

## 8. Controles y pantallas

### 8.1 Controles táctiles (estilo de la captura, arte propio)
- **Izquierda**: palanca (fija o flotante, 8 direcciones con "imán" y zona muerta ajustable) o cruz (4 flechas, y las
  diagonales deslizando).
- **Derecha**: **1** Golpe adelante, **2** Golpe atrás, **3** Patada adelante, **4** Patada atrás (los números grabados,
  como en la captura), **Bloqueo** (escudo), **Agarre**, **Cambiar postura**, **Pareja** (tag), **X-Ray** (aprieta los dos
  botones juntos).
- **Arriba**: Pausa (START), Select (BACK) y el botón de menú (F1/F2).
- Por dentro: un **mando virtual de SDL**. Para el juego es un mando de verdad: anda en los menús, en todos los modos y en
  el online con "Botones en el online".
- Vibración corta al tocar (regulable), opacidad, y se esconden solos al conectar un mando.
- **Editor**: arrastrar, tamaño de 50 a 200 %, opacidad por botón, perfiles (Clásico, Compacto, Zurdo), volver al original.
- **Latencia**: `requestUnbufferedDispatch` (Android 11+) y el táctil leído justo antes del cuadro.

### 8.2 Diseño
Arte nuevo y original con el estilo de la captura: aros de metal envejecido con remaches, centro rojo con el número o el
ícono grabado, el nombre abajo en el idioma del juego, brillo al apretar. Lo genera un script (vector → atlas PNG a
1×/2×/3×), como los íconos de Apóyame. Antes de programarlo: capturas de muestra para que las apruebes.

### 8.3 Atajos (como los botones FATALITY de la captura)
Botones que hacen un especial o una fatality con un toque. Offline: sí (Arcade, Práctica, Historia). **Online: a
decidir** (para no dar ventaja contra PC: apagados, o "sólo si la sala lo permite").

### 8.4 Mandos
Bluetooth y USB por SDL3 (Xbox, DualShock/DualSense, Switch Pro, genéricos), íconos automáticos como en PC, dos mandos para
dos jugadores en el mismo celular.

### 8.5 Menús F1/F2 con el dedo
Botón de menú flotante y el botón Atrás de Android; todo más grande según la densidad de la pantalla; el teclado del
sistema para nombres y códigos de sala; márgenes del notch. Pantallas nuevas: Instalación, Rendimiento (preset, escala,
30/60 de imagen y un overlay como el de la captura: FPS, ms, MHz de CPU, RAM y uso de GPU donde Android lo deja leer),
Táctil (el editor) y Driver (Adreno).

### 8.6 Primer arranque
Bienvenida → elegir la ISO (selector de Android) → chequeo (SHA-256 del `default.xex`, como en PC) → "usar la ISO donde
está" (no ocupa más) o "copiar al celular" (después se puede borrar la ISO) → detectar el celular y elegir el preset →
preparar los gráficos → menú.

## 9. Archivos, instalación y actualizaciones
- La ISO por el selector de Android (abre en Descargas), con permiso permanente; leída en el lugar con el `disc_image_device` del SDK sobre
  el descriptor, o copiando los 1.263 archivos que usa el juego (la lógica del instalador de PC).
- Todo en el almacenamiento de la app (`Android/data/<paquete>/files`: `game_root`, `user_data`, `logs`, cachés). Botón
  "Compartir logs" para mandarlos al Discord.
- Trajes de Vita y Kratos: las mismas descargas que en PC.
- **Actualizador**: APK + `.sig` en GitHub (la firma ECC de hoy, además de la del APK). La app baja el APK, lo verifica y
  abre el instalador de Android.
- El APK se firma con una clave propia guardada fuera del repo: si se pierde, ya no se puede actualizar encima.

## 10. Fases

Cada fase termina con algo que se ve. Después de cada una, la versión de PC sigue igual: pair test, rey de la colina y
prueba cruzada con la versión publicada.

| Fase | Qué se hace | Termina cuando |
|---|---|---|
| **F0 Preparación** | Liberar ~40 GB en C (hoy 6,8); JDK 17, Android SDK (platform-tools/adb, NDK, CMake), emulador x86_64; tus celulares por adb (USB o Wi-Fi); lista de celulares de prueba (tuyos, del Discord, Samsung Remote Test Lab, Firebase Test Lab) | `adb devices` ve al menos un Adreno y un Mali |
| **F1 Arranca** | Target de CMake para Android (arm64, y x86_64 sólo para el emulador), proyecto Gradle con SDLActivity, memoria (memfd, 16 KB), señales, rutas, logs; repeticiones con hashes para comparar con PC | llega al menú principal en un Adreno y en un Mali, con el log copiado a la PC |
| **F2 Se ve igual que en PC** | Renut en el Vulkan de Android: Turnip/libadrenotools, la variante 1.1 si hace falta, BC en Mali, point sprites sin geometry shader, salidas compactas, D24S8, pre-rotación, caché y preparación de pipelines, pipelines en segundo plano | los escenarios en pelea con la imagen igual a PC (capturas comparadas) en Adreno, Mali Valhall y Mali-G52 o Xclipse |
| **F3 Rinde** | Presets, escala + upscaler, 30 de imagen, hilos + ADPF + API térmica, ritmo de cuadros, puntos calientes, LTO/PGO | las metas de §4 en sesiones de 20 minutos por nivel (fps, temperatura, la lógica nunca debajo de 60) |
| **F4 Se juega con el dedo** | Controles táctiles + editor + arte + vibración; F1/F2 táctiles; primer arranque | Arcade, Práctica y una sala online completas sólo con el dedo; prueba con 3-5 jugadores |
| **F5 Online y crossplay** | curl+TLS, Wi-Fi de baja latencia, segundo plano, repeticiones PC↔ARM, retraso con el costo del rollback, protocolo nuevo | 0 desync en ≥ 200 peleas cruzadas (1v1, tag, rey de la colina, 2v2; Wi-Fi y datos móviles) y rollback sin tirones en un celular medio |
| **F6 Beta** | Firma, actualizador, paquete de la release, guía para jugadores de Android, beta con probadores del Discord | una semana de beta sin cierres ni cuelgues sin explicar |
| **F7 Publicación** | Android y PC 1.5.0 juntas | con tu OK |

Lo más largo: F2 (Mali) y F5 (crossplay).

## 11. Cómo se prueba
- **Celulares reales por adb**: desde esta PC se instala, se abre, se corren peleas con guion (`mk9_input_script`) y se
  bajan logs y capturas. Hace falta al menos un celular conectado.
- **Emulador x86_64**: menús, instalación, online y actualizador (no sirve para medir rendimiento ni para Mali).
- **Detectores** (AddressSanitizer y ThreadSanitizer, en la versión de Linux, solos o en una sala de dos): lo que se
  escribe fuera de lugar y lo que dos hilos tocan sin orden. `docs/building.md`.
- **Granjas**: Firebase Test Lab ("Game Loop": corre una pelea con guion y devuelve logs y video, en celulares reales de
  varias GPUs; 5 corridas por día gratis), Samsung Remote Test Lab (Galaxy con Exynos/Xclipse, a mano, gratis).
- **Probadores del Discord**: build "Probador" con el botón de compartir logs.
- **Herramientas**: Perfetto (hilos y frecuencias), Android GPU Inspector, Arm Performance Studio, Snapdragon Profiler,
  simpleperf.

## 12. Riesgos
| Riesgo | Qué hacemos |
|---|---|
| Diferencias x86/ARM (NaN, flush-to-zero) rompen el crossplay | repeticiones cuadro a cuadro desde F1, normalizar la operación, resincronización como red |
| Drivers de Mali con errores (DEVICE_LOST, cierres al crear pipelines) | robustez, pipelines de a uno, `VK_EXT_device_fault`, lista de celulares con arreglos propios |
| Calor: el celular baja la frecuencia a los 10 minutos | API térmica + resolución dinámica + 30 de imagen; sesiones de prueba de 20 minutos |
| Un celular flojo no alcanza a re-simular | retraso automático con el costo medido |
| RAM (4 GB) y espacio (8 GB) | ISO en el lugar, presupuestos de texturas, ASTC en vez de descomprimir |
| Android cierra la app en segundo plano | el juego se detiene solo; lo que sigue, con una notificación (7.5); las reglas de 10/20 s |
| Romper la versión de PC sin querer | todo detrás de `REX_PLATFORM_ANDROID` o de CMake; pruebas de PC después de cada fase |
| Compilación pesada (160 MB de C++) con el disco lleno | liberar espacio en F0; compilar Android desde Windows con el NDK; no correr juegos mientras compila |

## 13. Lo que hace falta del usuario
1. Qué celulares hay a mano (modelos) y la depuración USB activada en al menos uno.
2. ~40 GB libres en C (u otro disco).
3. Atajos de especiales y fatalities en el online: sí, no, o "si la sala lo permite".
4. Piso: Mali-G52 y 3 GB de RAM como "experimental", o afuera.
5. Nombre del paquete e ícono del APK.
6. 3-5 probadores del Discord con celulares distintos (un Adreno barato, un Mali barato, un Samsung con Exynos).

## Fuentes
- Lista de ports de Xbox 360 a Android: https://droidports.com/platforms/xbox-360/
- DBZ3: Dragon Fury: https://github.com/dfdx047/DBZ3-Android (README, releases, docs/ESTADO.md)
- MGR: Zandatsu: https://github.com/dfdx047/Zandatsu (README, releases, docs/KNOWN_ISSUES.md)
- NieR Gestalt: https://github.com/KijenP/nier-gestalt-port
- Banjo N&B (Renut-Android): https://github.com/Innersargento/Renut-Android
- FableDroid: https://github.com/hardsilinder/FableDroid
- Unleashed Recomp Android: https://github.com/SansNope/UnleashedRecomp-Android (docs/GRAPHICS_DRIVERS.md)
- GTA V recomp: https://github.com/andrewnakas/gtav-recomp (docs/ANDROID_STATUS.md, docs/ARM64_NOTES_FOR_ANDROID.md)
- Dante's Inferno Android: https://github.com/vladector/Dantes-inferno-Android
- GTA IV Liberty Recomp Android: https://github.com/vaduur/LibertyRecompAndroid
- Forks del SDK: https://github.com/naubasurq/rexglue-sdk-android, https://github.com/GenryTheFox0/rexglue-android
- Turnip en Android (Collabora): https://www.collabora.com/news-and-blog/news-and-events/mesa-on-android-how-we-brought-turnip,-skiavk,-and-cuttlefish-to-ci.html
- Páginas de 16 KB: https://developer.android.com/guide/practices/page-sizes
- Punteros con tag: https://source.android.com/docs/security/test/tagged-pointers
- ADPF: https://developer.android.com/games/optimize/adpf
- Wi-Fi de baja latencia: https://source.android.com/docs/core/connect/wifi-low-latency
- Firebase Test Lab (cuotas): https://firebase.google.com/docs/test-lab/usage-quotas-pricing
- Samsung Remote Test Lab: https://developer.samsung.com/remote-test-lab
