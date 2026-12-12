// Spec Ops: The Line: game-specific host code.
//
// Every address belongs to default.xex 0.0.0.6 (title 54540843, media 22D4312F),
// as pinned in disc-manifest.json.

#include "specops_pch.h"

#include <sched.h>
#include <time.h>

#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>

#include <rex/logging/log_category.h>

namespace {

uint32_t LoadWord(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, sizeof(value));
  return __builtin_bswap32(value);
}

void StoreWord(uint8_t* base, uint32_t address, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(base + address, &value, sizeof(value));
}

// Compares two of the engine's strings (+0 UTF-16 text, +4 length with the final zero) without case.
bool IsSameName(const uint8_t* base, uint32_t first, uint32_t second) {
  const uint32_t length = LoadWord(base, first + 4);
  if (length != LoadWord(base, second + 4)) {
    return false;
  }
  const uint8_t* a = base + LoadWord(base, first);
  const uint8_t* b = base + LoadWord(base, second);
  for (uint32_t i = 0; i < 2 * length; ++i) {
    if (std::tolower(a[i]) != std::tolower(b[i])) {
      return false;
    }
  }
  return true;
}

// A pause for loops that poll without one: it yields during the first millisecond of a wait, so short
// waits end as soon as the answer is there, and sleeps 0.1 ms per check after that. A call more than a
// millisecond after the last one belongs to a new wait.
class PollPause {
 public:
  void Wait() {
    const auto now = Clock::now();
    if (now - last_pause_ > std::chrono::milliseconds(1)) {
      wait_started_ = now;
    }
    if (now - wait_started_ < std::chrono::milliseconds(1)) {
      sched_yield();
    } else {
      const timespec pause = {0, 100000};
      nanosleep(&pause, nullptr);
    }
    last_pause_ = Clock::now();
  }

 private:
  using Clock = std::chrono::steady_clock;
  Clock::time_point wait_started_;
  Clock::time_point last_pause_;
};

}  // namespace

// The XDK Direct3D library waits for the GPU (ring buffer space, fences) in loops that call
// sub_82DE0418 with a wait record its callers set up (+0 device, +4 reason, +20 start timebase).
// It pauses with 32 db16cyc instructions, checks for a GPU hang, and returns 1 to keep waiting.
// The pause translates to nothing, so a waiting thread would spin a whole core. A check that says
// "keep waiting" yields during the first millisecond of a wait, so short waits end as soon as the
// GPU catches up, and sleeps 0.1 ms at a time after that.
REX_EXTERN(__imp__sub_82DE0418);
REX_HOOK_RAW(sub_82DE0418) {
  using Clock = std::chrono::steady_clock;
  thread_local uint32_t wait_record = 0;
  thread_local uint32_t wait_started_tb = 0;
  thread_local Clock::time_point wait_started;
  const uint32_t record = ctx.r3.u32;
  __imp__sub_82DE0418(ctx, base);
  if (ctx.r3.u32 == 0) {
    return;
  }
  const uint32_t started_tb = LoadWord(base, record + 20);
  const auto now = Clock::now();
  if (record != wait_record || started_tb != wait_started_tb) {
    wait_record = record;
    wait_started_tb = started_tb;
    wait_started = now;
  }
  if (now - wait_started < std::chrono::milliseconds(1)) {
    sched_yield();
  } else {
    const timespec pause = {0, 100000};
    nanosleep(&pause, nullptr);
  }
}

// Unreal Engine 3 culls with occlusion queries, and the rendering thread waits for each answer in
// sub_82A46A58: call the Direct3D GetData (sub_82DD0830), repeat until it has the answer. The
// manifest calls this at the top of that loop.
void SpecOpsQueryPollPause() {
  static thread_local PollPause pause;
  pause.Wait();
}

// The rendering thread's main loop (sub_82421EB0) calls Sleep(0) while its command queue is empty and
// looks again. Sleep(0) returns at once here, so the idle thread used about 90% of a core, above all
// behind a full-screen movie. The manifest calls this just before that Sleep(0).
void SpecOpsRenderQueueEmpty() {
  static thread_local PollPause pause;
  pause.Wait();
}

// Opens a save or add-on under a drive name: XContentCreate(user index, root name, content data,
// flags, disposition, license mask, overlapped).
//
// With an overlapped, the runtime finishes the call about 100 ms later and reads the root name
// from guest memory only then. A caller that built the name on its own stack has returned by that
// time, and the content is mounted under whatever the stack holds (Batman: Arkham City, the same
// engine, lost its add-ons this way). So the wrapper returns only once the call has finished.
REX_EXTERN(__imp__sub_82F3C778);
REX_HOOK_RAW(sub_82F3C778) {
  constexpr uint32_t kIoPending = 997;
  const uint32_t root = ctx.r4.u32;
  const uint32_t overlapped = ctx.r9.u32;
  const std::string name =
      root ? std::string(reinterpret_cast<const char*>(base + root),
                         strnlen(reinterpret_cast<const char*>(base + root), 64))
           : std::string();
  __imp__sub_82F3C778(ctx, base);
  if (overlapped && ctx.r3.u32 == kIoPending) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (LoadWord(base, overlapped) == kIoPending && std::chrono::steady_clock::now() < limit) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  REXLOG_INFO("XContentCreate '{}' returned {}, overlapped {}", name, ctx.r3.u32,
              overlapped ? LoadWord(base, overlapped) : 0);
}

