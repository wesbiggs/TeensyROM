/* SPDX-License-Identifier: MIT */
#include "d64.h"
#include <string.h>

/* sectors per track of a 1541 (also each side of a 1571) */
VD_COLD static int spt35(uint8_t t)
{
    static const uint8_t n[41] D64_FLASH = {
        0,
        21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
        19, 19, 19, 19, 19, 19, 19,
        18, 18, 18, 18, 18, 18,
        17, 17, 17, 17, 17, 17, 17, 17, 17, 17,
    };
    return t >= 1 && t <= 40 ? n[t] : 0;
}

VD_COLD static int spt(const d64_t *d, uint8_t t)
{
    if (d->fmt == D64_FMT_DNP) return (t >= 1 && t <= d->tracks) ? 256 : 0;
    if (d->fmt == D64_FMT_D81) return (t >= 1 && t <= 80) ? 40 : 0;
    if (d->fmt == D64_FMT_D71) return t > 35 ? (t <= 70 ? spt35((uint8_t)(t - 35)) : 0) : spt35(t);
    return spt35(t);
}
VD_COLD int d64_sectors_in_track(const d64_t *d, uint8_t t) { return spt(d, t); }

VD_COLD long d64_sector_offset(const d64_t *d, uint8_t t, uint8_t s)
{
    if (t < 1 || t > d->tracks || s >= spt(d, t)) return -1;
    long off = 0;
    if (d->fmt == D64_FMT_D81) off = (long)(t - 1) * 40;
    else if (d->fmt == D64_FMT_DNP) off = (long)(t - 1) * 256;
    else for (uint8_t i = 1; i < t; i++) off += spt(d, i);
    return (off + s) * D64_SECTOR;
}

/* file size -> format and track count (images may carry one error byte per sector after the data) */
VD_COLD static int classify(size_t len, uint8_t *tracks, uint8_t *fmt)
{
    if (len >= 819200)      { *fmt = D64_FMT_D81; *tracks = 80; }
    else if (len >= 349696) { *fmt = D64_FMT_D71; *tracks = 70; }
    else if (len >= 196608) { *fmt = D64_FMT_D64; *tracks = 40; }
    else if (len >= 174848) { *fmt = D64_FMT_D64; *tracks = 35; }
    else return -1;
    return 0;
}

VD_COLD static void geometry(d64_t *d, uint8_t tracks)
{
    d->fmt = tracks == 80 ? D64_FMT_D81 : tracks == 70 ? D64_FMT_D71 : D64_FMT_D64;
    d->tracks = tracks == 80 || tracks == 70 || tracks == 40 ? tracks : 35;
}

/* the geometry of a memory image: a DNP by its flag (its size alone could be a D64's or a D81's), the rest by size */
VD_COLD static int mem_geometry(const d64_mem_t *m, d64_t *tmp)
{
    memset(tmp, 0, sizeof *tmp);
    if (m->dnp) { tmp->fmt = D64_FMT_DNP; tmp->tracks = (uint8_t)(m->len / 65536); return 0; }
    return classify(m->len, &tmp->tracks, &tmp->fmt);
}

VD_COLD static int mem_write(void *ctx, uint8_t t, uint8_t s, const uint8_t *buf)
{
    d64_mem_t *m = (d64_mem_t *)ctx;
    d64_t tmp;
    if (mem_geometry(m, &tmp)) return -1;
    long off = d64_sector_offset(&tmp, t, s);
    if (off < 0 || (size_t)off + D64_SECTOR > m->len) return -1;
    memcpy(m->data + off, buf, D64_SECTOR);
    return 0;
}

VD_COLD static int mem_read(void *ctx, uint8_t t, uint8_t s, uint8_t *buf)
{
    d64_mem_t *m = (d64_mem_t *)ctx;
    d64_t tmp;
    if (mem_geometry(m, &tmp)) return -1;
    long off = d64_sector_offset(&tmp, t, s);
    if (off < 0 || (size_t)off + D64_SECTOR > m->len) return -1;
    memcpy(buf, m->data + off, D64_SECTOR);
    return 0;
}
VD_COLD void d64_mem_init(d64_mem_t *m, uint8_t *data, size_t len) { m->data = data; m->len = len; m->dnp = 0; }
VD_COLD int d64_open(d64_t *d, d64_read_fn rd, void *ctx, uint8_t tracks)
{
    d->read = rd; d->write = NULL; d->ctx = ctx; d->ro = 0;
    d->errtab = NULL; d->bad = d->bad_t = d->bad_s = 0;
    d->hdr_t = d->hdr_s = 0;
    geometry(d, tracks);
    return 0;
}
VD_COLD int d64_dnp_check(const uint8_t *hdr, const uint8_t *bam, size_t size)
{
    if (size == 0 || size % 65536 || size / 65536 > 255) return -1;
    if (hdr[2] != 0x48 || bam[2] != 0x48 || bam[8] != size / 65536) return -1;   /* 'H' twice, the BAM's track count = the length */
    return 0;
}
VD_COLD int d64_open_dnp(d64_t *d, d64_read_fn rd, void *ctx, size_t size)
{
    uint8_t hdr[D64_SECTOR], bam[D64_SECTOR];
    if (size == 0 || size % 65536 || size / 65536 > 255 || !rd) return -1;
    d64_open(d, rd, ctx, 35);
    d->fmt = D64_FMT_DNP; d->tracks = (uint8_t)(size / 65536);
    d->hdr_t = 1; d->hdr_s = 1;                                    /* the root directory */
    if (rd(ctx, 1, 1, hdr) || rd(ctx, 1, 2, bam) || d64_dnp_check(hdr, bam, size)) return -1;   /* is it one? (only here, on a mount) */
    return 0;
}
VD_COLD int d64_open_size(d64_t *d, d64_read_fn rd, void *ctx, size_t size)
{
    uint8_t tracks, fmt;
    if (classify(size, &tracks, &fmt)) return -1;
    return d64_open(d, rd, ctx, tracks);
}
VD_COLD int d64_open_exact(d64_t *d, d64_read_fn rd, void *ctx, size_t size)
{
    static const uint8_t tracks[] D64_FLASH = { 35, 40, 70, 80 };
    for (size_t i = 0; i < sizeof tracks; i++) {
        d64_open(d, rd, ctx, tracks[i]);
        size_t n = (size_t)d64_sectors(d);
        if (size == n * D64_SECTOR || size == n * (D64_SECTOR + 1)) return 0;
    }
    return -1;
}
VD_COLD int d64_sectors(const d64_t *d)
{
    int n = 0;
    for (unsigned t = 1; t <= d->tracks; t++) n += spt(d, (uint8_t)t);   /* not uint8_t: a dnp can have 255 tracks */
    return n;
}
VD_COLD long d64_errtab_offset(const d64_t *d, size_t size)
{
    size_t n = (size_t)d64_sectors(d);
    return size == n * (D64_SECTOR + 1) ? (long)(n * D64_SECTOR) : -1;
}
VD_COLD int d64_errcode(uint8_t e)
{
    static const uint8_t code[16] D64_FLASH = { 0, 0, 20, 21, 22, 23, 24, 0, 0, 27, 0, 29, 0, 0, 0, 74 };
    return e < 16 ? code[e] : 0;
}
VD_COLD int d64_open_mem_dnp(d64_t *d, d64_mem_t *m)
{
    m->dnp = 1;                                                    /* mem_read takes the geometry from it */
    if (d64_open_dnp(d, mem_read, m, m->len)) { m->dnp = 0; return -1; }
    d->write = mem_write;
    return 0;
}
VD_COLD int d64_open_mem(d64_t *d, d64_mem_t *m)
{
    m->dnp = 0;
    int r = d64_open_size(d, mem_read, m, m->len);
    if (r) return r;
    d->write = mem_write;
    long eo = d64_errtab_offset(d, m->len);
    if (eo >= 0) d->errtab = m->data + eo;
    return 0;
}

VD_COLD static int rd(d64_t *d, uint8_t t, uint8_t s, uint8_t *b)
{
    long off = d64_sector_offset(d, t, s);
    if (off < 0) return D64_E_IO;
    if (d->read(d->ctx, t, s, b)) return D64_E_IO;
    int e = d->errtab ? d64_errcode(d->errtab[off / D64_SECTOR]) : 0;
    if (!e) return 0;
    if (!d->bad) { d->bad = (uint8_t)e; d->bad_t = t; d->bad_s = s; }
    return D64_E_BADSEC;
}
VD_COLD static int not_writable(const d64_t *d) { return !d->write || d->ro; }

VD_COLD static int wr(d64_t *d, uint8_t t, uint8_t s, const uint8_t *b)
{
    if (not_writable(d)) return D64_E_RO;
    if (d64_sector_offset(d, t, s) < 0) return D64_E_IO;
    return d->write(d->ctx, t, s, b) ? D64_E_IO : 0;
}

/* ---- layout of the formats ----
 *   d64: header + BAM 18/0 (name $90, id $A2, DOS $A5), directory 18/1.., 4 bytes per track at $04 (count + 3 bitmap bytes)
 *   d71: as d64 for tracks 1-35, flag $80 at 18/0 byte 3; side 2 counts at 18/0 $DD.., bitmaps (3 bytes per track) in 53/0
 *   d81: header 40/0 (name $04, id $16, DOS $19), BAM 40/1 (tracks 1-40) and 40/2 (41-80), 6 bytes per track from $10
 *        (count + 5 bitmap bytes), directory 40/3..
 *   dnp: a CMD native partition (CMD HD / RAMLink / FD, sd2iec), 256 sectors on each of 1-255 tracks (the size / 64 KB). The root
 *        header 1/1 (name $04, id $16, DOS $19 as on a d81; $00/$01 the first directory sector, 1/34), BAM 1/2-1/33: 32 bytes per
 *        track, track t at byte 32 * t of those 32 sectors taken as one, no counts, sector s = bit 7 - (s % 8) of byte s / 8. 1/0-1/63
 *        are never counted free nor given to files: a new partition has 1/0-1/34 taken, and directories grow into the rest. Directories hold entries of type 6 (DIR) whose t/s is a sub-directory's header (laid out as the
 *        root's, plus $20/$21 = itself, $22/$23 = the parent's header, $24/$25 = the sector of its entry in the parent and $26 = the
 *        entry's type byte in there); d64_t.hdr_t/hdr_s is the directory in use.
 * A set bitmap bit = free sector; sector s is bit (s % 8) of byte (s / 8) (dnp: see above). */
/* a file can't have more sectors than the disk: longer chains are loops */
VD_COLD static uint16_t chain_limit(const d64_t *d)
{
    return d->fmt == D64_FMT_DNP ? (uint16_t)(d->tracks * 256) : d->fmt == D64_FMT_D81 ? 3300 : d->fmt == D64_FMT_D71 ? 1400 : 800;
}
/* the header of the directory in use (d64 / d71 18/0, d81 40/0, dnp the root's or a sub-directory's) */
VD_COLD static uint8_t hdr_track(const d64_t *d) { return d->fmt == D64_FMT_DNP ? d->hdr_t : d->fmt == D64_FMT_D81 ? 40 : 18; }
VD_COLD static uint8_t hdr_sector(const d64_t *d) { return d->fmt == D64_FMT_DNP ? d->hdr_s : 0; }
/* REL files with a super side sector (up to 126 groups of 6 side sectors): the 1581 and the CMD native partition */
VD_COLD static int big_rel(const d64_t *d) { return d->fmt == D64_FMT_D81 || d->fmt == D64_FMT_DNP; }
VD_COLD static uint8_t dir_track(const d64_t *d) { return d->fmt == D64_FMT_D81 ? 40 : 18; }
VD_COLD static uint8_t dir_sector0(const d64_t *d) { return d->fmt == D64_FMT_D81 ? 3 : 1; }   /* first directory sector */
VD_COLD static uint8_t bam_tracks(const d64_t *d)
{
    return d->fmt == D64_FMT_DNP ? d->tracks : d->fmt == D64_FMT_D81 ? 80 : d->fmt == D64_FMT_D71 ? 70 : 35;
}
#define DNP_DIR0  34                                   /* dnp: 1/34, the root's first directory sector: below it the header and BAM */
#define DNP_DATA0 64                                   /* dnp: 1/64, the first sector files can have */
/* the most sectors a directory can have (d64_dir_next gives up past it) */
VD_COLD static uint8_t dir_limit(const d64_t *d) { return d->fmt == D64_FMT_DNP ? 254 : 64; }
VD_COLD static uint8_t bam_reserved(const d64_t *d, uint8_t t)   /* tracks never given to files: directory (and the d71 side-2 BAM) */
{
    return d->fmt != D64_FMT_DNP && (t == dir_track(d) || (d->fmt == D64_FMT_D71 && t == 53));
}

