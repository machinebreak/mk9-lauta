// MK9 online: the online screens in the player's language (i18n.h).

#include "online/i18n.h"

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <rex/cvar.h>
#include <rex/logging.h>

#include "mk9_platform.h"

REXCVAR_DEFINE_STRING(mk9_online_language, "auto", "MK9 Online",
                      "The online screens' language: auto (the game's: English and Portuguese as they are, French, "
                      "German and Italian in English), es, en, pt")
    .allowed({"auto", "es", "en", "pt"});

namespace mk9::i18n {
namespace {

enum Lang { kEs, kEn, kPt };

std::atomic<int> g_chosen{-1};  // ApplyAtStart's, then SetLanguage's

// The texts' language for the game's (the SDK's user_language: 5 Spanish, 9 Portuguese, 1 English, 3 4 6 the others,
// whose texts here are in English).
Lang ForGame(std::string_view game) { return game == "5" ? kEs : game == "9" ? kPt : kEn; }

// mk9-lauta (2026-11-17): the game's language (XGetLanguage's code) for a language's ISO 639-1 code: the six the
// game has (the European Komplete Edition: En, Fr, De, Es, It, Pt), any other in English.
const char* GameCode(std::string_view iso) {
  if (iso == "es") return "5";
  if (iso == "pt") return "9";
  if (iso == "fr") return "4";
  if (iso == "de") return "3";
  if (iso == "it") return "6";
  return "1";
}

const char* GameName(std::string_view game) {
  if (game == "5") return "Spanish";
  if (game == "9") return "Portuguese";
  if (game == "4") return "French";
  if (game == "3") return "German";
  if (game == "6") return "Italian";
  if (game == "1") return "English";
  return "another";
}

// The first letters of a locale's name, lower case ("es" of "es-AR", "es_AR.UTF-8"); empty for C and POSIX.
std::string IsoOf(std::string_view locale) {
  std::string iso;
  for (const char c : locale) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break;
    iso += char(c | 0x20);
  }
  if (iso == "c" || iso == "posix" || iso.size() < 2 || iso.size() > 3) return {};
  return iso;
}

// This PC's language as ISO 639-1 ("es", "en"...; empty: unknown): Windows' display language (the one its own menus
// are in), Linux's LANGUAGE (its first), LC_ALL, LC_MESSAGES or LANG.
std::string SystemIso() {
  // tests: another PC's language (MK9_TEST_SYSTEM_LANGUAGE=en, pt_BR, ru...)
  if (const char* test = std::getenv("MK9_TEST_SYSTEM_LANGUAGE"); test && *test) return IsoOf(test);
#if defined(_WIN32)
  const LANGID id = GetUserDefaultUILanguage();
  wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
  if (LCIDToLocaleName(MAKELCID(id, SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0) > 0) {
    std::string ascii;
    for (const wchar_t* c = name; *c && *c < 0x80; ++c) ascii += char(*c);
    if (std::string iso = IsoOf(ascii); !iso.empty()) return iso;
  }
  switch (PRIMARYLANGID(id)) {
    case LANG_SPANISH: return "es";
    case LANG_ENGLISH: return "en";
    case LANG_PORTUGUESE: return "pt";
    case LANG_FRENCH: return "fr";
    case LANG_GERMAN: return "de";
    case LANG_ITALIAN: return "it";
    default: return {};
  }
#else
  for (const char* var : {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"}) {
    const char* value = std::getenv(var);
    if (!value || !*value) continue;
    const std::string_view v(value);
    if (std::string iso = IsoOf(v.substr(0, v.find(':'))); !iso.empty()) return iso;
  }
  return {};
#endif
}

// A value without its spaces, quotes and comment ("5" of " \"5\"  # Spanish").
std::string Bare(std::string value) {
  if (const size_t hash = value.find('#'); hash != std::string::npos) value.resize(hash);
  std::string out;
  for (const char c : value) {
    if (c != ' ' && c != '\t' && c != '"' && c != '\'' && c != '\r') out += c;
  }
  return out;
}

// The game's language the player chose: user_language on the command line, in REX_USER_LANGUAGE (the SDK's cvars
// from the environment) or in mk9.toml (the first start's steps and F2 write it there). Empty: none, the PC's then.
std::string PlayerGameLanguage() {
  const std::vector<std::string> args = platform::OwnArguments();
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (a.rfind("--user_language", 0) != 0) continue;
    if (const size_t eq = a.find('='); eq != std::string::npos) return Bare(a.substr(eq + 1));
    return i + 1 < args.size() ? Bare(args[i + 1]) : std::string("?");
  }
  if (const char* env = std::getenv("REX_USER_LANGUAGE"); env && *env) return Bare(env);
  std::ifstream in(platform::ExeDir() / "mk9.toml");
  for (std::string line; std::getline(in, line);) {
    const size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos || line.compare(i, 13, "user_language") != 0) continue;
    const size_t j = line.find_first_not_of(" \t", i + 13);
    if (j == std::string::npos || line[j] != '=') continue;
    if (std::string value = Bare(line.substr(j + 1)); !value.empty()) return value;
  }
  return {};
}

Lang Current() {
  if (const int chosen = g_chosen.load(std::memory_order_relaxed); chosen >= 0) return Lang(chosen);
  // before the start's ApplyAtStart (the installer's window, before the SDK reads mk9.toml): the player's language,
  // else this PC's
  static const Lang early = [] {
    const std::string chosen = PlayerGameLanguage();
    return ForGame(chosen.empty() ? GameCode(SystemIso()) : chosen);
  }();
  return early;
}

struct Text {
  const char* en;
  const char* pt;
};

const std::unordered_map<std::string_view, Text>& Table() {
  static const std::unordered_map<std::string_view, Text> table = {
      // lobby refusals
      {"Más despacio: un mensaje por segundo.", {"Slow down: one message a second.", "Mais devagar: uma mensagem por segundo."}},
      {"En el chat no se pueden pasar links.", {"Links are not allowed in the chat.", "Não é permitido enviar links no chat."}},
      {"Estás silenciado por un rato.", {"You are muted for a while.", "Você está silenciado por um tempo."}},
      {"No podés escribir en el chat.", {"You cannot write in the chat.", "Você não pode escrever no chat."}},
      {"Ese nombre está reservado.", {"That name is reserved.", "Esse nome está reservado."}},
      {"El nombre no puede quedar vacío.", {"The name cannot be empty.", "O nome não pode ficar vazio."}},
      // the connection
      {"Ping {:.0f} ms - variación {:.0f} ms - {:.0f}% perdidos - {}",
       {"Ping {:.0f} ms - jitter {:.0f} ms - {:.0f}% lost - {}", "Ping {:.0f} ms - variação {:.0f} ms - {:.0f}% perdidos - {}"}},
      {"por relay (TURN)", {"through a relay (TURN)", "por relay (TURN)"}},
      {"conexión directa", {"direct connection", "conexão direta"}},
      {"Conexión inestable (%.0f%% perdidos, variación %.0f ms)",
       {"Unstable connection (%.0f%% lost, jitter %.0f ms)", "Conexão instável (%.0f%% perdidos, variação %.0f ms)"}},
      // the window
      {"Online  (F1 para mostrar u ocultar)", {"Online  (F1 to show or hide)", "Online  (F1 para mostrar ou ocultar)"}},
      {"El online está apagado (mk9_lobby_url vacío).", {"Online is off (mk9_lobby_url empty).", "O online está desligado (mk9_lobby_url vazio)."}},
      {"Sala", {"Room", "Sala"}},
      {"Salas", {"Rooms", "Salas"}},
      {"Chat global", {"Global chat", "Chat global"}},
      {"Elegí tu nombre de usuario para jugar online. Es el que ven los demás en las salas y en el chat (de 2 a 20 letras).",
       {"Choose your username to play online. It is what the others see in the rooms and the chat (2 to 20 letters).",
        "Escolha seu nome de usuário para jogar online. É o que os outros veem nas salas e no chat (de 2 a 20 letras)."}},
      {"Guardar", {"Save", "Salvar"}},
      {"Cancelar", {"Cancel", "Cancelar"}},
      {"El nombre tiene que tener por lo menos 2 letras.", {"The name must have at least 2 letters.", "O nome precisa ter pelo menos 2 letras."}},
      {"Conectado", {"Connected", "Conectado"}},
      {"- %d en línea", {"- %d online", "- %d online"}},
      {"Conectando al lobby...", {"Connecting to the lobby...", "Conectando ao lobby..."}},
      {"Sin conexión con el lobby: reintentando", {"No connection to the lobby: retrying", "Sem conexão com o lobby: tentando de novo"}},
      {"Desconectado", {"Disconnected", "Desconectado"}},
      {"Sos:", {"You:", "Você:"}},
      {"Cambiar", {"Change", "Mudar"}},
      {"Aviso: %s", {"Notice: %s", "Aviso: %s"}},
      // the rooms
      {"Partida rápida", {"Quick match", "Partida rápida"}},
      {"Crear sala pública", {"Create public room", "Criar sala pública"}},
      {"Crear sala privada", {"Create private room", "Criar sala privada"}},
      {"Unirse con código:", {"Join with a code:", "Entrar com código:"}},
      {"Unirse", {"Join", "Entrar"}},
      {"Salas abiertas (%d)", {"Open rooms (%d)", "Salas abertas (%d)"}},
      {"Ping aprox.", {"Est. ping", "Ping aprox."}},
      {"Estado", {"Status", "Estado"}},
      {"Estimado por la distancia entre los dos países; el real se ve al entrar.",
       {"Estimated from the distance between the two countries; the real one shows once you join.",
        "Estimado pela distância entre os dois países; o real aparece ao entrar."}},
      {"Entrar", {"Join", "Entrar"}},
      {"esperando", {"waiting", "esperando"}},
      {"jugando", {"playing", "jogando"}},
      // the room
      {"Sala %s", {"Room %s", "Sala %s"}},
      {"pública", {"public", "pública"}},
      {"privada", {"private", "privada"}},
      {"Copiar código", {"Copy code", "Copiar código"}},
      {"Host: vos (", {"Host: you (", "Host: você ("}},
      {"Rival:", {"Opponent:", "Rival:"}},
      {"Vos:", {"You:", "Você:"}},
      {"Pelea con rollback", {"Fight with rollback", "Luta com rollback"}},
      {"Menús en lockstep", {"Menus in lockstep", "Menus em lockstep"}},
      {"El host (jugador 1) lleva los menús hasta VERSUS; el rival se suma con START en la pantalla de 2 jugadores. "
       "Después cada uno elige su luchador.",
       {"The host (player 1) goes through the menus to VERSUS; the opponent joins with START on the 2-player screen. "
        "Then each one picks a fighter.",
        "O host (jogador 1) navega pelos menus até VERSUS; o rival entra com START na tela de 2 jogadores. Depois cada "
        "um escolhe seu lutador."}},
      {"Terminar la sesión y volver al lobby", {"End the session and go back to the lobby", "Encerrar a sessão e voltar ao lobby"}},
      {"Cancelar listo", {"Not ready", "Cancelar pronto"}},
      {"Estoy listo", {"I'm ready", "Estou pronto"}},
      {"Somos dos en esta PC (dos contra dos de a cuatro)",
       {"Two of us at this PC (two vs two with four players)", "Somos dois neste PC (dois contra dois com quatro)"}},
      {"El mando 1 es uno y el mando 2 (o el teclado como jugador 2, en F2 > Controles) es el otro. Si en la otra PC "
       "también son dos, juegan los cuatro en 4 JUGADORES > MODO VERSUS.",
       {"Controller 1 is one player and controller 2 (or the keyboard as player 2, in F2 > Controls) is the other. If "
        "there are two at the other PC too, the four play in 4 JUGADORES > MODO VERSUS.",
        "O controle 1 é um e o controle 2 (ou o teclado como jogador 2, em F2 > Controles) é o outro. Se no outro PC "
        "também são dois, os quatro jogam em 4 JUGADORES > MODO VERSUS."}},
      {"Los cuatro: en el menú principal, RB hasta 4 JUGADORES > MODO VERSUS. En ELIGE TU EQUIPO cada uno mueve su "
       "mando a un lado y aprieta A; el relevo es con LB.",
       {"All four: in the main menu, RB until 4 JUGADORES > MODO VERSUS. In ELIGE TU EQUIPO each one moves their "
        "controller to a side and presses A; tag with LB.",
        "Os quatro: no menu principal, RB até 4 JUGADORES > MODO VERSUS. Em ELIGE TU EQUIPO cada um move seu "
        "controle para um lado e aperta A; a troca é com LB."}},
      {"Los tres: en el menú principal, RB hasta 3 JUGADORES > MODO VERSUS. En ELIGE TU EQUIPO cada uno mueve su "
       "mando a un lado y aprieta A; el que queda solo elige dos luchadores.",
       {"All three: in the main menu, RB until 3 JUGADORES > MODO VERSUS. In ELIGE TU EQUIPO each one moves their "
        "controller to a side and presses A; the one alone on a team picks two fighters.",
        "Os três: no menu principal, RB até 3 JUGADORES > MODO VERSUS. Em ELIGE TU EQUIPO cada um move seu "
        "controle para um lado e aperta A; quem fica sozinho escolhe dois lutadores."}},
      {"%s y otro jugador juegan desde la misma PC.",
       {"%s and another player play from the same PC.", "%s e outro jogador jogam do mesmo PC."}},
      {"%s está listo", {"%s is ready", "%s está pronto"}},
      {"%s todavía no está listo", {"%s is not ready yet", "%s ainda não está pronto"}},
      {"Cuando los dos estén listos, el juego arranca de nuevo ya conectado.",
       {"When both are ready, the game starts again, already connected.",
        "Quando os dois estiverem prontos, o jogo reinicia já conectado."}},
      {"Arrancando la pelea...", {"Starting the fight...", "Iniciando a luta..."}},
      {"Salir de la sala", {"Leave the room", "Sair da sala"}},
      {"Chat de la sala", {"Room chat", "Chat da sala"}},
      {"Enviar", {"Send", "Enviar"}},
      // silenced players
      {"Silenciados (%d)", {"Muted (%d)", "Silenciados (%d)"}},
      {"Quitar", {"Remove", "Remover"}},
      {"Silenciar (no ver sus mensajes ni sus salas)", {"Mute (hide their messages and rooms)", "Silenciar (não ver suas mensagens nem suas salas)"}},
      // the session
      {"el rival", {"the opponent", "o rival"}},
      {" - retraso {}", {" - delay {}", " - atraso {}"}},
      {"Esperando a %s... %.0f s", {"Waiting for %s... %.0f s", "Esperando %s... %.0f s"}},
      {"Las dos partidas dejaron de coincidir: mandá logs\\session_*.mk9net",
       {"The two games stopped matching: send logs\\session_*.mk9net", "As duas partidas deixaram de coincidir: envie logs\\session_*.mk9net"}},
      {"Conectando con %s...", {"Connecting to %s...", "Conectando com %s..."}},
      {"Saliste de la sesión.", {"You left the session.", "Você saiu da sessão."}},
      {"{} se fue de la sesión.", {"{} left the session.", "{} saiu da sessão."}},
      {"Se cortó la conexión con {}.", {"The connection with {} was lost.", "A conexão com {} caiu."}},
      // mk9-lauta (2026-12-11): what the silence usually is
      {"{} dejó de responder: se le cerró o se le congeló el juego, o se le cortó internet.",
       {"{} stopped answering: their game closed or froze, or their internet dropped.",
        "{} parou de responder: o jogo fechou ou travou, ou a internet caiu."}},
      {"¡QUITALITY! {} dejó la pelea: cuenta como ganada para vos.",
       {"QUITALITY! {} left the fight: it counts as a win for you.",
        "QUITALITY! {} saiu da luta: conta como vitória para você."}},
      {"El juego no es la ventana activa: el teclado no le llega.",
       {"The game is not the active window: the keyboard does not reach it.",
        "O jogo não é a janela ativa: o teclado não chega a ele."}},
      {"Hacé clic en la ventana del juego (los mandos siguen andando).",
       {"Click on the game's window (the controllers keep working).",
        "Clique na janela do jogo (os controles continuam funcionando)."}},
      {"Dejaste la pelea a la mitad: cuenta como perdida.",
       {"You left the fight halfway: it counts as a loss.", "Você saiu da luta no meio: conta como derrota."}},
      {"Las dos partidas dejaron de coincidir (se desincronizaron).",
       {"The two games stopped matching (they desynced).", "As duas partidas deixaram de coincidir (dessincronizaram)."}},
      {"No se pudo conectar con {}.", {"Could not connect to {}.", "Não foi possível conectar com {}."}},
      {"{} tiene otra versión de mk9-lauta: {} (vos: {}).\nPara jugar online tienen que tener la misma: actualicen los dos "
       "(F2 > Acerca de).",
       {"{} has another version of mk9-lauta: {} (you: {}).\nTo play online you both need the same one: update both "
        "(F2 > About).",
        "{} tem outra versão do mk9-lauta: {} (você: {}).\nPara jogar online vocês precisam da mesma: atualizem os dois "
        "(F2 > Sobre)."}},
      {"0.2.0 o anterior", {"0.2.0 or older", "0.2.0 ou anterior"}},
      {"La sesión terminó.", {"The session ended.", "A sessão terminou."}},
      {"Fin de la sesión", {"Session over", "Fim da sessão"}},
      {"Volvés al lobby en %d s.", {"Back to the lobby in %d s.", "Voltando ao lobby em %d s."}},
      {"Volver al lobby ahora", {"Back to the lobby now", "Voltar ao lobby agora"}},
      // the room's own lines and statuses (room.cpp)
      {"Sala de {}", {"{}'s room", "Sala de {}"}},
      {"Entrando a la sala {}...", {"Joining room {}...", "Entrando na sala {}..."}},
      {"El rival", {"The opponent", "O rival"}},
      {"Esperando un rival", {"Waiting for an opponent", "Esperando um rival"}},
      {"Arranca la pelea", {"The fight is starting", "A luta vai começar"}},
      {"Rival en la sala", {"Opponent in the room", "Rival na sala"}},
      {"{} entró a la sala", {"{} joined the room", "{} entrou na sala"}},
      {"En la sala de {}", {"In {}'s room", "Na sala de {}"}},
      {"Entraste a la sala de {}", {"You joined {}'s room", "Você entrou na sala de {}"}},
      {"Esa sala ya tiene dos jugadores", {"That room already has two players", "Essa sala já tem dois jogadores"}},
      // mk9-lauta (2026-11-17): rooms of four (two against two, each at a PC)
      {"Sala pública de 2 contra 2: esperando jugadores",
       {"Public 2 vs 2 room: waiting for players", "Sala pública de 2 contra 2: esperando jogadores"}},
      {"Sala privada de 2 contra 2: pasales el código a los otros tres",
       {"Private 2 vs 2 room: give the code to the other three", "Sala privada de 2 contra 2: passe o código para os outros três"}},
      {"Esperando jugadores", {"Waiting for players", "Esperando jogadores"}},
      {"{} de {} personas en la sala", {"{} of {} people in the room", "{} de {} pessoas na sala"}},
      {"Esa sala de 2 contra 2 ya está completa (o es de otra versión)",
       {"That 2 vs 2 room is full (or of another version)", "Essa sala de 2 contra 2 já está cheia (ou é de outra versão)"}},
      {"Alguien", {"Someone", "Alguém"}},
      {" y ", {" and ", " e "}},
      {"Partida rápida 2 contra 2", {"Quick match 2 vs 2", "Partida rápida 2 contra 2"}},
      {"Entrás a una sala de 2 contra 2 que esté esperando (o abrís una): juegan cuatro, cada uno desde su PC.",
       {"You join a 2 vs 2 room that is waiting (or open one): four play, each from their own PC.",
        "Você entra numa sala de 2 contra 2 que esteja esperando (ou abre uma): jogam quatro, cada um do seu PC."}},
      {"Sala de 2 contra 2 (cuatro personas)", {"2 vs 2 room (four people)", "Sala de 2 contra 2 (quatro pessoas)"}},
      {"Sala de 2 contra 2: %d de 4 personas", {"2 vs 2 room: %d of 4 people", "Sala de 2 contra 2: %d de 4 pessoas"}},
      {"Jugador", {"Player", "Jogador"}},
      {" · dos en esa PC", {" · two at that PC", " · dois nesse PC"}},
      {"listo", {"ready", "pronto"}},
      {"todavía no está listo", {"not ready yet", "ainda não está pronto"}},
      {"Empezar la pelea", {"Start the fight", "Começar a luta"}},
      {"Cuando estén todos listos, empezá la pelea: con cuatro juegan 2 contra 2, con tres 2 contra 1. El juego arranca "
       "de nuevo ya conectado.",
       {"When everyone is ready, start the fight: with four it is 2 vs 2, with three 2 vs 1. The game starts again "
        "already connected.",
        "Quando todos estiverem prontos, comece a luta: com quatro jogam 2 contra 2, com três 2 contra 1. O jogo "
        "começa de novo já conectado."}},
      {"Cuando estén todos listos, el host empieza la pelea y el juego arranca de nuevo ya conectado.",
       {"When everyone is ready, the host starts the fight and the game starts again already connected.",
        "Quando todos estiverem prontos, o host começa a luta e o jogo começa de novo já conectado."}},
      {"{} se fue de la sala", {"{} left the room", "{} saiu da sala"}},
      {"{} se desconectó", {"{} disconnected", "{} se desconectou"}},
      {"Sala pública: esperando un rival", {"Public room: waiting for an opponent", "Sala pública: esperando um rival"}},
      {"Sala privada: pasale el código a tu rival", {"Private room: give the code to your opponent", "Sala privada: passe o código para o seu rival"}},
      {"El código tiene que tener de 4 a 8 letras o números", {"The code must have 4 to 8 letters or digits", "O código precisa ter de 4 a 8 letras ou números"}},
      {"Buscando rival...", {"Looking for an opponent...", "Procurando rival..."}},
      {"Saliste de la sala", {"You left the room", "Você saiu da sala"}},
      {"Conectando con el rival", {"Connecting to the opponent", "Conectando com o rival"}},
      {"Nadie esperando: tu sala quedó abierta para el próximo que busque",
       {"Nobody waiting: your room stays open for the next one who looks", "Ninguém esperando: sua sala ficou aberta para o próximo que procurar"}},
      {"La sala {} no responde", {"Room {} does not answer", "A sala {} não responde"}},
      // spectators (feed.h)
      {"Mirar", {"Watch", "Assistir"}},
      {"Mirando:", {"Watching:", "Assistindo:"}},
      {"Pidiendo la partida al host...", {"Asking the host for the match...", "Pedindo a partida ao host..."}},
      {"Dejar de mirar", {"Stop watching", "Parar de assistir"}},
      {"Alcanzando el vivo... (%.0f s)", {"Catching up with the live match... (%.0f s)", "Alcançando o ao vivo... (%.0f s)"}},
      {"%.1f s detrás del vivo", {"%.1f s behind live", "%.1f s atrás do ao vivo"}},
      {"La repetición se desvió de la partida.", {"The playback drifted from the match.", "A reprodução se desviou da partida."}},
      {"%d mirando", {"%d watching", "%d assistindo"}},
      {"No se pudo traer la partida.", {"The match could not be fetched.", "Não foi possível trazer a partida."}},
      {"Replays", {"Replays", "Replays"}},
      {"Conexión lenta: los menús responden con retraso",
       {"Slow connection: the menus answer late", "Conexão lenta: os menus respondem com atraso"}},
      {"Sin noticias de %s", {"No word from %s", "Sem notícias de %s"}},
      {"Si no vuelve, la sesión termina en %d s.",
       {"If they do not come back, the session ends in %d s.", "Se não voltar, a sessão termina em %d s."}},
      {"Puede ser su conexión o la tuya: el juego sigue en cuanto llegue.",
       {"It may be their connection or yours: the game goes on as soon as it arrives.",
        "Pode ser a conexão dele ou a sua: o jogo continua assim que chegar."}},
      {"Ver", {"Watch", "Ver"}},
      {"Cada sesión online queda grabada (las últimas 10): verla la juega de nuevo desde el principio, los menús rápido "
       "y las peleas a su ritmo.",
       {"Every online session is recorded (the last 10): watching one plays it again from the start, the menus fast and "
        "the fights at their pace.",
        "Cada sessão online fica gravada (as últimas 10): vê-la joga de novo desde o começo, os menus rápido e as lutas "
        "no seu ritmo."}},
      {"Todavía no hay sesiones grabadas.", {"No sessions recorded yet.", "Ainda não há sessões gravadas."}},
      {"Replay", {"Replay", "Replay"}},
      {"Adelantando los menús...", {"Skipping the menus...", "Adiantando os menus..."}},
      {"El replay terminó.", {"The replay is over.", "O replay terminou."}},
      {"No se pudo leer el replay.", {"The replay could not be read.", "Não foi possível ler o replay."}},
      {"Este replay es de otra versión de mk9-lauta: no se puede ver con esta.",
       {"This replay is from another version of mk9-lauta: it cannot be watched with this one.",
        "Este replay é de outra versão do mk9-lauta: não pode ser visto com esta."}},
      {"Hubo un desync: el reporte quedó en la carpeta logs.",
       {"There was a desync: its report is in the logs folder.", "Houve um desync: o relatório ficou na pasta logs."}},
      {"Abrir el reporte del desync", {"Open the desync report", "Abrir o relatório do desync"}},
      {"La partida se juega con otra versión de mk9-lauta: para mirarla hay que tener la misma (F2 > Acerca de).",
       {"The match is played with another version of mk9-lauta: to watch it you need the same one (F2 > About).",
        "A partida é jogada com outra versão do mk9-lauta: para assisti-la é preciso ter a mesma (F2 > Sobre)."}},
      {"{} todavía no tiene a Kratos (se le descarga solo): cuando le termine, tiene que reiniciar el juego para pelear "
       "online con vos.",
       {"{} does not have Kratos yet (he downloads by himself): once it is done, they must restart the game to fight "
        "you online.",
        "{} ainda não tem o Kratos (ele baixa sozinho): quando terminar, precisa reiniciar o jogo para lutar online "
        "com você."}},
      {"{} ya tiene a Kratos y vos todavía no: se está descargando solo (abajo a la derecha del menú). Cuando termine, "
       "reiniciá el juego.",
       {"{} already has Kratos and you do not yet: he is downloading by himself (bottom right of the menu). When it is "
        "done, restart the game.",
        "{} já tem o Kratos e você ainda não: ele está baixando sozinho (embaixo à direita do menu). Quando terminar, "
        "reinicie o jogo."}},
      {"La partida se juega con Kratos y vos todavía no lo tenés: se descarga solo; cuando termine, reiniciá el juego.",
       {"The match is played with Kratos and you do not have him yet: he downloads by himself; when it is done, "
        "restart the game.",
        "A partida é jogada com o Kratos e você ainda não o tem: ele baixa sozinho; quando terminar, reinicie o jogo."}},
      {"Los jugadores de esta partida todavía no tienen a Kratos: para mirarla hay que tener lo mismo que ellos.",
       {"The players of this match do not have Kratos yet: to watch it you need what they have.",
        "Os jogadores desta partida ainda não têm o Kratos: para assistir é preciso ter o mesmo que eles."}},
      {"{} tiene los trajes de PS Vita y vos no (F2 > Controles, y reiniciá el juego): para pelear online tienen que "
       "tener lo mismo.",
       {"{} has the PS Vita costumes and you do not (F2 > Controls, then restart the game): to fight online you both "
        "need the same.",
        "{} tem os trajes de PS Vita e você não (F2 > Controles, e reinicie o jogo): para lutar online vocês precisam "
        "ter o mesmo."}},
      {"{} no tiene los trajes de PS Vita (una versión anterior de mk9-lauta, o los apagó en F2): para pelear online "
       "tienen que tener lo mismo.",
       {"{} does not have the PS Vita costumes (an older version of mk9-lauta, or they turned them off in F2): to fight "
        "online you both need the same.",
        "{} não tem os trajes de PS Vita (uma versão anterior do mk9-lauta, ou desligou no F2): para lutar online "
        "vocês precisam ter o mesmo."}},
      {"{} tiene otra versión de los trajes de PS Vita: para pelear online tienen que tener la misma versión de "
       "mk9-lauta (F2 > Acerca de).",
       {"{} has another version of the PS Vita costumes: to fight online you both need the same version of mk9-lauta "
        "(F2 > About).",
        "{} tem outra versão dos trajes de PS Vita: para lutar online vocês precisam ter a mesma versão do mk9-lauta "
        "(F2 > Sobre)."}},
      {"La partida se juega sin los trajes de PS Vita y vos los tenés: para mirarla hay que tener lo mismo que los "
       "jugadores (F2 > Controles, y reiniciá el juego).",
       {"The match is played without the PS Vita costumes and you have them: to watch it you need what the players "
        "have (F2 > Controls, then restart the game).",
        "A partida é jogada sem os trajes de PS Vita e você os tem: para assistir é preciso ter o mesmo que os "
        "jogadores (F2 > Controles, e reinicie o jogo)."}},
      {"La partida se juega con los trajes de PS Vita y vos no los tenés: para mirarla hay que tener lo mismo que los "
       "jugadores (F2 > Controles, y reiniciá el juego).",
       {"The match is played with the PS Vita costumes and you do not have them: to watch it you need what the "
        "players have (F2 > Controls, then restart the game).",
        "A partida é jogada com os trajes de PS Vita e você não os tem: para assistir é preciso ter o mesmo que os "
        "jogadores (F2 > Controles, e reinicie o jogo)."}},
      {"{} todavía no tiene los trajes de PS Vita que se descargan aparte: tiene que cerrar el juego y volver a "
       "abrirlo para que se le descarguen.",
       {"{} does not have the PS Vita costumes that are downloaded separately yet: they have to close the game and "
        "open it again to get them.",
        "{} ainda não tem os trajes de PS Vita que são baixados à parte: precisa fechar o jogo e abrir de novo para "
        "que sejam baixados."}},
      {"{} tiene los trajes de PS Vita que se descargan aparte y vos todavía no: cerrá el juego y volvé a abrirlo "
       "para que se descarguen.",
       {"{} has the PS Vita costumes that are downloaded separately and you do not yet: close the game and open it "
        "again to download them.",
        "{} tem os trajes de PS Vita que são baixados à parte e você ainda não: feche o jogo e abra de novo para "
        "baixá-los."}},
      {"La partida se juega con los trajes de PS Vita que se descargan aparte y vos todavía no los tenés: cerrá el "
       "juego y volvé a abrirlo para que se descarguen.",
       {"The match is played with the PS Vita costumes that are downloaded separately and you do not have them yet: "
        "close the game and open it again to download them.",
        "A partida é jogada com os trajes de PS Vita que são baixados à parte e você ainda não os tem: feche o jogo e "
        "abra de novo para baixá-los."}},
      {"La partida se juega sin los trajes de PS Vita que se descargan aparte (un jugador todavía no los tiene): para "
       "mirarla hay que tener lo mismo que los jugadores.",
       {"The match is played without the PS Vita costumes that are downloaded separately (a player does not have them "
        "yet): to watch it you need what the players have.",
        "A partida é jogada sem os trajes de PS Vita que são baixados à parte (um jogador ainda não os tem): para "
        "assistir é preciso ter o mesmo que os jogadores."}},
      {"La partida se juega con otra versión de los trajes de PS Vita: para mirarla hay que tener la misma versión de "
       "mk9-lauta (F2 > Acerca de).",
       {"The match is played with another version of the PS Vita costumes: to watch it you need the same version of "
        "mk9-lauta (F2 > About).",
        "A partida é jogada com outra versão dos trajes de PS Vita: para assistir é preciso ter a mesma versão do "
        "mk9-lauta (F2 > Sobre)."}},
      {"Kratos listo: aparece la próxima vez que abras el juego",
       {"Kratos is ready: he appears the next time you open the game",
        "Kratos pronto: ele aparece na próxima vez que você abrir o jogo"}},
      {"Descargando a Kratos… {}%", {"Downloading Kratos… {}%", "Baixando o Kratos… {}%"}},
      {"La sala ya tiene el máximo de espectadores.",
       {"The room already has as many spectators as it takes.", "A sala já tem o máximo de espectadores."}},
      {"La partida que mirabas terminó.", {"The match you were watching ended.", "A partida que você assistia terminou."}},
      {"Mirando una partida online", {"Watching an online match", "Assistindo uma partida online"}},
      // the profile (stats.h)
      {"Perfil", {"Profile", "Perfil"}},
      {"(%d V - %d D)", {"(%d W - %d L)", "(%d V - %d D)"}},
      // mk9-lauta (2026-11-17): the fights' plates
      {"{}V {}D", {"{}W {}L", "{}V {}D"}},
      {" · racha {}", {" · streak {}", " · sequência {}"}},
      {"Todavía no jugaste partidas online.", {"You have not played online matches yet.", "Você ainda não jogou partidas online."}},
      {"Partidas: %d - Ganadas: %d - Perdidas: %d", {"Matches: %d - Won: %d - Lost: %d", "Partidas: %d - Vitórias: %d - Derrotas: %d"}},
      {"(%.0f%% ganadas)", {"(%.0f%% won)", "(%.0f%% vitórias)"}},
      {"Tus personajes:", {"Your characters:", "Seus personagens:"}},
      {"Últimas partidas", {"Latest matches", "Últimas partidas"}},
      {"Fecha", {"Date", "Data"}},
      {"Rival", {"Opponent", "Rival"}},
      {"Resultado", {"Result", "Resultado"}},
      {"Personajes", {"Characters", "Personagens"}},
      {"Ganaste", {"Won", "Venceu"}},
      {"Perdiste", {"Lost", "Perdeu"}},
      // Discord's Rich Presence (discord.h)
      {"En los menús", {"In the menus", "Nos menus"}},
      {"En el lobby online", {"In the online lobby", "No lobby online"}},
      {"En una sala online", {"In an online room", "Em uma sala online"}},
      {"con {}", {"with {}", "com {}"}},
      {"Online: en los menús", {"Online: in the menus", "Online: nos menus"}},
      {"Peleando online", {"Fighting online", "Lutando online"}},
      {"vs {}", {"vs {}", "vs {}"}},
      // the first start's steps (first_run_ui.cpp, F3)
      {"Para tener a mano:",
       {"Good to know:", "Para ter à mão:"}},
      {"El online: salas, chat global, tu perfil y los replays",
       {"Online: rooms, global chat, your profile and replays", "O online: salas, chat global, seu perfil e os replays"}},
      {"Las opciones: gráficos, controles, pantalla e idioma",
       {"Options: graphics, controls, display and language", "As opções: gráficos, controles, tela e idioma"}},
      {"Pantalla completa o ventana",
       {"Full screen or window", "Tela cheia ou janela"}},
      {"BACK + Y (mando)",
       {"BACK + Y (controller)", "BACK + Y (controle)"}},
      {"BACK + START (mando)",
       {"BACK + START (controller)", "BACK + START (controle)"}},
      {"El online",
       {"Online", "O online"}},
      {"Las opciones",
       {"Options", "As opções"}},
      {"Cambiar de pestaña",
       {"Change tabs", "Mudar de aba"}},
      {"Volver o cerrar",
       {"Back or close", "Voltar ou fechar"}},
      {"Paso %d de 4",
       {"Step %d of 4", "Passo %d de 4"}},
      {"¡Bienvenido a mk9-lauta!",
       {"Welcome to mk9-lauta!", "Bem-vindo ao mk9-lauta!"}},
      {"Mortal Kombat Komplete Edition en tu PC, con online y rollback.",
       {"Mortal Kombat Komplete Edition on your PC, with online play and rollback.", "Mortal Kombat Komplete Edition no seu PC, com online e rollback."}},
      {"Cuatro pasos y a jugar: el idioma, tu nombre para el online, la calidad de los gráficos y el mando. Todo se puede cambiar después: F2 abre las opciones y F1 el online (con el mando, BACK + START y BACK + Y).",
       {"Four steps and you are playing: the language, your online name, the graphics quality and the controller. Everything can be changed later: F2 opens the options and F1 the online screens (with a controller, BACK + START and BACK + Y).", "Quatro passos e pronto: o idioma, seu nome online, a qualidade gráfica e o controle. Tudo pode ser mudado depois: F2 abre as opções e F1 o online (com o controle, BACK + START e BACK + Y)."}},
      {"Empezar",
       {"Start", "Começar"}},
      {"Saltar",
       {"Skip", "Pular"}},
      {"Idioma",
       {"Language", "Idioma"}},
      {"El idioma de los textos del juego (en español el Modo Historia está doblado). Las pantallas del online van en español, inglés o portugués.",
       {"The language of the game's texts (in Spanish the Story Mode is dubbed). The online screens are in Spanish, English or Portuguese.", "O idioma dos textos do jogo (em espanhol o Modo História é dublado). As telas do online ficam em espanhol, inglês ou português."}},
      {"El juego cambia de idioma al volver a abrirlo: al final podés reiniciarlo.",
       {"The game changes its language when it starts again: you can restart it at the end.", "O jogo muda de idioma ao ser aberto de novo: no final você pode reiniciá-lo."}},
      {"Siguiente",
       {"Next", "Próximo"}},
      {"Atrás",
       {"Back", "Voltar"}},
      {"Tu nombre online",
       {"Your online name", "Seu nome online"}},
      {"Es el que ven los demás en las salas y en el chat (de 2 a 20 letras). Si lo dejás vacío, lo elegís después en F1.",
       {"It is what the others see in the rooms and the chat (2 to 20 letters). Leave it empty to choose it later in F1.", "É o que os outros veem nas salas e no chat (de 2 a 20 letras). Se deixar vazio, você escolhe depois no F1."}},
      {"Calidad de los gráficos",
       {"Graphics quality", "Qualidade gráfica"}},
      {"Tu PC: %s.",
       {"Your PC: %s.", "Seu PC: %s."}},
      {"placa de video desconocida",
       {"unknown graphics card", "placa de vídeo desconhecida"}},
      {" GB de RAM",
       {" GB of RAM", " GB de RAM"}},
      {"Para ella elegimos «%s». Si el juego no va fluido, probá una más baja.",
       {"We chose “%s” for it. If the game does not run smoothly, try a lower one.", "Para ele escolhemos “%s”. Se o jogo não rodar liso, tente uma mais baixa."}},
      {"Muy baja",
       {"Very low", "Muito baixa"}},
      {"Baja",
       {"Low", "Baixa"}},
      {"Consola",
       {"Console", "Console"}},
      {"Alta",
       {"High", "Alta"}},
      {"Ultra",
       {"Ultra", "Ultra"}},
      {"Para PCs con gráficos integrados viejos o 4 GB de RAM: 480p, y si no llega a 60 se dibuja uno de cada dos cuadros.",
       {"For PCs with old integrated graphics or 4 GB of RAM: 480p, and below 60 one frame in two is drawn.", "Para PCs com gráficos integrados antigos ou 4 GB de RAM: 480p, e abaixo de 60 se desenha um de cada dois quadros."}},
      {"Para PCs con poca placa de video: 480p, como en la consola.",
       {"For PCs with a modest graphics card: 480p, as on the console.", "Para PCs com pouca placa de vídeo: 480p, como no console."}},
      {"Como en la Xbox 360: 720p.",
       {"As on the Xbox 360: 720p.", "Como no Xbox 360: 720p."}},
      {"1080p, sombras nítidas, texturas filtradas.",
       {"1080p, sharp shadows, filtered textures.", "1080p, sombras nítidas, texturas filtradas."}},
      {"1440p y todo al máximo: para placas de video potentes.",
       {"1440p and everything at its best: for strong graphics cards.", "1440p e tudo no máximo: para placas de vídeo potentes."}},
      {"El mando",
       {"The controller", "O controle"}},
      {"Jugador %d: %s",
       {"Player %d: %s", "Jogador %d: %s"}},
      {"Ningún mando conectado. Los de Xbox, PlayStation y Switch Pro andan apenas se conectan. Sin mando jugás con el teclado: F2 > Controles muestra y cambia las teclas.",
       {"No controller connected. Xbox, PlayStation and Switch Pro controllers work as soon as they are connected. Without one you play with the keyboard: F2 > Controls shows and changes the keys.", "Nenhum controle conectado. Os de Xbox, PlayStation e Switch Pro funcionam assim que conectados. Sem controle você joga com o teclado: F2 > Controles mostra e muda as teclas."}},
      {"Apretá los botones: se encienden los que el juego recibe.",
       {"Press the buttons: the ones the game gets light up.", "Aperte os botões: acendem os que o jogo recebe."}},
      {"Qué golpe hace cada botón se cambia en el menú del juego: OPCIONES > MANDO.",
       {"Which attack each button does is changed in the game's menu: OPTIONS > CONTROLLER.", "Qual golpe cada botão faz se muda no menu do jogo: OPÇÕES > CONTROLE."}},
      {"START sigue.",
       {"START goes on.", "START continua."}},
      {"Arriba",
       {"Up", "Cima"}},
      {"Abajo",
       {"Down", "Baixo"}},
      {"Izquierda",
       {"Left", "Esquerda"}},
      {"Derecha",
       {"Right", "Direita"}},
      {"Stick",
       {"Stick", "Analógico"}},
      {"¡Listo!",
       {"All set!", "Pronto!"}},
      {"El idioma nuevo se ve al volver a abrir el juego.",
       {"The new language shows when the game starts again.", "O novo idioma aparece ao abrir o jogo de novo."}},
      {"Jugar",
       {"Play", "Jogar"}},
      {"Reiniciar ahora",
       {"Restart now", "Reiniciar agora"}},
      // mk9-lauta (2026-11-11, later): the lobby's diagnosis, the spectator's catching up, the plate's preview
      {"Así te ven en la pelea:",
       {"How the fights show you:", "Assim te veem na luta:"}},
      {"Tu conexión no encuentra el servidor del online (falla el DNS). Probá cambiar el DNS de Windows a 1.1.1.1 y 8.8.8.8, o conectarte con otra red (por ejemplo, los datos del celular).",
       {"Your connection cannot find the online server (DNS fails). Try setting Windows' DNS to 1.1.1.1 and 8.8.8.8, or another network (your phone's data, for example).", "Sua conexão não encontra o servidor do online (falha no DNS). Tente mudar o DNS do Windows para 1.1.1.1 e 8.8.8.8, ou outra rede (os dados do celular, por exemplo)."}},
      {"Tu conexión no llega al servidor del online: puede ser un firewall, un antivirus o tu proveedor de internet. Probá con otra red (por ejemplo, los datos del celular) o una VPN, y contanos qué proveedor tenés.",
       {"Your connection does not reach the online server: a firewall, an antivirus or your internet provider may block it. Try another network (your phone's data, for example) or a VPN, and tell us your provider.", "Sua conexão não chega ao servidor do online: pode ser um firewall, um antivírus ou seu provedor de internet. Tente outra rede (os dados do celular, por exemplo) ou uma VPN, e conte qual é seu provedor."}},
      // mk9-lauta (2026-11-13): Linux's (online_ui.cpp)
      {"Tu conexión no encuentra el servidor del online (falla el DNS). Probá cambiar el DNS de tu conexión a 1.1.1.1 y 8.8.8.8 (en la configuración de red del escritorio), o conectarte con otra red (por ejemplo, los datos del celular).",
       {"Your connection cannot find the online server (DNS fails). Try setting your connection's DNS to 1.1.1.1 and 8.8.8.8 (in the desktop's network settings), or another network (your phone's data, for example).", "Sua conexão não encontra o servidor do online (falha no DNS). Tente mudar o DNS da sua conexão para 1.1.1.1 e 8.8.8.8 (nas configurações de rede da área de trabalho), ou outra rede (os dados do celular, por exemplo)."}},
      {"No se pudo verificar la conexión segura con el servidor. Revisá que la fecha y la hora de la PC estén bien y que el sistema esté actualizado (sus certificados: el paquete ca-certificates).",
       {"The secure connection to the server could not be verified. Check that the PC's date and time are right and that the system is up to date (its certificates: the ca-certificates package).", "Não foi possível verificar a conexão segura com o servidor. Confira se a data e a hora do PC estão certas e se o sistema está atualizado (seus certificados: o pacote ca-certificates)."}},
      {"No se pudo verificar la conexión segura con el servidor. Revisá que la fecha y la hora de la PC estén bien y que Windows esté actualizado (sus certificados). Un antivirus que revisa las conexiones también puede causarlo.",
       {"The secure connection to the server could not be verified. Check that the PC's date and time are right and that Windows is up to date (its certificates). An antivirus that inspects connections can cause it too.", "Não foi possível verificar a conexão segura com o servidor. Confira se a data e a hora do PC estão certas e se o Windows está atualizado (seus certificados). Um antivírus que inspeciona as conexões também pode causar isso."}},
      {"El servidor del online respondió con un error: probá de nuevo en un rato.",
       {"The online server answered with an error: try again in a while.", "O servidor do online respondeu com um erro: tente de novo daqui a pouco."}},
      {"No se pudo conectar con el servidor del online.",
       {"Could not connect to the online server.", "Não foi possível conectar ao servidor do online."}},
      {"Copiar diagnóstico",
       {"Copy the details", "Copiar diagnóstico"}},
      {"Alcanzando el vivo: faltan {} de partida (unos {})",
       {"Catching up: {} of the match to go (about {})", "Alcançando o ao vivo: faltam {} de partida (uns {})"}},
      {"Alcanzando el vivo: faltan {} de partida",
       {"Catching up: {} of the match to go", "Alcançando o ao vivo: faltam {} de partida"}},
      {"Mirás la sesión desde el principio, más rápido hasta alcanzarla.",
       {"You watch the session from its start, faster until you reach it.", "Você assiste a sessão desde o começo, mais rápido até alcançá-la."}},
      {"La mirás desde el principio de la sesión, más rápido hasta alcanzar el vivo: si lleva mucho tiempo, eso tarda unos minutos.",
       {"You watch it from the session's start, faster until you reach the live match: if it has been going for a long time, that takes a few minutes.", "Você assiste desde o começo da sessão, mais rápido até alcançar o ao vivo: se ela já dura muito, isso leva uns minutos."}},
      // mk9-lauta (2026-11-11): the brand, the profile pictures and profiles, the replays, Discord
      {"Unirme al Discord",
       {"Join the Discord", "Entrar no Discord"}},
      {"Canal de WhatsApp",
       {"WhatsApp channel", "Canal do WhatsApp"}},
      {"Seguirme en Instagram",
       {"Follow me on Instagram", "Me siga no Instagram"}},
      {"Seguirme en Kick",
       {"Follow me on Kick", "Me siga na Kick"}},
      {"Seguirme en YouTube",
       {"Follow me on YouTube", "Me siga no YouTube"}},
      {"Seguirme en Twitter",
       {"Follow me on Twitter", "Me siga no Twitter"}},
      {"Unirme a la comunidad de Discord",
       {"Join the Discord community", "Entrar na comunidade do Discord"}},
      // mk9-lauta (2026-11-16): Apóyame (mk9_brand.cpp: F2's tab and the main menu's Apoyar)
      {"Apóyame",
       {"Support me", "Me apoie"}},
      {"Apoyar",
       {"Support", "Apoiar"}},
      {"Ayudá a mantener el servidor activo y las actualizaciones constantes",
       {"Help keep the server running and the updates coming", "Ajude a manter o servidor ativo e as atualizações constantes"}},
      {"MK9 Online by Lauta es gratis y lo hago en mi tiempo libre. Con tu donación ayudás a mantener el servidor del online activo y las actualizaciones constantes.",
       {"MK9 Online by Lauta is free and I make it in my spare time. A donation helps keep the online server running and the updates coming.", "O MK9 Online by Lauta é grátis e eu faço no meu tempo livre. Com a sua doação você ajuda a manter o servidor do online ativo e as atualizações constantes."}},
      {"Copiar el alias de Mercado Pago",
       {"Copy the Mercado Pago alias", "Copiar o alias do Mercado Pago"}},
      {"¡Copiado!",
       {"Copied!", "Copiado!"}},
      {"Donar en Ko-fi",
       {"Donate on Ko-fi", "Doar no Ko-fi"}},
      {"Sumarme al Patreon",
       {"Join my Patreon", "Entrar no Patreon"}},
      {"Por Mercado Pago, desde Argentina (tocalo para copiar el alias)",
       {"Through Mercado Pago, from Argentina (click it to copy the alias)", "Pelo Mercado Pago, da Argentina (clique para copiar o alias)"}},
      {"Desde cualquier país", {"From any country", "De qualquer país"}},
      {"Desde Latinoamérica y el resto del mundo",
       {"From Latin America and the rest of the world", "Da América Latina e do resto do mundo"}},
      {"Un aporte todos los meses",
       {"A contribution every month", "Uma contribuição todo mês"}},
      {"¿No podés donar? También me ayudás un montón siguiéndome en todas mis redes y compartiendo el proyecto:",
       {"Can't donate? Following me on all my networks and sharing the project helps a lot too:", "Não pode doar? Você também me ajuda muito me seguindo em todas as minhas redes e compartilhando o projeto:"}},
      {"Descargar MK9 Online",
       {"Download MK9 Online", "Baixar MK9 Online"}},
      {"Comunidad de Discord",
       {"Discord community", "Comunidade do Discord"}},
      {"¡Bienvenido a MK9 By Lauta!",
       {"Welcome to MK9 By Lauta!", "Bem-vindo ao MK9 By Lauta!"}},
      {"Disfrutá la experiencia de MK9 con online. Hecho por y para la comunidad.",
       {"Enjoy the MK9 experience with online play. Made by and for the community.", "Aproveite a experiência do MK9 com online. Feito pela e para a comunidade."}},
      {"ATT: Lauta",
       {"Lauta", "Lauta"}},
      {"Cuatro pasos antes de empezar a jugar: el idioma, tu nombre para el online, la calidad de los gráficos y una prueba del mando. Todo se puede cambiar después: F2 abre las opciones y F1 el online (con el mando, BACK + START y BACK + Y).",
       {"Four steps before you start playing: the language, your online name, the graphics quality and a controller test. Everything can be changed later: F2 opens the options and F1 the online screens (with a controller, BACK + START and BACK + Y).", "Quatro passos antes de começar a jogar: o idioma, seu nome no online, a qualidade gráfica e um teste do controle. Tudo pode ser mudado depois: F2 abre as opções e F1 o online (com o controle, BACK + START e BACK + Y)."}},
      {"SUMATE A LA COMUNIDAD",
       {"JOIN THE COMMUNITY", "ENTRE NA COMUNIDADE"}},
      {"No se pudo guardar la foto.",
       {"The picture could not be saved.", "Não foi possível salvar a foto."}},
      {"Foto de perfil guardada.",
       {"Profile picture saved.", "Foto de perfil salva."}},
      {"No se pudo abrir el selector de archivos.",
       {"The file picker could not open.", "Não foi possível abrir o seletor de arquivos."}},
      {"No se pudo abrir esa imagen: probá con una JPG o PNG.",
       {"That image could not be opened: try a JPG or PNG.", "Não foi possível abrir essa imagem: tente uma JPG ou PNG."}},
      {"Abrí Discord en esta PC y probá de nuevo.",
       {"Open Discord on this PC and try again.", "Abra o Discord neste PC e tente de novo."}},
      {"Tu cuenta de Discord no tiene foto.",
       {"Your Discord account has no picture.", "Sua conta do Discord não tem foto."}},
      {"No se pudo bajar tu foto de Discord.",
       {"Your Discord picture could not be downloaded.", "Não foi possível baixar sua foto do Discord."}},
      {"Elegí tu foto de perfil",
       {"Choose your profile picture", "Escolha sua foto de perfil"}},
      {"Imágenes",
       {"Images", "Imagens"}},
      {"Sin foto de perfil.",
       {"No profile picture.", "Sem foto de perfil."}},
      {"Elegir foto...",
       {"Choose picture...", "Escolher foto..."}},
      {"Cambiar foto...",
       {"Change picture...", "Trocar foto..."}},
      {"Usar mi foto de Discord",
       {"Use my Discord picture", "Usar minha foto do Discord"}},
      {"Quitar foto",
       {"Remove picture", "Tirar foto"}},
      {"Preparando la foto...",
       {"Preparing the picture...", "Preparando a foto..."}},
      {"Tu foto la ven tus rivales y quienes miran tus partidas. Viaja de tu juego al de ellos una sola vez (unos pocos KB) y no queda en ningún servidor.",
       {"Your rivals and whoever watches your matches see your picture. It goes from your game to theirs once (a few KB) and stays on no server.", "Seus rivais e quem assiste suas partidas veem sua foto. Ela vai do seu jogo para o deles uma só vez (poucos KB) e não fica em nenhum servidor."}},
      {"Ver perfil",
       {"View profile", "Ver perfil"}},
      {"Silenciar",
       {"Mute", "Silenciar"}},
      {"Quitar silencio",
       {"Unmute", "Tirar silêncio"}},
      {"No ver sus mensajes, sus salas ni su foto",
       {"Hide their messages, their rooms and their picture", "Não ver as mensagens, as salas nem a foto"}},
      {"Host (vos)",
       {"Host (you)", "Host (você)"}},
      {"Vos",
       {"You", "Você"}},
      {"Partidas",
       {"Matches", "Partidas"}},
      {"Ganadas",
       {"Won", "Vitórias"}},
      {"Perdidas",
       {"Lost", "Derrotas"}},
      {"Efectividad",
       {"Win rate", "Aproveitamento"}},
      {"Ganó",
       {"Won", "Ganhou"}},
      {"Perdió",
       {"Lost", "Perdeu"}},
      {"Perfil de {}",
       {"{}'s profile", "Perfil de {}"}},
      {"Todavía no jugó partidas online.",
       {"No online matches yet.", "Ainda não jogou partidas online."}},
      {"Sus personajes:",
       {"Their fighters:", "Seus personagens:"}},
      {"%s no respondió: puede estar jugando en una sala o tener una versión anterior de mk9-lauta.",
       {"%s did not answer: they may be playing in a room or have an older version of mk9-lauta.", "%s não respondeu: pode estar jogando em uma sala ou ter uma versão anterior do mk9-lauta."}},
      {"Pidiendo el perfil a %s...",
       {"Asking %s for their profile...", "Pedindo o perfil a %s..."}},
      {"Jugaron {} partidas: le ganaste {} y perdiste {}.",
       {"You played {} matches: you won {} and lost {}.", "Vocês jogaram {} partidas: você ganhou {} e perdeu {}."}},
      {"Preguntar de nuevo",
       {"Ask again", "Perguntar de novo"}},
      {"Cerrar",
       {"Close", "Fechar"}},
      {"Grabar mis sesiones online para verlas después",
       {"Record my online sessions to watch them later", "Gravar minhas sessões online para ver depois"}},
      {"Cada sesión online queda grabada (las últimas 10): verla la juega de nuevo desde el principio, los menús rápido y las peleas a su ritmo. Grabar no usa internet ni se nota en el juego: guarda las entradas, unos 3 KB por segundo.",
       {"Each online session is recorded (the last 10): watching one plays it again from the start, the menus fast and the fights at their pace. Recording uses no internet and does not show in the game: it keeps the inputs, about 3 KB a second.", "Cada sessão online fica gravada (as últimas 10): ver uma a joga de novo desde o começo, os menus rápido e as lutas no seu ritmo. Gravar não usa internet nem pesa no jogo: guarda as entradas, uns 3 KB por segundo."}},
      {"Apagado: tus sesiones no se graban. Activalo para guardar las próximas (no usa internet ni se nota en el juego: guarda las entradas, unos 3 KB por segundo).",
       {"Off: your sessions are not recorded. Turn it on to keep the next ones (it uses no internet and does not show in the game: it keeps the inputs, about 3 KB a second).", "Desligado: suas sessões não são gravadas. Ligue para guardar as próximas (não usa internet nem pesa no jogo: guarda as entradas, uns 3 KB por segundo)."}},
      {"Viendo un replay",
       {"Watching a replay", "Vendo um replay"}},
      {"Online: eligiendo luchador",
       {"Online: choosing a fighter", "Online: escolhendo lutador"}},
      {"{} jugadores en línea",
       {"{} players online", "{} jogadores online"}},
      {"Peleando (offline)",
       {"Fighting (offline)", "Lutando (offline)"}},
      {"Eligiendo luchador",
       {"Choosing a fighter", "Escolhendo lutador"}},
      {"En el menú principal",
       {"In the main menu", "No menu principal"}},
  // mk9-lauta (2026-11-17): the other windows' texts (F2, the installer, the updater, Kratos, the game's messages)
#include "online/i18n_ui.inc"
  };
  return table;
}

}  // namespace

