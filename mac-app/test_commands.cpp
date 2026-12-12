// Console commands for the macOS build only; the iOS app does not contain them.
//
// "cmd <text>" in the input script (input_script.cpp) queues a line here, so every campaign map can be
// loaded, checked and have its shaders recorded without playing the story to its end:
//   cmd open TheLine_P?mission=SP_Gorge01_P?GAME=SRAssets.YGameInfo_SP_Content   travel to a map
//   cmd god                         the player takes no damage, until the next "cmd god"
//   cmd cheat KillEnemies           a function of the game's cheat manager, with number arguments
//   cmd pc <Function> [numbers]     a function of the player's controller
//   cmd events                      list the loaded maps' console events, such as "cpBusRoof"
//   cmd ce <event>                  fire one: the developers' checkpoints jump through a mission
//
// Addresses belong to default.xex 0.0.0.6 (title 54540843, media 22D4312F).

#include "specops_pch.h"

#include <strings.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {
std::mutex g_lock;
std::vector<std::string> g_commands;
bool g_god = false;

uint32_t LoadWord(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, sizeof(value));
  return __builtin_bswap32(value);
}

void StoreWord(uint8_t* base, uint32_t address, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(base + address, &value, sizeof(value));
}
}  // namespace

void RunConsoleCommand(const std::string& text) {
  std::lock_guard lock(g_lock);
  g_commands.push_back(text);
}

REX_EXTERN(sub_822C84A8);  // FString::FString(this, const TCHAR* text)
REX_EXTERN(sub_823C5CE8);  // FString::operator=(this, const FString& other)
REX_EXTERN(sub_8232D6B0);  // UObject::FindFunctionChecked(this, FName name, global)

namespace {
constexpr uint32_t kEngine = 0x8369A2C0;     // GEngine
constexpr uint32_t kNameTable = 0x836B68A4;  // FName's table of entries: +8 the text

// The local player's controller: GEngine->GamePlayers[0]->Actor.
uint32_t PlayerController(const uint8_t* base) {
  const uint32_t engine = LoadWord(base, kEngine);
  const uint32_t players = engine ? LoadWord(base, engine + 0x45C) : 0;
  const uint32_t player = players ? LoadWord(base, players) : 0;
  return player ? LoadWord(base, player + 0x40) : 0;
}

uint32_t FindName(const uint8_t* base, const std::string& text) {
  const uint32_t names = LoadWord(base, kNameTable);
  const uint32_t count = LoadWord(base, kNameTable + 4);
  for (uint32_t i = 1; i < count; ++i) {
    const uint32_t entry = LoadWord(base, names + 4 * i);
    if (entry && strcasecmp(reinterpret_cast<const char*>(base + entry + 8), text.c_str()) == 0) {
      return i;
    }
  }
  return 0;
}

// Travels the way the menus do: UGameEngine::TravelURL and TravelType, read by the engine's tick.
void Travel(PPCContext& ctx, uint8_t* base, const std::string& url, uint32_t scratch) {
  const uint32_t engine = LoadWord(base, kEngine);
  const uint32_t text = scratch + 16;
  for (size_t i = 0; i <= url.size(); ++i) {
    base[text + 2 * i] = 0;
    base[text + 2 * i + 1] = i < url.size() ? uint8_t(url[i]) : 0;
  }
  ctx.r3.u64 = scratch;
  ctx.r4.u64 = text;
  sub_822C84A8(ctx, base);
  ctx.r3.u64 = engine + 0x63C;
  ctx.r4.u64 = scratch;
  sub_823C5CE8(ctx, base);
  base[engine + 0x648] = 0;  // TRAVEL_Absolute
}

// Calls a script function of an object with up to 8 number arguments.
void Call(PPCContext& ctx, uint8_t* base, uint32_t object, std::istringstream& words,
          uint32_t scratch) {
  std::string function;
  words >> function;
  const uint32_t name = FindName(base, function);
  if (!object || !name) {
    std::fprintf(stderr, "console: no %s '%s'\n", object ? "function" : "object for", function.c_str());
    return;
  }
  std::memset(base + scratch, 0, 256);
  std::string number;
  for (uint32_t at = scratch; at < scratch + 32 && words >> number; at += 4) {
    if (number.find('.') != std::string::npos) {
      const float value = std::strtof(number.c_str(), nullptr);
      uint32_t bits;
      std::memcpy(&bits, &value, sizeof(bits));
      StoreWord(base, at, bits);
    } else {
      StoreWord(base, at, uint32_t(std::strtol(number.c_str(), nullptr, 0)));
    }
  }
  ctx.r3.u64 = object;
  ctx.r4.u64 = uint64_t(name) << 32;
  ctx.r5.u64 = 0;
  sub_8232D6B0(ctx, base);
  const uint32_t code = ctx.r3.u32;
  ctx.r3.u64 = object;
  ctx.r4.u64 = code;
  ctx.r5.u64 = scratch;
  ctx.r6.u64 = 0;
  REX_CALL_INDIRECT_FUNC(LoadWord(base, LoadWord(base, object) + 252));  // UObject::ProcessEvent
}
// The text of an FName: its table entry and, when there is one, "_<number - 1>".
std::string NameText(const uint8_t* base, uint32_t at) {
  const uint32_t entry = LoadWord(base, LoadWord(base, kNameTable) + 4 * LoadWord(base, at));
  const uint32_t number = LoadWord(base, at + 4);
  std::string text = entry ? reinterpret_cast<const char*>(base + entry + 8) : "?";
  return number ? text + "_" + std::to_string(number - 1) : text;
}

// The console events of the loaded maps: the developers' own jump points and triggers.
void ListConsoleEvents(const uint8_t* base) {
  constexpr uint32_t kObjects = 0x836B68D4;  // UObject::GObjObjects: data, count
  const uint32_t objects = LoadWord(base, kObjects);
  const uint32_t count = LoadWord(base, kObjects + 4);
  const uint32_t wanted = FindName(base, "SeqEvent_Console");
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t object = LoadWord(base, objects + 4 * i);
    const uint32_t type = object ? LoadWord(base, object + 0x34) : 0;
    if (type && LoadWord(base, type + 0x2C) == wanted && LoadWord(base, object + 0x110)) {
      uint32_t package = object;
      while (const uint32_t outer = LoadWord(base, package + 0x28)) package = outer;
      std::fprintf(stderr, "event: %s %s\n", NameText(base, package + 0x2C).c_str(),
                   NameText(base, object + 0x110).c_str());
    }
  }
}

