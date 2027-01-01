// savelist DIR : what the app makes of this folder of a card (3ds/katam). First old saves become entries, if there are any that have not. Prints the list.
#include "../../ctr/source/savelist.h"
#include <stdio.h>
#include <sys/stat.h>

int main(int count, char **arg) {
    static SaveList l;
    char p[4][300];
    if (count != 2) return 2;
    static const char *const name[] = {"saves", "single.sav", "online.sav", "online-guest.sav"};
    for (int i = 0; i < 4; i++) snprintf(p[i], sizeof p[i], "%s/%s", arg[1], name[i]);
    mkdir(p[0], 0755);
    savelist_look(p[0], &(OldSaves){.single = p[1], .hosted = p[2], .joined = p[3]}, &l);
    for (int i = 0; i < l.count; i++) {
        const SaveEntry *e = &l.entry[i];
        printf("save-%04d.sav\t%s\t%d %%, %d chests, %d shards\t%s%s\n", e->id, e->name, e->percent, e->chests, e->shards, e->who, e->damaged ? "\tDAMAGED" : "");
    }
    return l.unreadable || l.incomplete;
}
