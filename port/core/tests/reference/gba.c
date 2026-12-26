// A Game Boy Advance without picture and sound, for comparing the port with the cartridge.
//
// Runs the original program: ARM7TDMI, memory map with mirrors and open bus, BIOS calls, DMA,
// timers, interrupts, keypad, line timing and save memory. Written from public documentation
// (GBATEK, ARM DDI 0100). Cycle counts follow the wait states and the cartridge prefetch buffer;
// they are close, not exact, so "how long a frame takes" is an estimate.
#include <stdint.h>
#include <string.h>

#define API __attribute__((used, visibility("default")))
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

// All state in one block, so that a snapshot is one copy. rom and the breakpoints stay outside.
static struct Machine {
    u8 ewram[0x40000], iwram[0x8000], pal[0x400], vram[0x18000], oam[0x400], sram[0x10000];
    u16 io[0x200];
    u32 r[16]; // r[15]: address of the running instruction, plus 2 instructions while it runs
    u32 bank[6][7]; // r8-r14 of: user, fiq, irq, supervisor, abort, undefined
    u32 spsr[6];
    u8 n, z, c, v, irq_off, thumb;
    u32 mode;
    u32 bios_latch, dma_latch, prefetch[2];
    u64 now, next_event;
    u8 halted;
    u16 wait_flags;  // IntrWait: which interrupts end it
    s64 stall;       // time left in a BIOS call
    // cartridge prefetch
    u32 pf_at; int pf_n, pf_t; u8 pf_on;
    u32 seq_at; // the next code address that would be a sequential access
    // video timing
    u64 line_start; u8 in_hblank;
    u32 frames; // VBlanks so far
    struct { u32 src, dst, n; } dma[4];
    struct { u64 start, next; u32 reload, at; u8 on; } tm[4];
    int fifo[2];
    u16 keys;
    u32 swi_count[0x30], bad_reads, bad_at, bad_pc, stopped;
    u16 tm_reload[4]; // written value; io keeps nothing for it
} m;
static u8 rom[0x2000000 / 2];
static u8 breaks[sizeof rom / 16];
static u32 hit;
// Stores to one address, for finding who changes it: pairs of instruction address and value.
static u32 watch_at = ~0u, watch_log[128], watch_n;
static inline void watch(u32 a, u32 bytes, u32 v) {
    if (watch_at - a < bytes && watch_n < 128) { watch_log[watch_n++] = m.r[15] - (m.thumb ? 4 : 8); watch_log[watch_n++] = v; }
}
// Bytes that belong to a new allocation and have not been written since: 1. Bytes of a freed block: 2.
// Reads of both are counted by instruction, because there the game depends on what the heap holds.
static u8 unset[0x48000];
static struct { u32 pc, at, n, kind; } unset_reads[512];
static int unset_on;
static inline int slot_of(u32 a) { return a >> 24 == 2 ? (int)(a & 0x3FFFF) : a >> 24 == 3 ? (int)(0x40000 + (a & 0x7FFF)) : -1; }
static void read_unset(u32 a, u32 bytes) {
    int s = slot_of(a);
    u32 pc = m.r[15] - (m.thumb ? 4 : 8);
    if (s < 0) return;
    for (u32 i = 0; i < bytes; i++) if (s + i < sizeof unset && unset[s + i]) {
        for (int k = 0; k < 512; k++) {
            if (!unset_reads[k].n) { unset_reads[k].pc = pc; unset_reads[k].at = a; unset_reads[k].kind = unset[s + i]; }
            if (unset_reads[k].pc == pc && unset_reads[k].kind == unset[s + i]) { unset_reads[k].n++; return; }
        }
        return;
    }
}
static void set_bytes(u32 a, u32 bytes) {
    int s = slot_of(a);
    if (s >= 0 && s + bytes <= sizeof unset) memset(unset + s, 0, bytes);
}
// What a read of the BIOS gives after an interrupt and after a BIOS call: the opcode fetched last.
// The addresses are documented (0x144, 0x190), the values are not in this project's sources.
static u32 after_irq = 0xE55EC002, after_call = 0xE3A02004;

#define IO(a) m.io[(a) >> 1]
enum { USER, FIQ, IRQ, SVC, ABT, UND };

static int bank_of(u32 mode) {
    switch (mode & 31) {
    case 17: return FIQ;
    case 18: return IRQ;
    case 19: return SVC;
    case 23: return ABT;
    case 27: return UND;
    default: return USER;
    }
}

// --- time ---

static u8 wait_n[16], wait_s[16], wait_n32[16], wait_s32[16];

static void set_waits(void) {
    static const u8 first[4] = { 4, 3, 2, 8 };
    u16 w = IO(0x204);
    for (int i = 0; i < 16; i++) wait_n[i] = wait_s[i] = wait_n32[i] = wait_s32[i] = 1;
    wait_n[2] = wait_s[2] = 3;
    wait_n32[2] = wait_s32[2] = 6;
    wait_n32[5] = wait_s32[5] = wait_n32[6] = wait_s32[6] = 2;
    for (int i = 0; i < 3; i++) {
        u32 n = first[w >> (2 + i * 3) & 3], s = w >> (4 + i * 3) & 1 ? 1 : i == 0 ? 2 : i == 1 ? 4 : 8;
        for (int k = 8 + i * 2; k < 10 + i * 2; k++) {
            wait_n[k] = 1 + n;
            wait_s[k] = 1 + s;
            wait_n32[k] = 2 + n + s;
            wait_s32[k] = 2 + 2 * s;
        }
    }
    wait_n[14] = wait_s[14] = wait_n[15] = wait_s[15] = 1 + first[w & 3];
    wait_n32[14] = wait_s32[14] = wait_n32[15] = wait_s32[15] = 1 + first[w & 3];
}

// Cycles in which the cartridge bus is free: the prefetch buffer fills.
static inline void idle(int n) {
    m.now += n;
    if (m.pf_on && m.pf_n < 8) {
        int s = wait_s[8];
        m.pf_t += n;
        while (m.pf_t >= s && m.pf_n < 8) { m.pf_t -= s; m.pf_n++; }
        if (m.pf_n == 8) m.pf_t = 0;
    }
}

static inline void data_time(u32 a, int wide, int seq) {
    u32 k = a >> 24 & 15;
    int t = wide ? seq ? wait_s32[k] : wait_n32[k] : seq ? wait_s[k] : wait_n[k];
    if (k >= 8) { m.pf_on = 0; m.seq_at = ~0u; m.now += t; }
    else { if (!m.pf_on) m.seq_at = ~0u; idle(t); }
}

static inline void code_time(u32 a, int bytes) {
    u32 k = a >> 24 & 15;
    if (k < 8) { idle(bytes == 4 ? wait_n32[k] : wait_n[k]); return; }
    if (k > 13) { m.now += wait_n32[14]; return; }
    if (IO(0x204) & 0x4000) {
        for (int i = 0; i < bytes; i += 2, a += 2) {
            if (m.pf_on && m.pf_at == a) {
                if (m.pf_n > 0) { m.pf_n--; if (i == 0 || bytes == 2) idle(1); }
                else { m.now += wait_s[k] - m.pf_t; m.pf_t = 0; }
            } else {
                m.now += i ? wait_s[k] : wait_n[k];
                m.pf_on = 1;
                m.pf_n = m.pf_t = 0;
            }
            m.pf_at = a + 2;
        }
    } else {
        int seq = m.seq_at == a;
        m.now += bytes == 4 ? seq ? wait_s32[k] : wait_n32[k] : seq ? wait_s[k] : wait_n[k];
        m.seq_at = a + bytes;
    }
}

