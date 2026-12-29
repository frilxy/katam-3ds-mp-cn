#ifndef GUARD_PORT_PRELUDE_H
#define GUARD_PORT_PRELUDE_H

/* Force-included ahead of every translation unit, before the game's own
 * headers.
 *
 * Two reasons it has to come first:
 *
 *  - The game uses INT_MAX / SHRT_MAX / USHRT_MAX without including
 *    <limits.h>, because agbcc's headers supplied them.
 *
 *  - global.h defines `abs` as a macro.  Any system header parsed after that
 *    point sees `int abs (int);` turn into nonsense, which takes out
 *    <stdlib.h> and everything that includes it -- <emscripten.h> among them.
 *    Pulling the system headers in here means their include guards are already
 *    set by the time the macro exists.
 */

/* And it is why _GNU_SOURCE has to be set *here* rather than in the .c file
 * that wants it.  glibc fixes which declarations exist the first time
 * features.h is reached, and this header reaches it before any translation
 * unit's own first line -- so a `#define _GNU_SOURCE` at the top of main.c is
 * already too late, and fails with nothing more helpful than `unknown type
 * name 'Dl_info'`.  PortCallStack needs dladdr to turn a PIE's return
 * addresses back into the link-time ones `nm` can resolve.  Harmless on the
 * hosts that do not have it: emscripten and MinGW ignore it. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

/* The game's compiler rounds the size and the alignment of every struct up to 4 bytes.  gcc for the
 * 3DS has an option for it.  See port/core/tools/struct_rule.py. */
#ifdef __3DS__
#define PORT_ABI
#else
#define PORT_ABI __attribute__((aligned(4)))
#endif

#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
/* The Windows member of that list, and it is not obvious: MinGW's <intrin.h>
 * redeclares abs, memcpy and friends as compiler intrinsics, and SDL_cpuinfo.h
 * includes it -- so <SDL.h> in platform/native/*.c is parsed with global.h's
 * `abs` macro already live and every declaration on that line becomes a syntax
 * error.  Same failure as <stdlib.h>, same fix: set the guard first. */
#include <intrin.h>
#endif

/* The 64-bit builds compile the game as C++, so that a GBA structure's pointer
 * members can stay four bytes wide -- see docs/SIXTYFOUR.md.  This is a no-op
 * for the C builds and must stay one. */
#include "port/cxx_compat.h"

/* PTR32, the four-byte pointer member itself.  It has to be visible before any
 * of the game's headers are parsed, because that is where it is used, and it
 * has to be outside the extern "C" block below, because a template cannot have
 * C language linkage. */
#include "port/p32.h"

/* The port's own hooks, declared here so that every translation unit sees a
 * prototype.  portify.py rewrites `asm("swi 3")` into a PortHalt() call inside
 * the game's own main.c, and the asm-wrapper stubs it generates call
 * PortMissingFunction -- neither file includes the port headers, and an
 * implicit declaration would give those calls the wrong wasm signature.
 *
 * "Wrong signature" is not a warning here, it is a trap.  An implicit
 * declaration is `int f()`, wasm-ld sees a call typed (...)->i32 against a
 * definition typed (...)->void, and rather than fail it emits a stub whose
 * entire body is `unreachable` and points the call at that.  The build
 * succeeds with one warning; the program dies the first time the call runs.
 * That is what happened to PortTrace below, when portify.py was injecting
 * calls to it into warp_star.c to find the warp-star hang: all 32 handlers
 * trapped the moment they ran, and the instrumentation killed the thing it was
 * measuring while printing nothing.  Those injections are gone now that the
 * bug is found (a structure 12 bytes on the console and 10 here -- see
 * docs/STATUS.md), but PortTrace stays declared here, because the next thing
 * portify.py injects will need it and this is the lesson: anything injected
 * into the game's own sources belongs in this list.
 *
 * uint32_t rather than u32: this header is parsed before gba/types.h, and it
 * is the same type (types.h does `typedef uint32_t u32`), so the declaration
 * here and the one in port/port.h agree.
 *
 * extern "C" for the 64-bit builds.  Those compile the game as C++ and
 * tools/cxxify.py gives every game header and source C linkage, so that the
 * C++ build links by the same rules the C builds do -- see cxxify.py's
 * "linkage" section.  AgbMain is defined over there and called from here, so
 * this declaration has to agree with it; the Port* hooks are the other
 * direction, defined in platform/ and called from the game, and they have to
 * agree for the same reason. */
