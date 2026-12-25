// Reports from -fsanitize=alignment,null (make SAN=1): each place once, with the address used.
// The ARM11 stops on a misaligned LDM, LDRD or VLDR, and gives another value than the GBA for a
// misaligned LDR. An access through NULL reads the BIOS on a GBA and stops the program here.
#include <3ds.h>
#include <stdio.h>
#include <string.h>

struct Where { const char *file; u32 line, column; };
struct Type { u16 kind, info; char name[]; };
struct Mismatch { struct Where where; const struct Type *type; u8 log_align, check; };

char gUbsanLog[32768];
u32 gUbsanPlaces, gUbsanTotal;
extern u32 PortFrameNumber(void);

static void note(struct Mismatch *m, u32 at)
{
    static struct { struct Mismatch *m; bool null; } seen[512];
    size_t n = strlen(gUbsanLog);

    gUbsanTotal++;
    for (u32 i = 0; i < gUbsanPlaces; i++)
        if (seen[i].m == m && seen[i].null == !at) return;
    if (gUbsanPlaces == 512) return;
    seen[gUbsanPlaces].m = m;
    seen[gUbsanPlaces++].null = !at;
    const char *file = strrchr(m->where.file, '/');
    snprintf(gUbsanLog + n, sizeof gUbsanLog - n, "%s:%lu %s kind %u align %u at %08lX frame %lu\n",
             file ? file + 1 : m->where.file, m->where.line, m->type->name, m->check, 1u << m->log_align,
             at, PortFrameNumber());
}
void __ubsan_handle_type_mismatch_v1(struct Mismatch *m, u32 at) { note(m, at); }
void __ubsan_handle_nonnull_arg(void *m) { (void)m; }
