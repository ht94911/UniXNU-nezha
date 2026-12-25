#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* Configure device-specific loader hash and pinned payload extent via config.env */
static char g_cfg_android_slot[8] = "_a";
static char g_cfg_ios_slot[8] = "_b";
static char g_cfg_loader_sha[65] = "";
static uint64_t g_cfg_loader_size = 12591104ULL;
static char g_cfg_payload_path[256] = "/data/unixnu/ios27/payload-main.img";
static uint64_t g_cfg_payload_phys = 0ULL;
static uint64_t g_cfg_payload_len = 176160768ULL;

#define SECTOR_SIZE 4096U
#define GPT_MAGIC "EFI PART"
#define QTI_ATTR_PRI_MASK  0x03U
#define QTI_ATTR_ACTIVE    0x04U
#define QTI_ATTR_RETRY_MSK 0x38U
#define QTI_ATTR_RETRY_1   0x08U
#define QTI_ATTR_SUCCESS   0x40U
#define QTI_ATTR_UNBOOT    0x80U

/* --- Compact SHA-256 --- */
typedef struct {
    uint32_t s[8];
    uint64_t bits;
    uint8_t buf[64];
    size_t len;
} sha256_ctx;

static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

static inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(sha256_ctx *c, const uint8_t b[64]) {
    uint32_t w[64], a, bv, cv, d, e, f, g, h;
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)b[4*i]<<24)|((uint32_t)b[4*i+1]<<16)|((uint32_t)b[4*i+2]<<8)|b[4*i+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i-15],7) ^ rotr32(w[i-15],18) ^ (w[i-15]>>3);
        uint32_t s1 = rotr32(w[i-2],17) ^ rotr32(w[i-2],19) ^ (w[i-2]>>10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a=c->s[0]; bv=c->s[1]; cv=c->s[2]; d=c->s[3]; e=c->s[4]; f=c->s[5]; g=c->s[6]; h=c->s[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e,6)^rotr32(e,11)^rotr32(e,25);
        uint32_t ch = (e&f)^((~e)&g);
        uint32_t t1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a,2)^rotr32(a,13)^rotr32(a,22);
        uint32_t maj = (a&bv)^(a&cv)^(bv&cv);
        uint32_t t2 = S0 + maj;
        h=g; g=f; f=e; e=d+t1; d=cv; cv=bv; bv=a; a=t1+t2;
    }
    c->s[0]+=a; c->s[1]+=bv; c->s[2]+=cv; c->s[3]+=d;
    c->s[4]+=e; c->s[5]+=f; c->s[6]+=g; c->s[7]+=h;
}

static void sha256_init(sha256_ctx *c) {
    c->s[0]=0x6a09e667; c->s[1]=0xbb67ae85; c->s[2]=0x3c6ef372; c->s[3]=0xa54ff53a;
    c->s[4]=0x510e527f; c->s[5]=0x9b05688c; c->s[6]=0x1f83d9ab; c->s[7]=0x5be0cd19;
    c->bits = 0; c->len = 0;
}

static void sha256_update(sha256_ctx *c, const uint8_t *p, size_t n) {
    c->bits += (uint64_t)n * 8ULL;
    while (n) {
        size_t take = 64 - c->len;
        if (take > n) take = n;
        memcpy(c->buf + c->len, p, take);
        c->len += take; p += take; n -= take;
        if (c->len == 64) { sha256_block(c, c->buf); c->len = 0; }
    }
}

static void sha256_final_hex(sha256_ctx *c, char out[65]) {
    uint64_t bits = c->bits;
    uint8_t pad = 0x80;
    sha256_update(c, &pad, 1);
    uint8_t z = 0;
    while (c->len != 56) sha256_update(c, &z, 1);
    uint8_t be[8];
    for (int i = 0; i < 8; i++) be[i] = (uint8_t)(bits >> (56 - 8*i));
    sha256_update(c, be, 8);
    for (int i = 0; i < 8; i++) sprintf(out + 8*i, "%08x", c->s[i]);
    out[64] = '\0';
}

