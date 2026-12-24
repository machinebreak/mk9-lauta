# MK9 by Lauta para Android: guía de la beta

La versión para celulares de MK9 Online by Lauta, todavía en **beta de prueba**. Sirve para encontrar qué celulares la
corren bien, cuáles no y por qué. Cada reporte con logs ayuda a que la versión final ande en más celulares.

## Qué hace falta

- **Un celular con Android 10 o más nuevo y procesador de 64 bits** (arm64): casi todos los de 2019 en adelante.
- **Vulkan 1.1 con direcciones de búfer** (VK_KHR_buffer_device_address) en el driver de la GPU: la tienen los Mali
  desde el G72, los Xclipse, los PowerVR BXM, los Maleoon y los Snapdragon con Adreno 600 o más nuevo, con el sistema
  actualizado. No la tienen los Adreno 500 (Snapdragon 630, 636, 660, 835) ni los PowerVR GE8320 (Helio G25, G35, P35):
  en esos no puede andar. En un Adreno 600 con el driver viejo, el juego usa primero **Turnip**, el driver libre de Mesa
  que viene dentro del APK, y si no anda el del celular. Desde la beta 4 no hace falta averiguarlo antes: el instalador
  mira la GPU, la memoria y el espacio del celular y lo dice **antes** de copiar nada.
- **Tu copia de Mortal Kombat Komplete Edition de Xbox 360** como imagen `.iso` (la misma que usás en la PC).
- **Espacio libre**: unos 8 GB para el juego, más lo que ocupa la ISO mientras se instala (unos 7,5 GB). Después de
  instalar podés borrar la ISO.

## Instalar

1. Bajá el `.apk` de la página de la versión en GitHub (la beta para Android) y abrilo. Android pide permiso para
   instalar apps del navegador o del administrador de archivos: aceptalo para esa app.
2. Abrí **MK9 by Lauta**. La primera vez aparece el instalador. A la izquierda dice si el celular puede con el juego: la
   GPU, la memoria y el espacio libre, cada una con un tilde, un aviso o una cruz. Si la GPU tiene la cruz, no hace falta
   que sigas (se puede instalar igual, pero no va a arrancar).
3. Copiá la ISO al celular (por cable, desde la PC, a la carpeta Descargas por ejemplo). Tiene que ser el archivo `.iso`:
   si lo bajaste comprimido (`.zip`, `.rar`, `.7z`), descomprimilo antes. Si está en Drive o en otra nube, bajalo primero.
4. En el juego tocá **Elegir la ISO...** y buscala. Se revisa que sea la versión europea y se copian ~7 GB a la carpeta
   del juego. Tarda unos minutos y mientras tanto podés usar otra app: una notificación dice cuánto va. Si se corta,
   abrilo de nuevo y elegí la ISO otra vez: lo que había quedado a medias se borra solo.
5. Listo: el juego arranca. Las próximas veces abre directo.

Si ya tenés el juego instalado y sale una beta nueva, el menú (el botón de arriba a la izquierda) la encuentra en
**Acerca de > Buscar ahora** y la instala sin perder nada (Android pide confirmar).

## Controles

- **Táctiles**: palanca a la izquierda; a la derecha 1-2-3-4 (golpe y patada, adelante y atrás), bloqueo, agarre,
  postura, X-Ray y pareja (tag). Arriba a la derecha la pausa y arriba a la izquierda el menú (si estás en una sala, abre en su página).
- **Mandos**: cualquier mando Bluetooth o USB (Xbox, PlayStation, 8BitDo y similares). Al tocar el mando, los botones
  de la pantalla se esconden; al tocar la pantalla, vuelven.
- **Acomodar los botones**: en el menú, Opciones > Controles > **Mover los botones**. Arrastrá cada botón a donde te quede cómodo;
  tocá uno y cambiá su tamaño con la barra de arriba. **Guardar** termina; **Restablecer** vuelve a la posición de fábrica.
  En la misma pestaña están el tamaño y la opacidad de todos juntos, la vibración y los nombres debajo de los botones.
