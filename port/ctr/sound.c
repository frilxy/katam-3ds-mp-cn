// Sound for the 3DS: one fixed block per frame, handed over in the frame that made it.
// The sequencer and the channel mixer are the shared platform/m4a_mixer.c, included because its
// parts are static, with PortMixerRender renamed by the Makefile. Replaces platform/audio.c and audio_out.c, which chase a device clock.
#include "gen/m4a_mixer.c"
#include "host.h"
#include "diag/diag.h"

bool8 gCtrNoSoundDevice;

void CtrSoundReset(void)
{
    if (gCtrNoSoundDevice)
        sRate = 0;
    else
        PortMixerInit(CTR_RATE, CTR_BLOCK);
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
    total = c->fw + (u64)step * CTR_BLOCK;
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

// The shared render function for a block length that never changes, so the reverb ring never wraps
// inside a block and needs no division.
static void MixBlock(struct SoundInfo *info)
{
    s32 *r = sRingR + sRingPos, *l = sRingL + sRingPos;
    int next = sRingPos + CTR_BLOCK == sRingLen ? 0 : sRingPos + CTR_BLOCK;
    int i;

    if (info->reverb) {
        const s32 *r2 = sRingR + next, *l2 = sRingL + next;
        s32 gain = info->reverb;

        for (i = 0; i < CTR_BLOCK; i++)
            sAccR[i] = sAccL[i] = ((r[i] + l[i] + r2[i] + l2[i]) * gain) >> 9;
    } else {
        memset(sAccR, 0, CTR_BLOCK * sizeof(s32));
        memset(sAccL, 0, CTR_BLOCK * sizeof(s32));
    }
    for (i = 0; i < info->maxChans; i++)
        MixChannel(info, &info->chans[i], CTR_BLOCK);
    for (i = 0; i < CTR_BLOCK; i++) {
        r[i] = sAccR[i];
        l[i] = sAccL[i];
        sStage[2 * i] = Clip(l[i]);
        sStage[2 * i + 1] = Clip(r[i]);
    }
    sRingPos = next;
    sStageFrames = CTR_BLOCK;
}

void PortMixerRender(struct SoundInfo *info)
{
    int i;

    if (sRate == 0)
        return;
    if (gCtrMix) {
        diag_timer_start(DIAG_T_MIX);
        MixBlock(info);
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
    info->pcmSamplesPerVBlank = CTR_BLOCK;
    info->pcmFreq = CTR_RATE;
    info->divFreq = (0x1000000 / CTR_RATE + 1) >> 1;
    info->pcmDmaPeriod = 1;
    if (info->freq >= 1 && info->freq <= 12)
        PortMixerSetFixedRate((597275 * gPcmSamplesPerVBlankTable[info->freq - 1] + 5000) / 10000);
}

void m4aSoundVSync(void) {}
void PortAudioStartup(void) {}
int PortAudioBlockSamples(void) { return CTR_BLOCK; }
void PortAudioTestTone(u32 hz) { (void)hz; }
