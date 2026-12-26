// mk9-lauta (2026-11-17): the texts of the windows besides the online ones, in English and Portuguese (i18n.cpp
// includes this file in its table): F2, the first start's installer, the updater, Kratos' download, the game's
// messages (a damaged file, the graphics API, the close question), the keys' and the moves' names. The Spanish text
// is the key: it is the one in the sources, exactly (escapes and all).

      // --- F2: the window and its tabs
      {"Gráficos", {"Graphics", "Gráficos"}},
      {"Controles", {"Controls", "Controles"}},
      {"Pantalla e idioma", {"Display and language", "Tela e idioma"}},
      {"Acerca de", {"About", "Sobre"}},
      {"No se pudo guardar en mk9.toml", {"Could not save to mk9.toml", "Não foi possível salvar no mk9.toml"}},
      {"Calidad {}", {"Quality {}", "Qualidade {}"}},
      {"Para equipos muy modestos (netbooks, celulares de gama baja, 4 GB de RAM): 480p, todo como en la consola y, si no "
       "llega a 60, se dibuja uno de cada dos cuadros (el juego sigue a su velocidad).",
       {"For very modest machines (netbooks, low-end phones, 4 GB of RAM): 480p, everything as on the console and, if it "
        "cannot reach 60, one of every two frames is drawn (the game keeps its speed).",
        "Para aparelhos bem modestos (netbooks, celulares de entrada, 4 GB de RAM): 480p, tudo como no console e, se não "
        "chegar a 60, se desenha um a cada dois quadros (o jogo segue na sua velocidade)."}},
      // (a phone's)
      {"Para celulares de gama baja o con 4 GB de RAM: hasta 480p, con todo lo más liviano.",
       {"For low-end phones or those with 4 GB of RAM: up to 480p, with everything at its lightest.",
        "Para celulares de entrada ou com 4 GB de RAM: até 480p, com tudo no mais leve."}},
      {"Para celulares de gama media: hasta 540p, con las sombras y los efectos de la consola.",
       {"For mid-range phones: up to 540p, with the console's shadows and effects.",
        "Para celulares intermediários: até 540p, com as sombras e os efeitos do console."}},
      {"Para celulares de gama alta: hasta 720p, como en la Xbox 360.",
       {"For high-end phones: up to 720p, as on the Xbox 360.",
        "Para celulares de ponta: até 720p, como no Xbox 360."}},
      {"Para los celulares más potentes: hasta 1080p, sombras nítidas, texturas filtradas. Calienta más y gasta más "
       "batería.",
       {"For the most powerful phones: up to 1080p, sharp shadows, filtered textures. It runs hotter and uses more battery.",
        "Para os celulares mais potentes: até 1080p, sombras nítidas, texturas filtradas. Esquenta mais e gasta mais "
        "bateria."}},
      {"Hasta 1440p y todo al máximo: calienta mucho y gasta mucha batería.",
       {"Up to 1440p and everything at its highest: it runs very hot and uses a lot of battery.",
        "Até 1440p e tudo no máximo: esquenta muito e gasta muita bateria."}},
      {"Para equipos con poca placa de video: 480p, sombras y efectos como en la consola.",
       {"For machines with weak graphics: 480p, shadows and effects as on the console.",
        "Para aparelhos com vídeo fraco: 480p, sombras e efeitos como no console."}},

      // --- F2 > Gráficos
      {"Resolución interna", {"Internal resolution", "Resolução interna"}},
      {"480p (la más liviana)", {"480p (the lightest)", "480p (a mais leve)"}},
      {"360p (la más liviana)", {"360p (the lightest)", "360p (a mais leve)"}},
      {"720p (la de la consola)", {"720p (the console's)", "720p (a do console)"}},
      {"La resolución más alta a la que se dibuja el juego. Con la resolución dinámica baja sola cuando hace falta.",
       {"The highest resolution the game is drawn at. With the dynamic resolution it goes down by itself when needed.",
        "A resolução mais alta em que o jogo é desenhado. Com a resolução dinâmica ela baixa sozinha quando precisa."}},
      {"La resolución a la que se dibuja el juego. Bajarla es lo que más ayuda si no llega a 60.",
       {"The resolution the game is drawn at. Lowering it helps the most when it cannot reach 60.",
        "A resolução em que o jogo é desenhado. Baixá-la é o que mais ajuda quando não chega a 60."}},
      {"Sombras", {"Shadows", "Sombras"}},
      {"Según la resolución", {"By the resolution", "Conforme a resolução"}},
      {"Consola (1x)", {"Console (1x)", "Console (1x)"}},
      {"Nítidas (2x)", {"Sharp (2x)", "Nítidas (2x)"}},
      {"Muy nítidas (3x)", {"Very sharp (3x)", "Muito nítidas (3x)"}},
      {"Máximas (4x)", {"Maximum (4x)", "Máximas (4x)"}},
      {"La resolución de las sombras. \"Consola\" es la más liviana.",
       {"The shadows' resolution. \"Console\" is the lightest.", "A resolução das sombras. \"Console\" é a mais leve."}},
      {"Oclusión ambiental", {"Ambient occlusion", "Oclusão ambiente"}},
      {"Media resolución (consola)", {"Half resolution (console)", "Meia resolução (console)"}},
      {"Resolución completa", {"Full resolution", "Resolução completa"}},
      {"Las sombras de contacto entre objetos.",
       {"The contact shadows between objects.", "As sombras de contato entre objetos."}},
      {"Filtrado de texturas", {"Texture filtering", "Filtragem de texturas"}},
      {"El del juego", {"The game's", "O do jogo"}},
      {"Texturas más nítidas vistas de costado (el piso). Cuesta poco.",
       {"Sharper textures seen at an angle (the floor). It costs little.",
        "Texturas mais nítidas vistas de lado (o chão). Custa pouco."}},
      {"Brillos y desenfoque", {"Glow and blur", "Brilho e desfoque"}},
      {"Como en la consola", {"As on the console", "Como no console"}},
      {"Más precisos", {"More precise", "Mais precisos"}},
      {"La precisión del brillo (bloom), la profundidad de campo y la oclusión ambiental.",
       {"The precision of the glow (bloom), the depth of field and the ambient occlusion.",
        "A precisão do brilho (bloom), da profundidade de campo e da oclusão ambiente."}},
      {"Cuadros dibujados", {"Frames drawn", "Quadros desenhados"}},
      {"Todos (60 por segundo)", {"All (60 a second)", "Todos (60 por segundo)"}},
      {"Automático (la mitad si no llega)",
       {"Automatic (half if it cannot keep up)", "Automático (a metade se não der conta)"}},
      {"Uno de cada dos (30 por segundo)", {"One of every two (30 a second)", "Um a cada dois (30 por segundo)"}},
      {"Con poca placa de video: el juego sigue a su velocidad (la pelea a 60 cuadros por segundo) y se dibuja uno de "
       "cada dos, la mitad de trabajo para la placa. \"Automático\" lo hace sólo mientras no llega a 60.",
       {"With a weak graphics card: the game keeps its speed (the fight at 60 frames a second) and one of every two "
        "frames is drawn, half the work for the card. \"Automatic\" does it only while it cannot reach 60.",
        "Com placa de vídeo fraca: o jogo segue na sua velocidade (a luta a 60 quadros por segundo) e se desenha um a "
        "cada dois, metade do trabalho para a placa. \"Automático\" faz isso só enquanto não chega a 60."}},
      {"Sincronización vertical", {"Vertical sync", "Sincronização vertical"}},
      {"Activada (sin cortes de imagen)", {"On (no tearing)", "Ligada (sem cortes na imagem)"}},
      {"Desactivada", {"Off", "Desligada"}},
      {"Activada, la imagen no se corta. Desactivada puede bajar un poco la latencia en monitores de más de 60 Hz.",
       {"On, the picture does not tear. Off can lower the latency a little on monitors above 60 Hz.",
        "Ligada, a imagem não corta. Desligada pode baixar um pouco a latência em monitores de mais de 60 Hz."}},
      {"Resolución dinámica", {"Dynamic resolution", "Resolução dinâmica"}},
      {"Apagada", {"Off", "Desligada"}},
      {"Activada", {"On", "Ligada"}},
      {"Para que la pelea vaya siempre a 60: si el celular no llega a dibujarla, baja la resolución (hasta 360p) y la "
       "vuelve a subir cuando puede; nunca pasa de la que elegiste arriba.",
       {"To keep the fight at 60: when the phone cannot draw it in time, the resolution goes down (to 360p at the lowest) "
        "and back up when it can; it never goes above the one you chose above.",
        "Para a luta ficar sempre em 60: se o celular não consegue desenhá-la a tempo, a resolução baixa (até 360p) e volta "
        "a subir quando dá; nunca passa da que você escolheu acima."}},
      {"Si el juego no llega a 60 (un X-Ray, muchos efectos), baja la resolución interna un escalón (1080p, 720p, 480p) y "
       "la vuelve a subir cuando sobra tiempo; nunca pasa de la que elegiste arriba.",
       {"If the game cannot reach 60 (an X-Ray, many effects), it lowers the internal resolution one step (1080p, 720p, "
        "480p) and raises it again when there is time to spare; it never goes above the one you chose above.",
        "Se o jogo não chegar a 60 (um X-Ray, muitos efeitos), baixa a resolução interna um degrau (1080p, 720p, 480p) e "
        "volta a subir quando sobra tempo; nunca passa da que você escolheu acima."}},
      {"Ahorro de memoria", {"Memory saving", "Economia de memória"}},
      {"Apagado", {"Off", "Desligado"}},
      {"Activado (con 4-6 GB de RAM)", {"On (with 4-6 GB of RAM)", "Ligado (com 4-6 GB de RAM)"}},
      {"Suelta las texturas que no se usan y guarda menos copias: menos memoria a cambio de volver a armarlas cuando "
       "hacen falta. Se activa solo con 6 GB o menos.",
       {"Drops the textures not in use and keeps fewer copies: less memory in exchange for building them again when "
        "they are needed. It turns on by itself with 6 GB or less.",
        "Libera as texturas que não estão em uso e guarda menos cópias: menos memória em troca de montá-las de novo "
        "quando forem necessárias. Liga sozinho com 6 GB ou menos."}},
      {"Apagado (el del juego)", {"Off (the game's)", "Desligado (o do jogo)"}},
      {"Placa de video", {"Graphics card", "Placa de vídeo"}},
      {"Automática usa la que tiene más memoria (en una notebook, la dedicada). Se aplica al volver a abrir el juego.",
       {"Automatic uses the one with the most memory (on a laptop, the dedicated one). Applies when the game is opened "
        "again.",
        "Automática usa a que tem mais memória (num notebook, a dedicada). Vale ao abrir o jogo de novo."}},
      {"Automática", {"Automatic", "Automática"}},
      {"Automático", {"Automatic", "Automático"}},

      // --- F2 > Pantalla e idioma
      {"Pantalla", {"Display", "Tela"}},
      {"Pantalla completa", {"Fullscreen", "Tela cheia"}},
      {"Ventana", {"Window", "Janela"}},
      {"F11 o Alt+Enter cambian entre pantalla completa y ventana en cualquier momento.",
       {"F11 or Alt+Enter switch between fullscreen and window at any time.",
        "F11 ou Alt+Enter alternam entre tela cheia e janela a qualquer momento."}},
      {"DirectX 11 (placas o drivers viejos)", {"DirectX 11 (old cards or drivers)", "DirectX 11 (placas ou drivers antigos)"}},
      {"Si el juego anda mal o se ve raro con una, probá otra (algunas placas y drivers van mejor con Vulkan). DirectX "
       "11 es para placas o drivers viejos donde las otras no arrancan o se cierran. Se aplica al volver a abrir el "
       "juego.",
       {"If the game runs badly or looks wrong with one, try another (some cards and drivers do better with Vulkan). "
        "DirectX 11 is for old cards or drivers where the others do not start or close. Applies when the game is "
        "opened again.",
        "Se o jogo roda mal ou fica estranho com uma, teste outra (algumas placas e drivers vão melhor com Vulkan). "
        "DirectX 11 é para placas ou drivers antigos onde as outras não iniciam ou fecham. Vale ao abrir o jogo de "
        "novo."}},
      {"Automático (según la pantalla)", {"Automatic (by the screen)", "Automático (conforme a tela)"}},
      {"El tamaño del texto de estas ventanas. Automático lo agranda en pantallas de más de 1080 líneas (1440p, 4K) y "
       "sigue la escala de Windows (125 %, 150 %).",
       {"The text size of these windows. Automatic makes it bigger on screens above 1080 lines (1440p, 4K) and follows "
        "Windows' scale (125 %, 150 %).",
        "O tamanho do texto destas janelas. Automático o aumenta em telas de mais de 1080 linhas (1440p, 4K) e segue a "
        "escala do Windows (125 %, 150 %)."}},
      {"El tamaño del texto de estas ventanas. Automático lo agranda en pantallas de más de 1080 líneas (1440p, 4K) y "
       "sigue la escala del escritorio (125 %, 150 %).",
       {"The text size of these windows. Automatic makes it bigger on screens above 1080 lines (1440p, 4K) and follows "
        "the desktop's scale (125 %, 150 %).",
        "O tamanho do texto destas janelas. Automático o aumenta em telas de mais de 1080 linhas (1440p, 4K) e segue a "
        "escala da área de trabalho (125 %, 150 %)."}},
      {"El tamaño del texto de estos menús. Automático: según el tamaño y la forma de la pantalla.",
       {"The text size of these menus. Automatic: by the screen's size and shape.",
        "O tamanho do texto destes menus. Automático: conforme o tamanho e a forma da tela."}},
      {"Mostrar", {"Show", "Mostrar"}},
      {"Idioma del juego", {"Game language", "Idioma do jogo"}},
      {"Logos al iniciar", {"Startup logos", "Logos ao iniciar"}},
      {"Cinemáticas", {"Cutscenes", "Cinemáticas"}},
      {"Sonido", {"Sound", "Som"}},
      {"Reiniciar la posición en Práctica (BACK)", {"Practice's position reset (BACK)", "Reiniciar a posição no Treino (BACK)"}},
      {"Al medio (como el juego)", {"In the middle (as the game does)", "No meio (como o jogo)"}},
      {"Esquina izquierda (vos contra la pared)", {"Left corner (you against the wall)", "Canto esquerdo (você contra a parede)"}},
      {"Esquina derecha (el rival contra la pared)", {"Right corner (the opponent against the wall)",
                                                      "Canto direito (o rival contra a parede)"}},
      {"Dónde quedan los dos al apretar BACK en Práctica. BACK + izquierda o derecha elige esa esquina para ese "
       "reinicio, sin cambiar esta opción.",
       {"Where both fighters end up when you press BACK in Practice. BACK + left or right picks that corner for that "
        "reset, without changing this option.",
        "Onde os dois ficam ao apertar BACK no Treino. BACK + esquerda ou direita escolhe esse canto para esse reinício, "
        "sem mudar esta opção."}},
      {"Tu luchador mientras grabás al rival", {"Your fighter while you record the opponent",
                                                "Seu lutador enquanto você grava o rival"}},
      {"Quieto", {"Stands still", "Parado"}},
      {"Se cubre de pie", {"Blocks standing", "Defende em pé"}},
      {"Se cubre agachado", {"Blocks crouching", "Defende agachado"}},
      {"Las presiones del rival siguen distinto si te pegan o si las cubrís: grabalas contra lo que quieras practicar. "
       "En Práctica también cambia con F8.",
       {"The opponent's pressure goes on differently when it hits you and when you block it: record it against what "
        "you want to practice. In Practice, F8 changes it too.",
        "As pressões do rival continuam diferente se acertam ou se você defende: grave contra o que quiser praticar. "
        "No Treino, F8 também muda."}},
      {"Dos jugadores en el mismo teclado", {"Two players on the same keyboard", "Dois jogadores no mesmo teclado"}},
      {"Dos jugadores en el teclado", {"Two players on the keyboard", "Dois jogadores no teclado"}},
      {"Un jugador en el teclado", {"One player on the keyboard", "Um jogador no teclado"}},
      {"{} del otro jugador", {"the other player's {}", "{} do outro jogador"}},
      {"Una tecla es de un solo jugador: si la elegís para uno, se la saco al otro. Algunos teclados no registran "
       "muchas teclas apretadas a la vez.",
       {"A key belongs to one player only: choosing it for one takes it from the other. Some keyboards don't register "
        "many keys pressed at once.",
        "Uma tecla é de um só jogador: se você a escolhe para um, ela sai do outro. Alguns teclados não registram "
        "muitas teclas apertadas ao mesmo tempo."}},
      {"Automático (según la placa de sonido)", {"Automatic (as the sound device says)",
                                                 "Automático (conforme a placa de som)"}},
      {"Estéreo (parlantes o auriculares)", {"Stereo (speakers or headphones)", "Estéreo (alto-falantes ou fones)"}},
      {"Si no se escuchan el locutor ni las presentaciones de los personajes, o las voces suenan bajas, elegí "
       "Estéreo: el sistema dice tener parlantes 5.1 o 7.1 y el juego manda las voces al parlante del centro. Se aplica al "
       "volver a abrir el juego.",
       {"If the announcer and the fighters' introductions can't be heard, or the voices sound low, choose Stereo: "
        "the system says it has 5.1 or 7.1 speakers and the game sends the voices to the center speaker. Applies when the "
        "game is opened again.",
        "Se o locutor e as apresentações dos personagens não são ouvidos, ou as vozes soam baixas, escolha Estéreo: "
        "o sistema diz ter alto-falantes 5.1 ou 7.1 e o jogo manda as vozes para o alto-falante central. Vale ao abrir o "
        "jogo de novo."}},
      {"Videos de las cinemáticas", {"Cutscene videos", "Vídeos das cinemáticas"}},
      {"Los .bik si están (HD)", {"The .bik files if present (HD)", "Os .bik se existirem (HD)"}},
      {"Los del juego", {"The game's own", "Os do jogo"}},
      {"Si copiaste en la carpeta Movies del juego los .bik de la versión de PC (por ejemplo el mod de videos HQ "
       "sacados de PS3), las cinemáticas se ven con esos; el sonido sigue siendo el del juego.",
       {"If you copied the PC version's .bik files into the game's Movies folder (e.g. the HQ videos mod taken from "
        "the PS3), the cutscenes show those; the sound is still the game's.",
        "Se você copiou os .bik da versão de PC para a pasta Movies do jogo (por exemplo o mod de vídeos HQ tirados "
        "do PS3), as cinemáticas usam esses; o som continua sendo o do jogo."}},
      {"Se saltean con START o A", {"Skipped with START or A", "Pular com START ou A"}},
      {"Como el original", {"As the original", "Como o original"}},
      {"Las del Modo Historia: START o A las saltean, también la primera vez (el original no deja).",
       {"Story Mode's: START or A skips them, the first time too (the original does not let you).",
        "As do Modo História: START ou A as pulam, também da primeira vez (o original não deixa)."}},
      {"Saltear", {"Skip", "Pular"}},
      {"Los videos de WB y NetherRealm del arranque (16 s). Al volver de una sesión online se saltean siempre. Se "
       "aplica al volver a abrir el juego.",
       {"The WB and NetherRealm videos at startup (16 s). Coming back from an online session they are always "
        "skipped. Applies when the game is opened again.",
        "Os vídeos da WB e da NetherRealm na abertura (16 s). Ao voltar de uma sessão online são sempre pulados. "
        "Vale ao abrir o jogo de novo."}},
      {"Otra versión", {"Another version", "Outra versão"}},
      {"En bucle", {"In a loop", "Em loop"}},
      {"Una vez", {"Once", "Uma vez"}},
      {"no", {"no", "não"}},
      {"Trajes de PS Vita activados", {"PS Vita costumes on", "Trajes de PS Vita ativados"}},
      {"Trajes de PS Vita desactivados", {"PS Vita costumes off", "Trajes de PS Vita desativados"}},
      {"Los textos del juego y de estas ventanas (estas cambian al momento; el juego, al volver a abrirlo). Si no "
       "elegís uno, es el del sistema. En español el Modo Historia está doblado.",
       {"The texts of the game and of these windows (these change at once; the game, when it is opened again). Unless "
        "you choose one, it is the system's. In Spanish, Story Mode is dubbed.",
        "Os textos do jogo e destas janelas (estas mudam na hora; o jogo, ao abri-lo de novo). Se você não escolher "
        "um, é o do sistema. Em espanhol o Modo História é dublado."}},
      {"Automático (el principal)", {"Automatic (the main one)", "Automático (o principal)"}},
      {"Monitor", {"Monitor", "Monitor"}},
      {"En qué monitor se abre el juego (en pantalla completa, ese). Se aplica al volver a abrir el juego.",
       {"Which monitor the game opens on (in fullscreen, that one). Applies when the game is opened again.",
        "Em qual monitor o jogo abre (em tela cheia, esse). Vale ao abrir o jogo de novo."}},
      {"Automático (1280x720)", {"Automatic (1280x720)", "Automático (1280x720)"}},
      {"Tamaño de la ventana", {"Window size", "Tamanho da janela"}},
      {"El tamaño con el que abre en ventana (también se puede arrastrar el borde). Se aplica al volver a abrir el "
       "juego.",
       {"The size it opens with in a window (you can also drag the edge). Applies when the game is opened again.",
        "O tamanho com que abre em janela (também dá para arrastar a borda). Vale ao abrir o jogo de novo."}},

      // --- F2 > Controles
      {"Íconos de los botones", {"Button icons", "Ícones dos botões"}},
      {"Automático (según el mando)", {"Automatic (by the controller)", "Automático (conforme o controle)"}},
      {"Los botones que muestra el juego en sus menús y en la lista de movimientos. Automático: los del primer mando "
       "conectado al abrir el juego, o las teclas si no hay ninguno. Se aplica al volver a abrir el juego.",
       {"The buttons the game shows in its menus and in the move list. Automatic: those of the first controller "
        "connected when the game opens, or the keys if there is none. Applies when the game is opened again.",
        "Os botões que o jogo mostra nos menus e na lista de golpes. Automático: os do primeiro controle conectado ao "
        "abrir o jogo, ou as teclas se não houver nenhum. Vale ao abrir o jogo de novo."}},
      {"Los botones que muestra el juego en sus menús y en la lista de movimientos. Automático: los del mando con el que "
       "jugás o, sin mando, los de la pantalla (A, B, X, Y).",
       {"The buttons the game shows in its menus and in the move list. Automatic: those of the controller you play with "
        "or, without one, those on the screen (A, B, X, Y).",
        "Os botões que o jogo mostra nos menus e na lista de golpes. Automático: os do controle com que você joga ou, sem "
        "controle, os da tela (A, B, X, Y)."}},
      {"Jugar con el teclado", {"Play with the keyboard", "Jogar com o teclado"}},
      {"Teclado activado", {"Keyboard on", "Teclado ligado"}},
      {"Teclado desactivado", {"Keyboard off", "Teclado desligado"}},
      {"El teclado maneja al", {"The keyboard controls", "O teclado controla o"}},
      {"Jugador 1", {"Player 1", "Jogador 1"}},
      {"Jugador 2", {"Player 2", "Jogador 2"}},
      {"El teclado maneja al Jugador 1", {"The keyboard controls Player 1", "O teclado controla o Jogador 1"}},
      {"El teclado maneja al Jugador 2", {"The keyboard controls Player 2", "O teclado controla o Jogador 2"}},
      {"Jugador 2: para un Versus en esta PC con el teclado y un mando (el mando es el Jugador 1). Online manejás a tu "
       "luchador con el teclado y con cualquier mando conectado.",
       {"Player 2: for a Versus on this PC with the keyboard and a controller (the controller is Player 1). Online you "
        "control your fighter with the keyboard and with any connected controller.",
        "Jogador 2: para um Versus neste PC com o teclado e um controle (o controle é o Jogador 1). Online você "
        "controla seu lutador com o teclado e com qualquer controle conectado."}},
      {"Vibración del mando", {"Controller vibration", "Vibração do controle"}},
      // the frame data's panel in Practice (mk9_frame_data.cpp)
      {"Arranque", {"Startup", "Início"}},
      {"Total", {"Total", "Total"}},
      {"No tocó", {"Whiffed", "Errou"}},
      {"Al golpear", {"On hit", "No acerto"}},
      {"Al bloquear", {"On block", "Na defesa"}},
      {"Ninguno. Los de Xbox, PlayStation y Switch Pro andan apenas se conectan; el primero que se conecta es el "
       "Jugador 1.",
       {"None. Xbox, PlayStation and Switch Pro controllers work as soon as they connect; the first one connected is "
        "Player 1.",
        "Nenhum. Os de Xbox, PlayStation e Switch Pro funcionam assim que se conectam; o primeiro a se conectar é o "
        "Jogador 1."}},
      {"Botones en el online", {"Online buttons", "Botões no online"}},
      {"Volver a los botones de fábrica", {"Back to the default buttons", "Voltar aos botões de fábrica"}},
      {"Botones en el online: los de fábrica", {"Online buttons: the defaults", "Botões no online: os de fábrica"}},
      {"Botones en el online: {}", {"Online buttons: {}", "Botões no online: {}"}},
      {"X (Cuadrado)", {"X (Square)", "X (Quadrado)"}},
      {"Y (Triángulo)", {"Y (Triangle)", "Y (Triângulo)"}},
      {"A (Cruz)", {"A (Cross)", "A (Xis)"}},
      {"B (Círculo)", {"B (Circle)", "B (Círculo)"}},
      {"Golpe frontal (Front Punch)", {"Front Punch", "Soco frontal (Front Punch)"}},
      {"Golpe trasero (Back Punch)", {"Back Punch", "Soco traseiro (Back Punch)"}},
      {"Patada frontal (Front Kick)", {"Front Kick", "Chute frontal (Front Kick)"}},
      {"Patada trasera (Back Kick)", {"Back Kick", "Chute traseiro (Back Kick)"}},
      {"Agarre (Throw)", {"Throw", "Agarrão (Throw)"}},
      {"Relevo (Tag)", {"Tag", "Troca (Tag)"}},
      {"Bloquear (Block)", {"Block", "Bloquear (Block)"}},
      {"Cambiar de postura (Flip Stance)", {"Flip Stance", "Trocar de postura (Flip Stance)"}},
      {"Mando", {"Controller", "Controle"}},
      {"Teclas", {"Keys", "Teclas"}},
      {"Teclado", {"Keyboard", "Teclado"}},
      {"Apretá una tecla...", {"Press a key...", "Aperte uma tecla..."}},
      {"(ninguna)", {"(none)", "(nenhuma)"}},
      {"Volver a las teclas de fábrica", {"Back to the default keys", "Voltar às teclas de fábrica"}},
      {"Teclas de fábrica", {"Default keys", "Teclas de fábrica"}},
      {"Esa tecla no se puede usar: elegí otra", {"That key cannot be used: choose another", "Essa tecla não pode ser usada: escolha outra"}},
      {" (se la saqué a {})", {" (taken from {})", " (tirada de {})"}},
      // the actions (mk9_controls.cpp) and the keys' names
      {"Arriba (saltar)", {"Up (jump)", "Cima (pular)"}},
      {"Abajo (agacharse)", {"Down (crouch)", "Baixo (agachar)"}},
      {"Izquierda", {"Left", "Esquerda"}},
      {"Derecha", {"Right", "Direita"}},
      {"Stick arriba", {"Stick up", "Analógico para cima"}},
      {"Stick abajo", {"Stick down", "Analógico para baixo"}},
      {"Stick izquierda", {"Stick left", "Analógico para a esquerda"}},
      {"Stick derecha", {"Stick right", "Analógico para a direita"}},
      {"Puño frontal (1)", {"Front Punch (1)", "Soco frontal (1)"}},
      {"Puño trasero (2)", {"Back Punch (2)", "Soco traseiro (2)"}},
      {"Patada frontal (3) / aceptar", {"Front Kick (3) / accept", "Chute frontal (3) / aceitar"}},
      {"Patada trasera (4) / volver", {"Back Kick (4) / back", "Chute traseiro (4) / voltar"}},
      {"Agarre", {"Throw", "Agarrão"}},
      {"Cubrirse", {"Block", "Defender"}},
      {"Cambio de guardia", {"Flip Stance", "Inverter postura"}},
      {"Relevo (peleas por equipos)", {"Tag (tag team fights)", "Troca (lutas em dupla)"}},
      {"Pausa (Start)", {"Pause (Start)", "Pausa (Start)"}},
      {"Espacio", {"Space", "Espaço"}},
      {"Retroceso", {"Backspace", "Backspace"}},
      {"Flecha arriba", {"Up arrow", "Seta para cima"}},
      {"Flecha abajo", {"Down arrow", "Seta para baixo"}},
      {"Flecha izquierda", {"Left arrow", "Seta para a esquerda"}},
      {"Flecha derecha", {"Right arrow", "Seta para a direita"}},
      {"Supr", {"Delete", "Delete"}},
      {"Inicio", {"Home", "Home"}},
      {"Fin", {"End", "End"}},
      {"Re Pág", {"Page Up", "Page Up"}},
      {"Av Pág", {"Page Down", "Page Down"}},
      {"Bloq Mayús", {"Caps Lock", "Caps Lock"}},
      {"Clic izquierdo", {"Left click", "Clique esquerdo"}},
      {"Clic derecho", {"Right click", "Clique direito"}},
      {"Clic de la rueda", {"Wheel click", "Clique da rodinha"}},

      // --- F2 > Online
      {"Retraso de entrada en las peleas", {"Input delay in fights", "Atraso de entrada nas lutas"}},
      {"Automático (recomendado)", {"Automatic (recommended)", "Automático (recomendado)"}},
      {"Ninguno", {"None", "Nenhum"}},
      {"1 cuadro", {"1 frame", "1 quadro"}},
      {"2 cuadros", {"2 frames", "2 quadros"}},
      {"3 cuadros", {"3 frames", "3 quadros"}},
      {"4 cuadros", {"4 frames", "4 quadros"}},
      {"5 cuadros", {"5 frames", "5 quadros"}},
      {"6 cuadros", {"6 frames", "6 quadros"}},
      {"7 cuadros", {"7 frames", "7 quadros"}},
      {"Cuadros que espera cada golpe tuyo antes de verse. Con menos retraso tus golpes salen antes pero el rollback "
       "corrige más (los personajes \"saltan\"); con más, al revés. Automático: 2 cuadros con ping bajo y más con ping "
       "alto, ajustándose durante toda la pelea. Cada jugador elige el suyo.",
       {"Frames each of your hits waits before it shows. With less delay your hits come out sooner but rollback "
        "corrects more (the characters \"jump\"); with more, the other way around. Automatic: 2 frames with low ping and "
        "more with high ping, adjusting through the whole fight. Each player chooses their own.",
        "Quadros que cada golpe seu espera antes de aparecer. Com menos atraso seus golpes saem antes, mas o rollback "
        "corrige mais (os personagens \"pulam\"); com mais, o contrário. Automático: 2 quadros com ping baixo e mais "
        "com ping alto, ajustando-se durante toda a luta. Cada jogador escolhe o seu."}},
      {"Sólo la señal", {"Signal only", "Só o sinal"}},
      {"La foto de cada jugador al lado de su nombre. Se cargan antes de la pelea: no cuestan nada mientras se juega.",
       {"Each player's picture next to their name. They load before the fight: they cost nothing while playing.",
        "A foto de cada jogador ao lado do nome. Carregam antes da luta: não custam nada enquanto se joga."}},
      {"Fotos de los otros jugadores", {"Other players' pictures", "Fotos dos outros jogadores"}},
      {"Las fotos de perfil de los demás, en la sala, en la pelea y en los perfiles. Las de los jugadores que "
       "silenciaste no se ven nunca.",
       {"The others' profile pictures, in the room, in the fight and in the profiles. Those of the players you muted "
        "never show.",
        "As fotos de perfil dos outros, na sala, na luta e nos perfis. As dos jogadores que você silenciou nunca "
        "aparecem."}},
      {"Grabar replays", {"Record replays", "Gravar replays"}},
      {"Guarda las entradas de cada sesión online (unos 3 KB por segundo, en la carpeta logs; las últimas 10) para "
       "verlas en Replays. No usa internet ni se nota en el juego. Vale desde la próxima sesión.",
       {"Keeps the inputs of each online session (about 3 KB a second, in the logs folder; the last 10) to watch them "
        "in Replays. It uses no internet and does not show in the game. Applies from the next session.",
        "Guarda as entradas de cada sessão online (uns 3 KB por segundo, na pasta logs; as últimas 10) para vê-las em "
        "Replays. Não usa internet nem pesa no jogo. Vale a partir da próxima sessão."}},

      // --- F2 > Acerca de
      {"Mortal Kombat Komplete Edition para PC, con online con rollback. Hecho por y para la comunidad.",
       {"Mortal Kombat Komplete Edition for PC, with rollback online. Made by and for the community.",
        "Mortal Kombat Komplete Edition para PC, com online com rollback. Feito pela e para a comunidade."}},
      {"Buscar una versión nueva al iniciar", {"Look for a new version at startup", "Procurar uma versão nova ao iniciar"}},
      {"Buscar ahora", {"Check now", "Procurar agora"}},
      {"Abriste el juego con RecompLauncher, que instala las versiones nuevas: acá no hay nada que hacer.",
       {"You started the game with RecompLauncher, which installs new versions: there is nothing to do here.",
        "Você abriu o jogo com o RecompLauncher, que instala as versões novas: aqui não há nada a fazer."}},
      {"Abrir la carpeta de logs", {"Open the logs folder", "Abrir a pasta de logs"}},
      {"Reportar un problema", {"Report a problem", "Relatar um problema"}},
      {"Página del proyecto", {"Project page", "Página do projeto"}},
      {"Comunidad y redes", {"Community and socials", "Comunidade e redes"}},

      // --- the updater (F2 > Acerca de, and its banner)
      {"dirección inválida", {"invalid address", "endereço inválido"}},
      {"sin conexión", {"no connection", "sem conexão"}},
      {"la descarga se cortó", {"the download was cut off", "o download foi interrompido"}},
      {"sin conexión con GitHub", {"no connection to GitHub", "sem conexão com o GitHub"}},
      {"Buscando una versión nueva...", {"Looking for a new version...", "Procurando uma versão nova..."}},
      {"No se pudo buscar una versión nueva ({}).", {"Could not look for a new version ({}).", "Não foi possível procurar uma versão nova ({})."}},
      {"GitHub no dio la última versión.", {"GitHub did not give the latest version.", "O GitHub não informou a última versão."}},
      {"Tenés la última versión.", {"You have the latest version.", "Você tem a última versão."}},
      {"La v{} ya está bajada: tocá Instalar ahora.",
       {"v{} is already downloaded: tap Install now.", "A v{} já foi baixada: toque Instalar agora."}},
      {"La v{} ya está bajada: se instala al reiniciar.",
       {"v{} is already downloaded: it installs at the restart.", "A v{} já foi baixada: instala ao reiniciar."}},
      {"Hay una versión nueva, pero sin el archivo firmado: bajala a mano.",
       {"There is a new version, but without the signed file: download it by hand.",
        "Há uma versão nova, mas sem o arquivo assinado: baixe-a manualmente."}},
      {"Hay una versión nueva: v{}.", {"A new version is out: v{}.", "Há uma versão nova: v{}."}},
      {"No se pudo bajar la firma ({}).", {"Could not download the signature ({}).", "Não foi possível baixar a assinatura ({})."}},
      {"Bajando la v%s... %.0f MB de %.0f MB", {"Downloading v%s... %.0f MB of %.0f MB", "Baixando a v%s... %.0f MB de %.0f MB"}},
      {"No se pudo bajar la v{} ({}).", {"Could not download v{} ({}).", "Não foi possível baixar a v{} ({})."}},
      {"Verificando la firma...", {"Checking the signature...", "Verificando a assinatura..."}},
      {"La descarga no tiene una firma válida: no se instala.",
       {"The download does not have a valid signature: it is not installed.",
        "O download não tem uma assinatura válida: não será instalado."}},
      {"Preparando los archivos...", {"Preparing the files...", "Preparando os arquivos..."}},
      {"No se pudo descomprimir la v{}.", {"Could not unpack v{}.", "Não foi possível descompactar a v{}."}},
      {"La v{} está lista. Se instala al reiniciar.", {"v{} is ready. It installs at the restart.", "A v{} está pronta. Instala ao reiniciar."}},
      {"Actualizar ahora", {"Update now", "Atualizar agora"}},
      {"Tus partidas, opciones y archivos del juego no se tocan.",
       {"Your saves, options and game files are not touched.", "Seus saves, opções e arquivos do jogo não são mexidos."}},
      {"Bajarla de GitHub", {"Download it from GitHub", "Baixar do GitHub"}},
      {"Más tarde", {"Later", "Mais tarde"}},
      {"Novedades", {"What's new", "Novidades"}},
      {"Empezando la descarga...", {"Starting the download...", "Começando o download..."}},
      {"No está la actualización bajada.", {"The update is not downloaded.", "A atualização não está baixada."}},
      {"No se pudo instalar (¿la carpeta del juego es de solo lectura?). Quedó como estaba.",
       {"Could not install (is the game folder read-only?). Everything is as it was.",
        "Não foi possível instalar (a pasta do jogo é somente leitura?). Ficou como estava."}},
      {"La versión nueva quedó instalada: cerrá y abrí el juego.",
       {"The new version is installed: close and open the game.", "A versão nova foi instalada: feche e abra o jogo."}},

      // --- the first start's installer (mk9_installer.cpp)
      {"mk9-lauta - Instalación", {"mk9-lauta - Setup", "mk9-lauta - Instalação"}},
      {"Para jugar hace falta tu copia de Mortal Kombat Komplete Edition de Xbox 360. Elegí la imagen .iso del disco, "
       "o la carpeta donde ya la tenés extraída (la que tiene default.xex). Se revisa que sea la versión correcta y se "
       "prepara una sola vez: desde la ISO se copian ~7 GB al lado del juego.",
       {"To play you need your copy of Mortal Kombat Komplete Edition for Xbox 360. Choose the disc's .iso image, or the "
        "folder where you already have it extracted (the one with default.xex). It is checked to be the right version "
        "and prepared only once: from the ISO, ~7 GB are copied next to the game.",
        "Para jogar é preciso a sua cópia de Mortal Kombat Komplete Edition de Xbox 360. Escolha a imagem .iso do "
        "disco, ou a pasta onde você já a tem extraída (a que tem o default.xex). Verifica-se que é a versão certa e "
        "ela é preparada uma única vez: a partir da ISO são copiados ~7 GB ao lado do jogo."}},
      {"Para jugar hace falta tu copia de Mortal Kombat Komplete Edition de Xbox 360. Elegí la imagen .iso del disco, "
       "o la carpeta donde ya la tenés extraída (la que tiene default.xex). Se revisa que sea la versión correcta y se "
       "prepara una sola vez: desde la ISO se copian ~7 GB al lado del juego. También podés arrastrar la ISO o la "
       "carpeta a esta ventana.",
       {"To play you need your copy of Mortal Kombat Komplete Edition for Xbox 360. Choose the disc's .iso image, or the "
        "folder where you already have it extracted (the one with default.xex). It is checked to be the right version "
        "and prepared only once: from the ISO, ~7 GB are copied next to the game. You can also drag the ISO or the "
        "folder onto this window.",
        "Para jogar é preciso a sua cópia de Mortal Kombat Komplete Edition de Xbox 360. Escolha a imagem .iso do "
        "disco, ou a pasta onde você já a tem extraída (a que tem o default.xex). Verifica-se que é a versão certa e "
        "ela é preparada uma única vez: a partir da ISO são copiados ~7 GB ao lado do jogo. Você também pode arrastar "
        "a ISO ou a pasta para esta janela."}},
      {"Elegir la ISO...", {"Choose the ISO...", "Escolher a ISO..."}},
      {"Elegir una carpeta...", {"Choose a folder...", "Escolher uma pasta..."}},
      {"Salir", {"Quit", "Sair"}},
      {"Elegí la carpeta del juego (la que tiene default.xex)",
       {"Choose the game's folder (the one with default.xex)", "Escolha a pasta do jogo (a que tem o default.xex)"}},
      {"Imagen de disco de Xbox 360 (*.iso)", {"Xbox 360 disc image (*.iso)", "Imagem de disco de Xbox 360 (*.iso)"}},
      {"Todos los archivos", {"All files", "Todos os arquivos"}},
      {"Elegí la ISO del juego", {"Choose the game's ISO", "Escolha a ISO do jogo"}},
      {"No se pudo abrir el selector de archivos de tu escritorio: arrastrá la ISO o la carpeta a esta ventana.",
       {"Your desktop's file picker could not be opened: drag the ISO or the folder onto this window.",
        "Não foi possível abrir o seletor de arquivos da sua área de trabalho: arraste a ISO ou a pasta para esta "
        "janela."}},
      {"Android no pudo abrir su selector de archivos. Instalá un administrador de archivos (por ejemplo, Files de "
       "Google) y volvé a probar.",
       {"Android could not open its file picker. Install a file manager (Files by Google, for example) and try again.",
        "O Android não conseguiu abrir o seletor de arquivos. Instale um gerenciador de arquivos (por exemplo, o Files "
        "do Google) e tente de novo."}},
      {"Ese archivo está en la nube: bajalo al celular y elegilo desde ahí.",
       {"That file is in the cloud: download it to the phone and choose it from there.",
        "Esse arquivo está na nuvem: baixe-o para o celular e escolha-o dali."}},
      {"Ese archivo está comprimido (.zip, .rar o .7z): descomprimilo y elegí la imagen .iso que tiene adentro.",
       {"That file is an archive (.zip, .rar or .7z): extract it and choose the .iso image inside.",
        "Esse arquivo está compactado (.zip, .rar ou .7z): descompacte-o e escolha a imagem .iso que está dentro."}},
      {"  ({} %, {} de {} MB)", {"  ({} %, {} of {} MB)", "  ({} %, {} de {} MB)"}},
      {"¡Listo! Arrancando el juego...", {"Done! Starting the game...", "Pronto! Iniciando o jogo..."}},
      {"Leyendo la imagen...", {"Reading the image...", "Lendo a imagem..."}},
      {"Revisando la carpeta...", {"Checking the folder...", "Verificando a pasta..."}},
      {"Cancelado.", {"Cancelled.", "Cancelado."}},
      {"Guardando los archivos...", {"Saving the files...", "Salvando os arquivos..."}},
      // (a phone's repair)
      {"Reparar el juego", {"Repair the game", "Reparar o jogo"}},
      {"Reparando el juego", {"Repairing the game", "Reparando o jogo"}},
      {"Revisando el juego", {"Checking the game", "Verificando o jogo"}},
      {"Un archivo del juego falta o está dañado: {}.",
       {"One of the game's files is missing or damaged: {}.", "Um arquivo do jogo está faltando ou danificado: {}."}},
      {"{} archivos del juego faltan o están dañados: {}.",
       {"{} of the game's files are missing or damaged: {}.", "{} arquivos do jogo estão faltando ou danificados: {}."}},
      {"Elegí la misma imagen .iso con la que lo instalaste.",
       {"Choose the same .iso image you installed it with.", "Escolha a mesma imagem .iso com que você o instalou."}},
      {"Se copian sólo los archivos que hacen falta. Tus partidas y tus opciones quedan como están.",
       {"Only the files that are needed are copied. Your saves and your options stay as they are.",
        "São copiados só os arquivos necessários. Seus saves e suas opções ficam como estão."}},
      {"Se copian sólo los archivos que hacían falta. Tus partidas y tus opciones quedan como están.",
       {"Only the files that were needed are copied. Your saves and your options stay as they are.",
        "São copiados só os arquivos que faziam falta. Seus saves e suas opções ficam como estão."}},
      {"Se mira cada archivo del juego por dentro, uno por uno. Tarda un minuto o dos.",
       {"Every game file is checked inside, one by one. It takes a minute or two.",
        "Cada arquivo do jogo é verificado por dentro, um por um. Leva um ou dois minutos."}},
      {"Todos los archivos del juego están bien.",
       {"All of the game's files are fine.", "Todos os arquivos do jogo estão certos."}},
      {"Jugar igual", {"Play anyway", "Jogar assim mesmo"}},
      {"El juego ya está reparado", {"The game is repaired", "O jogo já está reparado"}},
      {"El juego tiene archivos dañados", {"The game has damaged files", "O jogo tem arquivos danificados"}},
      {"Tocá para repararlo.", {"Tap to repair it.", "Toque para repará-lo."}},
      {"No se pudo abrir el archivo.", {"The file could not be opened.", "Não foi possível abrir o arquivo."}},
      {"No es una imagen de un disco de Xbox 360.", {"It is not an Xbox 360 disc image.", "Não é uma imagem de disco de Xbox 360."}},
      {"no es la versión que usa mk9-lauta (Mortal Kombat Komplete Edition de Xbox 360, la europea: En, Fr, De, Es, "
       "It, Pt).",
       {"it is not the version mk9-lauta uses (Mortal Kombat Komplete Edition for Xbox 360, the European one: En, Fr, De, "
        "Es, It, Pt).",
        "não é a versão que o mk9-lauta usa (Mortal Kombat Komplete Edition de Xbox 360, a europeia: En, Fr, De, Es, "
        "It, Pt)."}},
      {"Esta copia del juego no trae la lista de archivos.",
       {"This copy of the game does not come with its list of files.", "Esta cópia do jogo não traz a lista de arquivos."}},
      {"A la imagen le falta {}: {}", {"The image is missing {}: {}", "Falta {} na imagem: {}"}},
      {"En la imagen, {} tiene otro tamaño: {}", {"In the image, {} has a different size: {}", "Na imagem, {} tem outro tamanho: {}"}},
      {"No hay lugar: hacen falta {} GB libres en {}.",
       {"Not enough space: {} GB free are needed on {}.", "Sem espaço: são necessários {} GB livres em {}."}},
      {"No se puede escribir en {}: poné la carpeta del juego en otro lugar (por ejemplo Documentos).",
       {"Cannot write to {}: put the game folder somewhere else (for example Documents).",
        "Não é possível gravar em {}: coloque a pasta do jogo em outro lugar (por exemplo Documentos)."}},
      {"No se puede escribir en {}: poné la carpeta del juego en otro lugar (por ejemplo en tu carpeta personal).",
       {"Cannot write to {}: put the game folder somewhere else (for example in your home folder).",
        "Não é possível gravar em {}: coloque a pasta do jogo em outro lugar (por exemplo na sua pasta pessoal)."}},
      {"No se pudo escribir {}.", {"Could not write {}.", "Não foi possível gravar {}."}},
      {"No se pudo leer {} de la imagen (¿está dañada?).",
       {"Could not read {} from the image (is it damaged?).", "Não foi possível ler {} da imagem (está danificada?)."}},
      {"No se pudo escribir {} (¿se llenó el disco?).",
       {"Could not write {} (is the disk full?).", "Não foi possível gravar {} (o disco encheu?)."}},
      {"{} no coincide con el original: {}", {"{} does not match the original: {}", "{} não confere com o original: {}"}},
      {"la imagen está dañada.", {"the image is damaged.", "a imagem está danificada."}},
      {"No se pudo renombrar game_root.partial a game_root.",
       {"Could not rename game_root.partial to game_root.", "Não foi possível renomear game_root.partial para game_root."}},
      {"El juego ya está copiado, pero otro programa está usando la carpeta game_root.partial: cerralo para terminar.",
       {"The game is already copied, but another program is using the game_root.partial folder: close it to finish.",
        "O jogo já está copiado, mas outro programa está usando a pasta game_root.partial: feche-o para terminar."}},
      {"{}: falta", {"{}: missing", "{}: faltando"}},
      {"{}: otro tamaño", {"{}: different size", "{}: outro tamanho"}},
      {"El default.xex de esa carpeta {}", {"That folder's default.xex: {}", "O default.xex dessa pasta {}"}},
      {"{} archivo(s) del juego faltan o están incompletos en esa carpeta ({}{}). Elegí la carpeta donde está "
       "default.xex, o la ISO.",
       {"{} game file(s) missing or incomplete in that folder ({}{}). Choose the folder that has default.xex, or the "
        "ISO.",
        "{} arquivo(s) do jogo faltando ou incompletos nessa pasta ({}{}). Escolha a pasta onde está o default.xex, ou "
        "a ISO."}},
      {"mk9: no se encontraron los archivos del juego y no se puede abrir la ventana del instalador ({}).\n     Abrí "
       "el juego desde tu escritorio, o poné la carpeta game_root al lado del programa.\n",
       {"mk9: the game files were not found and the installer window cannot be opened ({}).\n     Open the game from "
        "your desktop, or put the game_root folder next to the program.\n",
        "mk9: os arquivos do jogo não foram encontrados e não é possível abrir a janela do instalador ({}).\n     Abra "
        "o jogo pela sua área de trabalho, ou coloque a pasta game_root ao lado do programa.\n"}},
      {"No se encontraron los archivos del juego y no se pudo abrir la ventana del instalador ({}).\n\nPoné la carpeta "
       "game_root de tu copia del juego (Xbox 360, Komplete Edition) al lado del programa mk9, o arrancá el juego con "
       "la variable MK9_INSTALL_FROM apuntando a tu .iso o a la carpeta que tiene default.xex.",
       {"The game files were not found and the installer window could not be opened ({}).\n\nPut the game_root folder "
        "from your copy of the game (Xbox 360, Komplete Edition) next to the mk9 program, or start the game with the "
        "MK9_INSTALL_FROM variable pointing to your .iso or to the folder that has default.xex.",
        "Os arquivos do jogo não foram encontrados e não foi possível abrir a janela do instalador ({}).\n\nColoque a "
        "pasta game_root da sua cópia do jogo (Xbox 360, Komplete Edition) ao lado do programa mk9, ou inicie o jogo "
        "com a variável MK9_INSTALL_FROM apontando para a sua .iso ou para a pasta que tem o default.xex."}},

      // --- a damaged game file at the start (mk9_file_check.cpp)
      {"{}: tiene {} bytes y tendría que tener {}", {"{}: has {} bytes and should have {}", "{}: tem {} bytes e deveria ter {}"}},
      {"El juego no puede arrancar: un archivo del juego falta o está incompleto en {}:",
       {"The game cannot start: a game file is missing or incomplete in {}:",
        "O jogo não pode iniciar: um arquivo do jogo está faltando ou incompleto em {}:"}},
      {"El juego no puede arrancar: {} archivos del juego faltan o están incompletos en {}:",
       {"The game cannot start: {} game files are missing or incomplete in {}:",
        "O jogo não pode iniciar: {} arquivos do jogo estão faltando ou incompletos em {}:"}},
      {"- y {} más (están todos en la carpeta logs)",
       {"- and {} more (they are all in the logs folder)", "- e mais {} (estão todos na pasta logs)"}},
      {"Volvé a copiar la carpeta game_root de tu copia del juego (Xbox 360, Komplete Edition) al lado de mk9.exe, "
       "entera.",
       {"Copy the game_root folder from your copy of the game (Xbox 360, Komplete Edition) next to mk9.exe again, all "
        "of it.",
        "Copie de novo a pasta game_root da sua cópia do jogo (Xbox 360, Komplete Edition) ao lado do mk9.exe, "
        "inteira."}},
      {"Volvé a copiar la carpeta game_root de tu copia del juego (Xbox 360, Komplete Edition) al lado de mk9, entera.",
       {"Copy the game_root folder from your copy of the game (Xbox 360, Komplete Edition) next to mk9 again, all of "
        "it.",
        "Copie de novo a pasta game_root da sua cópia do jogo (Xbox 360, Komplete Edition) ao lado do mk9, inteira."}},

      // --- the downloads before the game (mk9_fetch_window.cpp): Kratos' (mk9_kratos.cpp)
      {"Descargando a Kratos", {"Downloading Kratos", "Baixando o Kratos"}},
      {"Kratos se suma al juego (una sola vez, unos 96 MB). Cuando termine, el juego arranca con él, listo para jugar "
       "online con los que también lo tienen.",
       {"Kratos joins the game (only once, about 96 MB). When it finishes, the game starts with him, ready to play "
        "online with those who also have him.",
        "Kratos entra no jogo (uma única vez, uns 96 MB). Quando terminar, o jogo inicia com ele, pronto para jogar "
        "online com quem também o tem."}},
      {"{} de {} MB", {"{} of {} MB", "{} de {} MB"}},
      // the PS Vita costumes' pack (mk9_vita_costumes.cpp), in the same window
      {"Descargando los trajes de PS Vita", {"Downloading the PS Vita costumes", "Baixando os trajes de PS Vita"}},
      {"Los trajes extra de la versión de PS Vita se suman al juego (una sola vez, unos 15 MB). Cuando termine, el "
       "juego arranca con ellos.",
       {"The PS Vita version's extra costumes join the game (only once, about 15 MB). When it finishes, the game "
        "starts with them.",
        "Os trajes extras da versão de PS Vita entram no jogo (uma única vez, uns 15 MB). Quando terminar, o jogo "
        "inicia com eles."}},
      {"Si cerrás esta ventana se cierra el juego: la descarga sigue la próxima vez que lo abras.",
       {"Closing this window closes the game: the download goes on the next time you open it.",
        "Se você fechar esta janela, o jogo fecha: o download continua na próxima vez que você o abrir."}},

      // --- the close question (mk9_overlay_input.cpp)
      {"¿Cerrar el juego?", {"Close the game?", "Fechar o jogo?"}},
      {"Seguir jugando", {"Keep playing", "Continuar jogando"}},
      {"Cerrar el juego", {"Close the game", "Fechar o jogo"}},

      // --- the graphics API's notices (mk9_renderer_start.cpp)
      {"API gráfica", {"Graphics API", "API gráfica"}},
      {"El juego no pudo arrancar con {} en esta PC: volvió a {}, que sí anda. Si querés probar de nuevo, está en Opciones > "
       "Sistema > API gráfica.",
       {"The game could not start with {} on this PC: it went back to {}, which works. To try again, it is in Options > System > "
        "Graphics API.",
        "O jogo não conseguiu iniciar com {} neste PC: voltou para {}, que funciona. Se quiser tentar de novo, está em Opções > "
        "Sistema > API gráfica."}},
      {"El juego no llegó a mostrar imagen en los últimos {} arranques con {}: ahora usa {}. Si querés volver, está en Opciones > "
       "Sistema > API gráfica.",
       {"The game did not show a picture in the last {} starts with {}: it now uses {}. To go back, it is in Options > System > "
        "Graphics API.",
        "O jogo não chegou a mostrar imagem nas últimas {} inicializações com {}: agora usa {}. Se quiser voltar, está em Opções > "
        "Sistema > API gráfica."}},
      {"Tu celular no pudo arrancar el juego{}.\n\nEl driver de su GPU no tiene lo que el juego necesita: Vulkan 1.1 o más "
       "nuevo. Si hay una actualización del sistema, instalala y probá de nuevo.\n\nMandá los logs (el ícono \"MK9 "
       "logs\") en el Discord con el modelo del celular: así se puede ver si tiene arreglo.",
       {"Your phone could not start the game{}.\n\nIts GPU's driver lacks what the game needs: Vulkan 1.1 or newer. If there "
        "is a system update, install it and try again.\n\nSend the logs (the \"MK9 logs\" icon) on Discord with your "
        "phone's model, to see whether it can be fixed.",
        "Seu celular não conseguiu abrir o jogo{}.\n\nO driver da GPU não tem o que o jogo precisa: Vulkan 1.1 ou mais novo. "
        "Se houver uma atualização do sistema, instale-a e tente de novo.\n\nMande os logs (o ícone \"MK9 logs\") no "
        "Discord com o modelo do celular, para ver se tem conserto."}},
      {"El driver de tu placa de video no tiene lo que el juego necesita de Vulkan (Vulkan 1.2 con direcciones de buffer): "
       "ahora usa {}. Si actualizás el driver, Vulkan se puede volver a elegir en Opciones > Sistema > API gráfica.",
       {"Your graphics card's driver lacks what the game needs from Vulkan (Vulkan 1.2 with buffer device addresses): it now "
        "uses {}. If you update the driver, Vulkan can be chosen again in Options > System > Graphics API.",
        "O driver da sua placa de vídeo não tem o que o jogo precisa do Vulkan (Vulkan 1.2 com endereços de buffer): agora usa "
        "{}. Se você atualizar o driver, o Vulkan pode ser escolhido de novo em Opções > Sistema > API gráfica."}},
      {"La placa de video dejó de responder (se perdió el dispositivo de {}): el juego ya no puede dibujar.\n\nCerralo "
       "y volvé a abrirlo. Si vuelve a pasar, el próximo arranque prueba con {}. También ayuda actualizar el driver de "
       "la placa de video.\n\nEl detalle quedó en la carpeta logs.",
       {"The graphics card stopped responding (the {} device was lost): the game can no longer draw.\n\nClose it and "
        "open it again. If it happens again, the next start tries {}. Updating the graphics card's driver also "
        "helps.\n\nThe details are in the logs folder.",
        "A placa de vídeo parou de responder (o dispositivo {} foi perdido): o jogo não consegue mais desenhar.\n\n"
        "Feche e abra de novo. Se acontecer de novo, a próxima inicialização tenta com {}. Atualizar o driver da placa "
        "de vídeo também ajuda.\n\nOs detalhes ficaram na pasta logs."}},
      {"La placa de video dejó de responder (se perdió el dispositivo de Vulkan): el juego ya no puede dibujar.\n\n"
       "Cerralo y volvé a abrirlo. Si vuelve a pasar, actualizá el driver de la placa de video (Mesa en AMD e Intel, "
       "el de NVIDIA en NVIDIA).\n\nEl detalle quedó en la carpeta logs.",
       {"The graphics card stopped responding (the Vulkan device was lost): the game can no longer draw.\n\nClose it "
        "and open it again. If it happens again, update the graphics card's driver (Mesa on AMD and Intel, NVIDIA's on "
        "NVIDIA).\n\nThe details are in the logs folder.",
        "A placa de vídeo parou de responder (o dispositivo Vulkan foi perdido): o jogo não consegue mais desenhar.\n\n"
        "Feche e abra de novo. Se acontecer de novo, atualize o driver da placa de vídeo (Mesa na AMD e Intel, o da "
        "NVIDIA na NVIDIA).\n\nOs detalhes ficaram na pasta logs."}},

      // --- the lobby's own chat lines (lobby.cpp)
      {"{} baneó a {}", {"{} banned {}", "{} baniu {}"}},
      {"{} desbaneó a {}", {"{} unbanned {}", "{} desbaniu {}"}},
      {"{} silenció a {} por {} min", {"{} muted {} for {} min", "{} silenciou {} por {} min"}},
      {"Aviso de {}: {}", {"Notice from {}: {}", "Aviso de {}: {}"}},

      // --- King of the Hill (room.cpp, online_ui.cpp)
      {"pelea (jugador {})", {"fighting (player {})", "lutando (jogador {})"}},
      {" · rey, {} seguidas", {" · king, {} in a row", " · rei, {} seguidas"}},
      {"Mirás esta pelea: esperá tu turno en la fila.",
       {"You are watching this fight: wait for your turn in line.", "Você está assistindo a esta luta: espere sua vez na fila."}},
      {"Estás AFK: mirás sin pelear.", {"You are AFK: you watch without fighting.", "Você está AFK: assiste sem lutar."}},
      {"La fila te saltea hasta que lo saques. Si estás peleando, dejás tu lugar cuando termina esa pelea.",
       {"The line skips you until you turn it off. If you are fighting, you leave your place when that fight ends.",
        "A fila pula você até você desmarcar. Se estiver lutando, você deixa seu lugar quando essa luta terminar."}},
      {"Esa sala de Rey de la colina ya está completa (o es de otra versión)",
       {"That King of the Hill room is full (or of another version)",
        "Essa sala de Rei da colina já está completa (ou é de outra versão)"}},
      {"Sala pública de Rey de la colina: esperando jugadores (de 3 a 4)",
       {"Public King of the Hill room: waiting for players (3 to 4)",
        "Sala pública de Rei da colina: esperando jogadores (de 3 a 4)"}},
      {"Sala privada de Rey de la colina: pasales el código (de 3 a 4 personas)",
       {"Private King of the Hill room: give them the code (3 to 4 people)",
        "Sala privada de Rei da colina: passe o código para eles (de 3 a 4 pessoas)"}},
      {"Mirando · {}° en la fila", {"Watching · #{} in line", "Assistindo · {}º na fila"}},

      // --- Android (mk9-lauta, 2026-12-15): the touch controls' names and the installer on a phone
      {"Golpe adelante", {"Front punch", "Soco frente"}},
      {"Golpe atrás", {"Back punch", "Soco trás"}},
      {"Patada adelante", {"Front kick", "Chute frente"}},
      {"Patada atrás", {"Back kick", "Chute trás"}},
      {"Bloqueo", {"Block", "Bloqueio"}},
      {"Postura", {"Flip stance", "Virar"}},
      {"Pareja", {"Tag", "Dupla"}},
      // (2026-12-23) its pages in the menus' style (ui/start_screens.cpp)
      {"Instalar el juego", {"Install the game", "Instalar o jogo"}},
      {"Hace falta tu copia de Mortal Kombat Komplete Edition de Xbox 360: la imagen .iso del disco, guardada en el "
       "celular.",
       {"You need your copy of Mortal Kombat Komplete Edition for Xbox 360: the disc's .iso image, saved on the phone.",
        "É preciso a sua cópia de Mortal Kombat Komplete Edition de Xbox 360: a imagem .iso do disco, salva no "
        "celular."}},
      {"Se revisa que sea la versión europea y se copian unos 7 GB, una sola vez.",
       {"It is checked to be the European version and about 7 GB are copied, only once.",
        "Verifica-se que é a versão europeia e copiam-se uns 7 GB, uma única vez."}},
      {"Cuando termina, el juego arranca solo y podés borrar la ISO.",
       {"When it ends, the game starts by itself and you can delete the ISO.",
        "Quando termina, o jogo inicia sozinho e você pode apagar a ISO."}},
      {"Con menos de 4 GB de memoria, Android puede cerrar el juego en medio de una pelea.",
       {"With less than 4 GB of memory, Android may close the game in the middle of a fight.",
        "Com menos de 4 GB de memória, o Android pode fechar o jogo no meio de uma luta."}},
      {"Copiando el juego", {"Copying the game", "Copiando o jogo"}},
      {"Tarda unos minutos y se hace una sola vez. Mientras tanto podés usar otra app.",
       {"It takes a few minutes and is done only once. You can use another app meanwhile.",
        "Leva alguns minutos e só é feito uma vez. Enquanto isso, você pode usar outro app."}},
      {"Arrancando el juego...", {"Starting the game...", "Iniciando o jogo..."}},
      {"Este celular no puede con el juego", {"This phone cannot run the game", "Este celular não consegue rodar o jogo"}},
      {"A su GPU ({}) le falta algo que el juego usa para dibujar todo, y sin eso no arranca.",
       {"Its GPU ({}) lacks something the game draws everything with, and without it the game does not start.",
        "Falta à GPU dele ({}) algo que o jogo usa para desenhar tudo, e sem isso ele não inicia."}},
      {"Android no le da Vulkan al juego en este celular, y sin eso no puede dibujar nada.",
       {"On this phone Android gives the game no Vulkan, and without it nothing can be drawn.",
        "Neste celular o Android não dá Vulkan ao jogo, e sem isso ele não consegue desenhar nada."}},
      {"Te lo decimos antes de copiar los 7 GB: así no gastás tiempo ni espacio. En un celular más nuevo, anda.",
       {"We tell you before the 7 GB are copied, so you lose neither time nor space. On a newer phone, it runs.",
        "Avisamos antes de copiar os 7 GB: assim você não perde tempo nem espaço. Em um celular mais novo, ele roda."}},
      {"Instalarlo igual", {"Install it anyway", "Instalar mesmo assim"}},
      {"Este celular", {"This phone", "Este celular"}},
      {"sin Vulkan", {"no Vulkan", "sem Vulkan"}},
      {"Memoria", {"Memory", "Memória"}},
      {"Espacio libre", {"Free space", "Espaço livre"}},
      {"{} GB", {"{} GB", "{} GB"}},
      {"{} GB: es poca", {"{} GB: not much", "{} GB: é pouca"}},
      {"{} GB, faltan {}", {"{} GB, {} short", "{} GB, faltam {}"}},
      {"Si cerrás el juego, la descarga sigue la próxima vez que lo abras.",
       {"If you close the game, the download goes on the next time you open it.",
        "Se você fechar o jogo, o download continua na próxima vez que você abrir."}},
      {"Preparando los trajes de PS Vita", {"Preparing the PS Vita costumes", "Preparando os trajes de PS Vita"}},
      {"Se arman con los archivos de tu juego, una sola vez. Cuando termine, el juego arranca con ellos.",
       {"They are made from your game's files, only once. When it finishes, the game starts with them.",
        "São feitos com os arquivos do seu jogo, uma única vez. Quando terminar, o jogo começa com eles."}},
      {"Si cerrás el juego, sigue la próxima vez que lo abras.",
       {"If you close the game, it goes on the next time you open it.",
        "Se você fechar o jogo, continua na próxima vez que você abrir."}},
      // --- Android: the updater and F2 > Acerca de
      {"Instalar ahora", {"Install now", "Instalar agora"}},
      {"Mandar los logs", {"Send the logs", "Enviar os logs"}},
      {"La v{} está lista: tocá Instalar ahora.", {"v{} is ready: tap Install now.", "A v{} está pronta: toque Instalar agora."}},
      {"No se pudo abrir el instalador de Android.", {"Android's installer could not be opened.", "Não foi possível abrir o instalador do Android."}},
      {"Confirmá la instalación en la ventana de Android. Si Android pide permiso para instalar apps de MK9 by Lauta, "
       "dalo, volvé y tocá Instalar ahora otra vez.",
       {"Confirm the installation in Android's window. If Android asks for permission to install apps from MK9 by "
        "Lauta, allow it, come back and tap Install now again.",
        "Confirme a instalação na janela do Android. Se o Android pedir permissão para instalar apps do MK9 by Lauta, "
        "permita, volte e toque Instalar agora de novo."}},
      // --- Android: F2 > Controles, the touch controls
      {"Controles táctiles", {"Touch controls", "Controles de toque"}},
      {"Botones en la pantalla", {"On-screen buttons", "Botões na tela"}},
      {"Siempre", {"Always", "Sempre"}},
      {"Nunca", {"Never", "Nunca"}},
      {"Automático: se esconden mientras usás un mando y vuelven al tocar la pantalla.",
       {"Automatic: they hide while you use a controller and come back when you touch the screen.",
        "Automático: somem enquanto você usa um controle e voltam ao tocar na tela."}},
      {"Tamaño", {"Size", "Tamanho"}},
      {"Opacidad", {"Opacity", "Opacidade"}},
      {"{}: {} %", {"{}: {} %", "{}: {} %"}},
      {"Vibrar al tocar un botón", {"Vibrate on a button press", "Vibrar ao tocar um botão"}},
      {"Nombres debajo de los botones", {"Names under the buttons", "Nomes embaixo dos botões"}},
      {"Mortal Kombat Komplete Edition para Android, con online con rollback y crossplay con PC.",
       {"Mortal Kombat Komplete Edition for Android, with rollback online and crossplay with PC.",
        "Mortal Kombat Komplete Edition para Android, com online com rollback e crossplay com PC."}},
      {"Tu celular: %s.", {"Your phone: %s.", "Seu celular: %s."}},
      {"La pausa", {"Pause", "A pausa"}},
      {"Deslizar el dedo", {"Swipe", "Deslizar o dedo"}},
      {"Ver más en una ventana", {"See more of a window", "Ver mais de uma janela"}},
      // --- Android: an Adreno's driver (F2 > Gráficos)
      {"Forma de dibujar", {"Way to draw", "Forma de desenhar"}},
      {"El driver del celular", {"The phone's driver", "O driver do celular"}},
      {"Turnip (Mesa)", {"Turnip (Mesa)", "Turnip (Mesa)"}},
      {"El driver del celular, modo cuidadoso", {"The phone's driver, careful mode", "O driver do celular, modo cuidadoso"}},
      {"Turnip (Mesa), modo cuidadoso", {"Turnip (Mesa), careful mode", "Turnip (Mesa), modo cuidadoso"}},
      {"Normal", {"Normal", "Normal"}},
      {"Modo cuidadoso", {"Careful mode", "Modo cuidadoso"}},
      {"Modo cuidadoso, segunda forma", {"Careful mode, second way", "Modo cuidadoso, segunda forma"}},
      {"Automática usa la primera que ande bien en este celular: si el juego se cierra solo, la próxima vez prueba otra. El "
       "modo cuidadoso le pide menos al driver y es un poco más lento: probalo si ves la imagen rota o con parpadeos. "
       "Turnip es un driver libre para los Snapdragon que trae el juego.",
       {"Automatic uses the first one that works on this phone: if the game closes by itself, it tries another one next "
        "time. The careful mode asks less of the driver and is a little slower: try it if the picture is broken or "
        "flickers. Turnip is a free driver for Snapdragon phones that comes with the game.",
        "Automática usa a primeira que funcionar neste celular: se o jogo fechar sozinho, na próxima vez ele tenta outra. "
        "O modo cuidadoso pede menos do driver e é um pouco mais lento: experimente se a imagem aparecer quebrada ou "
        "piscando. Turnip é um driver livre para os Snapdragon que vem com o jogo."}},
      {"Probando la GPU de este celular: tarda unos minutos. No cierres el juego.",
       {"Testing this phone's GPU: it takes a few minutes. Do not close the game.",
        "Testando a GPU deste celular: leva alguns minutos. Não feche o jogo."}},
      {"El driver no puede con {} de los {} dibujos del juego.",
       {"The driver cannot do {} of the game's {} drawings.", "O driver não consegue fazer {} dos {} desenhos do jogo."}},
      {"{} de los {} dibujos del juego salen distintos que en una PC.",
       {"{} of the game's {} drawings come out unlike a PC's.", "{} dos {} desenhos do jogo saem diferentes de um PC."}},
      {"Tu GPU dibuja todo lo del juego igual que una PC.",
       {"Your GPU draws all of the game as a PC does.", "Sua GPU desenha tudo do jogo igual a um PC."}},
      {"El driver puede con todos los dibujos del juego.",
       {"The driver can make all of the game's drawings.", "O driver consegue fazer todos os desenhos do jogo."}},
      {"El driver gráfico del celular falló y el juego se cerró solo. Ahora usa otra forma de dibujar: {}. Si anda bien, "
       "queda así; si no, prueba la que sigue.",
       {"The phone's graphics driver failed and the game closed by itself. It draws another way now: {}. If that works, it "
        "stays so; if not, it tries the next one.",
        "O driver gráfico do celular falhou e o jogo fechou sozinho. Agora ele desenha de outra forma: {}. Se funcionar "
        "bem, fica assim; se não, ele tenta a próxima."}},
      {"El juego se cerró solo después de un cambio en los gráficos, que se deshizo: {}.",
       {"The game closed by itself after a change in the graphics, which has been undone: {}.",
        "O jogo fechou sozinho depois de uma mudança nos gráficos, que foi desfeita: {}."}},
      {"Al celular le faltó memoria y Android cerró el juego: desde ahora usa menos. También ayuda cerrar las otras "
       "aplicaciones antes de jugar.",
       {"The phone ran out of memory and Android closed the game: from now on it uses less. Closing your other apps before "
        "you play helps too.",
        "Faltou memória no celular e o Android fechou o jogo: a partir de agora ele usa menos. Fechar os outros "
        "aplicativos antes de jogar também ajuda."}},
      // --- Android: the game out of the screen (mk9_background.cpp): its notifications
      {"Tocá para volver al juego.", {"Tap to go back to the game.", "Toque para voltar ao jogo."}},
      {"Tu pelea online sigue", {"Your online fight goes on", "Sua luta online continua"}},
      {"La sala {} sigue abierta", {"Room {} is still open", "A sala {} continua aberta"}},
      {"Lo que sigue en segundo plano", {"What goes on in the background", "O que continua em segundo plano"}},
      {"Avisos del juego", {"Game alerts", "Avisos do jogo"}},
      {"Se cerró la sala", {"The room was closed", "A sala foi fechada"}},
      {"Sala {}", {"Room {}", "Sala {}"}},
      {"¡Empieza la pelea!", {"The fight is starting!", "A luta vai começar!"}},
      {"{} está listo", {"{} is ready", "{} está pronto"}},
      {"Pasaron {} minutos con el juego en segundo plano.",
       {"The game was in the background for {} minutes.", "O jogo ficou {} minutos em segundo plano."}},
      {"Instalando el juego", {"Installing the game", "Instalando o jogo"}},
      {"{} % ({} de {} MB)", {"{}% ({} of {} MB)", "{}% ({} de {} MB)"}},
      {"Revisando los archivos...", {"Checking the files...", "Verificando os arquivos..."}},
      {"El juego ya está instalado", {"The game is installed", "O jogo já está instalado"}},
      {"Tocá para jugar.", {"Tap to play.", "Toque para jogar."}},
      {"La instalación se cortó", {"The installation stopped", "A instalação foi interrompida"}},
      {"Terminó: tocá para seguir.", {"Done: tap to go on.", "Terminou: toque para continuar."}},
      {"Avisar con el juego en segundo plano",
       {"Alert me with the game in the background", "Avisar com o jogo em segundo plano"}},
      {"Si salís del juego con una sala abierta, la sala sigue. Una notificación te avisa cuando entra un rival, cuando está "
       "listo o te escribe, y cuando empieza la pelea.",
       {"If you leave the game with a room open, the room goes on. A notification tells you when an opponent comes in, is "
        "ready or writes to you, and when the fight starts.",
        "Se você sair do jogo com uma sala aberta, a sala continua. Uma notificação avisa quando entra um rival, quando ele "
        "está pronto ou escreve, e quando a luta começa."}},
      // --- Android: the touch layout editor
      {"Mover los botones", {"Move the buttons", "Mover os botões"}},
      {"Arrastrá cada botón a donde te quede cómodo.",
       {"Drag each button to where it suits you.", "Arraste cada botão para onde ficar confortável."}},
      {"Tocá un botón para cambiar su tamaño.",
       {"Touch a button to change its size.", "Toque um botão para mudar o tamanho dele."}},
      {"Restablecer", {"Reset", "Restaurar"}},
      {"Palanca", {"Stick", "Alavanca"}},
      {"Pausa", {"Pause", "Pausa"}},
      {"Menú", {"Menu", "Menu"}},