/* count byte at (ct,cs)+co (a dnp has none: it is given the bitmap's place, see bam_load), bitmap at (bt,bs)+bo, nb bytes */
typedef struct { uint8_t ct, cs, co, bt, bs, bo, nb; } bamloc_t;

VD_COLD static uint8_t bam_bit(const d64_t *d, uint8_t s) { return (uint8_t)(d->fmt == D64_FMT_DNP ? 0x80 >> (s % 8) : 1 << (s % 8)); }

VD_COLD static void bam_loc(const d64_t *d, uint8_t t, bamloc_t *b)
{
    if (d->fmt == D64_FMT_DNP) {
        b->ct = b->bt = 1; b->cs = b->bs = (uint8_t)(2 + t / 8);
        b->co = b->bo = (uint8_t)(t % 8 * 32); b->nb = 32;
    } else if (d->fmt == D64_FMT_D81) {
        uint8_t u = t > 40 ? (uint8_t)(t - 40) : t;
        b->ct = b->bt = 40; b->cs = b->bs = t > 40 ? 2 : 1;
        b->co = (uint8_t)(16 + 6 * (u - 1)); b->bo = (uint8_t)(b->co + 1); b->nb = 5;
    } else if (d->fmt == D64_FMT_D71 && t > 35) {
        b->ct = 18; b->cs = 0; b->co = (uint8_t)(0xDD + (t - 36));
        b->bt = 53; b->bs = 0; b->bo = (uint8_t)(3 * (t - 36)); b->nb = 3;
    } else {
        b->ct = b->bt = 18; b->cs = b->bs = 0;
        b->co = (uint8_t)(4 * t); b->bo = (uint8_t)(4 * t + 1); b->nb = 3;
    }
}

/* Read the BAM sector(s) for track t; *cnt / *bits point into bufA / bufB. *cnt is NULL on a dnp, which keeps no counts. */
VD_COLD static int bam_load(d64_t *d, uint8_t t, bamloc_t *L, uint8_t *bufA, uint8_t *bufB, uint8_t **cnt, uint8_t **bits)
{
    bam_loc(d, t, L);
    int r = rd(d, L->bt, L->bs, bufA);
    if (r) return r;
    *bits = bufA + L->bo;
    if (d->fmt == D64_FMT_DNP) { *cnt = NULL; return 0; }
    if (L->ct == L->bt && L->cs == L->bs) { *cnt = bufA + L->co; return 0; }
    if ((r = rd(d, L->ct, L->cs, bufB))) return r;
    *cnt = bufB + L->co;
    return 0;
}

VD_COLD static int bam_store(d64_t *d, const bamloc_t *L, const uint8_t *bufA, const uint8_t *bufB)
{
    int r = wr(d, L->bt, L->bs, bufA);
    if (r) return r;
    if (L->ct != L->bt || L->cs != L->bs) r = wr(d, L->ct, L->cs, bufB);
    return r;
}

VD_COLD static void strip(char *dst, const uint8_t *src, int n)
{
    int len = n;
    while (len > 0 && src[len - 1] == 0xA0) len--;
    memcpy(dst, src, len);
    dst[len] = 0;
}

VD_COLD int d64_header(d64_t *d, char name[17], char id[3], char dos[3])
{
    uint8_t b[D64_SECTOR];
    const int x = d->fmt == D64_FMT_D81 || d->fmt == D64_FMT_DNP;
    int n = x ? 0x04 : 0x90, i = x ? 0x16 : 0xA2, o = x ? 0x19 : 0xA5;
    if (rd(d, hdr_track(d), hdr_sector(d), b)) return -1;
    strip(name, b + n, 16);
    id[0] = b[i]; id[1] = b[i + 1]; id[2] = 0;
    dos[0] = b[o]; dos[1] = b[o + 1]; dos[2] = 0;
    return 0;
}

/* dnp: the free bits of tracks 1..tracks (bytes past the last track are not looked at: CMD sets them all free), without
 * 1/0-1/63, as a CMD drive counts */
VD_COLD static int dnp_blocks_free(d64_t *d)
{
    static const uint8_t nib[16] D64_FLASH = { 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4 };
    uint8_t b[D64_SECTOR];
    int free_ = 0;
    for (unsigned t = 1; t <= d->tracks; t++) {
        if (t == 1 || t % 8 == 0) if (rd(d, 1, (uint8_t)(2 + t / 8), b)) return -1;
        for (unsigned k = t == 1 ? 8 : 0; k < 32; k++) { uint8_t v = b[(t % 8) * 32 + k]; free_ += nib[v & 15] + nib[v >> 4]; }
    }
    return free_;
}

VD_COLD int d64_blocks_free(d64_t *d)
{
    uint8_t b[D64_SECTOR], held_t = 0, held_s = 0xFF;
    int free_ = 0;
    if (d->fmt == D64_FMT_DNP) return dnp_blocks_free(d);
    for (uint8_t t = 1; t <= bam_tracks(d); t++) {
        bamloc_t L;
        bam_loc(d, t, &L);
        if (L.ct != held_t || L.cs != held_s) { if (rd(d, L.ct, L.cs, b)) return -1; held_t = L.ct; held_s = L.cs; }
        if (!bam_reserved(d, t)) free_ += b[L.co];
    }
    return free_;
}

VD_COLD int d64_dir_first(d64_t *d, d64_dir_t *it)
{
    uint8_t b[D64_SECTOR];
    if (rd(d, hdr_track(d), hdr_sector(d), b)) return -1;
    it->track = b[0] ? b[0] : d->fmt == D64_FMT_DNP ? 0 : dir_track(d);
    it->sector = b[0] ? b[1] : dir_sector0(d);
    it->slot = 8;               /* force load on first next() */
    it->guard = 0;
    return 0;
}

VD_COLD int d64_dir_next(d64_t *d, d64_dir_t *it, d64_entry_t *e)
{
    for (;;) {
        if (it->slot >= 8) {
            if (it->track == 0) return 0;
            if (++it->guard > dir_limit(d)) return -2;   /* loop in chain */
            if (rd(d, it->track, it->sector, it->buf)) return -1;
            it->cur_t = it->track; it->cur_s = it->sector;
            it->track = it->buf[0]; it->sector = it->buf[1];   /* next sector in chain */
            it->slot = 0;
        }
        const uint8_t *p = it->buf + it->slot * 32;
        it->slot++;
        if (p[2] == 0) continue;                           /* scratched / empty */
        e->type = p[2];
        e->track = p[3]; e->sector = p[4];
        e->blocks = p[30] | (p[31] << 8);
        strip(e->name, p + 5, 16);
        e->dir_t = it->cur_t; e->dir_s = it->cur_s; e->dir_slot = (uint8_t)(it->slot - 1);
        e->ss_t = p[21]; e->ss_s = p[22]; e->reclen = p[23];
        return 1;
    }
}

VD_COLD int d64_match(const char *name, const char *pat)
{
    for (;; name++, pat++) {
        if (*pat == '*') return 1;
        if (*pat == 0) return *name == 0;
        if (*name == 0) return 0;
        if (*pat != '?' && *pat != *name) return 0;
    }
}

VD_COLD int d64_find(d64_t *d, const char *pat, d64_entry_t *e)
{
    d64_dir_t it;
    int r = d64_dir_first(d, &it);
    if (r) return r;
    while ((r = d64_dir_next(d, &it, e)) > 0)
        if (((e->type & 7) != 0 || (e->type & 0x80)) && (e->type & 7) != 6) if (d64_match(e->name, pat)) return 1;
    return r;
}

/* ---- dnp sub-directories ---------------------------------------------- */
VD_COLD static int find_dir(d64_t *d, const char *name, d64_entry_t *e)   /* as d64_find, for the DIR entry of exactly this name */
{
    d64_dir_t it;
    int r = d64_dir_first(d, &it);
    if (r) return r;
    while ((r = d64_dir_next(d, &it, e)) > 0)
        if ((e->type & 7) == 6 && (e->type & 0x80) && !strcmp(e->name, name)) return 1;
    return r;
}
VD_COLD int d64_dir_enter(d64_t *d, const char *name)
{
    d64_entry_t e;
    uint8_t b[D64_SECTOR];
    if (d->fmt != D64_FMT_DNP) return D64_E_NOTFOUND;
    int r = find_dir(d, name, &e);
    if (r <= 0) return r ? r : D64_E_NOTFOUND;
    if ((r = rd(d, e.track, e.sector, b))) return r;               /* the header must be readable before it is the directory in use */
    d->hdr_t = e.track; d->hdr_s = e.sector;
    return 0;
}
VD_COLD int d64_dir_up(d64_t *d)
{
    uint8_t b[D64_SECTOR];
    if (d->fmt != D64_FMT_DNP || (d->hdr_t == 1 && d->hdr_s == 1)) return 0;
    int r = rd(d, d->hdr_t, d->hdr_s, b);
    if (r) return r;
    if (b[0x22] && d64_sector_offset(d, b[0x22], b[0x23]) >= 0) { d->hdr_t = b[0x22]; d->hdr_s = b[0x23]; }
    else { d->hdr_t = 1; d->hdr_s = 1; }                           /* no parent link: the root */
    return 1;
}
VD_COLD void d64_dir_root(d64_t *d) { if (d->fmt == D64_FMT_DNP) { d->hdr_t = 1; d->hdr_s = 1; } }

VD_COLD int d64_file_open(d64_t *d, const d64_entry_t *e, d64_file_t *f)
{
    (void)d;
    f->next_t = e->track; f->next_s = e->sector;
    f->loaded = 0; f->pos = f->end = 0; f->guard = 0;
    return 0;
}

VD_COLD int d64_file_eof(const d64_file_t *f)
{
    return f->pos >= f->end && f->next_t == 0;
}

VD_COLD int d64_file_read(d64_t *d, d64_file_t *f, uint8_t *out, size_t n)
{
    size_t got = 0;
    while (got < n) {
        if (f->pos >= f->end) {
            if (f->next_t == 0) break;                       /* EOF (or empty file) */
            if (++f->guard > chain_limit(d)) return -2;      /* chain loop */
            if (rd(d, f->next_t, f->next_s, f->buf)) return -1;
            uint8_t lt = f->buf[0], ls = f->buf[1];
            f->pos = 2;
            f->end = lt ? 256 : (uint16_t)(ls < 1 ? 2 : ls + 1);   /* last sector: ls = index of last used byte */
            f->next_t = lt; f->next_s = ls;
            f->loaded = 1;
            continue;
        }
        size_t c = (size_t)(f->end - f->pos);
        if (c > n - got) c = n - got;
        memcpy(out + got, f->buf + f->pos, c);
        f->pos = (uint16_t)(f->pos + c); got += c;
    }
    return (int)got;
}

/* ---- write support ------------------------------------------------------ */

/* The next free sector of a dnp, as VICE takes it: the sector after *t,*s, then the one after that, up to the end of the partition and
 * on from 1/64 (*t == 0: after the first sector of the directory in use). dir: a sector for a directory whose last one is *t,*s,
 * which first tries the rest of that track, on track 1 the part kept for directories too. take: mark it used in the BAM. */
