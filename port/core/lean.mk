# What katam_lean.c has to see. Every program with the smaller snapshots needs $(KATAM_LEAN_LINK) in its link step; without it
# the link stops, because the __real_ functions are missing.
KATAM_LEAN_WRAP := EwramMalloc VramMalloc LZ77UnCompWram RLUnCompWram CpuSet CpuFastSet PortDmaSet sub_08001408 sub_0800A8C8 sub_0800A8F8
KATAM_LEAN_LINK := $(KATAM_LEAN_WRAP:%=-Wl,--wrap=%)