/* --- IEEE CRC32 --- */
static uint32_t crc32_ieee(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (0xEDB88320U & (-(int32_t)(crc & 1U)));
    }
    return ~crc;
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p+4)<<32);
}
static void wr32(uint8_t *p, uint32_t v) {
    p[0]=v&0xff; p[1]=(v>>8)&0xff; p[2]=(v>>16)&0xff; p[3]=(v>>24)&0xff;
}

/* --- Load optional config.env --- */
static void load_config(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        if (line[0] == '#' || !line[0]) continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "ANDROID_SLOT")) snprintf(g_cfg_android_slot, sizeof(g_cfg_android_slot), "%s", v);
        else if (!strcmp(k, "IOS_SLOT")) snprintf(g_cfg_ios_slot, sizeof(g_cfg_ios_slot), "%s", v);
        else if (!strcmp(k, "LOADER_SHA256")) snprintf(g_cfg_loader_sha, sizeof(g_cfg_loader_sha), "%s", v);
        else if (!strcmp(k, "LOADER_SIZE")) g_cfg_loader_size = strtoull(v, NULL, 10);
        else if (!strcmp(k, "PAYLOAD_PATH")) snprintf(g_cfg_payload_path, sizeof(g_cfg_payload_path), "%s", v);
        else if (!strcmp(k, "PAYLOAD_PHYS")) g_cfg_payload_phys = strtoull(v, NULL, 10);
        else if (!strcmp(k, "PAYLOAD_LEN")) g_cfg_payload_len = strtoull(v, NULL, 10);
    }
    fclose(f);
}

static int run_cmd_capture(const char *cmd, char *buf, size_t bufsz) {
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    size_t off = 0;
    while (off + 1 < bufsz) {
        size_t n = fread(buf + off, 1, bufsz - 1 - off, p);
        if (n == 0) break;
        off += n;
    }
    buf[off] = '\0';
    int st = pclose(p);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int parse_aidl_int(const char *out, int *val) {
    /* Result: Parcel(	00000000 00000001   '...') */
    const char *p = strstr(out, "Parcel(");
    if (!p) return -1;
    unsigned int status = 0xffffffffU, v = 0;
    if (sscanf(p, "Parcel(%x %x", &status, &v) != 2) return -1;
    if (status != 0) return -2;
    *val = (int)v;
    return 0;
}

static int aidl_get_int(int code, int has_arg, int arg, int *out_val) {
    char cmd[256], buf[512];
    if (has_arg)
        snprintf(cmd, sizeof(cmd), "/system/bin/service call android.hardware.boot.IBootControl/default %d i32 %d 2>&1", code, arg);
    else
        snprintf(cmd, sizeof(cmd), "/system/bin/service call android.hardware.boot.IBootControl/default %d 2>&1", code);
    if (run_cmd_capture(cmd, buf, sizeof(buf)) != 0) return -1;
    return parse_aidl_int(buf, out_val);
}

static int aidl_call_void(int code, int has_arg, int arg) {
    char cmd[256], buf[512];
    if (has_arg)
        snprintf(cmd, sizeof(cmd), "/system/bin/service call android.hardware.boot.IBootControl/default %d i32 %d 2>&1", code, arg);
    else
        snprintf(cmd, sizeof(cmd), "/system/bin/service call android.hardware.boot.IBootControl/default %d 2>&1", code);
    if (run_cmd_capture(cmd, buf, sizeof(buf)) != 0) return -1;
    const char *p = strstr(buf, "Parcel(");
    if (!p) return -1;
    unsigned int status = 0xffffffffU;
    if (sscanf(p, "Parcel(%x", &status) != 1 || status != 0) return -2;
    return 0;
}

static int check_pinned_file(const char *path, int check_ext, uint64_t want_phys, uint64_t want_len, char *err, size_t errsz) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { snprintf(err, errsz, "cannot open %s: %s", path, strerror(errno)); return -1; }
    int flags = 0;
    if (ioctl(fd, FS_IOC_GETFLAGS, &flags) != 0) {
        snprintf(err, errsz, "GETFLAGS failed on %s: %s", path, strerror(errno));
        close(fd); return -1;
    }
    if (!(flags & FS_IMMUTABLE_FL)) {
        snprintf(err, errsz, "%s missing immutable (+i) flag (0x%x)", path, flags);
        close(fd); return -1;
    }
    if (!(flags & FS_NOCOW_FL)) {
        snprintf(err, errsz, "%s missing pinned/nocow (+C) flag (0x%x)", path, flags);
        close(fd); return -1;
    }
    if (check_ext) {
        uint8_t buf[sizeof(struct fiemap) + 4 * sizeof(struct fiemap_extent)];
        memset(buf, 0, sizeof(buf));
        struct fiemap *fm = (struct fiemap *)buf;
        fm->fm_start = 0;
        fm->fm_length = ~0ULL;
        fm->fm_flags = FIEMAP_FLAG_SYNC;
        fm->fm_extent_count = 4;
        if (ioctl(fd, FS_IOC_FIEMAP, fm) != 0) {
            snprintf(err, errsz, "FIEMAP failed on %s: %s", path, strerror(errno));
            close(fd); return -1;
        }
        if (fm->fm_mapped_extents != 1 ||
            fm->fm_extents[0].fe_logical != 0 ||
            fm->fm_extents[0].fe_physical != want_phys ||
            fm->fm_extents[0].fe_length != want_len) {
            snprintf(err, errsz, "%s extent mismatch: cnt=%u phys=%llu len=%llu (want phys=%llu len=%llu)",
                     path, fm->fm_mapped_extents,
                     (unsigned long long)fm->fm_extents[0].fe_physical,
                     (unsigned long long)fm->fm_extents[0].fe_length,
                     (unsigned long long)want_phys, (unsigned long long)want_len);
            close(fd); return -1;
        }
    }
    close(fd);
    return 0;
}