// --- interrupts, timers, DMA ---

static void reschedule(void) {
    u64 e = m.line_start + (m.in_hblank ? 1232 : 1006);
    for (int i = 0; i < 4; i++) if (m.tm[i].on && m.tm[i].next < e) e = m.tm[i].next;
    m.next_event = e;
}

static u32 read32(u32 a, int seq);
static u32 read16(u32 a, int seq);
static void write32(u32 a, u32 v, int seq);
static void write16(u32 a, u32 v, int seq);
static void note_outside(u32 a, u32 write);

static void run_dma(int ch, int sound) {
    u16 h = IO(0xBA + ch * 12);
    int wide = h >> 10 & 1 || sound;
    u32 n = sound ? 4 : m.dma[ch].n, step = wide ? 4 : 2;
    u32 src = m.dma[ch].src, dst = m.dma[ch].dst;
    static const int dir[4] = { 1, -1, 0, 1 };
    int ds = dir[h >> 7 & 3] * (int)step, dd = sound ? 0 : dir[h >> 5 & 3] * (int)step;
    u32 kept = m.bios_latch;
    src &= ~(step - 1);
    dst &= ~(step - 1);
    m.now += 2;
    for (u32 i = 0; i < n; i++) {
        u32 v;
        if ((src >> 24) < 2) { note_outside(src, 0); v = wide ? m.dma_latch : m.dma_latch >> (dst & 2) * 8 & 0xFFFF; m.now++; } // cannot read the BIOS
        else if (wide) v = m.dma_latch = read32(src, i > 0);
        else { v = read16(src, i > 0); m.dma_latch = v | v << 16; }
        if (wide) write32(dst, v, i > 0); else write16(dst, v, i > 0);
        src += ds;
        dst += dd;
    }
    m.bios_latch = kept;
    m.dma[ch].src = src;
    if (!sound) m.dma[ch].dst = dst;
    if (h & 0x4000) IO(0x202) |= 0x100 << ch;
    if (!(h & 0x200) || (h >> 12 & 3) == 0) IO(0xBA + ch * 12) &= ~0x8000;
    else if (!sound) {
        m.dma[ch].n = IO(0xB8 + ch * 12) & (ch == 3 ? 0xFFFF : 0x3FFF);
        if (!m.dma[ch].n) m.dma[ch].n = ch == 3 ? 0x10000 : 0x4000;
        if ((h >> 5 & 3) == 3) m.dma[ch].dst = IO(0xB4 + ch * 12) | IO(0xB6 + ch * 12) << 16;
    }
}
static void start_dma(int when) {
    for (int ch = 0; ch < 4; ch++) {
        u16 h = IO(0xBA + ch * 12);
        if ((h & 0x8000) && (h >> 12 & 3) == when) run_dma(ch, 0);
    }
}

static const u8 prescale[4] = { 0, 6, 8, 10 };
static u32 timer_value(int i) {
    u16 h = IO(0x102 + i * 4);
    if (!(h & 0x80)) return m.tm[i].at;
    if (i && h & 4) return m.tm[i].at;
    return (m.tm[i].reload + (u32)((m.now - m.tm[i].start) >> prescale[h & 3])) & 0xFFFF;
}
static void timer_overflow(int i) {
    if (IO(0x102 + i * 4) & 0x40) IO(0x202) |= 8 << i;
    if (i < 2)
        for (int f = 0; f < 2; f++) {
            u16 s = IO(0x82), h = IO(0xC6 + f * 12);
            if ((s >> (10 + f * 4) & 1) != i || !(s >> (8 + f * 4) & 3)) continue;
            if (m.fifo[f] > 0) m.fifo[f]--;
            if (m.fifo[f] <= 16 && (h & 0x8000) && (h >> 12 & 3) == 3) run_dma(1 + f, 1);
        }
    if (i < 3 && (IO(0x106 + i * 4) & 0x84) == 0x84 && ++m.tm[i + 1].at > 0xFFFF) {
        m.tm[i + 1].at = IO(0x104 + i * 4);
        timer_overflow(i + 1);
    }
}
static void timer_write(int i, u16 h) {
    u16 old = IO(0x102 + i * 4);
    u32 now = timer_value(i);
    IO(0x102 + i * 4) = h & 0xC7;
    if (h & 0x80) {
        if (!(old & 0x80)) now = m.tm_reload[i];
        m.tm[i].at = now;
        m.tm[i].on = !(i && h & 4);
        m.tm[i].start = m.now;
        m.tm[i].reload = now;
        m.tm[i].next = m.now + ((u64)(0x10000 - now) << prescale[h & 3]);
    } else {
        m.tm[i].at = now;
        m.tm[i].on = 0;
    }
    reschedule();
}

static void events(void) {
    while (m.now >= m.next_event) {
        for (int i = 0; i < 4; i++)
            while (m.tm[i].on && m.now >= m.tm[i].next) {
                m.tm[i].reload = m.tm_reload[i];
                m.tm[i].start = m.tm[i].next;
                m.tm[i].next += (u64)(0x10000 - m.tm_reload[i]) << prescale[IO(0x102 + i * 4) & 3];
                timer_overflow(i);
            }
        if (!m.in_hblank && m.now >= m.line_start + 1006) {
            m.in_hblank = 1;
            IO(4) |= 2;
            if (IO(4) & 0x10) IO(0x202) |= 2;
            if (IO(6) < 160) start_dma(2);
        } else if (m.in_hblank && m.now >= m.line_start + 1232) {
            m.in_hblank = 0;
            m.line_start += 1232;
            IO(4) &= ~2;
            IO(6) = IO(6) == 227 ? 0 : IO(6) + 1;
            if (IO(6) == (IO(4) >> 8)) { IO(4) |= 4; if (IO(4) & 0x20) IO(0x202) |= 4; }
            else IO(4) &= ~4;
            if (IO(6) == 160) {
                m.frames++;
                IO(4) |= 1;
                if (IO(4) & 8) IO(0x202) |= 1;
                start_dma(1);
            }
            if (IO(6) == 227) IO(4) &= ~1;
        }
        reschedule();
    }
}

// --- memory ---

// Every place that reads or writes where the console has no memory: address of the code,
// first address touched, how often, 1 = write. Kept apart from the machine, it is not part of its state.
static u32 outside[256][4], outside_n;
static void note_outside(u32 a, u32 write) {
    u32 pc = m.r[15], i = 0;
    while (i < outside_n && (outside[i][0] != pc || outside[i][3] != write)) i++;
    if (i == 256) return;
    if (i == outside_n) { outside_n++; outside[i][0] = pc; outside[i][1] = a; outside[i][3] = write; }
    outside[i][2]++;
}
static void bad_read(u32 a) { m.bad_reads++; m.bad_at = a; m.bad_pc = m.r[15]; note_outside(a, 0); }

static u32 open_bus(u32 a) {
    bad_read(a);
    if (!m.thumb) return m.prefetch[1];
    u32 k = m.r[15] >> 24;
    if (k == 3) return m.r[15] & 2 ? m.prefetch[0] | m.prefetch[1] << 16 : m.prefetch[1] | m.prefetch[0] << 16;
    return m.prefetch[1] << 16 | m.prefetch[1];
}