// The title screen's level script (FRONTEND-TheLine_P) starts twice: once when the map opens, and
// again when the player's profile has been read, after unloading every menu level. Each pass starts
// the 4-second fade SeqAct_CameraFade_2, whose first output asks for the level Intel_Menu, and later
// waits for that level to be visible. Unreal Engine 3 ignores an impulse to an operation that is
// still active. On a console the first pass is still reading levels from the disc when the profile
// arrives. Here it finishes in under a second, so the second pass meets the running fade, Intel_Menu
// is never asked for again, and the title screen shows its loading circle for ever.
//
// So an impulse to this one fade while it is running starts it again: the hook clears the "active"
// bit in the register the engine is about to test. Offsets are the engine's own: object +28 outer,
// +2C name, +30 name number + 1; operation +9C input links, whose +0C top bit is "has impulse".
thread_local const uint8_t* g_script_base = nullptr;

REX_EXTERN(__imp__sub_8267B968);
REX_HOOK_RAW(sub_8267B968) {
  g_script_base = base;
  __imp__sub_8267B968(ctx, base);
}

void SpecOpsRestartMenuFade(PPCRegister& operation, PPCRegister& flags) {
  constexpr uint32_t kActive = 0x80000000;
  constexpr uint32_t kNameTable = 0x836B68A4;
  if (!(flags.u32 & kActive) || !g_script_base) {
    return;
  }
  const uint8_t* base = g_script_base;
  const uint32_t object = operation.u32;
  if (LoadWord(base, object + 0x30) != 3) {
    return;
  }
  const uint32_t inputs = LoadWord(base, object + 0x9C);
  if (!inputs || !(LoadWord(base, inputs + 0x0C) & 0x80000000)) {
    return;
  }
  const auto is_named = [base](uint32_t named_object, const char* text) {
    const uint32_t entry =
        LoadWord(base, LoadWord(base, kNameTable) + 4 * LoadWord(base, named_object + 0x2C));
    return entry && std::strcmp(reinterpret_cast<const char*>(base + entry + 8), text) == 0;
  };
  if (!is_named(object, "SeqAct_CameraFade")) {
    return;
  }
  uint32_t package = object;
  while (const uint32_t outer = LoadWord(base, package + 0x28)) {
    package = outer;
  }
  if (is_named(package, "FRONTEND-TheLine_P")) {
    flags.u32 &= ~kActive;
    REXLOG_INFO("Title screen: fade restarted, the profile arrived while it was running");
  }
}

// A level script plays a film with YSeqAct_FullscreenMoviePlayer, which calls the movie player's
// PlayMovie once and then asks every frame whether that film has ended (sub_82C6F3C0, 1 = ended).
// PlayMovie does nothing while another movie is on the screen. A level that loads faster than its
// loading movie is taken down loses its film that way, and the script waits for ever behind a black
// screen: chapter 5 (SP_Gorge01_P) never got to play 03a_transition. So once the movie player is free
// and its last movie is another one, the film was never started, and the request is made again. (A
// film the player skips also "has not ended" for one frame, but then it is the last movie.)
// Offsets: operation +F4 film name, +9C input links, first link +0C top bit "has impulse" (the "play"
// input); movie player +1C name of the last movie.
REX_EXTERN(__imp__sub_82C6F4A0);  // the operation's Activated
REX_EXTERN(sub_823A9FE8);         // movie player: has this film ended (empty name: has any film ended)
REX_EXTERN(__imp__sub_82C6F3C0);
REX_HOOK_RAW(sub_82C6F3C0) {
  constexpr uint32_t kMoviePlayer = 0x8369B488;
  constexpr uint32_t kEmptyString = 0x8206AD78;
  const uint32_t operation = ctx.r3.u32;
  __imp__sub_82C6F3C0(ctx, base);
  if (ctx.r3.u32) {
    return;
  }
  const uint32_t player = LoadWord(base, kMoviePlayer);
  if (IsSameName(base, operation + 0xF4, player + 0x1C)) {
    return;
  }
  ctx.r3.u64 = player;
  ctx.r4.u64 = kEmptyString;
  sub_823A9FE8(ctx, base);
  const uint32_t inputs = LoadWord(base, operation + 0x9C);
  if (ctx.r3.u32 && inputs) {
    const uint32_t impulse = LoadWord(base, inputs + 0x0C);
    StoreWord(base, inputs + 0x0C, impulse | 0x80000000);
    ctx.r3.u64 = operation;
    __imp__sub_82C6F4A0(ctx, base);
    StoreWord(base, inputs + 0x0C, impulse);
    REXLOG_INFO("Full-screen movie: asked for again, another movie was playing the first time");
  }
  ctx.r3.u64 = 0;
}

// UGameEngine::Tick, called once per pass of the main loop. In play the pass waits for a picture to be
// shown, 30 times a second. While a full-screen movie or a loading screen covers the game nothing
// paces the loop, and here it ran about 300 times a second behind a 30 FPS movie, with the main and
// rendering threads each using about 90% of a core. A pass now starts at least 1/60 s after the last.
REX_EXTERN(__imp__sub_825B5980);
REX_HOOK_RAW(sub_825B5980) {
  using Clock = std::chrono::steady_clock;
  constexpr auto kShortestPass = std::chrono::microseconds(16600);
  static Clock::time_point next_pass;
  const auto now = Clock::now();
  if (now < next_pass) {
    std::this_thread::sleep_until(next_pass);
    next_pass += kShortestPass;
  } else {
    next_pass = now + kShortestPass;
  }
  __imp__sub_825B5980(ctx, base);
}
