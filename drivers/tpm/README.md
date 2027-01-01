# The PC's security chip (TPM 2.0)

`pawtpm.sys` talks to the TPM, whether it's a chip on the motherboard or part of the processor (Intel PTT, AMD fTPM).
`tbs.dll` is what Windows programs use to reach it.

- **Found by** the ACPI device `MSFT0101`. `acpi.sys` hands over the firmware's `TPM2` table and can call its start method.
- **Two ways to talk:** the TIS/FIFO registers (start method 6) and the command buffer (2, 7, 8).
- **Programs don't get in each other's way:** keys and sessions belong to the handle that made them and go when it's closed.
- **Limited accounts** can ask questions and use keys. Clearing the TPM or changing its settings is for administrators.
- **No answers are made up.** Programs hear what the chip says, or that there is none.
- TPM 1.2 isn't supported.

Test, on a PC with PawOS: `ninja tpmtest`, then run `tpmtest.exe`. Without a TPM it checks that everybody is told so.
It doesn't change what's stored in the chip. In QEMU: `swtpm` with `-device tpm-crb` or `-device tpm-tis`.

Tried so far in QEMU only: start methods 6 and 7. Not tried: a real chip, and start methods 2 and 8.