static u16 io_read(u32 a) {
    if (a >= 0x400) return (u16)(open_bus(0x04000000 + a) >> (a & 2) * 8);
    if (a >= 0x100 && a < 0x110 && !(a & 2)) return (u16)timer_value((a - 0x100) >> 2);
    if ((a >= 0x10 && a < 0x48) || a == 0x4C || (a >= 0x54 && a < 0x60) || (a >= 0xA0 && a < 0xB8) ||
        (a >= 0xBC && a < 0xC4) || (a >= 0xC8 && a < 0xD0) || (a >= 0xD4 && a < 0xDC))
        return (u16)(open_bus(0x04000000 + a) >> (a & 2) * 8);
    if (a == 0xB8 || a == 0xC4 || a == 0xD0 || a == 0xDC) return 0;
    if (a == 0x130) return ~m.keys & 0x3FF;
    return m.io[a >> 1];
}

static void io_write(u32 a, u16 v) {
    if (a >= 0x400) return;
    switch (a) {
    case 0x04: IO(4) = (IO(4) & 7) | (v & 0xFFF8); return;
    case 0x06: case 0x130: return;
    case 0x82:
        if (v & 0x0800) m.fifo[0] = 0;
        if (v & 0x8000) m.fifo[1] = 0;
        IO(0x82) = v & 0x770F;
        return;
    case 0xA0: case 0xA2: if (m.fifo[0] < 32) m.fifo[0] += 2; return;
    case 0xA4: case 0xA6: if (m.fifo[1] < 32) m.fifo[1] += 2; return;
    case 0xBA: case 0xC6: case 0xD2: case 0xDE: {
        int ch = (int)(a - 0xBA) / 12;
        u16 old = IO(a);
        IO(a) = v;
        if ((v & 0x8000) && !(old & 0x8000)) {
            u32 b = 0xB0 + ch * 12;
            m.dma[ch].src = (IO(b) | IO(b + 2) << 16) & (ch ? 0x0FFFFFFF : 0x07FFFFFF);
            m.dma[ch].dst = (IO(b + 4) | IO(b + 6) << 16) & (ch == 3 ? 0x0FFFFFFF : 0x07FFFFFF);
            m.dma[ch].n = IO(b + 8) & (ch == 3 ? 0xFFFF : 0x3FFF);
            if (!m.dma[ch].n) m.dma[ch].n = ch == 3 ? 0x10000 : 0x4000;
            if ((v >> 12 & 3) == 0) run_dma(ch, 0);
        }
        return;
    }
    case 0x100: case 0x104: case 0x108: case 0x10C: m.tm_reload[(a - 0x100) >> 2] = v; return;
    case 0x102: case 0x106: case 0x10A: case 0x10E: timer_write((int)(a - 0x102) >> 2, v); return;
    case 0x202: IO(0x202) &= ~v; return;
    case 0x204: IO(0x204) = v & 0x5FFF; set_waits(); return;
    case 0x208: IO(0x208) = v & 1; return;
    default: m.io[a >> 1] = v;
    }
}

static inline u32 vram_at(u32 a) { a &= 0x1FFFF; return a < 0x18000 ? a : a - 0x8000; }

static u32 raw32(u32 a) { // aligned
    u32 v;
    switch (a >> 24) {
    case 2: memcpy(&v, m.ewram + (a & 0x3FFFC), 4); return v;
    case 3: memcpy(&v, m.iwram + (a & 0x7FFC), 4); return v;
    case 4: { u32 lo = io_read(a & 0xFFFFFF); return lo | (u32)io_read((a & 0xFFFFFF) + 2) << 16; }
    case 5: memcpy(&v, m.pal + (a & 0x3FC), 4); return v;
    case 6: memcpy(&v, m.vram + vram_at(a & ~3u), 4); return v;
    case 7: memcpy(&v, m.oam + (a & 0x3FC), 4); return v;
    case 8: case 9: case 10: case 11: case 12: case 13:
        if ((a & 0x1FFFFFF) >= sizeof rom) return (a >> 1 & 0xFFFF) | ((a >> 1) + 1) << 16;
        memcpy(&v, rom + (a & 0x1FFFFFC), 4);
        return v;
    case 14: case 15: return m.sram[a & 0xFFFF] * 0x01010101u;
    case 0: if (a < 0x4000) { bad_read(a); return m.bios_latch; }
    }
    return open_bus(a);
}

static u32 read32(u32 a, int seq) { data_time(a, 1, seq); return raw32(a & ~3u); }
static u32 read16(u32 a, int seq) {
    data_time(a, 0, seq);
    if (a >> 24 == 4) return io_read(a & 0xFFFFFE);
    if (a >> 25 == 7) return m.sram[a & 0xFFFF] * 0x0101u;
    return raw32(a & ~3u) >> (a & 2) * 8 & 0xFFFF;
}
static u32 read8(u32 a) {
    data_time(a, 0, 0);
    if (a >> 24 == 4) return io_read(a & 0xFFFFFE) >> (a & 1) * 8 & 0xFF;
    if (a >> 25 == 7) return m.sram[a & 0xFFFF];
    return raw32(a & ~3u) >> (a & 3) * 8 & 0xFF;
}

static void write16(u32 a, u32 v, int seq) {
    watch(a, 2, v);
    if (unset_on) set_bytes(a & ~1u, 2);
    u16 h = (u16)v;
    data_time(a, 0, seq);
    a &= ~1u;
    switch (a >> 24) {
    case 2: memcpy(m.ewram + (a & 0x3FFFE), &h, 2); return;
    case 3: memcpy(m.iwram + (a & 0x7FFE), &h, 2); return;
    case 4: io_write(a & 0xFFFFFF, h); return;
    case 5: memcpy(m.pal + (a & 0x3FE), &h, 2); return;
    case 6: memcpy(m.vram + vram_at(a), &h, 2); return;
    case 7: memcpy(m.oam + (a & 0x3FE), &h, 2); return;
    case 14: case 15: m.sram[a & 0xFFFF] = (u8)h; return;
    }
    note_outside(a, 1);
}
static void write32(u32 a, u32 v, int seq) {
    watch(a, 4, v);
    if (unset_on) set_bytes(a & ~3u, 4);
    data_time(a, 1, seq);
    a &= ~3u;
    switch (a >> 24) {
    case 2: memcpy(m.ewram + (a & 0x3FFFC), &v, 4); return;
    case 3: memcpy(m.iwram + (a & 0x7FFC), &v, 4); return;
    case 4: io_write(a & 0xFFFFFF, (u16)v); io_write((a & 0xFFFFFF) + 2, v >> 16); return;
    case 5: memcpy(m.pal + (a & 0x3FC), &v, 4); return;
    case 6: memcpy(m.vram + vram_at(a), &v, 4); return;
    case 7: memcpy(m.oam + (a & 0x3FC), &v, 4); return;
    case 14: case 15: m.sram[a & 0xFFFF] = (u8)v; return;
    }
    note_outside(a, 1);
}
static void write8(u32 a, u32 v) {
    watch(a, 1, v);
    if (unset_on) set_bytes(a, 1);
    v &= 0xFF;
    data_time(a, 0, 0);
    switch (a >> 24) {
    case 2: m.ewram[a & 0x3FFFF] = (u8)v; return;
    case 3: m.iwram[a & 0x7FFF] = (u8)v; return;
    case 4: {
        u32 o = a & 0xFFFFFF;
        if (o >= 0x400) return;
        if ((o & ~1u) == 0x202) { io_write(0x202, (u16)(v << (o & 1) * 8)); return; }
        u16 old = m.io[o >> 1];
        io_write(o & ~1u, (u16)(o & 1 ? (old & 0xFF) | v << 8 : (old & 0xFF00) | v));
        return;
    }
    case 5: m.pal[a & 0x3FE] = m.pal[(a & 0x3FE) | 1] = (u8)v; return;
    case 6: { u32 o = vram_at(a & ~1u); if (o < 0x10000) m.vram[o] = m.vram[o + 1] = (u8)v; return; }
    case 14: case 15: m.sram[a & 0xFFFF] = (u8)v; return;
    }
    note_outside(a, 1);
}

