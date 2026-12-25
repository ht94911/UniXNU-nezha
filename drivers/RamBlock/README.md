# RamBlock

RAM-backed block device and sparse seed storage.

used for the RAM-backed Data volume and the optional persistent overlay.

Build and interface details: [documentation](https://unixnu.com/drivers/ram-block). Component sources and dependencies: [catalog](https://unixnu.com/reference/components).

The explicit `ram-data-volatile-4g=1` argument with `sheng-data-persist=0`
permits a packed logical Data disk through4GiB to use the existing sparse
RAM I/O. Its pointer table is at most8MiB on a64-bit kernel, and data pages
are allocated only when present or written. That instance never attaches a
persistent store. Without the argument, with persistence requested, or above
4GiB, the original backing policy remains in force. Seed identity stays plain
through2GiB and SHNGSEED2 above it, matching DarwinBoot. This is computer
preparation; an actual large writable APFS mount still needs qualification.
