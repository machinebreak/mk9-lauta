# MK9 by Lauta para Android: guía de la beta

La versión para celulares de MK9 Online by Lauta, todavía en **beta de prueba**. Sirve para encontrar qué celulares la
corren bien, cuáles no y por qué. Cada reporte con logs ayuda a que la versión final ande en más celulares.

## Qué hace falta

- **Un celular con Android 10 o más nuevo y procesador de 64 bits** (arm64): casi todos los de 2019 en adelante.
- **Vulkan 1.2** con su driver. La mayoría de los Snapdragon (Adreno 600 y 700), Exynos (Mali y Xclipse), MediaTek
  Dimensity y Helio G (Mali-G57, G68, G77, G610, G710 y más nuevos) lo tienen con el sistema actualizado. Si el celular
  no puede, el juego lo dice al abrir y deja el detalle en los logs.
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

Si ya tenés el juego instalado y sale una beta nueva, **F2 > Acerca de > Buscar ahora** la encuentra y la instala sin
perder nada (Android pide confirmar).

## Controles

- **Táctiles**: palanca a la izquierda; a la derecha 1-2-3-4 (golpe y patada, adelante y atrás), bloqueo, agarre,
  postura, X-Ray y pareja (tag). Arriba a la derecha la pausa y arriba a la izquierda el menú de opciones.
- **Mandos**: cualquier mando Bluetooth o USB (Xbox, PlayStation, 8BitDo y similares). Al tocar el mando, los botones
  de la pantalla se esconden; al tocar la pantalla, vuelven.
- Los menús de opciones (F1 online y F2 opciones en la PC) se usan con el dedo.

## Online

El online es **el mismo que el de la PC**: las mismas salas, el mismo lobby y crossplay con Windows y Linux. Conviene
jugar con Wi-Fi; con datos móviles anda, pero el rollback se nota más.

## Cómo reportar

1. Tocá el ícono **MK9 logs** (aparece junto al del juego) o **F2 > Acerca de > Mandar los logs**.
2. Elegí Discord (o WhatsApp, o el mail) y mandalos al canal de la beta.
3. Escribí en el mensaje:
   - **el modelo del celular** (por ejemplo, Samsung Galaxy A54 o Redmi Note 12);
   - **qué pasó** (no abre, pantalla negra, se cerró en tal momento, gráficos rotos, lento);
   - **cómo anda**: los FPS en el menú y en una pelea (F2 > Pantalla e idioma > Mostrar los FPS), y si se calienta.

Los logs no tienen datos personales: dicen qué hizo el juego, el modelo de la GPU y su driver.

## Lo que se sabe hasta ahora

- Probado en el emulador de Android (gráficos de PC): instala, juega Arcade y Práctica con el dedo, entra a salas
  online contra la PC con rollback.
- **No probado todavía en celulares reales**: para eso es esta beta.
- **Mali y PowerVR**: no leen las texturas comprimidas del juego; esta beta las descomprime en el procesador (usa más
  memoria). Si un Mali muestra algo mal, los logs dicen qué.
- **Algunos Adreno 600** con el driver de fábrica no tienen enteros de 64 bits en los shaders: unos pocos efectos
  pueden no verse.
- El rendimiento en gama baja y media está por medirse: los FPS de cada reporte son los que van a decidir las calidades
  automáticas de la versión final.