// --- processor ---

static u32 get_cpsr(void) {
    return (u32)m.n << 31 | (u32)m.z << 30 | (u32)m.c << 29 | (u32)m.v << 28 | m.irq_off << 7 | m.thumb << 5 | m.mode;
}
static void set_mode(u32 mode) {
    int a = bank_of(m.mode), b = bank_of(mode);
    m.mode = mode & 31;
    if (a == b) return;
    if (a == FIQ || b == FIQ) {
        memcpy(m.bank[a == FIQ ? FIQ : USER], &m.r[8], 20);
        memcpy(&m.r[8], m.bank[b == FIQ ? FIQ : USER], 20);
    }
    m.bank[a][5] = m.r[13]; m.bank[a][6] = m.r[14];
    m.r[13] = m.bank[b][5]; m.r[14] = m.bank[b][6];
}
static void set_flags(u32 v) { m.n = v >> 31; m.z = v >> 30 & 1; m.c = v >> 29 & 1; m.v = v >> 28 & 1; }
static void set_cpsr(u32 v) { set_flags(v); m.irq_off = v >> 7 & 1; m.thumb = v >> 5 & 1; set_mode(v & 31); }

static u32 fetch(u32 a) {
    u32 v = 0;
    if (m.thumb) {
        code_time(a, 2);
        a &= ~1u;
        switch (a >> 24) {
        case 8: case 9: case 10: case 11: case 12: case 13: memcpy(&v, rom + (a & 0xFFFFFF), 2); return v;
        case 3: memcpy(&v, m.iwram + (a & 0x7FFE), 2); return v;
        case 2: memcpy(&v, m.ewram + (a & 0x3FFFE), 2); return v;
        default: return raw32(a & ~3u) >> (a & 2) * 8 & 0xFFFF;
        }
    }
    code_time(a, 4);
    // The BIOS interrupt entry, as documented: save, call the handler at 0x03FFFFFC, return.
    if (a < 0x4000) {
        switch (a) {
        case 0x18: v = 0xEA000042; break;
        case 0x128: v = 0xE92D500F; break;
        case 0x12C: v = 0xE3A00301; break;
        case 0x130: v = 0xE28FE000; break;
        case 0x134: v = 0xE510F004; break;
        case 0x138: v = 0xE8BD500F; break;
        case 0x13C: v = 0xE25EF004; break;
        case 0x144: v = after_irq; break;
        }
        return m.bios_latch = v;
    }
    return raw32(a & ~3u);
}

static void jump(u32 a) { // refill the pipeline
    if (m.thumb) {
        a &= ~1u;
        if (m.pf_at != a) m.pf_on = 0;
        m.prefetch[0] = fetch(a);
        m.prefetch[1] = fetch(a + 2);
        m.r[15] = a;
    } else {
        a &= ~3u;
        if (m.pf_at != a) m.pf_on = 0;
        m.prefetch[0] = fetch(a);
        m.prefetch[1] = fetch(a + 4);
        m.r[15] = a;
    }
    if (a >> 24 == 8 && breaks[(a & 0xFFFFFF) >> 4] >> (a >> 1 & 7) & 1) hit = a;
}

static void interrupt(void) {
    u32 back = m.r[15] + 4, was = get_cpsr();
    set_mode(18);
    m.spsr[IRQ] = was;
    m.irq_off = 1;
    m.thumb = 0;
    m.r[14] = back;
    jump(0x18);
}

static u32 shifted(u32 v, u32 type, u32 n, int by_reg, u8 *c) {
    if (!by_reg && n == 0) {
        if (type == 0) return v;
        if (type == 3) { u32 o = (u32)*c << 31 | v >> 1; *c = v & 1; return o; }
        n = 32;
    }
    if (n == 0) return v;
    switch (type) {
    case 0: *c = n <= 32 ? n == 32 ? v & 1 : v >> (32 - n) & 1 : 0; return n < 32 ? v << n : 0;
    case 1: *c = n <= 32 ? v >> (n - 1) & 1 : 0; return n < 32 ? v >> n : 0;
    case 2:
        if (n > 31) { *c = v >> 31; return (u32)((s32)v >> 31); }
        *c = (u32)((s32)v >> (n - 1)) & 1;
        return (u32)((s32)v >> n);
    default: n &= 31; if (n) v = v >> n | v << (32 - n); *c = v >> 31; return v;
    }
}
static inline u32 add(u32 a, u32 b, u32 c) {
    u64 u = (u64)a + b + c;
    u32 o = (u32)u;
    m.c = u >> 32 & 1; m.v = (~(a ^ b) & (a ^ o)) >> 31; m.n = o >> 31; m.z = !o;
    return o;
}
static inline u32 nz(u32 v) { m.n = v >> 31; m.z = !v; return v; }
static int mul_time(u32 v, int is_signed) {
    if (is_signed && v >> 31) v = ~v;
    return v < 0x100 ? 1 : v < 0x10000 ? 2 : v < 0x1000000 ? 3 : 4;
}
static int passes(u32 cond) {
    int t;
    switch (cond >> 1) {
    case 0: t = m.z; break;
    case 1: t = m.c; break;
    case 2: t = m.n; break;
    case 3: t = m.v; break;
    case 4: t = m.c && !m.z; break;
    case 5: t = m.n == m.v; break;
    case 6: t = !m.z && m.n == m.v; break;
    default: return 1;
    }
    return t ^ (cond & 1);
}
static u32 load32(u32 a) { if (unset_on) read_unset(a & ~3u, 4); u32 v = read32(a, 0), n = (a & 3) * 8; idle(1); return n ? v >> n | v << (32 - n) : v; }
static u32 load16(u32 a) { if (unset_on) read_unset(a & ~1u, 2); u32 v = read16(a & ~1u, 0); idle(1); return a & 1 ? v >> 8 | v << 24 : v; }
static u32 load_s16(u32 a) {
    if (unset_on) read_unset(a & ~1u, 2);
    if (a & 1) { u32 v = read8(a); idle(1); return (u32)(s8)v; }
    u32 v = read16(a, 0); idle(1); return (u32)(s16)v;
}
static u32 load8(u32 a) { if (unset_on) read_unset(a, 1); u32 v = read8(a); idle(1); return v; }

static void bios_call(u32 n);