#ifdef __cplusplus
extern "C" {
#endif

void PortMissingFunction(const char *name);
void PortUnimplemented(const char *what);
void PortHalt(void);
void PortTrace(const char *tag, uint32_t a, uint32_t b, uint32_t c);

/* Defined by the game in src/main.c; the port calls it to start. */
void AgbMain(void);

#ifdef __cplusplus
}
#endif

/* --- the sound engine's own globals, at their hardware addresses -----------
 *
 * These are the same problem tools/gen_ram_symbols.py solves for the game's
 * 189 linker-script globals, but they come from a section placement
 * (`. = 0x00000560; src/m4a.o(common_data);` in linker.ld) rather than a named
 * symbol, so the generator does not see them.
 *
 * They cannot be ordinary C globals here, and the reason is specific: the ROM
 * holds gMPlayTable, four {info, tracks, ...} records whose pointers are the
 * GBA addresses below.  m4aSoundInit walks that table and calls
 * MPlayOpen(gMPlayTable[i].info, ...), while the game's own code writes
 * m4aMPlayFadeOut(&gMPlayInfo_1, ...).  If gMPlayInfo_1 is a compiler-placed
 * global those two are different objects and the fade silently applies to
 * nothing.  Putting them where the ROM already thinks they are is the same
 * decision the whole port rests on -- see docs/ARCHITECTURE.md.
 *
 * tools/portify.py deletes the definitions in src/m4a.c and comments the
 * matching externs out of gba/m4a.h, exactly as gen_ram_symbols.py does.
 * Addresses are from katam.map (src/m4a.o(common_data) and
 * data/sound_data.o(ewram_data)).
 *
 * gNumMusicPlayers and gMaxLines are not storage at all: linker.ld sets them
 * to the literal values 4 and 0 and m4a.h casts the *address* to an integer.
 * gMaxLines being zero is load-bearing -- it is what keeps SoundMain's
 * scanline-budget branch dormant, so the mixer never reads REG_VCOUNT and
 * never has to be resumable half way through a frame.
 */
#define gSoundInfo         (*(struct SoundInfo *)0x03000560)
/* PTR32_TD, because this one is an *array* at a fixed address with a fixed
 * extent.  linker.ld gives gMPlayJumpTable 0x90 bytes -- 36 entries of four --
 * and MPlayFunc is a function pointer, so on a 64-bit host the entries become
 * eight bytes and index 35 lands at 0x03001628, past the end of the table and
 * inside gCgbChans, which nothing has written.  Clear64byte then calls zero.
 *
 * That is the failure docs/SIXTYFOUR.md predicted from the address map before
 * any of this was built, and it is the first thing the narrowing had to fix
 * that is not a structure member. */
#define gMPlayJumpTable    ((PTR32_TD(MPlayFunc) *)0x03001510)
#define gCgbChans          ((struct CgbChannel *)0x030015A0)
#define gMPlayInfo_0       (*(struct MusicPlayerInfo *)0x030016A0)
#define gMPlayInfo_1       (*(struct MusicPlayerInfo *)0x030016E0)
#define gMPlayInfo_2       (*(struct MusicPlayerInfo *)0x03001720)
#define gMPlayMemAccArea   ((u8 *)0x03001760)
#define gMPlayInfo_3       (*(struct MusicPlayerInfo *)0x03001770)
#define gNumMusicPlayers   ((char *)4)
#define gMaxLines          ((char *)0)