VD_COLD static int dnp_next_free(d64_t *d, uint8_t *t, uint8_t *s, int dir, int take)
{
    uint8_t b[D64_SECTOR], held = 0;
    int r;
    if (!*t) {
        if ((r = rd(d, d->hdr_t, d->hdr_s, b))) return r;
        *t = b[0] ? b[0] : d->hdr_t; *s = b[0] ? b[1] : d->hdr_s;
    }
    const unsigned n = d->tracks * 256u, track = (*t - 1) * 256u;
    unsigned at = track + *s;                                  /* sectors numbered from 1/0 */
    for (unsigned i = dir ? 1 : 256; i < 256 + n; i++) {
        if (i < 256) at = track + (uint8_t)(*s + i);
        else {
            if (i == 256) at = track + *s;
            if (++at >= n) at = 0;
            if (at < DNP_DATA0) at = DNP_DATA0;
        }
        if (at < DNP_DIR0 + 1) continue;                       /* header and BAM, whatever the BAM says of them */
        const uint8_t tr = (uint8_t)(at / 256 + 1), sec = (uint8_t)at, bs = (uint8_t)(2 + tr / 8);
        if (bs != held) { if ((r = rd(d, 1, bs, b))) return r; held = bs; }
        uint8_t *p = &b[tr % 8 * 32 + sec / 8];
        if (!(*p & bam_bit(d, sec))) continue;
        *p &= (uint8_t)~bam_bit(d, sec);
        if (take && (r = wr(d, 1, bs, b))) return r;
        *t = tr; *s = sec;
        return 0;
    }
    return D64_E_FULL;
}

/* allocation order: nearest the directory first, one side then the other; 0 = exhausted */
VD_COLD static int next_data_track(const d64_t *d, uint8_t t)
{
    if (d->fmt == D64_FMT_D81) {
        if (t == 0) return 39;
        if (t >= 2 && t <= 39) return t - 1;
        if (t == 1) return 41;
        if (t >= 41 && t <= 79) return t + 1;
        return 0;
    }
    if (t == 0) return 17;
    if (t >= 2 && t <= 17) return t - 1;
    if (t == 1) return 19;
    if (t >= 19 && t <= 34) return t + 1;
    if (d->fmt == D64_FMT_D71) {
        if (t == 35) return 52;
        if (t >= 37 && t <= 52) return t - 1;
        if (t == 36) return 54;
        if (t >= 54 && t <= 69) return t + 1;
    }
    return 0;
}

/* Allocate one sector. In: *t,*s = hint (t==0: none). dirmode: the directory track only, never sector 0 (dnp: see dnp_next_free, which
 * has its own order and no interleave). */
VD_COLD static int alloc_sector(d64_t *d, uint8_t *t, uint8_t *s, int interleave, int dirmode)
{
    uint8_t bufA[D64_SECTOR], bufB[D64_SECTOR], *cnt, *bits;
    bamloc_t L;
    uint8_t tr; int hint, restarted = dirmode || !*t;
    if (d->fmt == D64_FMT_DNP) return dnp_next_free(d, t, s, dirmode, 1);
    if (dirmode)   { tr = dir_track(d); hint = (*t == tr) ? *s + interleave : dir_sector0(d); }
    else if (*t)   { tr = *t; hint = *s + interleave; }
    else           { tr = (uint8_t)next_data_track(d, 0); hint = 0; }
    for (;;) {
        if (tr == 0 || tr > bam_tracks(d)) {
            if (restarted) return D64_E_FULL;
            restarted = 1;                                    /* a 1541 searches the tracks before the hint too */
            tr = (uint8_t)next_data_track(d, 0); hint = 0;
        }
        if (dirmode || !bam_reserved(d, tr)) {
            int r = bam_load(d, tr, &L, bufA, bufB, &cnt, &bits);
            if (r) return r;
            if (*cnt > 0) {
                int n = spt(d, tr);
                for (int i = 0; i < n; i++) {
                    int sec = (hint + i) % n;
                    if (dirmode && sec < dir_sector0(d)) continue;   /* the header, and on a D81 its BAM sectors */
                    if (bits[sec / 8] & (1 << (sec % 8))) {
                        bits[sec / 8] &= (uint8_t)~(1 << (sec % 8));
                        (*cnt)--;
                        r = bam_store(d, &L, bufA, bufB);
                        if (r) return r;
                        *t = tr; *s = (uint8_t)sec;
                        return 0;
                    }
                }
            }
        }
        if (dirmode) return D64_E_FULL;
        tr = (uint8_t)next_data_track(d, tr);
        hint = 0;
    }
}

VD_COLD static int free_sector(d64_t *d, uint8_t t, uint8_t s)
{
    uint8_t bufA[D64_SECTOR], bufB[D64_SECTOR], *cnt, *bits;
    bamloc_t L;
    if (t < 1 || t > bam_tracks(d) || s >= spt(d, t)) return D64_E_IO;
    int r = bam_load(d, t, &L, bufA, bufB, &cnt, &bits);
    if (r) return r;
    uint8_t bit = bam_bit(d, s), *p = &bits[s / 8];
    if (!(*p & bit)) { *p |= bit; if (cnt) (*cnt)++; }
    return bam_store(d, &L, bufA, bufB);
}

VD_COLD int d64_block_read(d64_t *d, uint8_t t, uint8_t s, uint8_t *buf) { return rd(d, t, s, buf); }
VD_COLD int d64_block_write(d64_t *d, uint8_t t, uint8_t s, const uint8_t *buf) { return wr(d, t, s, buf); }
VD_COLD int d64_block_free(d64_t *d, uint8_t t, uint8_t s) { return !not_writable(d) ? free_sector(d, t, s) : D64_E_RO; }

VD_COLD int d64_alloc_next(d64_t *d, uint8_t *t, uint8_t *s)
{
    if (not_writable(d)) return D64_E_RO;
    return alloc_sector(d, t, s, 10, 0);
}

VD_COLD static int popcount_track(const d64_t *d, uint8_t t, const uint8_t *bits)
{
    int n = 0;
    for (int k = 0; k < spt(d, t); k++) n += (bits[k / 8] >> (k % 8)) & 1;
    return n;
}

VD_COLD int d64_blocks_allocatable(d64_t *d)
{
    uint8_t bufA[D64_SECTOR], bufB[D64_SECTOR], *cnt, *bits;
    bamloc_t L;
    int n = 0;
    if (d->fmt == D64_FMT_DNP) return dnp_blocks_free(d);
    for (uint8_t t = 1; t <= bam_tracks(d); t++) {
        if (bam_reserved(d, t)) continue;
        int r = bam_load(d, t, &L, bufA, bufB, &cnt, &bits);
        if (r) return r;
        int f = popcount_track(d, t, bits);
        n += *cnt < f ? *cnt : f;          /* alloc_sector needs both a count above 0 and a free bit */
    }
    return n;
}

VD_COLD int d64_dir_check(d64_t *d, uint8_t *t, uint8_t *s)
{
    uint8_t b[D64_SECTOR], seen[D64_SECTOR / 8], dt = dir_track(d);
    int r = rd(d, hdr_track(d), hdr_sector(d), b);
    if (r) return r;
    if (d->fmt == D64_FMT_DNP) {                               /* on any track, so a loop shows by the length */
        *t = b[0]; *s = b[1];
        if (!*t) return D64_E_NOTFOUND;
        for (uint8_t n = 0; *t; n++) {
            if (n == dir_limit(d) || *t > d->tracks || (*t == 1 && *s < DNP_DIR0)) return D64_E_LOOP;
            if ((r = rd(d, *t, *s, b))) return r;
            *t = b[0]; *s = b[1];
        }
        return 0;
    }
    memset(seen, 0, sizeof seen);
    *t = b[0]; *s = b[1];
    if (!*t) return D64_E_NOTFOUND;
    while (*t) {
        if (*t != dt || *s < dir_sector0(d) || *s >= spt(d, dt) || (seen[*s / 8] >> (*s % 8)) & 1) return D64_E_LOOP;
        seen[*s / 8] |= (uint8_t)(1 << (*s % 8));
        if ((r = rd(d, *t, *s, b))) return r;
        *t = b[0]; *s = b[1];
    }
    return 0;
}

VD_COLD int d64_dir_room(d64_t *d, uint8_t *t, uint8_t *s)
{
    uint8_t b[D64_SECTOR], bufA[D64_SECTOR], bufB[D64_SECTOR], *cnt, *bits, dt = dir_track(d), n = 0, lt = 0, ls = 0;
    bamloc_t L;
    int r = d64_dir_check(d, t, s);
    if (r) return r;
    if ((r = rd(d, hdr_track(d), hdr_sector(d), b))) return r;
    for (*t = b[0], *s = b[1]; *t; *t = b[0], *s = b[1]) {
        if ((r = rd(d, *t, *s, b))) return r;
        for (int i = 0; i < 8; i++) if (b[i * 32 + 2] == 0) return 1;
        lt = *t; ls = *s; n++;
    }
    if (d->fmt == D64_FMT_DNP) {
        if ((r = rd(d, d->hdr_t, d->hdr_s, b))) return r;
        for (*t = b[0], *s = b[1]; *t; *t = b[0], *s = b[1]) {
            if ((r = bam_load(d, *t, &L, bufA, bufB, &cnt, &bits))) return r;
            if (bits[*s / 8] & bam_bit(d, *s)) return D64_E_BAM;
            if ((r = rd(d, *t, *s, b))) return r;
        }
        return n == dir_limit(d) ? D64_E_FULL : dnp_next_free(d, &lt, &ls, 1, 0);
    }
    if ((r = bam_load(d, dt, &L, bufA, bufB, &cnt, &bits))) return r;
    if ((r = rd(d, dt, 0, b))) return r;
    for (*t = b[0], *s = b[1]; *t; *t = b[0], *s = b[1]) {      /* a sector growing the directory must not be one it holds */
        if (bits[*s / 8] & (1 << (*s % 8))) return D64_E_BAM;
        if ((r = rd(d, *t, *s, b))) return r;
    }
    if (*cnt > 0)
        for (int k = dir_sector0(d); k < spt(d, dt); k++) if (bits[k / 8] & (1 << (k % 8))) return 0;
    return D64_E_FULL;
}

VD_COLD int d64_block_alloc(d64_t *d, uint8_t t, uint8_t s, uint8_t *nt, uint8_t *ns)
{
    uint8_t bufA[D64_SECTOR], bufB[D64_SECTOR], *cnt, *bits;
    bamloc_t L;
    if (t < 1 || t > bam_tracks(d) || s >= spt(d, t)) return D64_E_IO;
    if (not_writable(d)) return D64_E_RO;
    int r = bam_load(d, t, &L, bufA, bufB, &cnt, &bits);
    if (r) return r;
    if (bits[s / 8] & bam_bit(d, s)) {
        bits[s / 8] &= (uint8_t)~bam_bit(d, s);
        if (cnt && *cnt) (*cnt)--;
        return bam_store(d, &L, bufA, bufB);
    }
    /* taken: report the next free sector at or after it (track by track, wrapping), as DOS does with error 65 */
    *nt = *ns = 0;
    if (d->fmt == D64_FMT_DNP) {
        if ((r = dnp_next_free(d, &t, &s, 0, 0)) == 0) { *nt = t; *ns = s; }
        return r && r != D64_E_FULL ? r : D64_E_EXISTS;
    }
    uint8_t tr = t, first = s + 1;
    for (int n = 0; n < bam_tracks(d); n++) {
        if (!bam_reserved(d, tr)) {
            if ((r = bam_load(d, tr, &L, bufA, bufB, &cnt, &bits))) return r;
            for (int k = (n ? 0 : first); k < spt(d, tr); k++)
                if (bits[k / 8] & (1 << (k % 8))) { *nt = tr; *ns = (uint8_t)k; return D64_E_EXISTS; }
        }
        tr = (uint8_t)(tr % bam_tracks(d) + 1);
    }
    return D64_E_EXISTS;
}

