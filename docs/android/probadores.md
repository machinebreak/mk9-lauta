# MK9 by Lauta para Android: guía de la beta

La versión para celulares de MK9 Online by Lauta, todavía en **beta de prueba**. Sirve para encontrar qué celulares la
corren bien, cuáles no y por qué. Cada reporte con logs ayuda a que la versión final ande en más celulares.

## Qué hace falta

- **Un celular con Android 10 o más nuevo y procesador de 64 bits** (arm64): casi todos los de 2019 en adelante.
- **Vulkan con direcciones de búfer** (VK_KHR_buffer_device_address) en el driver de la GPU: alcanza con Vulkan 1.1 si
  tiene esa extensión. La mayoría de los Exynos (Mali y Xclipse), MediaTek Dimensity y Helio G (Mali-G57, G68, G77,
  G610, G710 y más nuevos) la tienen con el sistema actualizado. En los **Snapdragon** (Adreno 600 y 700) cuyo driver
  no alcanza, el juego usa solo **Turnip**, el driver libre de Mesa que viene dentro del APK. Si el celular no puede de
  ninguna forma, el juego lo dice al abrir y deja el detalle en los logs.
- **Tu copia de Mortal Kombat Komplete Edition de Xbox 360** como imagen `.iso` (la misma que usás en la PC).
- **Espacio libre**: unos 8 GB para el juego, más lo que ocupa la ISO mientras se instala (unos 7,5 GB). Después de
  instalar podés borrar la ISO.

## Instalar

1. Bajá el `.apk` de la página de la versión en GitHub (la beta para Android) y abrilo. Android pide permiso para
   instalar apps del navegador o del administrador de archivos: aceptalo para esa app.
2. Copiá la ISO al celular (por cable, desde la PC, a la carpeta Descargas por ejemplo).
3. Abrí **MK9 by Lauta**. La primera vez aparece el instalador: tocá **Elegir la ISO...** y buscala. Se revisa que sea
   la versión correcta y se copian ~7 GB a la carpeta del juego (tarda unos minutos; no cierres la app).
4. Listo: el juego arranca. Las próximas veces abre directo.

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
más lento), qué parte de los cuadros se dibujó, el estado térmico de Android (0 normal, 1 leve, 2 moderado, 3 severo:
desde ahí Android baja la velocidad del celular) y la temperatura de la batería. Con un escenario ya ayuda; con varios,
mejor.

## Lo que se sabe hasta ahora

- Probado en el emulador de Android (gráficos de PC): instala, juega Arcade y Práctica con el dedo, entra a salas
  online contra la PC con rollback.
- **No probado todavía en celulares reales**: para eso es esta beta.
- **Mali y PowerVR**: no leen las texturas comprimidas del juego; esta beta las descomprime en el procesador (usa más
  memoria). Si un Mali muestra algo mal, los logs dicen qué.
- **Snapdragon y Turnip**: si el driver de fábrica del Adreno no alcanza (Vulkan 1.1 viejo, o sin enteros de 64 bits
  en los shaders, como casi todos los Adreno 600), el juego arranca con Turnip. Se puede elegir a mano en F2 >
  Gráficos > Driver de la GPU (Automático, El del celular o Turnip; se aplica al reiniciar). Si Turnip no llega a
  arrancar dos veces seguidas, el juego vuelve al driver del sistema.
- **Calidad automática**: la primera vez se elige según la GPU. Los de gama alta (Snapdragon 865 / 888 / 8 Gen 1 y más
  nuevos, Dimensity 9000, Exynos 2200 y más nuevos) arrancan en Consola (720p); los de gama media en Baja (480p); los
  demás en Muy baja: 480p y, si no llega a 60, se dibuja uno de cada dos cuadros (el juego sigue a 60). Se cambia en
  F2 > Gráficos.
- **Reportes de la beta 1**: un Snapdragon 732G (Adreno 618, Vulkan 1.1.128) se cerraba después de bajar los trajes de
  Vita: el juego pedía Vulkan 1.2 y se cerraba sin avisar. Desde la beta 2 usa Turnip y, si un celular no puede, lo
  dice en pantalla. Un Helio G95 (Mali-G76) no abría: hacen falta sus logs para saber por qué.
- El rendimiento en gama baja y media está por medirse: los FPS de cada reporte son los que van a decidir las calidades
  automáticas de la versión final.