// Instructions see r15 two ahead. `next` is where to go on; a change of it refills the pipeline.
static u8 ran[0x200000 >> 1]; // which half words of the first 2 MB of the cartridge were executed
static void step_thumb(void) {
    u32 op = m.prefetch[0], pc = m.r[15], *r = m.r;
    if (pc >> 21 == 0x08000000 >> 21) ran[(pc & 0x1FFFFF) >> 1] = 1;
    m.prefetch[0] = m.prefetch[1];
    m.prefetch[1] = fetch(pc + 4);
    r[15] = pc + 4;
    u32 rd = op & 7, rs = op >> 3 & 7, rn = op >> 6 & 7, imm = op & 0xFF, k = op >> 8 & 7;
    switch (op >> 11) {
    case 0: case 1: case 2: r[rd] = nz(shifted(r[rs], op >> 11 & 3, op >> 6 & 31, 0, &m.c)); break;
    case 3: {
        u32 b = op & 0x400 ? rn : r[rn];
        r[rd] = op & 0x200 ? add(r[rs], ~b, 1) : add(r[rs], b, 0);
        break;
    }
    case 4: r[k] = nz(imm); break;
    case 5: add(r[k], ~imm, 1); break;
    case 6: r[k] = add(r[k], imm, 0); break;
    case 7: r[k] = add(r[k], ~imm, 1); break;
    case 8:
        if (!(op & 0x400)) {
            u32 a = r[rd], b = r[rs];
            switch (op >> 6 & 15) {
            case 0: r[rd] = nz(a & b); break;
            case 1: r[rd] = nz(a ^ b); break;
            case 2: r[rd] = nz(shifted(a, 0, b & 255, 1, &m.c)); idle(1); break;
            case 3: r[rd] = nz(shifted(a, 1, b & 255, 1, &m.c)); idle(1); break;
            case 4: r[rd] = nz(shifted(a, 2, b & 255, 1, &m.c)); idle(1); break;
            case 5: r[rd] = add(a, b, m.c); break;
            case 6: r[rd] = add(a, ~b, m.c); break;
            case 7: r[rd] = nz(shifted(a, 3, b & 255, 1, &m.c)); idle(1); break;
            case 8: nz(a & b); break;
            case 9: r[rd] = add(0, ~b, 1); break;
            case 10: add(a, ~b, 1); break;
            case 11: add(a, b, 0); break;
            case 12: r[rd] = nz(a | b); break;
            case 13: r[rd] = nz(a * b); idle(mul_time(a, 1)); break;
            case 14: r[rd] = nz(a & ~b); break;
            default: r[rd] = nz(~b); break;
            }
        } else {
            u32 d = rd | (op >> 4 & 8), s = op >> 3 & 15, v = r[s];
            switch (op >> 8 & 3) {
            case 0: v += r[d]; if (d == 15) { jump(v); return; } r[d] = v; break;
            case 1: add(r[d], ~v, 1); break;
            case 2: if (d == 15) { jump(v); return; } r[d] = v; break;
            default: m.thumb = v & 1; jump(v); return;
            }
        }
        break;
    case 9: r[k] = load32((r[15] & ~2u) + imm * 4); break;
    case 10: case 11: {
        u32 a = r[rs] + r[rn];
        switch (op >> 9 & 7) {
        case 0: write32(a, r[rd], 0); break;
        case 1: write16(a, r[rd], 0); break;
        case 2: write8(a, r[rd]); break;
        case 3: r[rd] = (u32)(s8)load8(a); break;
        case 4: r[rd] = load32(a); break;
        case 5: r[rd] = load16(a); break;
        case 6: r[rd] = load8(a); break;
        default: r[rd] = load_s16(a); break;
        }
        break;
    }
    case 12: write32(r[rs] + (op >> 6 & 31) * 4, r[rd], 0); break;
    case 13: r[rd] = load32(r[rs] + (op >> 6 & 31) * 4); break;
    case 14: write8(r[rs] + (op >> 6 & 31), r[rd]); break;
    case 15: r[rd] = load8(r[rs] + (op >> 6 & 31)); break;
    case 16: write16(r[rs] + (op >> 6 & 31) * 2, r[rd], 0); break;
    case 17: r[rd] = load16(r[rs] + (op >> 6 & 31) * 2); break;
    case 18: write32(r[13] + imm * 4, r[k], 0); break;
    case 19: r[k] = load32(r[13] + imm * 4); break;
    case 20: r[k] = (r[15] & ~2u) + imm * 4; break;
    case 21: r[k] = r[13] + imm * 4; break;
    case 22:
        if ((op & 0xF00) == 0) r[13] += op & 0x80 ? -(op & 0x7F) * 4 : (op & 0x7F) * 4;
        else if ((op & 0x600) == 0x400) {
            u32 n = (u32)__builtin_popcount(op & 0x1FF), a = r[13] -= n * 4;
            int s = 0;
            for (int i = 0; i < 8; i++) if (op >> i & 1) { write32(a, r[i], s++); a += 4; }
            if (op & 0x100) write32(a, r[14], s);
        } else m.stopped = pc;
        break;
    case 23:
        if ((op & 0x600) == 0x400) {
            u32 a = r[13];
            int s = 0;
            for (int i = 0; i < 8; i++) if (op >> i & 1) { r[i] = read32(a, s++); a += 4; }
            if (op & 0x100) { u32 to = read32(a, s); r[13] = a + 4; idle(1); jump(to); return; }
            r[13] = a;
            idle(1);
        } else m.stopped = pc;
        break;
    case 24: {
        u32 a = r[k], n = (u32)__builtin_popcount(imm);
        int s = 0;
        if (!imm) { write32(a, r[15] + 2, 0); r[k] = a + 0x40; break; }
        for (int i = 0; i < 8; i++) if (imm >> i & 1) {
            write32(a + s * 4, i == (int)k && s ? r[k] + n * 4 : r[i], s);
            s++;
        }
        r[k] = a + n * 4;
        break;
    }
    case 25: {
        u32 a = r[k];
        int s = 0;
        if (!imm) { u32 to = read32(a, 0); r[k] = a + 0x40; jump(to); return; }
        for (int i = 0; i < 8; i++) if (imm >> i & 1) { r[i] = read32(a, s++); a += 4; }
        if (!(imm >> k & 1)) r[k] = a;
        idle(1);
        break;
    }
    case 26: case 27: {
        u32 cond = op >> 8 & 15;
        if (cond == 15) { r[15] = pc + 2; bios_call(imm); return; }
        if (cond == 14) { m.stopped = pc; break; }
        if (passes(cond)) { jump(r[15] + (u32)((s32)(s8)imm * 2)); return; }
        break;
    }
    case 28: jump(r[15] + (u32)((s32)(op << 21) >> 20)); return;
    case 30: r[14] = r[15] + (u32)((s32)(op << 21) >> 9); break;
    case 31: { u32 to = r[14] + (op & 0x7FF) * 2; r[14] = (pc + 2) | 1; jump(to); return; }
    default: m.stopped = pc;
    }
    r[15] = pc + 2;
}

