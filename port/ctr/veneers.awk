# Prepares an original Thumb source file for the 3DS linker and the .3dsx format, which refuses
# relocations at halfword addresses and mishandles the linker's own ARM-to-Thumb stubs.
#  - Each function gets a local name and an ARM entry with the global name.
#  - Each call to another file goes through a veneer that holds a word-aligned address.
# glue: names whose callers need the adapter gba_<name> from asm_glue.s.
BEGIN { n = split(glue, g, " "); for (i = 1; i <= n; i++) adapt[g[i]] = 1 }
FNR == NR { if ($1 == "thumb_func_start") { mine[$2] = 1; names[++fc] = $2 } next }
FNR == 1 { print "\t.include \"" symbols "\"" }
$1 == "thumb_func_start" { print "\t.align 2, 0\n\t.thumb"; next }
$1 == "thumb_func_end" { next }
/^[A-Za-z_][A-Za-z0-9_]*:/ {
    name = substr($1, 1, index($1, ":") - 1)
    if (name in mine) sub(name ":", ".Lt_" name ":")
}
# The one place that enters an object into the collision lists by itself: through the C function, which
# guards a full list. Here r5 is the object and r1 its room. What follows is no longer reached.
$1 == "ldr" && $3 == "_080A21A4" { print "\tadds r0, r5, #0"; $0 = "\tbl PortCollisionAdd"; after = "\tb _080A219E" }
$1 == "bl" {
    if ($2 in mine) $0 = "\tbl .Lt_" $2
    else {
        if (!($2 in seen)) { seen[$2] = 1; order[++count] = $2 }
        $0 = "\tbl .Lv_" $2
    }
}
{ print; if (after) print after; after = "" }
END {
    print "\t.text\n\t.pool"
    for (i = 1; i <= count; i++) {
        f = order[i]
        print "\t.align 2, 0\n\t.thumb\n.Lv_" f ":\n\tbx pc\n\tnop\n\t.arm\n\tldr pc, [pc, #-4]"
        print "\t.word " (f in adapt ? "gba_" f : f)
    }
    print "\t.arm\n\t.align 2, 0"
    for (i = 1; i <= fc; i++) {
        f = names[i]
        print "\t.global " f "\n\t.type " f ", %function\n" f ":\n\tldr pc, [pc, #-4]\n\t.word .Lt_" f " + 1"
    }
}