static int hash_partition_prefix(const char *dev, uint64_t bytes, char out_hex[65], char *err, size_t errsz) {
    int fd = open(dev, O_RDONLY);
    if (fd < 0) { snprintf(err, errsz, "open %s failed: %s", dev, strerror(errno)); return -1; }
    uint8_t *buf = malloc(262144);
    if (!buf) { close(fd); snprintf(err, errsz, "oom"); return -1; }
    sha256_ctx ctx;
    sha256_init(&ctx);
    uint64_t rem = bytes;
    while (rem > 0) {
        size_t want = rem > 262144 ? 262144 : (size_t)rem;
        ssize_t got = read(fd, buf, want);
        if (got <= 0) {
            snprintf(err, errsz, "read %s failed (rem=%llu): %s", dev, (unsigned long long)rem, strerror(errno));
            free(buf); close(fd); return -1;
        }
        sha256_update(&ctx, buf, (size_t)got);
        rem -= (uint64_t)got;
    }
    sha256_final_hex(&ctx, out_hex);
    free(buf);
    close(fd);
    return 0;
}

typedef struct {
    uint8_t hdr[SECTOR_SIZE];
    uint8_t *entries;
    uint32_t hdr_size;
    uint32_t entry_count;
    uint32_t entry_size;
    size_t entries_bytes;
    uint64_t my_lba;
    uint64_t alt_lba;
    uint64_t entries_lba;
} gpt_copy;

static int pread_all(int fd, void *buf, size_t len, off_t off) {
    uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = pread(fd, p, len, off);
        if (n <= 0) return -1;
        p += n; off += n; len -= (size_t)n;
    }
    return 0;
}

static int pwrite_all(int fd, const void *buf, size_t len, off_t off) {
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = pwrite(fd, p, len, off);
        if (n <= 0) return -1;
        p += n; off += n; len -= (size_t)n;
    }
    return 0;
}