- El menú (el online, el chat, tu perfil y las opciones) se usa con el dedo; el botón Atrás de Android lo cierra.
- **Escribir en la pelea**: en una sala, el botón del globito (arriba) abre un renglón con frases ya hechas y el
  teclado del celular, sin salir de la pelea.

## Online

El online es **el mismo que el de la PC**: las mismas salas, el mismo lobby y crossplay con Windows y Linux. Conviene
jugar con Wi-Fi; con datos móviles anda, pero el rollback se nota más.

## Cómo reportar

1. Tocá el ícono **MK9 logs** (aparece junto al del juego) o, en el menú, **Acerca de > Mandar los logs**.
2. Elegí Discord (o WhatsApp, o el mail) y mandalos al canal de la beta.
3. Escribí en el mensaje:
   - **el modelo del celular** (por ejemplo, Samsung Galaxy A54 o Redmi Note 12);
   - **qué pasó** (no abre, pantalla negra, se cerró en tal momento, gráficos rotos, lento);
   - **cómo anda**: los FPS en el menú y en una pelea (Opciones > Interfaz > Cuadros por segundo), y si se calienta.

Si el juego **se cerró solo**, abrilo de nuevo: en el menú sale un aviso con el botón **Mandar los logs** (en Android
11 o más nuevo). Esos logs ya dicen por qué Android lo cerró: un error, la memoria o porque no respondía.

Si **no pudiste instalarlo**, mandá los logs igual, con el ícono **MK9 logs**: el instalador anota en `mk9_install.log`
qué celular es, qué archivo se eligió y qué falló.

Los logs no tienen datos personales: dicen qué hizo el juego, el modelo de la GPU y su driver.

## Prueba de 20 minutos (rendimiento y calor)

Sirve para saber si un celular aguanta: el juego tiene que ir siempre a 60 cuadros por segundo (la lógica), la imagen
a 60 en gama media y alta (30 o más en gama baja) y sin que el calor lo frene.

1. Cargá el celular o dejalo con batería de sobra, y cerrá las otras apps.
2. Entrá a **Práctica** y elegí dos luchadores y un escenario: ahí el escenario no cambia y no hay que pasar de pelea.
   Si en las opciones del rival hay una forma de que pelee solo, activala; si no, peleá vos un rato largo.
3. Seguí **20 minutos** en ese escenario sin salir.
4. Mandá los logs (ícono **MK9 logs**) con el modelo del celular y el escenario.

Cada minuto, los logs anotan una línea `[perf]` con la velocidad del juego y de la imagen (el promedio y el segundo
más lento), qué parte de los cuadros se dibujó, cuánto trabajó el procesador en cada cuadro, el estado térmico de Android
(0 normal, 1 leve, 2 moderado, 3 severo: desde ahí Android baja la velocidad del celular) y la temperatura de la batería.
Con un escenario ya ayuda; con varios, mejor.

## Qué probar además

- **Una llamada, o ir a otra app, en plena pelea**: el juego se tiene que callar y, al volver, estar en su menú de pausa
  con el sonido andando.
- **Mandar el código de la sala por WhatsApp**: la sala sigue abierta y una notificación avisa cuando entra tu rival.
- **Conectar o sacar los auriculares** (con cable o Bluetooth) mientras jugás: el sonido tiene que seguir.
- **Apagar la pantalla un rato** y volver.

## Lo que se sabe hasta ahora

- Probado en el emulador de Android (gráficos de PC): instala, juega Arcade y Práctica con el dedo, entra a salas
  online contra la PC con rollback.
- **No probado todavía en celulares reales**: para eso es esta beta.
- **Memoria**: los Mali, los PowerVR, los Xclipse y varios Adreno 600 (610, 618, 660) no leen las texturas comprimidas
  del juego. Hasta la beta 3 se descomprimían y ocupaban entre cuatro y ocho veces más, y a un celular con poca memoria
  Android le podía cerrar el juego. Desde la beta 4 se pasan a ASTC, que sí leen. Si alguna textura se ve mal, los
  logs dicen cómo se cargan.
- **Batería y calor**: desde la beta 4 cada cuadro mueve menos de la mitad de memoria que antes, con la misma imagen. Y
  las betas 1 a 3 tenían un núcleo del procesador ocupado todo el tiempo sin hacer nada (un error de SDL, arreglado).