// Fires a console event, as the console's "ce <name>" does: PlayerController.CauseEvent(name).
void CauseEvent(PPCContext& ctx, uint8_t* base, uint32_t controller, std::string name,
                uint32_t scratch) {
  uint32_t number = 0;
  uint32_t index = FindName(base, name);
  const size_t line = name.rfind('_');
  if (!index && line != std::string::npos) {
    number = uint32_t(std::atoi(name.c_str() + line + 1)) + 1;
    index = FindName(base, name.substr(0, line));
  }
  if (!index) {
    std::fprintf(stderr, "console: no event '%s'\n", name.c_str());
    return;
  }
  std::istringstream call("CauseEvent " + std::to_string(index) + " " + std::to_string(number));
  Call(ctx, base, controller, call, scratch);
}
}  // namespace

// YGameEngine::Tick, once per frame on the main thread. Queued lines run before it, with the caller's
// registers put back afterwards.
REX_EXTERN(__imp__sub_82C80EB8);
REX_HOOK_RAW(sub_82C80EB8) {
  std::vector<std::string> commands;
  {
    std::lock_guard lock(g_lock);
    commands.swap(g_commands);
  }
  for (const std::string& command : commands) {
    if (!LoadWord(base, kEngine)) break;
    const PPCContext saved = ctx;
    ctx.r1.u64 -= 1536;
    const uint32_t scratch = ctx.r1.u32 + 256;
    std::istringstream words(command.substr(0, 400));
    std::string verb;
    words >> verb;
    const uint32_t controller = PlayerController(base);
    if (verb == "open") {
      std::string url;
      words >> url;
      Travel(ctx, base, url, scratch);
    } else if (verb == "pc") {
      Call(ctx, base, controller, words, scratch);
    } else if (verb == "god") {
      g_god = !g_god;
    } else if (verb == "events") {
      ListConsoleEvents(base);
    } else if (verb == "ce") {
      std::string name;
      words >> name;
      CauseEvent(ctx, base, controller, name, scratch);
    } else if (verb == "cheat") {
      Call(ctx, base, controller ? LoadWord(base, controller + 0x47C) : 0, words, scratch);
    }
    std::fprintf(stderr, "console: ran '%s'\n", command.c_str());
    ctx = saved;
  }
  if (const uint32_t controller = g_god ? PlayerController(base) : 0) {
    StoreWord(base, controller + 0x208, LoadWord(base, controller + 0x208) | 0x40000000);  // bGodMode
  }
  // Engine ticks per second, to compare with the frame rate in the renderer's log lines.
  static uint32_t ticks = 0;
  static auto counted_from = std::chrono::steady_clock::now();
  ++ticks;
  const std::chrono::duration<double> counted = std::chrono::steady_clock::now() - counted_from;
  if (counted.count() >= 5) {
    std::fprintf(stderr, "console: %.1f engine ticks per second\n", ticks / counted.count());
    ticks = 0;
    counted_from = std::chrono::steady_clock::now();
  }
  __imp__sub_82C80EB8(ctx, base);
}