VD_COLD static int valid_name(const char *n)
{
    size_t l = strlen(n);
    if (l < 1 || l > 16) return 0;
    for (; *n; n++) if (*n == '*' || *n == '?' || *n == ',' || *n == ':' || *n == '=' || *n == '"') return 0;
    return 1;
}

/* Update directory entry bytes in place. */
VD_COLD static int dir_update(d64_t *d, uint8_t dt, uint8_t ds, uint8_t slot, const uint8_t *entry30 /* NULL: leave */,
                      int type, int blocks)
{
    uint8_t b[D64_SECTOR];
    int r = rd(d, dt, ds, b);
    if (r) return r;
    uint8_t *p = b + slot * 32;
    if (entry30) memcpy(p + 2, entry30, 30);
    if (type >= 0) p[2] = (uint8_t)type;
    if (blocks >= 0) { p[30] = (uint8_t)blocks; p[31] = (uint8_t)(blocks >> 8); }
    return wr(d, dt, ds, b);
}

VD_COLD static int free_chain(d64_t *d, uint8_t t, uint8_t s)
{
    uint8_t b[D64_SECTOR];
    for (int guard = 0; t && guard < chain_limit(d); guard++) {
        int r = rd(d, t, s, b);
        if (r) break;                       /* broken chain: free what we can */
        uint8_t nt = b[0], ns = b[1];
        if (t <= bam_tracks(d) && (r = free_sector(d, t, s))) return r;   /* 40-track images: tracks 36-40 are not in the BAM */
        t = nt; s = ns;
    }
    return 0;
}

/* A 1581 partition (type 5, CBM): not a chain but e->blocks sectors in a row from its t/s, whose bytes 0/1 are its own data */
VD_COLD static int is_partition(const d64_t *d, uint8_t type) { return d->fmt == D64_FMT_D81 && (type & 7) == 5; }

VD_COLD static int free_run(d64_t *d, uint8_t t, uint8_t s, uint16_t n)
{
    for (; n && d64_sector_offset(d, t, s) >= 0; n--) {
        int r = t == dir_track(d) ? 0 : free_sector(d, t, s);   /* no partition holds the directory track, whatever its entry says */
        if (r) return r;
        if (++s == spt(d, t)) { s = 0; t++; }
    }
    return 0;
}

VD_COLD int d64_scratch_entry(d64_t *d, const d64_entry_t *e)
{
    int r;
    if (not_writable(d)) return D64_E_RO;
    if (e->type & 0x40) return D64_E_LOCKED;
    if ((e->type & 7) == 6) return D64_E_TYPE;                   /* its chain is a directory, and the files in it would be lost */
    /* the entry first: a write failing after it loses blocks, but one failing before it would leave a file whose blocks are free */
    if ((r = dir_update(d, e->dir_t, e->dir_s, e->dir_slot, NULL, 0, -1))) return r;
    r = is_partition(d, e->type) ? free_run(d, e->track, e->sector, e->blocks) : free_chain(d, e->track, e->sector);
    if (r) return r;
    return (e->type & 7) == 4 ? free_chain(d, e->ss_t, e->ss_s) : 0;   /* REL: the side sectors (d81: from the super side sector) */
}

VD_COLD int d64_scratch(d64_t *d, const char *pat)
{
    d64_dir_t it; d64_entry_t e;
    int r = d64_dir_first(d, &it), n = 0;
    if (r) return r;
    while ((r = d64_dir_next(d, &it, &e)) > 0) {
        if ((e.type & 7) == 6 || !d64_match(e.name, pat)) continue;
        r = d64_scratch_entry(d, &e);
        if (r == D64_E_LOCKED) continue;
        if (r) return r;
        n++;
    }
    return r < 0 ? r : n;
}

VD_COLD int d64_rename(d64_t *d, const char *oldn, const char *newn)
{
    d64_entry_t e, x;
    if (!valid_name(newn)) return D64_E_NAME;
    if (not_writable(d)) return D64_E_RO;
    int r = d64_find(d, oldn, &e);
    if (r < 0) return r;
    if (r == 0) return D64_E_NOTFOUND;
    if ((r = d64_find(d, newn, &x)) < 0) return r;
    if (r == 1) return D64_E_EXISTS;
    uint8_t b[D64_SECTOR];
    if ((r = rd(d, e.dir_t, e.dir_s, b))) return r;
    uint8_t *p = b + e.dir_slot * 32 + 5;
    size_t l = strlen(newn);
    memset(p, 0xA0, 16); memcpy(p, newn, l);
    return wr(d, e.dir_t, e.dir_s, b);
}

/* The directory in use took one more sector: its entry in the parent counts it (dnp; the root has no entry). An entry that is not this
 * directory's is left alone, as the link to it is only as good as the image. */
VD_COLD static int dnp_dir_grew(d64_t *d)
{
    uint8_t b[D64_SECTOR];
    int r;
    if (d->hdr_t == 1 && d->hdr_s == 1) return 0;
    if ((r = rd(d, d->hdr_t, d->hdr_s, b))) return r;
    const uint8_t t = b[0x24], s = b[0x25], at = b[0x26];
    if (at % 32 != 2 || d64_sector_offset(d, t, s) < 0) return 0;
    if ((r = rd(d, t, s, b))) return r;
    uint8_t *p = b + at - 2;
    if ((p[2] & 7) != 6 || p[3] != d->hdr_t || p[4] != d->hdr_s) return 0;
    if (++p[30] == 0) p[31]++;
    return wr(d, t, s, b);
}

/* Find a free directory slot, extending the directory if necessary. */
VD_COLD static int dir_slot_alloc(d64_t *d, uint8_t *dt, uint8_t *ds, uint8_t *slot)
{
    uint8_t b[D64_SECTOR], t, s;
    int r = rd(d, hdr_track(d), hdr_sector(d), b);
    if (r) return r;
    if (!b[0] && d->fmt == D64_FMT_DNP) return D64_E_IO;       /* a directory without a sector: nothing says where one belongs */
    t = b[0] ? b[0] : dir_track(d); s = b[0] ? b[1] : dir_sector0(d);
    for (int guard = 0; guard < dir_limit(d); guard++) {
        if ((r = rd(d, t, s, b))) return r;
        for (int i = 0; i < 8; i++)
            if (b[i * 32 + 2] == 0) { *dt = t; *ds = s; *slot = (uint8_t)i; return 0; }
        if (b[0] == 0) {                       /* last dir sector, full: extend */
            uint8_t nt = t, ns = s;
            if (guard + 1 == dir_limit(d)) return D64_E_FULL;
            if ((r = alloc_sector(d, &nt, &ns, 3, 1))) return r;
            memset(b, 0, sizeof b); b[1] = 0xFF;       /* written before it is linked: the sector may hold anything */
            if (!(r = wr(d, nt, ns, b)) && !(r = rd(d, t, s, b))) { b[0] = nt; b[1] = ns; r = wr(d, t, s, b); }
            if (r) { free_sector(d, nt, ns); return r; }
            if (d->fmt == D64_FMT_DNP && (r = dnp_dir_grew(d))) return r;
            *dt = nt; *ds = ns; *slot = 0;
            return 0;
        }
        t = b[0]; s = b[1];
    }
    return D64_E_LOOP;
}

/* a directory header but for its links: name, id and DOS type as on a d81, 'H' for the format */
VD_COLD static void dnp_header(uint8_t *b, const char *name, const uint8_t *id)
{
    memset(b, 0, D64_SECTOR);
    b[2] = 'H';
    memset(b + 0x04, 0xA0, 25); memcpy(b + 0x04, name, strlen(name));
    b[0x16] = id[0]; b[0x17] = id[1];
    b[0x19] = '1'; b[0x1A] = 'H';
}

VD_COLD int d64_dir_make(d64_t *d, const char *name)
{
    d64_entry_t e;
    uint8_t b[D64_SECTOR], id[2], ent[30], ht = 0, hs = 0, ft, fs, dt, ds, slot;
    int r;
    if (d->fmt != D64_FMT_DNP) return D64_E_TYPE;
    if (not_writable(d)) return D64_E_RO;
    if (!valid_name(name)) return D64_E_NAME;
    if ((r = find_dir(d, name, &e)) < 0) return r;
    if (r == 1) return D64_E_EXISTS;
    if ((r = rd(d, 1, 1, b))) return r;
    id[0] = b[0x16]; id[1] = b[0x17];
    if ((r = alloc_sector(d, &ht, &hs, 0, 0))) return r;
    ft = ht; fs = hs;
    if ((r = alloc_sector(d, &ft, &fs, 0, 0))) { free_sector(d, ht, hs); return r; }
    if (!(r = dir_slot_alloc(d, &dt, &ds, &slot))) {
        memset(b, 0, sizeof b); b[1] = 0xFF;
        r = wr(d, ft, fs, b);
    }
    if (!r) {
        dnp_header(b, name, id);
        b[0] = ft; b[1] = fs;
        b[0x20] = ht; b[0x21] = hs; b[0x22] = d->hdr_t; b[0x23] = d->hdr_s;
        b[0x24] = dt; b[0x25] = ds; b[0x26] = (uint8_t)(slot * 32 + 2);
        r = wr(d, ht, hs, b);
    }
    if (!r) {
        memset(ent, 0, sizeof ent);
        ent[0] = 0x86; ent[1] = ht; ent[2] = hs;
        memset(ent + 3, 0xA0, 16); memcpy(ent + 3, name, strlen(name));
        ent[28] = 2;                                             /* the header and one directory sector */
        r = dir_update(d, dt, ds, slot, ent, -1, -1);
    }
    if (r) { free_sector(d, ht, hs); free_sector(d, ft, fs); }
    return r;
}

VD_COLD int d64_dir_remove(d64_t *d, const char *name)
{
    d64_entry_t e, x;
    d64_dir_t it;
    const uint8_t ht = d->hdr_t, hs = d->hdr_s;
    int r;
    if (d->fmt != D64_FMT_DNP) return D64_E_TYPE;
    if (not_writable(d)) return D64_E_RO;
    if ((r = find_dir(d, name, &e)) <= 0) return r ? r : D64_E_NOTFOUND;
    if (e.type & 0x40) return D64_E_LOCKED;
    d->hdr_t = e.track; d->hdr_s = e.sector;                   /* look into it */
    if (!(r = d64_dir_first(d, &it))) r = d64_dir_next(d, &it, &x);
    d->hdr_t = ht; d->hdr_s = hs;
    if (r) return r < 0 ? r : D64_E_NOTEMPTY;
    if ((r = dir_update(d, e.dir_t, e.dir_s, e.dir_slot, NULL, 0, -1))) return r;   /* first, as in d64_scratch_entry */
    return free_chain(d, e.track, e.sector);
}

VD_COLD int d64_create(d64_t *d, const char *name, uint8_t type, int replace, d64_wfile_t *w)
{
    d64_entry_t e;
    if (not_writable(d)) return D64_E_RO;
    if (!valid_name(name)) return D64_E_NAME;
    int found = d64_find(d, name, &e), r;
    if (found < 0) return found;
    if (found) {
        if (!replace) return D64_E_EXISTS;
        if (e.type & 0x40) return D64_E_LOCKED;
    }
    uint8_t ft = 0, fs = 0, dt, ds, slot;
    if ((r = alloc_sector(d, &ft, &fs, 10, 0))) return r;
    if ((r = dir_slot_alloc(d, &dt, &ds, &slot))) { free_sector(d, ft, fs); return r; }

    uint8_t ent[30];
    memset(ent, 0, sizeof ent);
    ent[0] = type & 7;                         /* unclosed until close */
    ent[1] = ft; ent[2] = fs;
    memset(ent + 3, 0xA0, 16); memcpy(ent + 3, name, strlen(name));
    if ((r = dir_update(d, dt, ds, slot, ent, -1, -1))) { free_sector(d, ft, fs); return r; }

    w->type = type & 7; w->dir_t = dt; w->dir_s = ds; w->dir_slot = slot;
    w->first_t = w->cur_t = ft; w->first_s = w->cur_s = fs;
    w->pos = 2; w->blocks = 1;
    w->app_t = w->app_s = w->app_end = w->app_type = 0; w->app_blocks = 0;
    if (found) w->rep = e; else w->rep.dir_t = 0;
    memset(w->buf, 0, sizeof w->buf);
    return 0;
}

