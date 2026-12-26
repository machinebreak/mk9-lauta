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
#elif defined(__ANDROID__)
#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_stdinc.h>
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
// are in), Linux's LANGUAGE (its first), LC_ALL, LC_MESSAGES or LANG. mk9-lauta (2026-12-26): a phone's are its
// settings' list, in its owner's order (Android gives a process no LANG: every phone's game started in English): the
// first one the game has ("ca-ES, es-ES": Spanish).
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
#elif defined(__ANDROID__)
  std::string iso;
  int count = 0;
  if (SDL_Locale** locales = SDL_GetPreferredLocales(&count)) {
    for (int i = 0; i < count; ++i) {
      const std::string one = IsoOf(locales[i]->language ? locales[i]->language : "");
      if (one == "en" || std::string_view(GameCode(one)) != "1") {
        iso = one;
        break;
      }
      if (iso.empty()) iso = one;
    }
    SDL_free(locales);
  }
  return iso;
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
      // the window
      {"El online está apagado (mk9_lobby_url vacío).", {"Online is off (mk9_lobby_url empty).", "O online está desligado (mk9_lobby_url vazio)."}},
      {"Sala", {"Room", "Sala"}},
      {"Chat global", {"Global chat", "Chat global"}},
      {"Guardar", {"Save", "Salvar"}},
      {"Cancelar", {"Cancel", "Cancelar"}},
      {"El nombre tiene que tener por lo menos 2 letras.", {"The name must have at least 2 letters.", "O nome precisa ter pelo menos 2 letras."}},
      {"Conectando al lobby...", {"Connecting to the lobby...", "Conectando ao lobby..."}},
      {"Desconectado", {"Disconnected", "Desconectado"}},
      // the rooms
      {"Partida rápida", {"Quick match", "Partida rápida"}},
      {"Entrar", {"Join", "Entrar"}},
      // the room
      {"Menús en lockstep", {"Menus in lockstep", "Menus em lockstep"}},
      {"Estoy listo", {"I'm ready", "Estou pronto"}},
      {"Los cuatro: en el menú principal, RB hasta 4 JUGADORES > MODO VERSUS. En ELIGE TU EQUIPO cada uno mueve su "
       "mando a un lado y aprieta A; el relevo es con LB.",
       {"All four: in the main menu, RB until 4 PLAYERS > VERSUS MODE. In CHOOSE YOUR TEAM each one moves their "
        "controller to a side and presses A; tag with LB.",
        "Os quatro: no menu principal, RB até 4 JOGADORES > MODO CONTRA. Em ESCOLHA SUA EQUIPE cada um move seu "
        "controle para um lado e aperta A; a troca é com LB."}},
      {"Los tres: en el menú principal, RB hasta 3 JUGADORES > MODO VERSUS. En ELIGE TU EQUIPO cada uno mueve su "
       "mando a un lado y aprieta A; el que queda solo elige dos luchadores.",
       {"All three: in the main menu, RB until 3 PLAYERS > VERSUS MODE. In CHOOSE YOUR TEAM each one moves their "
        "controller to a side and presses A; the one alone on a team picks two fighters.",
        "Os três: no menu principal, RB até 3 JOGADORES > MODO CONTRA. Em ESCOLHA SUA EQUIPE cada um move seu "
        "controle para um lado e aperta A; quem fica sozinho escolhe dois lutadores."}},
      {"Cuando los dos estén listos, el juego arranca de nuevo ya conectado.",
       {"When both are ready, the game starts again, already connected.",
        "Quando os dois estiverem prontos, o jogo reinicia já conectado."}},
      {"Salir de la sala", {"Leave the room", "Sair da sala"}},
      {"Enviar", {"Send", "Enviar"}},
      // silenced players
      // the session
      {"el rival", {"the opponent", "o rival"}},
      {"Las dos partidas dejaron de coincidir: mandá logs\\session_*.mk9net",
       {"The two games stopped matching: send logs\\session_*.mk9net", "As duas partidas deixaram de coincidir: envie logs\\session_*.mk9net"}},
      {"Saliste de la sesión.", {"You left the session.", "Você saiu da sessão."}},
      {"{} se fue de la sesión.", {"{} left the session.", "{} saiu da sessão."}},
      // mk9-lauta (2026-12-11): what the silence usually is
      {"{} dejó de responder: se le cerró o se le congeló el juego, o se le cortó internet.",
       {"{} stopped answering: their game closed or froze, or their internet dropped.",
        "{} parou de responder: o jogo fechou ou travou, ou a internet caiu."}},
      {"¡QUITALITY! {} dejó la pelea: cuenta como ganada para vos.",
       {"QUITALITY! {} left the fight: it counts as a win for you.",
        "QUITALITY! {} saiu da luta: conta como vitória para você."}},
      {"Dejaste la pelea a la mitad: cuenta como perdida.",
       {"You left the fight halfway: it counts as a loss.", "Você saiu da luta no meio: conta como derrota."}},
      {"Las dos partidas dejaron de coincidir (se desincronizaron).",
       {"The two games stopped matching (they desynced).", "As duas partidas deixaram de coincidir (dessincronizaram)."}},
      {"No se pudo conectar con {}.", {"Could not connect to {}.", "Não foi possível conectar com {}."}},
      {"{} tiene otra versión de mk9-lauta: {} (vos: {}).\nPara jugar online tienen que tener la misma: actualicen los dos "
       "(menú > Acerca de).",
       {"{} has another version of mk9-lauta: {} (you: {}).\nTo play online you both need the same one: update both "
        "(menu > About).",
        "{} tem outra versão do mk9-lauta: {} (você: {}).\nPara jogar online vocês precisam da mesma: atualizem os dois "
        "(menu > Sobre)."}},
      {"0.2.0 o anterior", {"0.2.0 or older", "0.2.0 ou anterior"}},
      {"La sesión terminó.", {"The session ended.", "A sessão terminou."}},
      {"Fin de la sesión", {"Session over", "Fim da sessão"}},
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
      {" · son dos jugadores", {" · two players", " · são dois jogadores"}},
      {"Empezar la pelea", {"Start the fight", "Começar a luta"}},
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
      {"Pidiendo la partida al host...", {"Asking the host for the match...", "Pedindo a partida ao host..."}},
      {"Dejar de mirar", {"Stop watching", "Parar de assistir"}},
      {"La repetición se desvió de la partida.", {"The playback drifted from the match.", "A reprodução se desviou da partida."}},
      {"No se pudo traer la partida.", {"The match could not be fetched.", "Não foi possível trazer a partida."}},
      {"Replays", {"Replays", "Replays"}},
      {"Conexión lenta: los menús responden con retraso",
       {"Slow connection: the menus answer late", "Conexão lenta: os menus respondem com atraso"}},
      {"Ver", {"Watch", "Ver"}},
      {"Todavía no hay sesiones grabadas.", {"No sessions recorded yet.", "Ainda não há sessões gravadas."}},
      {"Replay", {"Replay", "Replay"}},
      {"El replay terminó.", {"The replay is over.", "O replay terminou."}},
      {"No se pudo leer el replay.", {"The replay could not be read.", "Não foi possível ler o replay."}},
      {"Este replay es de otra versión de mk9-lauta: no se puede ver con esta.",
       {"This replay is from another version of mk9-lauta: it cannot be watched with this one.",
        "Este replay é de outra versão do mk9-lauta: não pode ser visto com esta."}},
      {"Hubo un desync: el reporte quedó en la carpeta logs.",
       {"There was a desync: its report is in the logs folder.", "Houve um desync: o relatório ficou na pasta logs."}},
      {"La partida se juega con otra versión de mk9-lauta: para mirarla hay que tener la misma (menú > Acerca de).",
       {"The match is played with another version of mk9-lauta: to watch it you need the same one (menu > About).",
        "A partida é jogada com outra versão do mk9-lauta: para assisti-la é preciso ter a mesma (menu > Sobre)."}},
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
      {"{} tiene los trajes de PS Vita y vos no (Opciones > Juego, y reiniciá el juego): para pelear online tienen que "
       "tener lo mismo.",
       {"{} has the PS Vita costumes and you do not (Options > Game, then restart the game): to fight online you both "
        "need the same.",
        "{} tem os trajes de PS Vita e você não (Opções > Jogo, e reinicie o jogo): para lutar online vocês precisam "
        "ter o mesmo."}},
      {"{} no tiene los trajes de PS Vita (una versión anterior de mk9-lauta, o los apagó en las opciones): para pelear online "
       "tienen que tener lo mismo.",
       {"{} does not have the PS Vita costumes (an older version of mk9-lauta, or they turned them off in the options): to fight "
        "online you both need the same.",
        "{} não tem os trajes de PS Vita (uma versão anterior do mk9-lauta, ou desligou nas opções): para lutar online "
        "vocês precisam ter o mesmo."}},
      {"{} tiene otra versión de los trajes de PS Vita: para pelear online tienen que tener la misma versión de "
       "mk9-lauta (menú > Acerca de).",
       {"{} has another version of the PS Vita costumes: to fight online you both need the same version of mk9-lauta "
        "(menu > About).",
        "{} tem outra versão dos trajes de PS Vita: para lutar online vocês precisam ter a mesma versão do mk9-lauta "
        "(menu > Sobre)."}},
      {"La partida se juega sin los trajes de PS Vita y vos los tenés: para mirarla hay que tener lo mismo que los "
       "jugadores (Opciones > Juego, y reiniciá el juego).",
       {"The match is played without the PS Vita costumes and you have them: to watch it you need what the players "
        "have (Options > Game, then restart the game).",
        "A partida é jogada sem os trajes de PS Vita e você os tem: para assistir é preciso ter o mesmo que os "
        "jogadores (Opções > Jogo, e reinicie o jogo)."}},
      {"La partida se juega con los trajes de PS Vita y vos no los tenés: para mirarla hay que tener lo mismo que los "
       "jugadores (Opciones > Juego, y reiniciá el juego).",
       {"The match is played with the PS Vita costumes and you do not have them: to watch it you need what the "
        "players have (Options > Game, then restart the game).",
        "A partida é jogada com os trajes de PS Vita e você não os tem: para assistir é preciso ter o mesmo que os "
        "jogadores (Opções > Jogo, e reinicie o jogo)."}},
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
       "mk9-lauta (menú > Acerca de).",
       {"The match is played with another version of the PS Vita costumes: to watch it you need the same version of "
        "mk9-lauta (menu > About).",
        "A partida é jogada com outra versão dos trajes de PS Vita: para assistir é preciso ter a mesma versão do "
        "mk9-lauta (menu > Sobre)."}},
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
      // mk9-lauta (2026-11-17): the fights' plates
      {"{}V {}D", {"{}W {}L", "{}V {}D"}},
      {" · racha {}", {" · streak {}", " · sequência {}"}},
      {"Últimas partidas", {"Latest matches", "Últimas partidas"}},
      {"Rival", {"Opponent", "Rival"}},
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
      {"Pantalla completa o ventana",
       {"Full screen or window", "Tela cheia ou janela"}},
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
      {"Es el que ven los demás en las salas y en el chat (de 2 a 20 letras). Si lo dejás vacío, lo elegís después en tu perfil.",
       {"It is what the others see in the rooms and the chat (2 to 20 letters). Leave it empty to choose it later in your profile.", "É o que os outros veem nas salas e no chat (de 2 a 20 letras). Se deixar vazio, você escolhe depois no seu perfil."}},
      {"Calidad de los gráficos",
       {"Graphics quality", "Qualidade gráfica"}},
      {"Tu PC: %s.",
       {"Your PC: %s.", "Seu PC: %s."}},
      {"placa de video desconocida",
       {"unknown graphics card", "placa de vídeo desconhecida"}},
      {" GB de RAM",
       {" GB of RAM", " GB de RAM"}},
      {"Elegimos «%s». Si el juego no va fluido, probá una más baja.",
       {"We chose “%s”. If the game does not run smoothly, try a lower one.", "Escolhemos “%s”. Se o jogo não rodar liso, tente uma mais baixa."}},
      {"Ningún mando conectado. Los de Xbox, PlayStation y Switch Pro andan apenas se conectan, por Bluetooth o USB. Sin "
       "mando jugás con los botones de la pantalla: en Opciones > Controles se mueven y se agrandan.",
       {"No controller connected. Xbox, PlayStation and Switch Pro controllers work as soon as they are connected, over "
        "Bluetooth or USB. Without one you play with the buttons on the screen: Options > Controls moves and resizes them.",
        "Nenhum controle conectado. Os de Xbox, PlayStation e Switch Pro funcionam assim que conectados, por Bluetooth ou "
        "USB. Sem controle você joga com os botões da tela: em Opções > Controles eles mudam de lugar e de tamanho."}},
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
      {"Para equipos muy modestos o con 4 GB de RAM: 480p, y si no llega a 60 se dibuja uno de cada dos cuadros.",
       {"For very modest machines or with 4 GB of RAM: 480p, and below 60 one frame in two is drawn.", "Para aparelhos bem modestos ou com 4 GB de RAM: 480p, e abaixo de 60 se desenha um de cada dois quadros."}},
      {"Para equipos con poca placa de video: 480p, como en la consola.",
       {"For machines with weak graphics: 480p, as on the console.", "Para aparelhos com vídeo fraco: 480p, como no console."}},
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
      {"Ningún mando conectado. Los de Xbox, PlayStation y Switch Pro andan apenas se conectan. Sin mando jugás con el teclado: Opciones > Controles muestra y cambia las teclas.",
       {"No controller connected. Xbox, PlayStation and Switch Pro controllers work as soon as they are connected. Without one you play with the keyboard: Options > Controls shows and changes the keys.", "Nenhum controle conectado. Os de Xbox, PlayStation e Switch Pro funcionam assim que conectados. Sem controle você joga com o teclado: Opções > Controles mostra e muda as teclas."}},
      {"Qué golpe hace cada botón se cambia en el menú del juego: OPCIONES > MANDO.",
       {"Which attack each button does is changed in the game's menu: OPTIONS > CONTROLLER.", "Qual golpe cada botão faz se muda no menu do jogo: OPÇÕES > COMANDOS."}},
      {"Izquierda",
       {"Left", "Esquerda"}},
      {"Derecha",
       {"Right", "Direita"}},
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
      // mk9-lauta (2026-12-23): a fight's start that waits for its pipelines (ui/notices.cpp)
      {"Preparando los gráficos (la primera vez en cada escenario)",
       {"Preparing the graphics (the first time at each stage)", "Preparando os gráficos (a primeira vez em cada cenário)"}},
      // mk9-lauta (2026-12-23): a phone's
      {"Tu conexión no encuentra el servidor del online (falla el DNS). Probá con otra red (los datos del celular en vez del Wi-Fi, o al revés) o, en los Ajustes de Android, buscá DNS privado y poné one.one.one.one.",
       {"Your connection cannot find the online server (DNS fails). Try another network (mobile data instead of Wi-Fi, or the other way round) or, in Android's Settings, search for Private DNS and enter one.one.one.one.", "Sua conexão não encontra o servidor do online (falha no DNS). Tente outra rede (os dados móveis em vez do Wi-Fi, ou o contrário) ou, nas Configurações do Android, procure DNS particular e digite one.one.one.one."}},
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
      {"Desde cualquier país", {"From any country", "De qualquer país"}},
      {"¿No podés donar? También me ayudás un montón siguiéndome en todas mis redes y compartiendo el proyecto:",
       {"Can't donate? Following me on all my networks and sharing the project helps a lot too:", "Não pode doar? Você também me ajuda muito me seguindo em todas as minhas redes e compartilhando o projeto:"}},
      {"Descargar MK9 Online",
       {"Download MK9 Online", "Baixar MK9 Online"}},
      {"Comunidad de Discord",
       {"Discord community", "Comunidade do Discord"}},
      {"Disfrutá la experiencia de MK9 con online. Hecho por y para la comunidad.",
       {"Enjoy the MK9 experience with online play. Made by and for the community.", "Aproveite a experiência do MK9 com online. Feito pela e para a comunidade."}},
      {"ATT: Lauta",
       {"Lauta", "Lauta"}},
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
      {"Todavía no jugó partidas online.",
       {"No online matches yet.", "Ainda não jogou partidas online."}},
      {"Jugaron {} partidas: le ganaste {} y perdiste {}.",
       {"You played {} matches: you won {} and lost {}.", "Vocês jogaram {} partidas: você ganhou {} e perdeu {}."}},
      {"Preguntar de nuevo",
       {"Ask again", "Perguntar de novo"}},
      {"Cerrar",
       {"Close", "Fechar"}},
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
  // mk9-lauta (2026-12-22): the one menu and what is drawn over the game
#include "online/i18n_menu.inc"
  };
  return table;
}

}  // namespace

void ApplyAtStart() {
  const std::string iso = SystemIso();
  if (PlayerGameLanguage().empty()) {
    const char* game = GameCode(iso);
    rex::cvar::SetFlagByName("user_language", game);
    REXLOG_INFO("[language] this PC's language: {} -> the game in {} (F2 > Sistema, or the first start's "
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
