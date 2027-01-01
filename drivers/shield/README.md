# The Shield (experiment)

A small layer *underneath* PawOS (a hypervisor, AMD-V only so far) that even the kernel can't get past. Not part of any build or disc yet.

`experiment/` shows whether the idea works: `shield.sys` puts the running PawOS inside a guest on every processor, makes the
kernel's code read only from below, and hides one page. `nasty.sys` is a harmless stand-in for a rootkit: it tries to change
one byte of the kernel, and puts it back if that worked.

Tried on 2027-01-01 in QEMU (`-cpu qemu64,+svm,+npt`, 2 processors, live disc of 58dd90b6b): without the shield the byte
changes, with it the write is stopped. Programs, network and a restart work with it on. **Never run on a real PC.**

What it is NOT yet, so nobody takes it for protection:
- It starts late, as a driver, so anything that started before it could have tampered with it.
- Its own memory is hidden and it has its own page tables (since step 2), but nothing checks it before it starts.
- No protection against devices that write to memory by themselves (needs the IOMMU), no Intel, no sleep, no off switch.
- `CALL_PEEK` and the skipped write in `stop_write` are for the test only.

It says honestly that it's there (CPUID leaf 0x40000000, "PawOS Shield!"), and never gives programs made-up answers about the PC.

Written from AMD's public manual (APM volume 2, chapter 15), nothing copied from other hypervisors.
Test: `experiment/build.sh` makes the drivers and a small CD; in PawOS run `go.cmd` from it. Results come out of COM1.