VD_COLD int d64_append(d64_t *d, const char *name, d64_wfile_t *w)
{
    d64_entry_t e;
    if (not_writable(d)) return D64_E_RO;
    int r = d64_find(d, name, &e);
    if (r < 0) return r;
    if (r == 0) return D64_E_NOTFOUND;
    if ((e.type & 7) == 4 || is_partition(d, e.type)) return D64_E_TYPE;
    uint8_t t = e.track, s = e.sector;
    uint16_t n = 0;
    for (;;) {                                                   /* to the last sector of the chain */
        if (++n > chain_limit(d)) return D64_E_LOOP;
        if ((r = rd(d, t, s, w->buf))) return r;
        if (!w->buf[0]) break;
        t = w->buf[0]; s = w->buf[1];
    }
    w->type = e.type & 7; w->dir_t = e.dir_t; w->dir_s = e.dir_s; w->dir_slot = e.dir_slot;
    w->first_t = e.track; w->first_s = e.sector; w->cur_t = t; w->cur_s = s;
    w->pos = (uint16_t)(w->buf[1] < 1 ? 2 : w->buf[1] + 1);
    w->blocks = n;
    w->app_t = t; w->app_s = s; w->app_end = w->buf[1]; w->app_type = e.type; w->app_blocks = n;
    w->rep.dir_t = 0;
    return dir_update(d, e.dir_t, e.dir_s, e.dir_slot, NULL, e.type & 0x7F, -1);   /* unclosed while it is written */
}

VD_COLD static void abort_write(d64_t *d, d64_wfile_t *w)
{   /* free exactly the sectors we allocated, then drop the directory entry (an append: put the old file back instead) */
    uint8_t t = w->first_t, s = w->first_s, b[D64_SECTOR];
    if (w->app_t) {
        if (rd(d, w->app_t, w->app_s, b) == 0) {
            t = b[0]; s = b[1];                                  /* sectors added since the append began; the last one is cur, not yet written */
            for (int i = w->app_blocks; i < w->blocks && t; i++) {
                uint8_t nt = 0, ns = 0, c[D64_SECTOR];
                if (i + 1 < w->blocks && rd(d, t, s, c) == 0) { nt = c[0]; ns = c[1]; }
                free_sector(d, t, s);
                t = nt; s = ns;
            }
            b[0] = 0; b[1] = w->app_end;
            wr(d, w->app_t, w->app_s, b);
            dir_update(d, w->dir_t, w->dir_s, w->dir_slot, NULL, w->app_type, w->app_blocks);
        }
    } else {
        for (int i = 0; i < w->blocks; i++) {
            uint8_t nt = 0, ns = 0;
            if (i + 1 < w->blocks && rd(d, t, s, b) == 0) { nt = b[0]; ns = b[1]; }
            free_sector(d, t, s);
            if (!nt) break;
            t = nt; s = ns;
        }
        dir_update(d, w->dir_t, w->dir_s, w->dir_slot, NULL, 0, -1);
    }
    w->dir_t = 0;                                                /* a dead handle: the directory is never on track 0 */
}

VD_COLD int d64_write(d64_t *d, d64_wfile_t *w, const uint8_t *data, size_t n)
{
    if (!w->dir_t) return D64_E_IO;
    for (size_t i = 0; i < n; i++) {
        if (w->pos == D64_SECTOR) {
            uint8_t nt = w->cur_t, ns = w->cur_s;
            int r = alloc_sector(d, &nt, &ns, 10, 0);
            if (r == 0) {
                w->buf[0] = nt; w->buf[1] = ns;
                r = wr(d, w->cur_t, w->cur_s, w->buf);
                if (r) free_sector(d, nt, ns);       /* don't leak the sector we just took */
            }
            if (r) { abort_write(d, w); return r; }
            w->cur_t = nt; w->cur_s = ns; w->blocks++;
            memset(w->buf, 0, sizeof w->buf);
            w->pos = 2;
        }
        w->buf[w->pos++] = data[i];
    }
    return (int)n;
}

VD_COLD int d64_close_write(d64_t *d, d64_wfile_t *w)
{
    if (!w->dir_t) return D64_E_IO;
    w->buf[0] = 0; w->buf[1] = (uint8_t)(w->pos - 1);   /* index of last used byte */
    int r = wr(d, w->cur_t, w->cur_s, w->buf);
    if (!r) r = dir_update(d, w->dir_t, w->dir_s, w->dir_slot, NULL, 0x80 | w->type, w->blocks);
    if (r) { abort_write(d, w); return r; }
    return w->rep.dir_t ? d64_scratch_entry(d, &w->rep) : 0;
}

/* ---- REL files ----------------------------------------------------------- */
#define SS_PER   120                                   /* data-block pointers in a side sector (bytes 16..255) */
#define SS_GROUP 6                                     /* side sectors listed in each one (bytes 4..15): a d64/d71 file, a d81 group */

VD_COLD static uint16_t rel_max_ss(const d64_t *d) { return big_rel(d) ? 126 * SS_GROUP : SS_GROUP; }
VD_COLD static uint8_t rel_fill(const d64_rel_t *r, uint32_t off) { return off % r->reclen ? 0x00 : 0xFF; }   /* empty records */

VD_COLD uint32_t d64_rel_records(const d64_rel_t *r)
{
    if (!r->nblocks || !r->reclen) return 0;
    return ((uint32_t)(r->nblocks - 1) * 254 + (r->last > 1 ? r->last - 1 : 0)) / r->reclen;
}

VD_COLD int d64_rel_flush(d64_t *d, d64_rel_t *r)
{
    if (!r->dirty) return 0;
    r->dirty = 0;
    return wr(d, r->cur_t, r->cur_s, r->buf);
}

/* t/s of side sector k (counted over the whole file) */
VD_COLD static int rel_ss_find(d64_t *d, const d64_rel_t *r, uint16_t k, uint8_t *t, uint8_t *s, uint8_t *tmp)
{
    uint8_t gt = r->ss_t, gs = r->ss_s;
    int rr;
    if (k + 1 == r->nss) { *t = r->lss_t; *s = r->lss_s; return 0; }
    if (big_rel(d)) {
        if (k / SS_GROUP >= 126) return D64_E_IO;
        if ((rr = rd(d, r->ss_t, r->ss_s, tmp))) return rr;
        gt = tmp[3 + 2 * (k / SS_GROUP)]; gs = tmp[4 + 2 * (k / SS_GROUP)];
    } else if (k >= SS_GROUP) return D64_E_IO;
    if ((rr = rd(d, gt, gs, tmp))) return rr;
    *t = tmp[4 + 2 * (k % SS_GROUP)]; *s = tmp[5 + 2 * (k % SS_GROUP)];
    return *t ? 0 : D64_E_IO;
}

/* bring data block idx into buf */
VD_COLD static int rel_load(d64_t *d, d64_rel_t *r, uint16_t idx)
{
    uint8_t t, s, tmp[D64_SECTOR];
    int rr;
    if (r->cur == idx) return 0;
    if (idx >= r->nblocks) return D64_E_IO;
    if ((rr = d64_rel_flush(d, r))) return rr;
    if (r->cur != 0xFFFF && idx == r->cur + 1 && r->buf[0]) { t = r->buf[0]; s = r->buf[1]; }   /* the next one: follow the link */
    else if (idx + 1 == r->nblocks) { t = r->last_t; s = r->last_s; }
    else {
        if ((rr = rel_ss_find(d, r, (uint16_t)(idx / SS_PER), &t, &s, tmp)) || (rr = rd(d, t, s, tmp))) return rr;
        t = tmp[16 + 2 * (idx % SS_PER)]; s = tmp[17 + 2 * (idx % SS_PER)];
    }
    r->cur = 0xFFFF;
    if ((rr = rd(d, t, s, r->buf))) return rr;
    r->cur = idx; r->cur_t = t; r->cur_s = s;
    return 0;
}

VD_COLD int d64_rel_get(d64_t *d, d64_rel_t *r, uint32_t off, uint8_t *b)
{
    int rr = rel_load(d, r, (uint16_t)(off / 254));
    if (rr) return rr;
    *b = r->buf[2 + off % 254];
    return 0;
}

VD_COLD int d64_rel_put(d64_t *d, d64_rel_t *r, uint32_t off, uint8_t b)
{
    if (not_writable(d)) return D64_E_RO;
    int rr = rel_load(d, r, (uint16_t)(off / 254));
    if (rr) return rr;
    r->buf[2 + off % 254] = b; r->dirty = 1;
    return 0;
}

/* block count (data + side sectors + d81 super side sector) and, for the first data block, its t/s into the directory entry */
VD_COLD static int rel_dir_sync(d64_t *d, const d64_rel_t *r, uint8_t first_t, uint8_t first_s)
{
    uint8_t b[D64_SECTOR];
    int rr = rd(d, r->dir_t, r->dir_s, b);
    if (rr) return rr;
    uint8_t *p = b + r->dir_slot * 32;
    unsigned n = r->nblocks + r->nss + big_rel(d);
    if (first_t) { p[3] = first_t; p[4] = first_s; }
    p[30] = (uint8_t)n; p[31] = (uint8_t)(n >> 8);
    return wr(d, r->dir_t, r->dir_s, b);
}