static int gpt_load(int fd, uint64_t hdr_lba, gpt_copy *g, char *err, size_t errsz) {
    memset(g, 0, sizeof(*g));
    if (pread_all(fd, g->hdr, SECTOR_SIZE, (off_t)(hdr_lba * SECTOR_SIZE)) != 0) {
        snprintf(err, errsz, "pread GPT hdr lba=%llu failed", (unsigned long long)hdr_lba);
        return -1;
    }
    if (memcmp(g->hdr, GPT_MAGIC, 8) != 0) {
        snprintf(err, errsz, "bad GPT magic at lba=%llu", (unsigned long long)hdr_lba);
        return -1;
    }
    g->hdr_size = rd32(g->hdr + 12);
    if (g->hdr_size < 92 || g->hdr_size > SECTOR_SIZE) {
        snprintf(err, errsz, "bad GPT hdr_size=%u", g->hdr_size);
        return -1;
    }
    uint32_t saved_hcrc = rd32(g->hdr + 16);
    uint8_t tmp[SECTOR_SIZE];
    memcpy(tmp, g->hdr, g->hdr_size);
    wr32(tmp + 16, 0);
    uint32_t calc_hcrc = crc32_ieee(tmp, g->hdr_size);
    if (calc_hcrc != saved_hcrc) {
        snprintf(err, errsz, "GPT hdr CRC mismatch at lba=%llu: saved=0x%08x calc=0x%08x",
                 (unsigned long long)hdr_lba, saved_hcrc, calc_hcrc);
        return -1;
    }
    g->my_lba = rd64(g->hdr + 24);
    g->alt_lba = rd64(g->hdr + 32);
    g->entries_lba = rd64(g->hdr + 72);
    g->entry_count = rd32(g->hdr + 80);
    g->entry_size = rd32(g->hdr + 84);
    uint32_t saved_ecrc = rd32(g->hdr + 88);
    if (g->my_lba != hdr_lba || g->entry_size != 128 || g->entry_count == 0 || g->entry_count > 256) {
        snprintf(err, errsz, "unsupported GPT geometry at lba=%llu", (unsigned long long)hdr_lba);
        return -1;
    }
    g->entries_bytes = (size_t)g->entry_count * g->entry_size;
    size_t aligned = (g->entries_bytes + SECTOR_SIZE - 1) & ~(size_t)(SECTOR_SIZE - 1);
    g->entries = malloc(aligned);
    if (!g->entries) { snprintf(err, errsz, "oom"); return -1; }
    if (pread_all(fd, g->entries, aligned, (off_t)(g->entries_lba * SECTOR_SIZE)) != 0) {
        snprintf(err, errsz, "pread GPT entries lba=%llu failed", (unsigned long long)g->entries_lba);
        free(g->entries); g->entries = NULL; return -1;
    }
    uint32_t calc_ecrc = crc32_ieee(g->entries, g->entries_bytes);
    if (calc_ecrc != saved_ecrc) {
        snprintf(err, errsz, "GPT entries CRC mismatch at lba=%llu: saved=0x%08x calc=0x%08x",
                 (unsigned long long)hdr_lba, saved_ecrc, calc_ecrc);
        free(g->entries); g->entries = NULL; return -1;
    }
    return 0;
}

static uint8_t *gpt_find_entry(gpt_copy *g, const char *ascii_name) {
    for (uint32_t i = 0; i < g->entry_count; i++) {
        uint8_t *e = g->entries + (size_t)i * g->entry_size;
        char name[40];
        size_t j = 0;
        for (; j < 36; j++) {
            uint16_t ch = (uint16_t)e[56 + 2*j] | ((uint16_t)e[56 + 2*j + 1] << 8);
            if (ch == 0) break;
            name[j] = (ch < 128) ? (char)ch : '?';
        }
        name[j] = '\0';
        if (strcmp(name, ascii_name) == 0) return e;
    }
    return NULL;
}

