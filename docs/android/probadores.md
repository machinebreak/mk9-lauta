# MK9 by Lauta para Android: guía

MK9 Online by Lauta en el celular: el mismo juego que en la PC, con botones en la pantalla, mandos y el mismo online.

## Qué hace falta

- **Android 10 o más nuevo, de 64 bits.** Casi todos los celulares de 2019 en adelante.
- **Una GPU con Vulkan 1.1.** La tienen casi todos desde 2018. No hace falta que lo averigües: el instalador mira la
  GPU, la memoria y el espacio de tu celular y te dice si puede **antes** de copiar nada.
- **4 GB de memoria RAM o más.** Con 3 GB el juego usa todo lo más liviano y va justo.
- **Tu copia de Mortal Kombat Komplete Edition de Xbox 360**, la europea, como imagen `.iso` (la misma que usás en la
  PC).
- **Espacio libre**: unos 8 GB para el juego, más los 7,5 GB de la ISO mientras se instala. Después podés borrarla.

## Instalar

1. Bajá el `.apk` de la página de la versión en GitHub y abrilo. Android pide permiso para instalar apps del navegador
   o del administrador de archivos: aceptalo para esa app.
2. Copiá la ISO al celular (por cable, desde la PC, a la carpeta Descargas por ejemplo). Tiene que ser el archivo
   `.iso`: si lo bajaste comprimido (`.zip`, `.rar`, `.7z`), descomprimilo antes. Si está en Drive o en otra nube,
   bajalo primero.
3. Abrí **MK9 by Lauta** y tocá **Elegir la ISO...**. Se revisa que sea la versión europea y se copian unos 7 GB. Tarda
   unos minutos y mientras tanto podés usar otra app: una notificación dice cuánto va. Si se corta, abrilo de nuevo y
   elegí la ISO otra vez.
4. La primera vez el juego baja solo a Kratos y los trajes de PS Vita (unos 110 MB: mejor con Wi-Fi) y arma los trajes
   con tus archivos, un minuto o menos, con una barra que dice cuánto falta. Después arranca, y las próximas veces abre
   directo.

Si ya lo tenés instalado, **Acerca de > Buscar ahora**, en el menú, encuentra la versión nueva y la instala sin perder
nada (Android pide confirmar).

## Si se cierra o se ve todo negro

1. **Dejá que lo intente de nuevo.** El juego anota hasta dónde llegó. Si lo que falló fue el driver gráfico del
   celular, se vuelve a abrir solo y esa vez dibuja de otra forma: tiene tres o cuatro, según la GPU, y se queda con la
   primera que anda. Si lo que faltó fue memoria, la próxima vez usa menos: cerrá las otras apps. Y si acababas de
   cambiar los gráficos, deshace ese cambio y te dice cuál era.
2. **Elegila a mano** si la imagen sale rota o parpadea: en el menú, Opciones > Gráficos > **Forma de dibujar**. Si no
   podés llegar al menú, tocá el ícono **MK9 logs** y después **Gráficos de fábrica**.
3. **Probá la GPU.** Tocá el ícono **MK9 logs** (aparece junto al del juego) y después **Probar la GPU**. No hace falta
   tener el juego instalado: dibuja unos minutos todo lo que usa el juego, lo compara con lo que dibuja una PC y al
   final te dice cómo salió, con un botón para mandarlo. Es lo que más ayuda a arreglar un celular donde no anda.
4. **Reparalo** si siempre se cierra en el mismo lugar (un escenario, un personaje, un video): **MK9 logs** > **Reparar
   el juego**. Mira todos los archivos por dentro, uno o dos minutos, y si alguno está dañado te pide la ISO y copia sólo
   ése. Tus partidas y tus opciones quedan como están. Si al arrancar falta algún archivo, el juego lo ofrece solo.

## La calidad

El juego elige la calidad según tu GPU y la va ajustando mientras jugás: si no llega a 60 cuadros por segundo baja la
resolución sola, hasta 360p, y si tampoco alcanza dibuja uno de cada dos cuadros. Lo que cede es la imagen, no la
velocidad de la pelea.
Se cambia en el menú, Opciones > Gráficos: de **Muy baja** (hasta 480p) a **Ultra** (hasta 1440p).