/* Append one data block of empty records, and a side sector (on a d81 maybe a new group) when the last one is full. */
VD_COLD static int rel_add_block(d64_t *d, d64_rel_t *r)
{
    uint8_t tmp[D64_SECTOR], t = r->last_t, s = r->last_s, nt, ns = 0;
    const uint16_t idx = r->nblocks, k = (uint16_t)(idx / SS_PER), j = (uint16_t)(k % SS_GROUP);
    const int new_ss = idx && idx % SS_PER == 0;
    int rr;
    if (new_ss && k >= rel_max_ss(d)) return D64_E_TOOBIG;
    if ((rr = d64_rel_flush(d, r))) return rr;
    r->cur = 0xFFFF;
    if ((rr = alloc_sector(d, &t, &s, 10, 0))) return rr;
    nt = t; ns = s;
    if (new_ss && (rr = alloc_sector(d, &nt, &ns, 10, 0))) { free_sector(d, t, s); return rr; }

    if (new_ss) {
        uint8_t list[2 * SS_GROUP];
        memset(list, 0, sizeof list);
        if (j) { if ((rr = rd(d, r->lss_t, r->lss_s, tmp))) return rr; memcpy(list, tmp + 4, sizeof list); }
        list[2 * j] = nt; list[2 * j + 1] = ns;
        memset(tmp, 0, sizeof tmp);
        tmp[1] = 17; tmp[2] = (uint8_t)j; tmp[3] = r->reclen;
        memcpy(tmp + 4, list, sizeof list);
        tmp[16] = t; tmp[17] = s;
        if ((rr = wr(d, nt, ns, tmp))) return rr;
        for (uint16_t i = 0; i < j; i++) {                     /* the others in the group learn of it; the previous one links to it */
            uint8_t ot = list[2 * i], os = list[2 * i + 1];
            if ((rr = rd(d, ot, os, tmp))) return rr;
            memcpy(tmp + 4, list, sizeof list);
            if (i + 1 == j) { tmp[0] = nt; tmp[1] = ns; }
            if ((rr = wr(d, ot, os, tmp))) return rr;
        }
        if (!j) {                                                /* new d81 group: the last side sector links on, the super side sector lists it */
            if ((rr = rd(d, r->lss_t, r->lss_s, tmp))) return rr;
            tmp[0] = nt; tmp[1] = ns;
            if ((rr = wr(d, r->lss_t, r->lss_s, tmp))) return rr;
            if ((rr = rd(d, r->ss_t, r->ss_s, tmp))) return rr;
            tmp[3 + 2 * (k / SS_GROUP)] = nt; tmp[4 + 2 * (k / SS_GROUP)] = ns;
            if ((rr = wr(d, r->ss_t, r->ss_s, tmp))) return rr;
        }
        r->lss_t = nt; r->lss_s = ns; r->nss++;
    } else {
        uint8_t e = (uint8_t)(16 + 2 * (idx % SS_PER));
        if ((rr = rd(d, r->lss_t, r->lss_s, tmp))) return rr;
        tmp[e] = t; tmp[e + 1] = s; tmp[1] = (uint8_t)(e + 1);
        if ((rr = wr(d, r->lss_t, r->lss_s, tmp))) return rr;
    }

    uint32_t base = (uint32_t)idx * 254, end = (base + 254) / r->reclen * r->reclen;   /* the last whole record ends here */
    tmp[0] = 0; tmp[1] = (uint8_t)(end - base + 1);
    for (int i = 0; i < 254; i++) tmp[2 + i] = rel_fill(r, base + (uint32_t)i);
    if ((rr = wr(d, t, s, tmp))) return rr;
    if (idx) {                                                   /* the old last block links on; its unused tail becomes empty records */
        if ((rr = rd(d, r->last_t, r->last_s, tmp))) return rr;
        for (int i = r->last + 1; i < 256; i++) tmp[i] = rel_fill(r, base - 254 + (uint32_t)(i - 2));
        tmp[0] = t; tmp[1] = s;
        if ((rr = wr(d, r->last_t, r->last_s, tmp))) return rr;
    }
    r->last_t = t; r->last_s = s; r->last = (uint8_t)(end - base + 1);
    r->nblocks++;
    return rel_dir_sync(d, r, idx ? 0 : t, s);
}

VD_COLD int d64_rel_extend(d64_t *d, d64_rel_t *r, uint32_t nrec)
{
    if (not_writable(d)) return D64_E_RO;
    while (d64_rel_records(r) < nrec) { int rr = rel_add_block(d, r); if (rr) return rr; }
    return 0;
}

/* drop a REL file we were making (creation or copy failed) */
VD_COLD static void rel_discard(d64_t *d, const d64_rel_t *r)
{
    uint8_t b[D64_SECTOR];
    if (rd(d, r->dir_t, r->dir_s, b)) return;
    const uint8_t *p = b + r->dir_slot * 32;
    d64_entry_t e;
    memset(&e, 0, sizeof e);
    e.type = 0x84; e.track = p[3]; e.sector = p[4]; e.ss_t = p[21]; e.ss_s = p[22];
    e.dir_t = r->dir_t; e.dir_s = r->dir_s; e.dir_slot = r->dir_slot;
    d64_scratch_entry(d, &e);
}

VD_COLD int d64_rel_create(d64_t *d, const char *name, uint8_t reclen, d64_rel_t *r)
{
    d64_entry_t e;
    uint8_t tmp[D64_SECTOR], st = 0, ss = 0, pt = 0, ps = 0, dt, ds, slot;
    const int d81 = big_rel(d);
    int rr;
    if (not_writable(d)) return D64_E_RO;
    if (!valid_name(name) || reclen < 1 || reclen > 254) return D64_E_NAME;
    if ((rr = d64_find(d, name, &e)) < 0) return rr;
    if (rr == 1) return D64_E_EXISTS;
    if ((rr = alloc_sector(d, &st, &ss, 10, 0))) return rr;                       /* side sector 0 */
    pt = st; ps = ss;
    if (d81 && (rr = alloc_sector(d, &pt, &ps, 10, 0))) { free_sector(d, st, ss); return rr; }   /* super side sector */
    if ((rr = dir_slot_alloc(d, &dt, &ds, &slot))) { free_sector(d, st, ss); if (d81) free_sector(d, pt, ps); return rr; }
    memset(tmp, 0, sizeof tmp);
    tmp[1] = 15; tmp[3] = reclen; tmp[4] = st; tmp[5] = ss;                       /* no data blocks yet */
    if (!(rr = wr(d, st, ss, tmp)) && d81) {
        memset(tmp, 0, sizeof tmp);
        tmp[0] = st; tmp[1] = ss; tmp[2] = 0xFE; tmp[3] = st; tmp[4] = ss;
        rr = wr(d, pt, ps, tmp);
    }
    if (!rr) {
        memset(tmp, 0, 30);
        tmp[0] = 0x84;                                           /* REL files are never "splat": closed from the start */
        memset(tmp + 3, 0xA0, 16); memcpy(tmp + 3, name, strlen(name));
        tmp[19] = d81 ? pt : st; tmp[20] = d81 ? ps : ss; tmp[21] = reclen;
        rr = dir_update(d, dt, ds, slot, tmp, -1, -1);
    }
    if (rr) { free_sector(d, st, ss); if (d81) free_sector(d, pt, ps); return rr; }
    memset(r, 0, sizeof *r);
    r->dir_t = dt; r->dir_s = ds; r->dir_slot = slot;
    r->ss_t = d81 ? pt : st; r->ss_s = d81 ? ps : ss;
    r->lss_t = st; r->lss_s = ss; r->nss = 1;
    r->reclen = reclen; r->cur = 0xFFFF;
    if ((rr = rel_add_block(d, r))) { rel_discard(d, r); return rr; }
    return 0;
}

VD_COLD int d64_rel_open(d64_t *d, const d64_entry_t *e, d64_rel_t *r)
{
    uint8_t tmp[D64_SECTOR], t = e->ss_t, s = e->ss_s;
    int rr;
    if ((e->type & 7) != 4) return D64_E_TYPE;
    memset(r, 0, sizeof *r);
    r->dir_t = e->dir_t; r->dir_s = e->dir_s; r->dir_slot = e->dir_slot;
    r->ss_t = e->ss_t; r->ss_s = e->ss_s; r->reclen = e->reclen; r->cur = 0xFFFF;
    if (!r->reclen) return D64_E_IO;
    if (big_rel(d)) { if ((rr = rd(d, t, s, tmp))) return rr; t = tmp[0]; s = tmp[1]; }
    while (t) {                                                  /* count the data blocks through the side sectors */
        if (r->nss >= rel_max_ss(d)) return D64_E_LOOP;
        if ((rr = rd(d, t, s, tmp))) return rr;
        uint16_t n = tmp[0] ? SS_PER : (uint16_t)(tmp[1] >= 17 ? (tmp[1] - 15) / 2 : 0);
        if (n > SS_PER) n = SS_PER;
        if (n) { r->last_t = tmp[14 + 2 * n]; r->last_s = tmp[15 + 2 * n]; }
        r->nblocks = (uint16_t)(r->nblocks + n); r->nss++;
        r->lss_t = t; r->lss_s = s;
        t = tmp[0]; s = tmp[1];
    }
    if (r->nblocks) {
        if ((rr = rd(d, r->last_t, r->last_s, tmp))) return rr;
        r->last = tmp[0] ? 255 : tmp[1];
    }
    return 0;
}

VD_COLD static int rel_copy(d64_t *d, const char *newname, const d64_entry_t *e)
{
    d64_rel_t a, b;
    int rr;
    if ((rr = d64_rel_open(d, e, &a)) || (rr = d64_rel_create(d, newname, a.reclen, &b))) return rr;
    while (!rr && b.nblocks < a.nblocks) rr = rel_add_block(d, &b);
    for (uint16_t i = 0; !rr && i < a.nblocks; i++)
        if (!(rr = rel_load(d, &a, i)) && !(rr = rel_load(d, &b, i))) {
            memcpy(b.buf + 2, a.buf + 2, 254);
            if (i + 1 == a.nblocks) { b.buf[1] = a.last; b.last = a.last; }
            b.dirty = 1;
        }
    if (!rr) rr = d64_rel_flush(d, &b);
    if (rr) rel_discard(d, &b);
    return rr;
}

/* d64_find, but never the entry being written (a pattern could match the new file's own splat entry) */
VD_COLD static int find_except(d64_t *d, const char *pat, const d64_wfile_t *w, d64_entry_t *e)
{
    d64_dir_t it;
    int r = d64_dir_first(d, &it);
    if (r) return r;
    while ((r = d64_dir_next(d, &it, e)) > 0)
        if (((e->type & 7) != 0 || (e->type & 0x80)) && (e->type & 7) != 6 && d64_match(e->name, pat)
            && !(w && e->dir_t == w->dir_t && e->dir_s == w->dir_s && e->dir_slot == w->dir_slot)) return 1;
    return r;
}

VD_COLD int d64_copy(d64_t *d, const char *newname, const char *const *src, int nsrc)
{
    d64_entry_t e;
    d64_file_t f;
    d64_wfile_t w;
    uint8_t type = 0, chunk[64];
    int r;
    if (not_writable(d)) return D64_E_RO;
    if (nsrc < 1 || !valid_name(newname)) return D64_E_NAME;
    for (int i = 0; i < nsrc; i++) {                           /* every source must exist before anything is written */
        if ((r = find_except(d, src[i], NULL, &e)) < 0) return r;
        if (r == 0) return D64_E_NOTFOUND;
        if ((e.type & 7) == 4 && nsrc > 1) return D64_E_TYPE;  /* REL: records + side sectors, not a byte stream to join */
        if (is_partition(d, e.type)) return D64_E_TYPE;
        if (i == 0) type = e.type & 7;
    }
    if (type == 4) return rel_copy(d, newname, &e);
    if ((r = d64_create(d, newname, type, 0, &w))) return r;
    for (int i = 0; i < nsrc; i++) {
        if ((r = find_except(d, src[i], &w, &e)) <= 0) { abort_write(d, &w); return r ? r : D64_E_NOTFOUND; }
        d64_file_open(d, &e, &f);
        while ((r = d64_file_read(d, &f, chunk, sizeof chunk)) > 0)
            if ((r = d64_write(d, &w, chunk, (size_t)r)) < 0) return r;     /* d64_write already removed the new file */
        if (r < 0) { abort_write(d, &w); return D64_E_IO; }
    }
    return d64_close_write(d, &w);
}

/* format() of a dnp: 1/0-1/34 used (boot sector, root header, BAM, first directory sector), every other bit set, also those of
 * tracks past the last one, as CMD leaves them */
VD_COLD static int dnp_format(d64_t *d, const char *name, const char *id, int clear)
{
    uint8_t b[D64_SECTOR], idb[2];
    int r;
    if (id) { idb[0] = (uint8_t)id[0]; idb[1] = (uint8_t)id[1]; }
    else {
        if ((r = rd(d, 1, 1, b))) return r;
        idb[0] = b[0x16]; idb[1] = b[0x17];
    }
    memset(b, 0, sizeof b);
    if (id && clear) for (unsigned t = 1; t <= d->tracks; t++)
        for (unsigned s = 0; s < 256; s++)
            if ((t > 1 || s == 0 || s > DNP_DIR0) && (r = wr(d, (uint8_t)t, (uint8_t)s, b))) return r;
    d->hdr_t = 1; d->hdr_s = 1;                                  /* the directory in use may just have gone */
    b[1] = 0xFF;
    if ((r = wr(d, 1, DNP_DIR0, b))) return r;
    dnp_header(b, name, idb);
    b[0] = 1; b[1] = DNP_DIR0;
    b[0x20] = 1; b[0x21] = 1;
    if ((r = wr(d, 1, 1, b))) return r;
    memset(b, 0xFF, sizeof b);
    for (uint8_t s = 33; s > 2; s--) if ((r = wr(d, 1, s, b))) return r;
    memset(b, 0, 32 + DNP_DIR0 / 8);
    b[2] = 'H'; b[3] = (uint8_t)~'H'; b[4] = idb[0]; b[5] = idb[1]; b[6] = 0xC0; b[8] = d->tracks;
    b[32 + DNP_DIR0 / 8] = 0xFF >> (DNP_DIR0 % 8 + 1);
    return wr(d, 1, 2, b);
}