- **Salir del juego un momento**: desde la beta 4, al ir a otra app el juego se pausa, se calla y casi no gasta. Antes
  seguía andando y sonando de fondo. Una sala abierta sigue abierta hasta 15 minutos (antes, al que entraba nadie le
  contestaba); la primera vez Android pide permiso para las notificaciones. Una pelea online no se puede pausar: sigue en
  silencio hasta que vuelvas.
- **Cierres al abrir y con el sonido**: desde la beta 4 están los arreglos de SDL (la ventana, el sonido y los mandos)
  para un cierre al arrancar en algunos Mali y otro cuando Android corta el sonido.
- **Primeras peleas**: desde la beta 4 el celular prepara los gráficos de cada escenario y luchador durante las cargas;
  la primera vez puede salir "Preparando los gráficos" antes de la pelea.
- **Las GPU de cada celular**: las betas 1 a 3 le pedían a Vulkan cosas que la mayoría de los celulares no tiene, y
  según el driver el juego no abría, se cerraba o dibujaba mal. Desde la beta 4 usa lo que cada GPU tiene. Está
  revisado en una PC que se hace pasar por esos celulares (Mali-G52, G57, G76 y G720, Adreno 610, 618, 650 y 740,
  Xclipse, PowerVR, Maleoon), no en los celulares: falta que alguien lo pruebe en el suyo.
- **Snapdragon y Turnip**: con un driver viejo del Adreno 600 (sin enteros de 64 bits en los shaders), el juego arranca
  con Turnip. Se puede elegir a mano en el menú, Opciones > Gráficos > Driver de la GPU (Automático, El del celular o
  Turnip; se aplica al reiniciar). Si Turnip no llega a arrancar dos veces seguidas, el juego vuelve al driver del
  sistema.
- **Sonido**: desde la beta 4 sale siempre en estéreo; antes se le daban al celular los seis canales del juego, y en
  algunos podían faltar las voces o todo el sonido.
- **Instalador**: en las betas 1 a 3, si la copia se cortaba cerca del final, lo que quedaba a medias ocupaba el lugar y
  el instalador decía siempre que no había espacio. Desde la beta 4 lo borra solo.
- **Toques cortos**: cuando el juego se trababa un momento, un toque rápido podía no llegarle. Desde la beta 4 cada toque
  cuenta hasta que el juego lo lee.
- **Online**: las barras de vida y los retratos parpadeaban cuando la conexión andaba mal, y con algunas conexiones el
  lobby se cortaba cada 20 o 30 segundos y la sala desaparecía de la lista. Arreglados en la beta 4.
- **Cámara, tabletas y plegables**: desde la beta 4, si la cámara tapa un botón o el menú, se corren lo justo. En una
  tableta o un plegable abierto los botones ya no crecen con la pantalla: van en las esquinas, al tamaño de un celular.
  Está visto en el emulador con pantallas de 720, 1080 y 1440 líneas, una tableta y un plegable.
- **Calidad automática**: la primera vez se elige según la GPU. Los de gama alta (Snapdragon 865 / 888 / 8 Gen 1 y más
  nuevos, Dimensity 9000, Exynos 2200 y más nuevos) arrancan en Consola (720p); los de gama media en Baja (480p); los
  demás en Muy baja: 480p y, si no llega a 60, se dibuja uno de cada dos cuadros (el juego sigue a 60). Se cambia en
  el menú, Opciones > Gráficos.
- **Reportes de las primeras betas**: un Snapdragon 732G (Adreno 618, Vulkan 1.1.128) se cerraba después de bajar los
  trajes de Vita: el juego pedía Vulkan 1.2 y se cerraba sin avisar. Desde la beta 2 usa Turnip y, si un celular no
  puede, lo dice en pantalla. Un Helio G95 (Mali-G76) no abría: su GPU no tiene dos de las cosas que el juego pedía
  hasta la beta 3.
- El rendimiento en gama baja y media está por medirse: los FPS de cada reporte son los que van a decidir las calidades
  automáticas de la versión final.