static void step_arm(void) {
    u32 op = m.prefetch[0], pc = m.r[15], *r = m.r;
    m.prefetch[0] = m.prefetch[1];
    m.prefetch[1] = fetch(pc + 8);
    r[15] = pc + 8;
    u32 rn = op >> 16 & 15, rd = op >> 12 & 15, rs = op >> 8 & 15, rm = op & 15;
    if (op >> 28 != 14 && (op >> 28 == 15 || !passes(op >> 28))) { r[15] = pc + 4; return; }

    if ((op & 0x0FFFFFF0) == 0x012FFF10) { m.thumb = r[rm] & 1; jump(r[rm]); return; }
    if ((op & 0x0E000000) == 0x0A000000) {
        u32 to = r[15] + (u32)((s32)(op << 8) >> 6);
        if (op & 0x01000000) r[14] = pc + 4;
        jump(to);
        return;
    }
    if ((op & 0x0FC000F0) == 0x00000090) { // mul, mla
        u32 v = r[rm] * r[rs] + (op & 0x00200000 ? r[rd] : 0);
        idle(mul_time(r[rs], 1) + (op >> 21 & 1));
        r[rn] = v;
        if (op & 0x00100000) nz(v);
    } else if ((op & 0x0F8000F0) == 0x00800090) { // long multiply
        u64 v = op & 0x00400000 ? (u64)((s64)(s32)r[rm] * (s32)r[rs]) : (u64)r[rm] * r[rs];
        if (op & 0x00200000) v += (u64)r[rn] << 32 | r[rd];
        idle(mul_time(r[rs], op >> 22 & 1) + 1 + (op >> 21 & 1));
        r[rd] = (u32)v;
        r[rn] = (u32)(v >> 32);
        if (op & 0x00100000) { m.n = v >> 63; m.z = !v; }
    } else if ((op & 0x0FB00FF0) == 0x01000090) { // swp
        u32 a = r[rn], v = r[rm];
        if (op & 0x00400000) { u32 o = read8(a); write8(a, v); r[rd] = o; }
        else { u32 o = load32(a); write32(a, v, 0); r[rd] = o; }
        idle(1);
    } else if ((op & 0x0E000090) == 0x00000090 && (op & 0x60)) { // half-words
        u32 kind = op >> 5 & 3, off = op & 0x00400000 ? rs << 4 | rm : r[rm];
        u32 base = r[rn], moved = op & 0x00800000 ? base + off : base - off;
        u32 a = op & 0x01000000 ? moved : base, back = !(op & 0x01000000) || (op & 0x00200000);
        if (op & 0x00100000) {
            u32 v = kind == 1 ? load16(a) : kind == 2 ? (u32)(s8)load8(a) : load_s16(a);
            if (back) r[rn] = moved;
            r[rd] = v;
            if (rd == 15) { jump(v); return; }
        } else {
            write16(a, rd == 15 ? pc + 12 : r[rd], 0);
            if (back) r[rn] = moved;
        }
    } else if ((op & 0x0C000000) == 0x04000000) { // word and byte load, store
        u8 c = m.c;
        u32 off = op & 0x02000000 ? shifted(r[rm], op >> 5 & 3, op >> 7 & 31, 0, &c) : op & 0xFFF;
        u32 base = r[rn], moved = op & 0x00800000 ? base + off : base - off;
        u32 a = op & 0x01000000 ? moved : base, back = !(op & 0x01000000) || (op & 0x00200000);
        if (op & 0x00100000) {
            u32 v = op & 0x00400000 ? load8(a) : load32(a);
            if (back) r[rn] = moved;
            if (rd == 15) { jump(v); return; }
            r[rd] = v;
        } else {
            u32 v = rd == 15 ? pc + 12 : r[rd];
            if (op & 0x00400000) write8(a, v); else write32(a, v, 0);
            if (back) r[rn] = moved;
        }
    } else if ((op & 0x0E000000) == 0x08000000) { // block transfer
        u32 list = op & 0xFFFF, n = (u32)__builtin_popcount(list), base = r[rn], user = op >> 22 & 1;
        u32 a = op & 0x00800000 ? base + (op >> 24 & 1) * 4 : base - n * 4 + (op >> 24 & 1 ? 0 : 4);
        u32 after = op & 0x00800000 ? base + n * 4 : base - n * 4, old = m.mode;
        int s = 0, from_user = user && !((op & 0x00100000) && list >> 15);
        if (!list) { m.stopped = pc; r[15] = pc + 4; return; }
        if (from_user) set_mode(31);
        if (op & 0x00100000) {
            u32 to = 0;
            if ((op & 0x00200000)) r[rn] = after;
            for (u32 i = 0; i < 16; i++) if (list >> i & 1) {
                u32 v = read32(a, s++);
                if (i == 15) to = v; else r[i] = v;
                a += 4;
            }
            idle(1);
            if (from_user) set_mode(old);
            if (list >> 15) {
                if (user) set_cpsr(m.spsr[bank_of(m.mode)]);
                jump(to);
                return;
            }
        } else {
            for (u32 i = 0; i < 16; i++) if (list >> i & 1) {
                write32(a, i == 15 ? pc + 12 : r[i], s);
                if (!s++ && (op & 0x00200000)) r[rn] = after;
                a += 4;
            }
            if (from_user) set_mode(old);
        }
    } else if ((op & 0x0F000000) == 0x0F000000) {
        r[15] = pc + 4;
        bios_call(op >> 16 & 0xFF);
        return;
    } else if ((op & 0x0FBF0FFF) == 0x010F0000) { // mrs
        r[rd] = op & 0x00400000 ? m.spsr[bank_of(m.mode)] : get_cpsr();
    } else if ((op & 0x0DB0F000) == 0x0120F000) { // msr
        u32 v = r[rm], mask = 0;
        if (op & 0x02000000) { u32 n = rs * 2; v = op & 0xFF; if (n) v = v >> n | v << (32 - n); }
        if (op & 0x10000) mask |= 0xFF;
        if (op & 0x80000) mask |= 0xF0000000;
        if (op & 0x00400000) { u32 *s = &m.spsr[bank_of(m.mode)]; *s = (*s & ~mask) | (v & mask); }
        else {
            if (m.mode == 16) mask &= 0xF0000000;
            u32 t = m.thumb;
            set_cpsr((get_cpsr() & ~mask) | (v & mask));
            m.thumb = (u8)t;
        }
    } else if ((op & 0x0C000000) == 0) { // data processing
        u32 kind = op >> 21 & 15, s = op >> 20 & 1, b, a, v = 0;
        u8 c = m.c, keep[4] = { m.n, m.z, m.c, m.v };
        int logic = 0, write = 1;
        if (op & 0x02000000) {
            u32 n = rs * 2;
            b = op & 0xFF;
            if (n) { b = b >> n | b << (32 - n); c = b >> 31; }
            a = r[rn];
        } else if (op & 0x10) {
            idle(1);
            r[15] = pc + 12;
            b = shifted(r[rm], op >> 5 & 3, r[rs] & 255, 1, &c);
            a = r[rn];
        } else {
            b = shifted(r[rm], op >> 5 & 3, op >> 7 & 31, 0, &c);
            a = r[rn];
        }
        switch (kind) {
        case 0: v = a & b; logic = 1; break;
        case 1: v = a ^ b; logic = 1; break;
        case 2: v = add(a, ~b, 1); break;
        case 3: v = add(b, ~a, 1); break;
        case 4: v = add(a, b, 0); break;
        case 5: v = add(a, b, m.c); break;
        case 6: v = add(a, ~b, m.c); break;
        case 7: v = add(b, ~a, m.c); break;
        case 8: v = a & b; logic = 1; write = 0; break;
        case 9: v = a ^ b; logic = 1; write = 0; break;
        case 10: add(a, ~b, 1); write = 0; break;
        case 11: add(a, b, 0); write = 0; break;
        case 12: v = a | b; logic = 1; break;
        case 13: v = b; logic = 1; break;
        case 14: v = a & ~b; logic = 1; break;
        default: v = ~b; logic = 1; break;
        }
        if (!s) { m.n = keep[0]; m.z = keep[1]; m.c = keep[2]; m.v = keep[3]; }
        else if (logic) { nz(v); m.c = c; }
        if (write) {
            if (rd == 15) {
                if (s) set_cpsr(m.spsr[bank_of(m.mode)]);
                jump(v);
                return;
            }
            r[rd] = v;
        }
    } else m.stopped = pc;
    r[15] = pc + 4;
}