void ApplyAtStart() {
  const std::string iso = SystemIso();
  if (PlayerGameLanguage().empty()) {
    const char* game = GameCode(iso);
    rex::cvar::SetFlagByName("user_language", game);
    REXLOG_INFO("[language] this PC's language: {} -> the game in {} (F2 > Pantalla e idioma, or the first start's "
                "steps, change it)",
                iso.empty() ? "unknown" : iso, GameName(game));
  } else {
    REXLOG_INFO("[language] the game in {}, as the player chose (this PC's language: {})",
                GameName(rex::cvar::GetFlagByName("user_language")), iso.empty() ? "unknown" : iso);
  }
  const std::string online = REXCVAR_GET(mk9_online_language);
  const Lang lang = online == "es"   ? kEs
                    : online == "en" ? kEn
                    : online == "pt" ? kPt
                                     : ForGame(rex::cvar::GetFlagByName("user_language"));
  g_chosen.store(lang, std::memory_order_relaxed);
}

void FollowGame(const char* user_language) {
  if (REXCVAR_GET(mk9_online_language) != "auto") return;
  g_chosen.store(ForGame(user_language ? user_language : ""), std::memory_order_relaxed);
}

void SetLanguage(const char* code) {
  if (REXCVAR_GET(mk9_online_language) != "auto") return;  // the player chose the online screens' own
  const std::string_view c(code ? code : "");
  g_chosen.store(c == "en" ? kEn : c == "pt" ? kPt : kEs, std::memory_order_relaxed);
}

const char* Language() {
  const Lang lang = Current();
  return lang == kEn ? "en" : lang == kPt ? "pt" : "es";
}

const char* T(const char* es) {
  const Lang lang = Current();
  if (lang == kEs) return es;
  const auto& table = Table();
  const auto it = table.find(es);
  if (it == table.end()) return es;
  return lang == kEn ? it->second.en : it->second.pt;
}

}  // namespace mk9::i18n
