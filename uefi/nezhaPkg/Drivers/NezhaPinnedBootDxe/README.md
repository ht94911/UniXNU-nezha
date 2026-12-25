# nezha pinned boot FAT

Single-payload iOS17 hardware boot qualified on 2026-10-28, run
`2026-10-28-multiboot-001`: 12 MiB temporary boot image loaded the preserved
144 MiB 018A payload, reached the interactive home screen and returned to
Android automatically. The owner confirmed Android and its data were normal;
all twelve boot-chain hashes, GPT and pinned file maps passed postflight.
Cross-version menu selection is not implemented by this driver yet.

The read-only BlockIo exposes one registered FAT payload, not a physical disk.
The ignored `PinnedConfig.h` contains this device's GPT identities, pinned file
extents and one SHA-256 per 128 KiB. Generate it with the local project's
`tools/pinned-boot-config.py` after Android extent/overlap checks.

Transport and completion policy: ShengUfs `e2b32cc` RootQueue/RootCommands/
TransferPoll. SM8850 firmware SMMU adoption and HIBERN8 exit: nezha's existing
pinned-file-root.patch, from pandora. BlockIo surface: UniXNURamDiskDxe.
Only firmware pass-through is accepted; no clock, PHY or SMMU programming.
No data-out descriptor, media-write, format or unmap command is available.

Before ExitBootServices, re-enter HIBERN8 and restore the firmware request list,
run/stop, interrupts and AHIT for the unchanged iOS17 XNU driver. Any uncertain
DMA quarantines its allocation and prevents handoff by cold reset.

PinnedPolicyTests covers bounds, overlap, all opcode/LUN combinations and SHA
vectors. PinnedTransportTests runs the actual driver read and restoration paths
against a memory-only UFS port, including corruption, timeout and fatal faults.
These tests do not establish live firmware/controller compatibility.