static int gpt_commit(int fd, gpt_copy *g, char *err, size_t errsz) {
    uint32_t ecrc = crc32_ieee(g->entries, g->entries_bytes);
    wr32(g->hdr + 88, ecrc);
    wr32(g->hdr + 16, 0);
    uint32_t hcrc = crc32_ieee(g->hdr, g->hdr_size);
    wr32(g->hdr + 16, hcrc);
    size_t aligned = (g->entries_bytes + SECTOR_SIZE - 1) & ~(size_t)(SECTOR_SIZE - 1);
    if (pwrite_all(fd, g->entries, aligned, (off_t)(g->entries_lba * SECTOR_SIZE)) != 0) {
        snprintf(err, errsz, "pwrite entries lba=%llu failed: %s", (unsigned long long)g->entries_lba, strerror(errno));
        return -1;
    }
    if (pwrite_all(fd, g->hdr, SECTOR_SIZE, (off_t)(g->my_lba * SECTOR_SIZE)) != 0) {
        snprintf(err, errsz, "pwrite hdr lba=%llu failed: %s", (unsigned long long)g->my_lba, strerror(errno));
        return -1;
    }
    return 0;
}

static int read_slot_bytes(const char *sde_path, uint8_t *out_a, uint8_t *out_b, int *backup_ok, char *err, size_t errsz) {
    int fd = open(sde_path, O_RDONLY);
    if (fd < 0) { snprintf(err, errsz, "open %s failed: %s", sde_path, strerror(errno)); return -1; }
    gpt_copy pri, bak;
    if (gpt_load(fd, 1, &pri, err, errsz) != 0) { close(fd); return -1; }
    uint8_t *ea = gpt_find_entry(&pri, "boot_a");
    uint8_t *eb = gpt_find_entry(&pri, "boot_b");
    if (!ea || !eb) { free(pri.entries); close(fd); snprintf(err, errsz, "boot_a/boot_b not found in GPT"); return -1; }
    *out_a = ea[54];
    *out_b = eb[54];
    *backup_ok = 0;
    if (pri.alt_lba > 1 && gpt_load(fd, pri.alt_lba, &bak, err, errsz) == 0) {
        uint8_t *ba = gpt_find_entry(&bak, "boot_a");
        uint8_t *bb = gpt_find_entry(&bak, "boot_b");
        if (ba && bb && ba[54] == ea[54] && bb[54] == eb[54]) *backup_ok = 1;
        free(bak.entries);
    }
    free(pri.entries);
    close(fd);
    return 0;
}

