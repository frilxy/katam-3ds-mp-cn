# Writes a C program that compares Unpack() and Assemble() of two versions of ppu_wide_screens.c: with the real
# table and with random ones, while the video memory changes. For screens_fuzz.sh.
import re,sys
new,old=sys.argv[1:3]
def cut(p,a,b):
    s=open(p).read(); return s[s.index(a):s.index(b)]
rest=[l for l in open(new).read().split('\n') if l.startswith('static int Rest(')][0]
END="// Assembled once, and again if the artwork has changed."
o=cut(old,"// The artwork of the background as palette numbers.",END); n=cut(new,"// A number for the artwork:",END)
for w in ('Unpack','Take','Assemble'): o=re.sub(r'\b%s\b'%w,'Old'+w,o)
o=o.replace('sArt','oArt').replace('sFill','oFill')
print('''#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppu_wide_fill.h"
#include "ppu_wide_fill_table.h"
typedef uint32_t u32; typedef uint16_t u16; typedef uint8_t u8; typedef int bool32;
#define TRUE 1
#define FALSE 0
#define GBA_VRAM_BASE ((uintptr_t)vram)
#define PPU_VRAM_SIZE 0x18000
#define min(a,b) ((a)<(b)?(a):(b))
#define FILL_W 512
#define FILL_H 256
static uint8_t sFill[FILL_W*FILL_H] __attribute__((aligned(32))),sArt[65536] __attribute__((aligned(32))),oFill[FILL_W*FILL_H],oArt[65536];
static u32 vram[PPU_VRAM_SIZE/4];
'''+rest+'\n'+o+n+'''
static u16 maps[4][64*64]; static u32 S=1;
static u32 rnd(void){S^=S<<13;S^=S>>17;S^=S<<5;return S;}
// The numbers of katam_lean.c: another one for each KB that has changed. Not always there.
static int numbered,used;
const u32*KatamLeanVram(void){
 static u32 was[PPU_VRAM_SIZE/4],number[96],last; if(!numbered)return NULL; used++;
 for(int i=0;i<96;i++)if(memcmp(was+i*256,vram+i*256,1024))memcpy(was+i*256,vram+i*256,1024),number[i]=++last;
 return number;}
int main(void){
 u32 last=0; const PpuWideFill*now=NULL; int bad=0,made=0,N=60000; u16 cnt=0; int k=0,m=0;
 for(size_t i=0;i<sizeof vram/4;i++)vram[i]=rnd(); for(int i=0;i<4*4096;i++)((u16*)maps)[i]=rnd();
 for(int n=0;n<N;n++){ switch(rnd()%12){
   case 0: k=rnd()%FILLS; break; case 1: cnt=(rnd()%3)<<2|(rnd()&1)<<7; break; case 2: m=rnd()&3; break;
   case 3: for(size_t i=0;i<sizeof vram/4;i++)vram[i]=rnd(); break;
   case 4: maps[m][rnd()&4095]^=1u<<(rnd()&15); break; case 5: memcpy(maps[rnd()&3],maps[m],sizeof maps[0]); break;
   default: {u32 at=rnd()%(PPU_VRAM_SIZE/4); if(rnd()&1)vram[at]^=1u<<(rnd()&31); else vram[at]=rnd()&rnd();} }
  const PpuWideFill*f=&kPpuWideFill[k]; int stride=f->sw>=256?32:rnd()&1?32:30; static int st; if(n%7==0)st=stride; stride=st<30?32:st; if(f->sw==256)stride=32;
  numbered=n/500%5!=0;
  u32 sum=ArtNumber(f,(u8*)vram,cnt,maps[m],stride);
  if(sum!=last||f!=now){Unpack(f,(u8*)vram,cnt,maps[m],stride);Assemble(f);last=sum;now=f;made++;}
  if(n%3==0||n<100){OldUnpack(f,(u8*)vram,cnt,maps[m],stride);OldAssemble(f); if(memcmp(sFill,oFill,f->w*f->h)){if(bad++<3)printf("fill %d differs at step %d\\n",k,n);}}
 }
 printf("%s: %d steps, assembled %d times\\n",bad?"FAILED":"ok",N,made);
 for(int i=0;i<65536;i++)sArt[i]=oArt[i]=rnd();
 static uint16_t run[40000]; static int16_t piece[2048][3]; int bad2=0;
 for(int t=0;t<20000;t++){ int n=rnd()%(t%10?300:32000)+1+600; for(int i=0;i<n;i++)run[i]=i>=600&&t%3==1?0x8000|(rnd()&0x7fff):i>=600&&t%3?rnd()&0xffff:i<600?rnd()&0x7fff:0;
  for(int i=0;i<2048;i++)piece[i][0]=rnd()%9?rnd()&3:rnd()&1?(int)(rnd()%256)<<2:255<<2,piece[i][1]=(int)(rnd()%600)-300,piece[i][2]=(int)(rnd()%600)-300;
  int w=(rnd()%64+1)*8,h=rnd()%FILL_H+1,sw=(rnd()%32+1)*8,sh=(rnd()%32+1)*8;
  PpuWideFill f={.w=w,.h=h,.ox=rnd()%100,.oy=rnd()%60,.fx=rnd()%100,.fy=rnd()%60,.fw=rnd()%200,.fh=rnd()%100,.sw=sw,.sh=sh,.cx=rnd()%sw,.cy=rnd()%sh,.wrapx=t&1,.wrapy=t>>1&1,.pieces=2047,.runs=n,.piece=piece,.run=run};
  Assemble(&f);OldAssemble(&f); long all=0; for(int i=0;i<n;i++)all+=run[i]&0x8000?run[i]&0x7fff:(run[i]&31)+1; int full=all/w<h?all/w:h; /* a row that the runs leave unfinished is left out */ if(memcmp(sFill,oFill,w*full))bad2++;}
 printf("%s: 20000 random tables, %d differ\\n",bad2?"FAILED":"ok",bad2);
 return bad||bad2;}''')
