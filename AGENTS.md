# UniXNU-nezha Device Repository

Board repository for the **Xiaomi 17 Ultra** (`nezha`, SM8850) following the [UniXNU Format 2 device repository specification](https://unixnu.com/porting/device-repository).

## Scope & Rules

1. **Authoritative specs**: Read [Device repository](https://unixnu.com/porting/device-repository), [Porting records](https://unixnu.com/porting/records), and [Repository layout](https://unixnu.com/contributing/repository) before modifying board configuration or code.
2. **No proprietary or Apple binaries**: Never commit Apple IPSW components, Mach-O binaries, vendor firmware blobs, stock DTB blobs, signing keys, certificates, or device-specific extent/hash tables (`PinnedConfig.h`, `.cache/firmware/`, `local.toml` stay gitignored).
3. **No Apple account / App Store login code**: Never commit source code, patches, hooks, or credentials for Apple ID sign-in, GSA/ADI/Anisette, Mescal signing, SINF handling, or FairPlay decryption. High-level architectural notes only are allowed in documentation.
4. **Non-destructive dual-boot boundary**: Keep `ShengUfs` pinned-file extent bounds strictly enforced; never add instructions or scripts that repartition, format, or flash Android active boot/system partitions.
5. **Maintain `porting.toml`**: Update affected `[[area]]` `findings`, `limits`, `next_action`, and `evidence` alongside every code change, and run:

```sh
python3 ../UniXNU/scripts/porting-record.py check --device .
```
