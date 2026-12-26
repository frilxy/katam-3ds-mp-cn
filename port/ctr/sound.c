// Sound for the 3DS: one fixed block per frame, handed over in the frame that made it.
// The driver's four tone and noise channels are registers in the I/O region; psg.c plays them.
// The sequencer and the channel mixer are the shared platform/m4a_mixer.c, included because its
// parts are static, with PortMixerRender renamed by the Makefile. Replaces platform/audio.c and audio_out.c, which chase a device clock.
static void PsgBefore(void);
static __UINT32_TYPE__ StepFor(__UINT32_TYPE__ freq);
#include "gen/m4a_mixer.c"
#include "host.h"
#include "psg.h"
#include "port/backend.h"
#include "diag/diag.h"

bool8 gCtrNoSoundDevice;

// The samples are mixed at the rate of the GBA's own mixer, whose sound depends on it, and brought to
// CTR_RATE afterwards. So a voice also moves through its sample, and ends, exactly as in the original.
#define GBA_RATE 15768
#define GBA_BLOCK 264
#define GBA_DIV_FREQ 532 // 2^23 / GBA_RATE

static u32 StepFor(u32 freq) { return freq * GBA_DIV_FREQ; }

// ---- Tone and noise channels -------------------------------------------------------------------

#define IO8(a) (*(vu8 *)(GBA_IO_BASE + (a)))
#define UNWRITTEN 0x38 // bits of NRx4 that nothing writes
static const u8 kStart[4] = { 0x65, 0x6D, 0x75, 0x7D }; // NR14, NR24, NR34, NR44

// Frame of each channel's last start, plus one. It belongs to the simulation, so app.c keeps it in
// snapshots: after a rollback it tells whether the note that sounds is still the right one.
u32 gCtrPsgStart[4];

u32 gCtrSoundTurns;
// Menus play without frames of the game: their blocks count as frames of their own.
#define NOW (PortFrameNumber() + gCtrSoundTurns + 1)

static Psg sPsg;
static PsgRegs sPsgRegs;
static struct { u32 start; u16 look; } sHeard[4]; // the notes that sPsg plays
static u8 sStartWas[4];

// The I/O region is plain memory, so a start leaves no trace when bit 7 was already set. Around the
// driver's run the four bytes hold a mark instead; afterwards they are what they would have been.
static void PsgBefore(void)
{
    int i;

    for (i = 0; i < 4; i++) {
        sStartWas[i] = IO8(kStart[i]);
        IO8(kStart[i]) = UNWRITTEN;
    }
}

static void PsgAfter(void)
{
    int i;

    for (i = 0; i < 4; i++) {
        if (IO8(kStart[i]) == UNWRITTEN)
            IO8(kStart[i]) = sStartWas[i];
        else if (IO8(kStart[i]) & 0x80)
            gCtrPsgStart[i] = NOW;
    }
}

static void PsgRead(PsgRegs *r)
{
    static const u8 at[4][5] = { { 0x60, 0x62, 0x63, 0x64, 0x65 }, { 0x60, 0x68, 0x69, 0x6C, 0x6D },
                                 { 0x70, 0x72, 0x73, 0x74, 0x75 }, { 0x70, 0x78, 0x79, 0x7C, 0x7D } };
    u8 *to[4] = { r->nr1, r->nr2, r->nr3, r->nr4 };
    int i, k;

    for (i = 0; i < 4; i++)
        for (k = 0; k < 5; k++)
            to[i][k] = IO8(at[i][k]);
    r->nr50 = IO8(0x80);
    r->nr51 = IO8(0x81);
    r->share = IO8(0x82) & 3;
    r->on = IO8(0x84) >> 7;
    // The driver fills bank 0 and plays only that. The region has no second one.
    for (i = 0; i < 16; i++)
        r->wave[0][i] = IO8(0x90 + i);
}

// Starts what the game started since the last block that was heard, replayed frames included.
static void PsgMix(s32 *left, s32 *right)
{
    u32 now = NOW;
    int i;

    PsgRead(&sPsgRegs);
    for (i = 0; i < 4; i++) {
        const u8 *n = i == 0 ? sPsgRegs.nr1 : i == 1 ? sPsgRegs.nr2 : i == 2 ? sPsgRegs.nr3 : sPsgRegs.nr4;
        u16 look = n[1] | n[2] << 8;

        if (i == 2)
            look &= 0xFF; // the wave channel's volume counts at once
        else if (look >> 8 == 8)
            sPsg.ch[i].on = 0; // the driver's way to switch off, also from outside its own run
        if (gCtrPsgStart[i] == sHeard[i].start && look == sHeard[i].look)
            continue;
        if (gCtrPsgStart[i])
            PsgStart(&sPsg, &sPsgRegs, i, (now - gCtrPsgStart[i]) * CTR_BLOCK);
        else
            sPsg.ch[i].on = 0;
        sHeard[i].start = gCtrPsgStart[i];
        sHeard[i].look = look;
    }
    PsgRender(&sPsg, &sPsgRegs, left, right, CTR_BLOCK);
}

// ---- Sampled channels --------------------------------------------------------------------------