/* TaskCreate for a task that only the local view has, see tools/portify.py. */
struct Task;
struct Task *PortTaskCreateLocal(void (*)(void), unsigned short, unsigned short, unsigned short,
                                 void (*)(struct Task *));
/* The same for the tasks that a function creates, between on and off. */
void PortLocalTasks(unsigned char on);
/* The same for one that nobody misses when the pool is nearly full. */
struct Task *PortTaskCreateMinor(void (*)(void), unsigned short, unsigned short, unsigned short,
                                 void (*)(struct Task *));
/* No slot of the pool is larger, see LocalTaskSlot in tools/portify.py. */
#define PortTaskCreateLocal(run, size, ...) ((void)sizeof(char[(size) <= 0xCC ? 1 : -1]), (PortTaskCreateLocal)(run, size, __VA_ARGS__))
#define PortTaskCreateMinor(run, size, ...) ((void)sizeof(char[(size) <= 0xCC ? 1 : -1]), (PortTaskCreateMinor)(run, size, __VA_ARGS__))

/* GameLoop's `while (1)`, see SESSION_EDITS in tools/portify.py.  A host that
 * wants to run single frames defines this before including src/main.c. */
#define PORT_LOOP_AGAIN 1

/* Index into gCurLevelInfo.  0xFF means that no player is in the room; 60 lies
 * in unused memory that is always zero.  See tools/gba_reads.py. */
static inline unsigned PortLevel(unsigned player) { return player == 0xFF ? 60 : player; }
extern unsigned char gPortStopSearch; /* see there too */
extern unsigned char gPortSession; /* a network session, set at every frame */
extern unsigned char gPortWideView; /* outside a session: rooms entered from now on go by the wide picture, see port/core/wide_rule.h */
extern unsigned char gPortCpuSlots; /* its slots that the CPU plays, one bit each; 0 outside a session */
void PortSessionOver(void);
void PortTitle(void); /* the title screen comes */
unsigned char PortMenuLeft(void); /* true: do not show the three files */
unsigned char PortMenuRow(void); /* of the page after a file was chosen, when it comes on its own */
unsigned short PortPressedKeys(void); /* gPressedKeys; in a session those of all players */
#define PORT_STILL_FRAME(sprite) ({ struct Sprite *s_ = (sprite); u8 speed_ = s_->unk1C; s_->unk1C = 0; sub_08155128(s_); s_->unk1C = speed_; })
unsigned char PortSweep(unsigned char all); /* see KeepStruct in tools/portify.py */
/* The byte of work RAM that an address up to 0x02FFFFFF stands for. */
/* Memory to read in place of NULL: what a GBA gives there after a BIOS call.  Never write to it. */
extern const unsigned gPortBios[64];
#define PORT_OR_BIOS(p) ((p) ? (void *)(p) : (void *)gPortBios)
#define PORT_EWRAM(place) (*(unsigned char *)((unsigned)&(place) & 0x0203FFFFu))
/* Can a structure of the game be read at p? */
#define PORT_IN_MEMORY(p) ((unsigned)(p) - 0x02000000u < 0x3FF00u || (unsigned)(p) - 0x03000000u < 0x7F00u || (unsigned)(p) - 0x08000000u < 0xFFFF00u)
/* Shifts by a register: ARM takes the lowest byte of the count. */
static inline unsigned PortLsl(unsigned v, unsigned n) { n &= 255; return n < 32 ? v << n : 0; }
static inline unsigned PortLsr(unsigned v, unsigned n) { n &= 255; return n < 32 ? v >> n : 0; }
static inline int PortAsr(int v, unsigned n) { n &= 255; return v >> (n < 32 ? n : 31); }
/* The version of sub_0813A6D0 that does not rely on the order of variables on the stack. */
#ifndef UBFIX
#define UBFIX
#endif
extern unsigned gPortSearchesStopped; /* a count for logs, not game state */

#endif