// --- BIOS calls ---

static s16 arc_tan(s32 i) {
    s32 a = -((i * i) >> 14), b = ((0xA9 * a) >> 14) + 0x390;
    b = ((b * a) >> 14) + 0x91C;
    b = ((b * a) >> 14) + 0xFB6;
    b = ((b * a) >> 14) + 0x16AA;
    b = ((b * a) >> 14) + 0x2081;
    b = ((b * a) >> 14) + 0x3651;
    b = ((b * a) >> 14) + 0xA2F9;
    return (s16)((i * b) >> 16);
}
static u16 arc_tan2(s32 x, s32 y) {
    if (!y) return x >= 0 ? 0 : 0x8000;
    if (!x) return y >= 0 ? 0x4000 : 0xC000;
    if (y >= 0) {
        if (x >= 0) { if (x >= y) return (u16)arc_tan((y << 14) / x); }
        else if (-x >= y) return (u16)(arc_tan((y << 14) / x) + 0x8000);
        return (u16)(0x4000 - arc_tan((x << 14) / y));
    }
    if (x <= 0) { if (-x > -y) return (u16)(arc_tan((y << 14) / x) + 0x8000); }
    else if (x >= -y) return (u16)(arc_tan((y << 14) / x) + 0x10000);
    return (u16)(0xC000 - arc_tan((x << 14) / y));
}
API u32 gba_arc_tan2(s32 x, s32 y) { return arc_tan2((s16)x, (s16)y); }

static u32 divide_time(u32 a, u32 b) {
    int n = a && b ? __builtin_clz(b) - __builtin_clz(a) : 0;
    return 20 + 13 * (u32)(n > 0 ? n + 1 : 1);
}

static void unpack(int rle, int vram) {
    u32 src = m.r[0], dst = m.r[1], head = raw32(src & ~3u), size = head >> 8, done = 0, half = 0;
    src += 4;
#define PUT(x) do { u32 b_ = (x); if (vram) { if (done & 1) write16(dst + done - 1, half | b_ << 8, 0); else half = b_; } \
                    else write8(dst + done, b_); done++; idle(12); } while (0)
#define BYTE(a) (vram && (a) == dst + done - 1 && (done & 1) ? half : read8(a))
    while (done < size) {
        u32 flags = read8(src++);
        idle(8);
        if (rle) {
            u32 n = flags & 0x7F;
            if (flags & 0x80) { u32 v = read8(src++); for (n += 3; n && done < size; n--) PUT(v); }
            else for (n += 1; n && done < size; n--) PUT(read8(src++));
        } else for (int i = 0; i < 8 && done < size; i++, flags <<= 1) {
            if (flags & 0x80) {
                u32 a = read8(src++), b = read8(src++), n = (a >> 4) + 3, back = ((a & 15) << 8 | b) + 1;
                for (; n && done < size; n--) PUT(read8(dst + done - back));
            } else PUT(read8(src++));
        }
    }
}

// Interrupts can come in during a call: the work is done at once, its time passes afterwards.
static void bios_call(u32 n) {
    u32 *r = m.r;
    u64 before = m.now;
    if (n < 0x30) m.swi_count[n]++;
    m.now += 40;
    switch (n) {
    case 0x00: // SoftReset: start again from the cartridge
        memset(m.iwram + 0x7E00, 0, 0x200);
        memset(m.bank, 0, sizeof m.bank);
        memset(m.r, 0, sizeof m.r);
        m.mode = 31; m.irq_off = 0; m.thumb = 0;
        r[13] = 0x03007F00; m.bank[IRQ][5] = 0x03007FA0; m.bank[SVC][5] = 0x03007FE0;
        jump(0x08000000);
        return;
    case 0x01: { // RegisterRamReset
        u32 f = r[0];
        if (f & 1) memset(m.ewram, 0, sizeof m.ewram);
        if (f & 2) memset(m.iwram, 0, sizeof m.iwram - 0x200);
        if (f & 4) memset(m.pal, 0, sizeof m.pal);
        if (f & 8) memset(m.vram, 0, sizeof m.vram);
        if (f & 16) memset(m.oam, 0, sizeof m.oam);
        break;
    }
    case 0x02: m.halted = 1; m.wait_flags = 0; break;
    case 0x03: m.halted = 2; m.wait_flags = 0; break;
    case 0x05: r[0] = 1; r[1] = 1; // fall through
    case 0x04: {
        u16 f;
        memcpy(&f, m.iwram + 0x7FF8, 2);
        if (!r[0] && f & r[1]) { f &= (u16)~r[1]; memcpy(m.iwram + 0x7FF8, &f, 2); IO(0x208) = 1; break; }
        f &= (u16)~r[1];
        memcpy(m.iwram + 0x7FF8, &f, 2);
        IO(0x208) = 1;
        m.wait_flags = (u16)r[1];
        m.halted = 1;
        break;
    }
    case 0x06: {
        s32 a = (s32)r[0], b = (s32)r[1];
        if (!b) { m.stopped = r[15]; b = 1; }
        s32 q = b == -1 ? (s32)(0u - (u32)a) : a / b;
        m.now += divide_time((u32)(a < 0 ? -a : a), (u32)(b < 0 ? -b : b));
        r[1] = b == -1 ? 0 : (u32)(a % b);
        r[0] = (u32)q;
        r[3] = q < 0 ? 0u - (u32)q : (u32)q;
        break;
    }
    case 0x08: {
        u32 v = r[0], q = 0;
        for (u32 b = 0x8000; b; b >>= 1) if ((u64)(q | b) * (q | b) <= v) q |= b;
        r[0] = q;
        m.now += 200;
        break;
    }
    case 0x09: r[0] = (u32)arc_tan((s32)r[0]); m.now += 80; break;
    case 0x0A: r[0] = arc_tan2((s16)r[0], (s16)r[1]); r[3] = 0x170; m.now += 220; break;
    case 0x0B: {
        u32 c = r[2], k = c & 0x1FFFFF, fixed = c >> 24 & 1, w = c >> 26 & 1 ? 4 : 2;
        u32 s = r[0] & ~(w - 1), d = r[1] & ~(w - 1), v = 0;
        if (s < 0x4000) { bad_read(s); break; } // refused by the BIOS
        for (u32 i = 0; i < k; i++, d += w) {
            if (!i || !fixed) { v = w == 4 ? read32(s, 0) : read16(s, 0); s += w; idle(3); }
            if (w == 4) write32(d, v, 0); else write16(d, v, 0);
            idle(fixed ? 5 : 6);
        }
        break;
    }
    case 0x0C: {
        u32 c = r[2], k = ((c & 0x1FFFFF) + 7) & ~7u, fixed = c >> 24 & 1, s = r[0] & ~3u, d = r[1] & ~3u, v = 0;
        if (s < 0x4000) { bad_read(s); break; }
        for (u32 i = 0; i < k; i++, d += 4) {
            if (!i || !fixed) { v = read32(s, i & 7); s += 4; }
            write32(d, v, i & 7);
            if (!(i & 7)) idle(6);
        }
        break;
    }
    case 0x11: unpack(0, 0); break;
    case 0x12: unpack(0, 1); break;
    case 0x14: unpack(1, 0); break;
    case 0x15: unpack(1, 1); break;
    case 0x19: IO(0x88) = (IO(0x88) & ~0x3FF) | (r[0] ? 0x200 : 0); m.now += 5000; break;
    default: m.stopped = r[15]; // MultiBoot and calls the game does not use
    }
    m.stall += (s64)(m.now - before);
    m.now = before;
    m.pf_on = 0;
    m.bios_latch = after_call;
}