/* clear: zero every sector that is not header / BAM / first directory sector (a full format); 0 for an image known to be blank */
VD_COLD static int format(d64_t *d, const char *name, const char *id, int clear)
{
    uint8_t b[D64_SECTOR];
    uint8_t idb[2];
    const int d81 = d->fmt == D64_FMT_D81, d71 = d->fmt == D64_FMT_D71;
    const uint8_t dt = dir_track(d);
    const int name_off = d81 ? 0x04 : 0x90, id_off = d81 ? 0x16 : 0xA2;
    if (not_writable(d)) return D64_E_RO;
    if (!valid_name(name)) return D64_E_NAME;
    if (id && strlen(id) != 2) return D64_E_NAME;
    if (d->fmt == D64_FMT_DNP) return dnp_format(d, name, id, clear);
    if (id) {
        idb[0] = (uint8_t)id[0]; idb[1] = (uint8_t)id[1];
        memset(b, 0, sizeof b);
        if (clear) for (uint8_t t = 1; t <= d->tracks; t++)
            for (int sct = 0; sct < spt(d, t); sct++)
                if (t != dt || sct > (d81 ? 3 : 1)) { int r = wr(d, t, (uint8_t)sct, b); if (r) return r; }
    } else {
        int r = rd(d, dt, 0, b);
        if (r) return r;
        idb[0] = b[id_off]; idb[1] = b[id_off + 1];
    }
    /* BAM: every sector free, then the system sectors taken */
    uint8_t bam[3][D64_SECTOR];                                 /* d64/d71: [0] = 18/0, [1] = 53/0.  d81: [1] = 40/1, [2] = 40/2 */
    memset(bam, 0, sizeof bam);
    for (uint8_t t = 1; t <= bam_tracks(d); t++) {
        bamloc_t L;
        bam_loc(d, t, &L);
        uint8_t *cs = bam[d81 ? L.cs : (L.ct == 18 ? 0 : 1)], *bs = bam[d81 ? L.bs : (L.bt == 18 ? 0 : 1)];
        int n = spt(d, t);
        cs[L.co] = (uint8_t)n;
        for (int sct = 0; sct < n; sct++) bs[L.bo + sct / 8] |= (uint8_t)(1 << (sct % 8));
    }
    if (d81) {
        bamloc_t L; bam_loc(d, 40, &L);
        bam[1][L.co] = 36; bam[1][L.bo] &= 0xF0;                /* 40/0..40/3 in use */
        for (int k = 1; k <= 2; k++) {
            bam[k][0] = k == 1 ? 40 : 0; bam[k][1] = k == 1 ? 2 : 0xFF;
            bam[k][2] = 'D'; bam[k][3] = 0xBB; bam[k][4] = idb[0]; bam[k][5] = idb[1]; bam[k][6] = 0xC0;
        }
        memset(b, 0, sizeof b);
        b[0] = 40; b[1] = 3; b[2] = 'D';
        memset(b + 0x04, 0xA0, 16); memcpy(b + 0x04, name, strlen(name));
        b[0x14] = b[0x15] = 0xA0;
        b[0x16] = idb[0]; b[0x17] = idb[1];
        b[0x18] = 0xA0; b[0x19] = '3'; b[0x1A] = 'D'; b[0x1B] = b[0x1C] = 0xA0;
        int r = wr(d, 40, 0, b); if (r) return r;
        if ((r = wr(d, 40, 1, bam[1]))) return r;
        if ((r = wr(d, 40, 2, bam[2]))) return r;
        memset(b, 0, sizeof b); b[1] = 0xFF;
        return wr(d, 40, 3, b);
    }
    uint8_t *h = bam[0];                                        /* header sector 18/0 = the first BAM sector */
    h[0] = 18; h[1] = 1; h[2] = 'A'; h[3] = d71 ? 0x80 : 0;
    bamloc_t L; bam_loc(d, 18, &L);
    h[L.co] -= 2; h[L.bo] &= 0xFC;                              /* 18/0 and 18/1 in use */
    if (d71) {
        bam_loc(d, 53, &L);
        bam[0][L.co] = 0;                                       /* track 53 holds the side-2 BAM: no file sectors */
        memset(bam[1] + L.bo, 0, 3);
    }
    memset(h + name_off, 0xA0, 16); memcpy(h + name_off, name, strlen(name));
    h[0xA0] = h[0xA1] = 0xA0;
    h[0xA2] = idb[0]; h[0xA3] = idb[1];
    h[0xA4] = 0xA0; h[0xA5] = '2'; h[0xA6] = 'A';
    h[0xA7] = h[0xA8] = h[0xA9] = h[0xAA] = 0xA0;
    int r = wr(d, 18, 0, h);
    if (r) return r;
    if (d71 && (r = wr(d, 53, 0, bam[1]))) return r;
    memset(b, 0, sizeof b); b[1] = 0xFF;
    return wr(d, 18, 1, b);
}

VD_COLD int d64_format(d64_t *d, const char *name, const char *id) { return format(d, name, id, 1); }
VD_COLD int d64_format_blank(d64_t *d, const char *name, const char *id) { return id ? format(d, name, id, 0) : D64_E_NAME; }

/* ---- validate ------------------------------------------------------------ */
#define GEOS_STRUCTURE 23                              /* directory entry of a GEOS file: 0 = one chain, 1 = VLIR */
#define GEOS_FILE_TYPE 24                              /* 0 = not a GEOS file */
#define GEOS_VLIR      1

typedef struct { uint8_t b[2][D64_SECTOR]; uint8_t t0, s0, t1, s1; } vbam_t;   /* the BAM sectors (d64: one; d71: 18/0, 53/0; d81: 40/1, 40/2) */

VD_COLD static uint8_t *vbam_at(vbam_t *v, uint8_t t, uint8_t s) { return t == v->t0 && s == v->s0 ? v->b[0] : v->b[1]; }

VD_COLD static int vbam_use(d64_t *d, void *map, uint8_t t, uint8_t s)
{
    vbam_t *v = (vbam_t *)map;
    bamloc_t L;
    if (t < 1 || t > bam_tracks(d) || s >= spt(d, t)) return 0;   /* 40-track images: tracks 36-40 are not in the BAM */
    bam_loc(d, t, &L);
    uint8_t *bits = vbam_at(v, L.bt, L.bs) + L.bo, *cnt = vbam_at(v, L.ct, L.cs) + L.co, bit = (uint8_t)(1 << (s % 8));
    if (bits[s / 8] & bit) { bits[s / 8] &= (uint8_t)~bit; if (*cnt) (*cnt)--; }
    return 0;
}

typedef int (*use_fn)(d64_t *d, void *map, uint8_t t, uint8_t s);   /* vbam_use or dnp_use: mark one sector used in its map */

/* Mark a whole chain used; ends at an illegal link or after chain_limit sectors. A sector that cannot be read is an error: the rest of
 * the file would be taken for free. */
VD_COLD static int mark_chain(d64_t *d, use_fn use, void *map, uint8_t t, uint8_t s, uint8_t *tmp)
{
    for (uint16_t n = 0; t && n < chain_limit(d); n++) {
        if (d64_sector_offset(d, t, s) < 0) break;
        int r = rd(d, t, s, tmp);
        if (r || (r = use(d, map, t, s))) return r;
        t = tmp[0]; s = tmp[1];
    }
    return 0;
}

VD_COLD static void vbam_run(d64_t *d, vbam_t *v, uint8_t t, uint8_t s, uint16_t n)   /* a 1581 partition */
{
    for (; n && d64_sector_offset(d, t, s) >= 0; n--) {
        vbam_use(d, v, t, s);
        if (++s == spt(d, t)) { s = 0; t++; }
    }
}

/* A dnp's BAM is 8 KB, too much for the stack: it is rebuilt DNP_WIN of its sectors (8 tracks each) at a time, with a walk through all
 * directories for each part. */
#define DNP_WIN   8
#define DNP_DEPTH 32                                             /* directories inside each other */
typedef struct {
    uint8_t b[DNP_WIN * D64_SECTOR];
    unsigned t0;                                                 /* b holds tracks t0 .. t0 + 8 * DNP_WIN - 1 */
    uint32_t left;                                               /* sectors the walk may still visit */
} dnpwin_t;

VD_COLD static int dnp_use(d64_t *d, void *map, uint8_t t, uint8_t s)
{
    dnpwin_t *w = (dnpwin_t *)map;
    if (!w->left--) return D64_E_LOOP;                           /* more than the partition has: something links back */
    if (t >= w->t0 && t < w->t0 + 8 * DNP_WIN) w->b[(t - w->t0) * 32 + s / 8] &= (uint8_t)~bam_bit(d, s);
    return 0;
}

/* A VLIR file's chain is one sector, the t/s of up to 127 records */
VD_COLD static int mark_records(d64_t *d, use_fn use, void *map, uint8_t t, uint8_t s, uint8_t *tmp)
{
    uint8_t index[D64_SECTOR];
    int r;
    if (d64_sector_offset(d, t, s) < 0) return 0;
    if ((r = rd(d, t, s, index))) return r;
    for (int i = 2; i < D64_SECTOR; i += 2) if ((r = mark_chain(d, use, map, index[i], index[i + 1], tmp))) return r;
    return 0;
}

/* Everything the closed file of directory entry p holds: its chain, a REL file's side sectors (d81, dnp: from the super side sector), a
 * GEOS file's info block and records */
VD_COLD static int mark_file(d64_t *d, use_fn use, void *map, const uint8_t *p, uint8_t *tmp)
{
    const int rel = (p[2] & 7) == 4, geos = !rel && p[GEOS_FILE_TYPE];
    int r = mark_chain(d, use, map, p[3], p[4], tmp);
    if (!r && rel) r = mark_chain(d, use, map, p[21], p[22], tmp);
    if (!r && geos && d64_sector_offset(d, p[21], p[22]) >= 0) r = use(d, map, p[21], p[22]);   /* one sector: its bytes 0/1 can be anything */
    if (!r && geos && p[GEOS_STRUCTURE] == GEOS_VLIR) r = mark_records(d, use, map, p[3], p[4], tmp);
    return r;
}

/* GEOS keeps files moved to the deskTop's border in a directory sector of its own, linked from the header alone. 0/0 = none */
VD_COLD static void geos_border(const d64_t *d, const uint8_t *hdr, uint8_t *t, uint8_t *s)
{
    const int has = !memcmp(hdr + 0xAD, "GEOS", 4) && d64_sector_offset(d, hdr[0xAB], hdr[0xAC]) >= 0;
    *t = has ? hdr[0xAB] : 0; *s = has ? hdr[0xAC] : 0;
}

/* Take every sector the directories hold out of w. The way back up is kept here, not read from the headers' parent links.
 * drop: delete the unclosed entries. Returns how many there are. */