La primera vez que jugás en cada escenario el celular prepara sus gráficos durante la carga; puede salir "Preparando los
gráficos" antes de la pelea.

## Controles

- **Táctiles**: palanca a la izquierda; a la derecha 1-2-3-4 (golpe y patada, adelante y atrás), bloqueo, agarre,
  postura, X-Ray y pareja (tag). Arriba a la derecha la pausa y arriba a la izquierda el menú (si estás en una sala,
  abre en su página).
- **Las letras**: los menús del juego y las listas de golpes piden los botones de un mando (A, B, X, Y, START). Cada botón
  de la pantalla tiene su letra debajo: el 3 es la A (elegir), el 4 es la B (volver) y la pausa es START.
- **Mandos**: cualquier mando Bluetooth o USB (Xbox, PlayStation, 8BitDo y similares). Al tocar el mando, los botones
  de la pantalla se esconden; al tocar la pantalla, vuelven.
- **Acomodar los botones**: en el menú, Opciones > Controles > **Mover los botones**. Arrastrá cada botón a donde te
  quede cómodo; tocá uno y cambiá su tamaño con la barra de arriba. **Guardar** termina; **Restablecer** vuelve a la
  posición de fábrica. En la misma pestaña están el tamaño y la opacidad de todos juntos, la vibración y los nombres
  debajo de los botones.
- El menú (el online, el chat, tu perfil y las opciones) se usa con el dedo; el botón Atrás de Android lo cierra.
- **Escribir en la pelea**: en una sala, el botón del globito (arriba) abre un renglón con frases ya hechas y el
  teclado del celular, sin salir de la pelea.

## Online

El online es **el mismo que el de la PC**: las mismas salas, el mismo lobby y crossplay con Windows y Linux. Conviene
jugar con Wi-Fi; con datos móviles anda, pero el rollback se nota más.

Si salís un momento a otra app, la sala te espera hasta 15 minutos y una notificación te avisa quién entró. Una pelea
online no se puede pausar: sigue en silencio hasta que vuelvas.

## Cómo reportar

1. Tocá el ícono **MK9 logs** o, en el menú, **Acerca de > Mandar los logs**.
2. Elegí Discord (o WhatsApp, o el mail) y mandalos.
3. Escribí en el mensaje:
   - **el modelo del celular** (por ejemplo, Samsung Galaxy A54 o Redmi Note 12);
   - **qué pasó** (no abre, pantalla negra, se cerró en tal momento, gráficos rotos, lento);
   - **cómo anda**: los FPS en el menú y en una pelea (Opciones > Interfaz > Cuadros por segundo), y si se calienta.

Si **no pudiste instalarlo**, mandá los logs igual: el instalador anota qué celular es, qué archivo se eligió y qué
falló. Si el juego **se cerró solo**, los logs ya dicen por qué: un error, la memoria o porque no respondía.

Los logs dicen qué hizo el juego, el modelo del celular, la GPU y su driver. De las salas anotan el código, los apodos y
el principio de la dirección de internet de cada uno, nunca entera.

## Prueba de 20 minutos (rendimiento y calor)

1. Cargá el celular o dejalo con batería de sobra, y cerrá las otras apps.
2. Entrá a **Práctica** y elegí dos luchadores y un escenario: ahí el escenario no cambia y no hay que pasar de pelea.
3. Jugá **20 minutos** en ese escenario sin salir.
4. Mandá los logs con el modelo del celular y el escenario.

Cada minuto, los logs anotan una línea `[perf]` con la velocidad del juego y de la imagen (el promedio y el segundo
más lento), cuánto trabajaron el procesador y la GPU en cada cuadro, el estado térmico de Android (0 normal, 1 leve,
2 moderado, 3 severo: desde ahí Android baja la velocidad del celular) y la temperatura de la batería.

## Dónde no puede andar

- **Celulares de 32 bits** o con Android 9 o más viejo.
- **GPU sin Vulkan 1.1**: el instalador lo dice.
- En los más flojos (procesador de ocho núcleos A53, como los Helio P22, P35 y G25) puede abrir y verse bien, pero ir
  lento: el juego entero corre en uno o dos núcleos.