// --- running ---

API u8 *gba_rom(void) { return rom; }
API u8 *gba_mem(int i) {
    switch (i) {
    case 0: return m.ewram;
    case 1: return m.iwram;
    case 2: return (u8 *)m.io;
    case 3: return m.pal;
    case 4: return m.vram;
    case 5: return m.oam;
    case 6: return m.sram;
    default: return (u8 *)&m;
    }
}
API void gba_unset(u32 a, u32 bytes, int kind) { // 1 a new allocation, 2 a freed one
    int s = slot_of(a);
    unset_on = 1;
    if (s >= 0 && s + bytes <= sizeof unset) memset(unset + s, kind, bytes);
}
API u32 gba_is_unset(u32 a) { int s = slot_of(a); return s >= 0 && unset[s] == 1; }
API u32 gba_unset_read(u32 i, int what) { return i < 512 ? what == 0 ? unset_reads[i].n : what == 1 ? unset_reads[i].pc : what == 2 ? unset_reads[i].at : unset_reads[i].kind : 0; }
API void gba_watch(u32 a) { watch_at = a; watch_n = 0; }
API u32 gba_watched(u32 i) { return i < watch_n ? watch_log[i] : 0; }
API void gba_bios_words(u32 irq, u32 call) { after_irq = irq; after_call = call; }
API u8 *gba_ran(void) { return ran; }
API u32 gba_size(void) { return sizeof m; }
API void gba_reset(void) {
    u8 save[sizeof m.sram];
    memcpy(save, m.sram, sizeof save);
    memset(&m, 0, sizeof m);
    memcpy(m.sram, save, sizeof save);
    m.mode = 31;
    m.r[13] = 0x03007F00; m.bank[IRQ][5] = 0x03007FA0; m.bank[SVC][5] = 0x03007FE0;
    m.bios_latch = 0xE129F000;
    IO(0x88) = 0x200;
    IO(0x134) = 0x8000;
    IO(0x300) = 1;
    set_waits();
    reschedule();
    jump(0x08000000);
}
API void gba_break(u32 a, int on) {
    u8 *b = &breaks[(a & 0xFFFFFF) >> 4], bit = (u8)(1 << (a >> 1 & 7));
    *b = on ? *b | bit : *b & ~bit;
}
API void gba_keys(u32 k) { m.keys = (u16)(k & 0x3FF); }
API u32 gba_reg(int i) { return m.r[i]; }
API void gba_set_reg(int i, u32 v) { m.r[i] = v; }
API u32 gba_info(int i) {
    switch (i) {
    case 0: return m.frames;
    case 1: return IO(6);
    case 2: return (u32)(m.now - m.line_start);
    case 3: return m.stopped;
    case 4: return m.bad_reads;
    case 5: return m.bad_at;
    case 6: return m.bad_pc;
    case 7: return (u32)m.now;
    case 8: return (u32)(m.now >> 32);
    case 9: return outside_n;
    default:
        if (i >= 0x1000) return outside[(i - 0x1000) >> 2 & 255][i & 3];
        return m.swi_count[i - 16];
    }
}

// Runs until a breakpoint is entered by a jump (its address), or for `frames` VBlanks (0).
API u32 gba_run(u32 frames) {
    u32 end = m.frames + frames;
    hit = 0;
    while (!hit && !m.stopped) {
        if (m.now >= m.next_event) {
            events();
            if ((s32)(m.frames - end) >= 0) return 0;
        }
        u32 irq = IO(0x200) & IO(0x202) & 0x3FFF;
        if (irq && m.halted) {
            if (!m.wait_flags) m.halted = 0;
        }
        if (irq && IO(0x208) && !m.irq_off) { interrupt(); continue; }
        if (m.mode != 18) { // a handler runs while the program below it waits
            if (m.stall > 0) {
                s64 t = (s64)(m.next_event - m.now);
                if (t > m.stall) t = m.stall;
                m.now += (u64)t;
                m.stall -= t;
                continue;
            }
            if (m.halted) {
                if (m.wait_flags) {
                    u16 f;
                    memcpy(&f, m.iwram + 0x7FF8, 2);
                    if (f & m.wait_flags) {
                        f &= (u16)~m.wait_flags;
                        memcpy(m.iwram + 0x7FF8, &f, 2);
                        m.wait_flags = 0;
                        m.halted = 0;
                        m.stall = 30;
                        m.bios_latch = after_call;
                        continue;
                    }
                }
                m.now = m.next_event;
                continue;
            }
        }
        if (m.thumb) step_thumb(); else step_arm();
    }
    return hit;
}

// Calls a function of the program from wherever it stands, with interrupts off. Its time does not count.
static u32 call_hangs; // where a call was that did not return
API u32 gba_call_hangs(void) { return call_hangs; }
API u32 gba_call(u32 fn, u32 a, u32 b, u32 c, u32 d, u32 sp0, u32 sp1) {
    static struct { u32 r[16], pre[2]; u64 now, next; u8 thumb; u16 ime; } k;
    memcpy(k.r, m.r, sizeof k.r);
    memcpy(k.pre, m.prefetch, sizeof k.pre);
    k.now = m.now; k.next = m.next_event; k.thumb = m.thumb; k.ime = IO(0x208);
    IO(0x208) = 0;
    m.next_event = ~0ull;
    m.r[13] -= 8;
    memcpy(m.iwram + (m.r[13] & 0x7FFC), &sp0, 4);
    memcpy(m.iwram + (m.r[13] & 0x7FFC) + 4, &sp1, 4);
    m.r[0] = a; m.r[1] = b; m.r[2] = c; m.r[3] = d;
    m.r[14] = 0x00000400; // an address the program never runs at
    m.thumb = fn & 1;
    jump(fn);
    call_hangs = 0;
    for (u32 steps = 0; m.r[15] != 0x400 && !m.stopped; steps++) {
        if (steps == 200000000) { call_hangs = m.r[15]; break; }
        if (m.thumb) step_thumb(); else step_arm();
        m.stall = 0;
    }
    u32 result = m.r[0];
    memcpy(m.r, k.r, sizeof k.r);
    memcpy(m.prefetch, k.pre, sizeof k.pre);
    m.now = k.now; m.next_event = k.next; m.thumb = k.thumb; IO(0x208) = k.ime;
    m.pf_on = 0;
    hit = 0;
    return result;
}