static int patch_sde_retry1(const char *sde_path, const char *target_part, const char *android_part, char *err, size_t errsz) {
    int fd = open(sde_path, O_RDWR | O_SYNC);
    if (fd < 0) { snprintf(err, errsz, "open %s rw failed: %s", sde_path, strerror(errno)); return -1; }
    gpt_copy pri, bak;
    if (gpt_load(fd, 1, &pri, err, errsz) != 0) { close(fd); return -1; }
    if (gpt_load(fd, pri.alt_lba, &bak, err, errsz) != 0) { free(pri.entries); close(fd); return -1; }

    uint8_t *pt = gpt_find_entry(&pri, target_part);
    uint8_t *pa = gpt_find_entry(&pri, android_part);
    uint8_t *bt = gpt_find_entry(&bak, target_part);
    uint8_t *ba = gpt_find_entry(&bak, android_part);
    if (!pt || !pa || !bt || !ba) {
        snprintf(err, errsz, "missing boot entries in GPT");
        free(pri.entries); free(bak.entries); close(fd); return -1;
    }

    /* Safety invariant: target must now be active & unbootable=0 & successful=0, android must be successful=1 & unbootable=0 */
    if (!(pt[54] & QTI_ATTR_ACTIVE) || (pt[54] & QTI_ATTR_UNBOOT) || (pt[54] & QTI_ATTR_SUCCESS)) {
        snprintf(err, errsz, "unexpected %s attr=0x%02x after setActiveBootSlot", target_part, pt[54]);
        free(pri.entries); free(bak.entries); close(fd); return -1;
    }
    if ((pa[54] & QTI_ATTR_UNBOOT) || !(pa[54] & QTI_ATTR_SUCCESS)) {
        snprintf(err, errsz, "safety abort: %s not bootable+successful (attr=0x%02x)", android_part, pa[54]);
        free(pri.entries); free(bak.entries); close(fd); return -1;
    }

    uint8_t new_byte = (uint8_t)((pt[54] & ~QTI_ATTR_RETRY_MSK) | QTI_ATTR_RETRY_1);
    pt[54] = new_byte;
    bt[54] = new_byte;

    if (gpt_commit(fd, &pri, err, errsz) != 0 || gpt_commit(fd, &bak, err, errsz) != 0) {
        free(pri.entries); free(bak.entries); close(fd); return -1;
    }
    fsync(fd);
    free(pri.entries);
    free(bak.entries);

    /* Re-read and verify both primary & backup GPT CRCs! */
    gpt_copy vpri, vbak;
    if (gpt_load(fd, 1, &vpri, err, errsz) != 0) { close(fd); return -1; }
    if (gpt_load(fd, vpri.alt_lba, &vbak, err, errsz) != 0) { free(vpri.entries); close(fd); return -1; }
    uint8_t *vpt = gpt_find_entry(&vpri, target_part);
    uint8_t *vbt = gpt_find_entry(&vbak, target_part);
    int ok = (vpt && vbt && vpt[54] == new_byte && vbt[54] == new_byte);
    free(vpri.entries);
    free(vbak.entries);
    close(fd);
    if (!ok) { snprintf(err, errsz, "GPT readback verification failed"); return -1; }
    return 0;
}

/* Dynamically resolve parent UFS LUN block device (e.g. /dev/block/sde or /dev/block/sdf) from /dev/block/by-name/boot_a */
static int resolve_boot_disk(char *out, size_t outsz, char *err, size_t errsz) {
    char rp[PATH_MAX];
    if (!realpath("/dev/block/by-name/boot_a", rp)) {
        snprintf(err, errsz, "realpath(/dev/block/by-name/boot_a) failed: %s", strerror(errno));
        return -1;
    }
    size_t len = strlen(rp);
    while (len > 0 && rp[len - 1] >= '0' && rp[len - 1] <= '9') len--;
    if (len == 0 || len >= outsz) {
        snprintf(err, errsz, "bad boot_a block path: %s", rp);
        return -1;
    }
    memcpy(out, rp, len);
    out[len] = '\0';
    return 0;
}

static void json_escape_print(const char *s) {
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') putchar('\\');
        if ((unsigned char)*s >= 0x20) putchar(*s);
    }
    putchar('"');
}