void CtrSoundReset(void)
{
    gCtrSoundTurns = 0;
    PsgReset(&sPsg, CTR_RATE);
    memset(sHeard, 0, sizeof sHeard);
    memset(gCtrPsgStart, 0, sizeof gCtrPsgStart);
    if (gCtrNoSoundDevice)
        sRate = 0;
    else
        PortMixerInit(GBA_RATE, GBA_BLOCK);
}

// Same end state as MixChannel(), without producing samples.
static void SkipChannel(struct SoundInfo *info, struct SoundChannel *c)
{
    u32 step;
    u64 total;
    s64 left;

    if (!(c->status & 0xC7))
        return;
    MixChannel(info, c, 0); // envelope, note start and note end only
    if (c->status == 0)
        return;
    step = c->type & TONEDATA_TYPE_FIX ? sFixedStep : StepFor(c->freq);
    total = c->fw + (u64)step * GBA_BLOCK;
    left = (s64)(s32)c->ct - (s64)(total >> 23);
    if (left <= 0) {
        s32 loop = c->status & 0x10 ? (s32)(c->wav->size - c->wav->loopStart) : 0;

        if (loop <= 0) {
            c->status = 0;
            return;
        }
        left = loop - (s32)((u32)-left % (u32)loop);
        c->cp = (u32)c->wav->data + c->wav->size - (u32)left;
    } else {
        c->cp += (u32)(total >> 23);
    }
    c->ct = (u32)left;
    c->fw = (u32)total & 0x7FFFFF;
}

static s32 Clip(s32 v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : v;
}

// The GBA's converter holds each sample until the next. An output sample is the average of that staircase
// over its own time: 264 / 548 = 66 / 137 of a sample.
static void Hold(const s32 *in, s32 *out)
{
    int i, at = 0; // in 137ths of a sample

    for (i = 0; i < CTR_BLOCK; i++) {
        int over = at + 66 - 137;

        if (over < 0) {
            out[i] = *in;
            at += 66;
        } else {
            s32 v = *in++;

            out[i] = over ? (v * (66 - over) + *in * over) / 66 : v;
            at = over;
        }
    }
}

// The shared render function for a block length that never changes, so the reverb ring never wraps
// inside a block and needs no division.
static void MixBlock(struct SoundInfo *info)
{
    static s32 left[CTR_BLOCK], right[CTR_BLOCK];
    s32 *r = sRingR + sRingPos, *l = sRingL + sRingPos;
    int next = sRingPos + GBA_BLOCK == sRingLen ? 0 : sRingPos + GBA_BLOCK;
    int i;

    if (info->reverb) {
        const s32 *r2 = sRingR + next, *l2 = sRingL + next;
        s32 gain = info->reverb;

        for (i = 0; i < GBA_BLOCK; i++)
            sAccR[i] = sAccL[i] = ((r[i] + l[i] + r2[i] + l2[i]) * gain) >> 9;
    } else {
        memset(sAccR, 0, GBA_BLOCK * sizeof(s32));
        memset(sAccL, 0, GBA_BLOCK * sizeof(s32));
    }
    for (i = 0; i < info->maxChans; i++)
        MixChannel(info, &info->chans[i], GBA_BLOCK);
    for (i = 0; i < GBA_BLOCK; i++) {
        r[i] = sAccR[i];
        l[i] = sAccL[i];
    }
    Hold(sAccL, left);
    Hold(sAccR, right);
    PsgMix(left, right); // after the ring: reverb is for sampled channels only
    for (i = 0; i < CTR_BLOCK; i++) {
        sStage[2 * i] = Clip(left[i]);
        sStage[2 * i + 1] = Clip(right[i]);
    }
    sRingPos = next;
    sStageFrames = CTR_BLOCK;
}

void PortMixerRender(struct SoundInfo *info)
{
    int i;

    PsgAfter();
    if (sRate == 0)
        return;
    if (gCtrMix) {
        // Menus may play on a thread of their own, which must not touch the timers.
        if (!gCtrSoundTurns)
            diag_timer_start(DIAG_T_MIX);
        MixBlock(info);
        if (!gCtrSoundTurns)
            diag_timer_stop(DIAG_T_MIX);
    } else {
        for (i = 0; i < info->maxChans; i++)
            SkipChannel(info, &info->chans[i]);
    }
}

// Silence when the game did not run its sound driver this frame.
u32 CtrTakeSound(const s16 **out)
{
    if (sStageFrames == 0)
        memset(sStage, 0, CTR_BLOCK * 2 * sizeof(s16));
    sStageFrames = 0;
    *out = sStage;
    return CTR_BLOCK;
}

void PortSampleRateSet(struct SoundInfo *info)
{
    if (sRate == 0) {
        info->pcmSamplesPerVBlank = info->pcmFreq = info->pcmDmaPeriod = 1;
        info->divFreq = 0;
        return;
    }
    info->pcmSamplesPerVBlank = GBA_BLOCK;
    info->pcmFreq = GBA_RATE;
    info->divFreq = GBA_DIV_FREQ;
    info->pcmDmaPeriod = 1;
    sFixedStep = 1u << 23;
}

void m4aSoundVSync(void) {}
void PortAudioStartup(void) {}
int PortAudioBlockSamples(void) { return CTR_BLOCK; }
void PortAudioTestTone(u32 hz) { (void)hz; }