VD_COLD static int dnp_walk(d64_t *d, dnpwin_t *w, int drop)
{
    struct { uint8_t t, s, slot, bt, bs; } up[DNP_DEPTH];
    uint8_t dirb[D64_SECTOR], tmp[D64_SECTOR], t, s, bt, bs, slot = 0;   /* bt/bs: the border sector, walked after the directory */
    int r, depth = 0, unclosed = 0;
    if ((r = rd(d, 1, 1, tmp)) || (r = dnp_use(d, w, 1, 1))) return r;
    t = tmp[0]; s = tmp[1];
    geos_border(d, tmp, &bt, &bs);
    for (;;) {
        if (!t && bt) { t = bt; s = bs; bt = 0; }
        else if (!t) {
            if (!depth) return unclosed;
            depth--; t = up[depth].t; s = up[depth].s; slot = up[depth].slot; bt = up[depth].bt; bs = up[depth].bs;
        }
        if ((r = rd(d, t, s, dirb)) || (!slot && (r = dnp_use(d, w, t, s)))) return r;
        int dirty = 0, down = 0;
        for (; slot < 8 && !down; slot++) {
            uint8_t *p = dirb + slot * 32;
            if (!p[2]) continue;
            if (!(p[2] & 0x80)) { unclosed++; if (drop) { p[2] = 0; dirty = 1; } continue; }
            if ((p[2] & 7) == 6) {
                if (depth == DNP_DEPTH) return D64_E_LOOP;
                if ((r = rd(d, p[3], p[4], tmp)) || (r = dnp_use(d, w, p[3], p[4]))) return r;
                up[depth].t = t; up[depth].s = s; up[depth].slot = (uint8_t)(slot + 1);
                up[depth].bt = bt; up[depth].bs = bs; depth++;
                geos_border(d, tmp, &bt, &bs);
                down = 1;
                continue;
            }
            if ((r = mark_file(d, dnp_use, w, p, tmp))) return r;
        }
        if (dirty && (r = wr(d, t, s, dirb))) return r;
        t = down ? tmp[0] : dirb[0]; s = down ? tmp[1] : dirb[1]; slot = 0;
    }
}

VD_COLD static int dnp_validate(d64_t *d)
{
    dnpwin_t w;
    uint8_t b[D64_SECTOR];
    int r, deleted = 0;
    if ((r = rd(d, 1, 2, b))) return r;
    for (w.t0 = 0; w.t0 <= d->tracks; w.t0 += 8 * DNP_WIN) {
        memset(w.b, 0xFF, sizeof w.b);
        w.left = d->tracks * 256u;
        if (!w.t0) {
            memcpy(w.b, b, 32);                                  /* what 1/2 holds before track 1's bits */
            memset(w.b + 32, 0, DNP_DIR0 / 8);
            w.b[32 + DNP_DIR0 / 8] = 0xFF >> (DNP_DIR0 % 8);     /* boot sector, header and BAM; the directory comes with the walk */
        }
        if ((r = dnp_walk(d, &w, 0)) < 0) return r;              /* fails, if it does, before anything is written */
        if (r) {                                                 /* before their sectors are free: such an entry must not outlive them */
            deleted = r;
            w.left = d->tracks * 256u;
            if ((r = dnp_walk(d, &w, 1)) < 0) return r;
        }
        for (unsigned i = 0; i < DNP_WIN && w.t0 + 8 * i <= d->tracks; i++) {
            const int e = wr(d, 1, (uint8_t)(2 + w.t0 / 8 + i), w.b + i * D64_SECTOR);
            if (e) return e;
        }
    }
    return deleted;
}

VD_COLD int d64_validate(d64_t *d)
{
    if (!not_writable(d) && d->fmt == D64_FMT_DNP) return dnp_validate(d);
    vbam_t v;
    uint8_t tmp[D64_SECTOR], dirb[D64_SECTOR];
    const int d81 = d->fmt == D64_FMT_D81, d71 = d->fmt == D64_FMT_D71;
    const uint8_t dt = dir_track(d);
    int r, deleted = 0;
    if (not_writable(d)) return D64_E_RO;
    v.t0 = dt; v.s0 = d81 ? 1 : 0; v.t1 = d81 ? 40 : 53; v.s1 = d81 ? 2 : 0;
    if ((r = rd(d, v.t0, v.s0, v.b[0]))) return r;
    if ((d81 || d71) && (r = rd(d, v.t1, v.s1, v.b[1]))) return r;
    for (uint8_t t = 1; t <= bam_tracks(d); t++) {              /* everything free (d71 track 53 stays all used, as formatted) */
        bamloc_t L;
        bam_loc(d, t, &L);
        uint8_t *bits = vbam_at(&v, L.bt, L.bs) + L.bo, n = (uint8_t)spt(d, t);
        if (d71 && t == 53) { vbam_at(&v, L.ct, L.cs)[L.co] = 0; memset(bits, 0, 3); continue; }
        vbam_at(&v, L.ct, L.cs)[L.co] = n;
        memset(bits, 0, L.nb);
        for (int k = 0; k < n; k++) bits[k / 8] |= (uint8_t)(1 << (k % 8));
    }
    vbam_use(d, &v, dt, 0);                                     /* header (d81: and the two BAM sectors) */
    if (d81) { vbam_use(d, &v, 40, 1); vbam_use(d, &v, 40, 2); }
    if ((r = rd(d, dt, 0, tmp))) return r;
    uint8_t t = tmp[0] ? tmp[0] : dt, s = tmp[0] ? tmp[1] : dir_sector0(d), bt, bs;
    geos_border(d, tmp, &bt, &bs);
    for (int guard = 0; t && guard < 64; guard++) {             /* the directory and every file in it */
        if ((r = rd(d, t, s, dirb))) return r;
        vbam_use(d, &v, t, s);
        int dirty = 0;
        for (int i = 0; i < 8; i++) {
            uint8_t *p = dirb + i * 32;
            if (!p[2]) continue;
            if (!(p[2] & 0x80)) { p[2] = 0; dirty = 1; deleted++; continue; }   /* unclosed: its chain is not trusted, the entry goes */
            if (is_partition(d, p[2])) { vbam_run(d, &v, p[3], p[4], (uint16_t)(p[30] | p[31] << 8)); continue; }
            if ((r = mark_file(d, vbam_use, &v, p, tmp))) return r;
        }
        if (dirty && (r = wr(d, t, s, dirb))) return r;
        t = dirb[0]; s = dirb[1];
        if (!t) { t = bt; s = bs; bt = 0; }
    }
    if ((r = wr(d, v.t0, v.s0, v.b[0]))) return r;
    if ((d81 || d71) && (r = wr(d, v.t1, v.s1, v.b[1]))) return r;
    return deleted;
}

VD_COLD int d64_lock(d64_t *d, const char *pat, int lock)
{
    d64_dir_t it; d64_entry_t e;
    int r = d64_dir_first(d, &it), n = 0;
    if (not_writable(d)) return D64_E_RO;
    if (r) return r;
    while ((r = d64_dir_next(d, &it, &e)) > 0) {
        if (!(e.type & 0x80) || !d64_match(e.name, pat)) continue;
        uint8_t type = lock < 0 ? (uint8_t)(e.type ^ 0x40) : lock ? (uint8_t)(e.type | 0x40) : (uint8_t)(e.type & ~0x40);
        if (type == e.type) continue;
        if ((r = dir_update(d, e.dir_t, e.dir_s, e.dir_slot, NULL, type, -1))) return r;
        n++;
    }
    return r < 0 ? r : n;
}

/* ---- BASIC listing ------------------------------------------------------ */
VD_COLD static void put(d64_bas_t *b, uint8_t c)
{
    if (b->len >= b->cap) { b->ok = 0; return; }
    b->p[b->len++] = c;
}
VD_COLD static void line_begin(d64_bas_t *b, uint16_t num)
{
    b->link_at = (uint16_t)b->len;
    put(b, 0); put(b, 0);                              /* link patched in line_end */
    put(b, num & 0xFF); put(b, num >> 8);
}
VD_COLD static void line_end(d64_bas_t *b)
{
    put(b, 0);
    uint16_t next = (uint16_t)(0x0401 + b->base + b->len - 2);   /* -2: load address bytes come first */
    if (b->ok) { b->p[b->link_at] = next & 0xFF; b->p[b->link_at + 1] = next >> 8; }
}
VD_COLD static void puts_(d64_bas_t *b, const char *s) { while (*s) put(b, (uint8_t)*s++); }

VD_COLD void d64_bas_begin_at(d64_bas_t *b, uint8_t *out, size_t cap, size_t base)
{
    b->p = out; b->cap = cap; b->len = 0; b->base = base; b->ok = 1; b->link_at = 0;
    if (base == 0) { put(b, 0x01); put(b, 0x04); }      /* load address $0401 */
}

VD_COLD void d64_bas_begin(d64_bas_t *b, uint8_t *out, size_t cap) { d64_bas_begin_at(b, out, cap, 0); }

VD_COLD void d64_bas_header(d64_bas_t *b, const char *name, const char *id, const char *dos)
{
    line_begin(b, 0);
    put(b, 0x12); put(b, '"');                         /* reverse video */
    int n = (int)strlen(name);
    for (int i = 0; i < 16; i++) put(b, i < n ? (uint8_t)name[i] : 0x20);
    put(b, '"'); put(b, ' '); puts_(b, id); put(b, ' '); puts_(b, dos);
    line_end(b);
}

VD_COLD void d64_bas_entry(d64_bas_t *b, uint16_t blocks, const char *name, const char *type3, int closed, int locked)
{
    line_begin(b, blocks);
    int pad = blocks < 10 ? 3 : blocks < 100 ? 2 : blocks < 1000 ? 1 : 0;
    for (int i = 0; i < pad; i++) put(b, ' ');
    put(b, '"');
    int l = (int)strlen(name);
    for (int i = 0; i < l; i++) put(b, (uint8_t)name[i]);
    put(b, '"');
    for (int i = l; i < 16; i++) put(b, ' ');
    put(b, closed ? ' ' : '*');
    puts_(b, type3);
    put(b, locked ? '<' : ' ');
    line_end(b);
}

VD_COLD void d64_bas_footer(d64_bas_t *b, uint16_t free_blocks)
{
    line_begin(b, free_blocks);
    static const char text[] D64_FLASH = "BLOCKS FREE.             ";
    puts_(b, text);
    line_end(b);
}

VD_COLD size_t d64_bas_end(d64_bas_t *b)
{
    put(b, 0); put(b, 0);                              /* end of program */
    return b->ok ? b->len : 0;
}

static const char TYPES[8][4] D64_FLASH = { "DEL", "SEQ", "PRG", "USR", "REL", "CBM", "DIR", "???" };

VD_COLD int d64_build_dir(d64_t *d, const char *pattern, uint8_t *out, size_t cap)
{
    d64_bas_t b;
    char name[17], id[3], dos[3];
    int r;
    d64_bas_begin(&b, out, cap);
    if ((r = d64_header(d, name, id, dos))) return r;
    d64_bas_header(&b, name, id, dos);

    d64_dir_t it; d64_entry_t e;
    if ((r = d64_dir_first(d, &it))) return r;
    while ((r = d64_dir_next(d, &it, &e)) > 0) {
        if (pattern && !d64_match(e.name, pattern)) continue;
        d64_bas_entry(&b, e.blocks, e.name, TYPES[e.type & 7], (e.type & 0x80) != 0, (e.type & 0x40) != 0);
    }
    if (r < 0) return r;

    int fr = d64_blocks_free(d);
    if (fr < 0) return fr;
    d64_bas_footer(&b, (uint16_t)fr);
    size_t n = d64_bas_end(&b);
    return n ? (int)n : D64_E_BUF;
}

VD_COLD size_t d64_sizeof_d64(void)   { return sizeof(d64_t); }
VD_COLD size_t d64_sizeof_mem(void)   { return sizeof(d64_mem_t); }
VD_COLD size_t d64_sizeof_dir(void)   { return sizeof(d64_dir_t); }
VD_COLD size_t d64_sizeof_wfile(void) { return sizeof(d64_wfile_t); }
VD_COLD size_t d64_sizeof_file(void)  { return sizeof(d64_file_t); }
VD_COLD size_t d64_sizeof_entry(void) { return sizeof(d64_entry_t); }
VD_COLD size_t d64_sizeof_rel(void)   { return sizeof(d64_rel_t); }