int main(int argc, char **argv) {
    load_config("/data/adb/modules/nezha_ios_boot/config.env");
    if (argc >= 3 && strcmp(argv[1], "--test-gpt") == 0) {
        /* Host offline verification mode: verify GPT parser + CRC32 on a 32KiB GPT dump file */
        int fd = open(argv[2], O_RDONLY);
        if (fd < 0) { perror("open"); return 1; }
        gpt_copy g; char err[256] = "";
        if (gpt_load(fd, 1, &g, err, sizeof(err)) != 0) { fprintf(stderr, "FAIL: %s\n", err); close(fd); return 1; }
        uint8_t *ea = gpt_find_entry(&g, "boot_a"), *eb = gpt_find_entry(&g, "boot_b");
        printf("OK: primary GPT valid! boot_a=0x%02x boot_b=0x%02x alt_lba=%llu\n",
               ea ? ea[54] : 0, eb ? eb[54] : 0, (unsigned long long)g.alt_lba);
        free(g.entries); close(fd);
        return 0;
    }

    const char *mode = (argc >= 2) ? argv[1] : "status";
    int do_reboot = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--reboot") == 0) do_reboot = 1;
    }

    char cur_slot[32] = "";
    run_cmd_capture("/system/bin/getprop ro.boot.slot_suffix", cur_slot, sizeof(cur_slot));
    char *nl = strpbrk(cur_slot, "\r\n ");
    if (nl) *nl = '\0';

    int active_slot = -1, merge_status = -1, bootable_a = -1, bootable_b = -1, succ_a = -1, succ_b = -1;
    aidl_get_int(1, 0, 0, &active_slot);
    aidl_get_int(4, 0, 0, &merge_status);
    aidl_get_int(6, 1, 0, &bootable_a);
    aidl_get_int(6, 1, 1, &bootable_b);
    aidl_get_int(7, 1, 0, &succ_a);
    aidl_get_int(7, 1, 1, &succ_b);

    uint8_t attr_a = 0, attr_b = 0;
    int bak_ok = 0;
    char gpt_err[256] = "";
    char boot_disk[PATH_MAX] = "/dev/block/sde";
    int gpt_ok = (resolve_boot_disk(boot_disk, sizeof(boot_disk), gpt_err, sizeof(gpt_err)) == 0 &&
                  read_slot_bytes(boot_disk, &attr_a, &attr_b, &bak_ok, gpt_err, sizeof(gpt_err)) == 0);

    char pin_err[256] = "";
    int pin_ok = (check_pinned_file(g_cfg_payload_path, 1, g_cfg_payload_phys, g_cfg_payload_len, pin_err, sizeof(pin_err)) == 0 &&
                  check_pinned_file("/data/unixnu/ios27/root.img", 0, 0, 0, pin_err, sizeof(pin_err)) == 0 &&
                  check_pinned_file("/data/unixnu/ios27/data-appsync.img", 0, 0, 0, pin_err, sizeof(pin_err)) == 0);

    char ios_dev[128];
    snprintf(ios_dev, sizeof(ios_dev), "/dev/block/by-name/boot%s", g_cfg_ios_slot);
    char actual_sha[65] = "", sha_err[256] = "";
    int loader_ok = (hash_partition_prefix(ios_dev, g_cfg_loader_size, actual_sha, sha_err, sizeof(sha_err)) == 0 &&
                     strcasecmp(actual_sha, g_cfg_loader_sha) == 0);

    int slot_ok = (strcmp(cur_slot, g_cfg_android_slot) == 0 && merge_status == 0);
    int ready = (slot_ok && gpt_ok && bak_ok && pin_ok && loader_ok);

    if (strcmp(mode, "status") == 0) {
        printf("{\n");
        printf("  \"ready\": %s,\n", ready ? "true" : "false");
        printf("  \"current_slot\": "); json_escape_print(cur_slot); printf(",\n");
        printf("  \"android_slot\": "); json_escape_print(g_cfg_android_slot); printf(",\n");
        printf("  \"ios_slot\": "); json_escape_print(g_cfg_ios_slot); printf(",\n");
        printf("  \"active_boot_slot\": %d,\n", active_slot);
        printf("  \"ota_merge_status\": %d,\n", merge_status);
        printf("  \"boot_a_attr\": \"0x%02x\",\n", attr_a);
        printf("  \"boot_b_attr\": \"0x%02x\",\n", attr_b);
        printf("  \"gpt_ok\": %s,\n", (gpt_ok && bak_ok) ? "true" : "false");
        printf("  \"gpt_err\": "); json_escape_print(gpt_err); printf(",\n");
        printf("  \"pinned_ok\": %s,\n", pin_ok ? "true" : "false");
        printf("  \"pinned_err\": "); json_escape_print(pin_err); printf(",\n");
        printf("  \"loader_ok\": %s,\n", loader_ok ? "true" : "false");
        printf("  \"loader_actual_sha\": "); json_escape_print(actual_sha); printf(",\n");
        printf("  \"loader_expected_sha\": "); json_escape_print(g_cfg_loader_sha); printf(",\n");
        printf("  \"loader_err\": "); json_escape_print(sha_err); printf("\n");
        printf("}\n");
        return ready ? 0 : 1;
    }

    if (strcmp(mode, "ensure-android") == 0) {
        int cur_idx = (strcmp(cur_slot, "_a") == 0) ? 0 : (strcmp(cur_slot, "_b") == 0 ? 1 : -1);
        if (cur_idx < 0 || strcmp(cur_slot, g_cfg_android_slot) != 0) {
            fprintf(stderr, "ensure-android: current_slot=%s != android_slot=%s; no action\n", cur_slot, g_cfg_android_slot);
            return 0;
        }
        int cur_succ = (cur_idx == 0) ? succ_a : succ_b;
        if (active_slot != cur_idx) {
            fprintf(stderr, "ensure-android: active_slot=%d != cur=%d, restoring Android primary\n", active_slot, cur_idx);
            aidl_call_void(9, 1, cur_idx);
        }
        if (cur_succ != 1) {
            aidl_call_void(8, 0, 0);
        }
        printf("OK: Android slot %s ensured primary\n", cur_slot);
        return 0;
    }

    if (strcmp(mode, "set-oneshot") == 0) {
        if (!ready) {
            fprintf(stderr, "REFUSED: pre-switch safety check failed (slot_ok=%d gpt_ok=%d bak_ok=%d pin_ok=%d[%s] loader_ok=%d[%s %s])\n",
                    slot_ok, gpt_ok, bak_ok, pin_ok, pin_err, loader_ok, actual_sha, sha_err);
            return 2;
        }
        int ios_idx = (strcmp(g_cfg_ios_slot, "_a") == 0) ? 0 : 1;
        char target_part[16], android_part[16];
        snprintf(target_part, sizeof(target_part), "boot%s", g_cfg_ios_slot);
        snprintf(android_part, sizeof(android_part), "boot%s", g_cfg_android_slot);

        printf("[1] Calling IBootControl::setActiveBootSlot(%d)...\n", ios_idx);
        if (aidl_call_void(9, 1, ios_idx) != 0) {
            fprintf(stderr, "ERROR: IBootControl::setActiveBootSlot(%d) failed!\n", ios_idx);
            return 3;
        }
        uint8_t mid_a = 0, mid_b = 0; int mid_bak = 0; char merr[256] = "";
        if (read_slot_bytes(boot_disk, &mid_a, &mid_b, &mid_bak, merr, sizeof(merr)) == 0) {
            printf("[2] Post-HAL GPT (%s): boot_a=0x%02x boot_b=0x%02x bak_ok=%d\n", boot_disk, mid_a, mid_b, mid_bak);
        }
        printf("[3] Patching %s RETRY_COUNT -> 1 in primary+backup GPT (%s)...\n", target_part, boot_disk);
        char perr[256] = "";
        if (patch_sde_retry1(boot_disk, target_part, android_part, perr, sizeof(perr)) != 0) {
            fprintf(stderr, "ERROR: patch_sde_retry1 failed (%s); rolling back to Android slot!\n", perr);
            int and_idx = (strcmp(g_cfg_android_slot, "_a") == 0) ? 0 : 1;
            aidl_call_void(9, 1, and_idx);
            return 4;
        }
        uint8_t fin_a = 0, fin_b = 0; int fin_bak = 0;
        read_slot_bytes(boot_disk, &fin_a, &fin_b, &fin_bak, merr, sizeof(merr));
        printf("[4] Verified one-shot GPT: boot_a=0x%02x boot_b=0x%02x bak_ok=%d\n", fin_a, fin_b, fin_bak);
        sync();
        if (do_reboot) {
            printf("[5] Rebooting into iOS 27 now...\n");
            fflush(stdout);
            execl("/system/bin/svc", "svc", "power", "reboot", (char *)NULL);
            execl("/system/bin/reboot", "reboot", (char *)NULL);
            perror("reboot");
            return 5;
        }
        return 0;
    }

    fprintf(stderr, "Usage: %s status | set-oneshot [--reboot] | ensure-android | --test-gpt FILE\n", argv[0]);
    return 1;
}
