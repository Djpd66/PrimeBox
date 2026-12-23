/*
 * eng2rb_sqlite.h — Minimal, read-only, zero-dependency SQLite3 B-tree reader
 *                   + tiny RFC 1951 DEFLATE/zlib inflater for Denon Engine m.db.
 *
 * Strictly O_RDONLY: never modifies Engine Library/Database2/m.db.
 * Bounds-checked against corrupt/truncated files so a bad USB cannot crash.
 */
#ifndef ENG2RB_SQLITE_H
#define ENG2RB_SQLITE_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

/* ---------------- safe big-endian / varint helpers ---------------- */

static inline void sq_copy_str(char *dst, size_t dsz, const char *src)
{
    if (!dst || dsz == 0) return;
    if (!src) { dst[0] = 0; return; }
    size_t n = strlen(src);
    if (n >= dsz) n = dsz - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static inline uint16_t sq_u16be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t sq_u32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static inline uint64_t sq_u64be(const uint8_t *p)
{
    return ((uint64_t)sq_u32be(p) << 32) | sq_u32be(p + 4);
}

static inline int sq_read_varint(const uint8_t *buf, size_t len, size_t *pos, uint64_t *out)
{
    uint64_t v = 0;
    for (int i = 0; i < 9; i++) {
        if (*pos >= len) return -1;
        uint8_t b = buf[(*pos)++];
        if (i == 8) {
            v = (v << 8) | b;
            *out = v;
            return 0;
        }
        v = (v << 7) | (b & 0x7F);
        if ((b & 0x80) == 0) {
            *out = v;
            return 0;
        }
    }
    return -1;
}

/* ---------------- minimal RFC 1951 zlib/DEFLATE inflater ---------------- */

typedef struct {
    const uint8_t *src;
    size_t src_len;
    size_t byte_pos;
    uint32_t bit_buf;
    int bit_cnt;
    uint8_t *dst;
    size_t dst_cap;
    size_t dst_pos;
} zi_state;

static inline int zi_bits(zi_state *s, int n, uint32_t *out)
{
    while (s->bit_cnt < n) {
        if (s->byte_pos >= s->src_len) return -1;
        s->bit_buf |= ((uint32_t)s->src[s->byte_pos++]) << s->bit_cnt;
        s->bit_cnt += 8;
    }
    *out = s->bit_buf & ((n == 32) ? 0xFFFFFFFFu : ((1u << n) - 1u));
    s->bit_buf >>= n;
    s->bit_cnt -= n;
    return 0;
}

typedef struct {
    int counts[16];
    int syms[288];
    int max_len;
} zi_huff;

static int zi_build_huff(zi_huff *h, const int *lens, int num)
{
    memset(h, 0, sizeof(*h));
    for (int i = 0; i < num; i++) {
        if (lens[i] < 0 || lens[i] > 15) return -1;
        h->counts[lens[i]]++;
        if (lens[i] > h->max_len) h->max_len = lens[i];
    }
    if (h->counts[0] == num) return 0;
    int left = 1;
    for (int l = 1; l <= 15; l++) {
        left <<= 1;
        left -= h->counts[l];
        if (left < 0) return -1;
    }
    int offs[16];
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = offs[l] + h->counts[l];
    for (int i = 0; i < num; i++) {
        if (lens[i] != 0) h->syms[offs[lens[i]]++] = i;
    }
    return 0;
}

static int zi_decode(zi_state *s, const zi_huff *h, int *out)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        uint32_t b = 0;
        if (zi_bits(s, 1, &b) != 0) return -1;
        code |= (int)b;
        int count = h->counts[len];
        if (code - count < first) {
            *out = h->syms[index + (code - first)];
            return 0;
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static int zi_inflate_block_huff(zi_state *s, const zi_huff *lit, const zi_huff *dist)
{
    static const int lbase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
        35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const int lext[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
        3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const int dbase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
        257,385,513,769,1025,1537,2049,3073,4097,6145,
        8193,12289,16385,24577
    };
    static const int dext[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
        7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };

    for (;;) {
        int sym = 0;
        if (zi_decode(s, lit, &sym) != 0) return -1;
        if (sym < 256) {
            if (s->dst_pos >= s->dst_cap) return -1;
            s->dst[s->dst_pos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else if (sym <= 285) {
            int li = sym - 257;
            uint32_t ex = 0;
            if (lext[li] > 0 && zi_bits(s, lext[li], &ex) != 0) return -1;
            int length = lbase[li] + (int)ex;
            int dsym = 0;
            if (zi_decode(s, dist, &dsym) != 0 || dsym >= 30) return -1;
            uint32_t dex = 0;
            if (dext[dsym] > 0 && zi_bits(s, dext[dsym], &dex) != 0) return -1;
            size_t distance = (size_t)(dbase[dsym] + (int)dex);
            if (distance == 0 || distance > s->dst_pos) return -1;
            if (s->dst_pos + (size_t)length > s->dst_cap) return -1;
            for (int i = 0; i < length; i++) {
                s->dst[s->dst_pos] = s->dst[s->dst_pos - distance];
                s->dst_pos++;
            }
        } else {
            return -1;
        }
    }
}

static int eng_zlib_inflate(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap, size_t *out_len)
{
    if (!src || src_len < 6 || !dst || dst_cap == 0) return -1;
    uint8_t cmf = src[0], flg = src[1];
    if ((cmf & 0x0F) != 8) return -1;
    if ((((uint16_t)cmf << 8) | flg) % 31 != 0) return -1;
    if (flg & 0x20) return -1; /* preset dict unsupported */

    zi_state s;
    memset(&s, 0, sizeof(s));
    s.src = src + 2;
    s.src_len = src_len - 2;
    s.dst = dst;
    s.dst_cap = dst_cap;

    uint32_t bfinal = 0;
    do {
        uint32_t btype = 0;
        if (zi_bits(&s, 1, &bfinal) != 0 || zi_bits(&s, 2, &btype) != 0) return -1;
        if (btype == 0) {
            s.bit_buf = 0;
            s.bit_cnt = 0;
            if (s.byte_pos + 4 > s.src_len) return -1;
            uint16_t len = (uint16_t)(s.src[s.byte_pos] | (s.src[s.byte_pos + 1] << 8));
            uint16_t nlen = (uint16_t)(s.src[s.byte_pos + 2] | (s.src[s.byte_pos + 3] << 8));
            s.byte_pos += 4;
            if ((len ^ nlen) != 0xFFFF) return -1;
            if (s.byte_pos + len > s.src_len || s.dst_pos + len > s.dst_cap) return -1;
            memcpy(s.dst + s.dst_pos, s.src + s.byte_pos, len);
            s.byte_pos += len;
            s.dst_pos += len;
        } else if (btype == 1) {
            int lenc[288], distc[32];
            for (int i = 0; i <= 143; i++) lenc[i] = 8;
            for (int i = 144; i <= 255; i++) lenc[i] = 9;
            for (int i = 256; i <= 279; i++) lenc[i] = 7;
            for (int i = 280; i <= 287; i++) lenc[i] = 8;
            for (int i = 0; i < 32; i++) distc[i] = 5;
            zi_huff lh, dh;
            if (zi_build_huff(&lh, lenc, 288) != 0 || zi_build_huff(&dh, distc, 32) != 0) return -1;
            if (zi_inflate_block_huff(&s, &lh, &dh) != 0) return -1;
        } else if (btype == 2) {
            static const int cl_order[19] = {
                16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
            };
            uint32_t nlen_u = 0, ndist_u = 0, ncode_u = 0;
            if (zi_bits(&s, 5, &nlen_u) != 0 || zi_bits(&s, 5, &ndist_u) != 0 ||
                zi_bits(&s, 4, &ncode_u) != 0) return -1;
            int nlen = (int)nlen_u + 257;
            int ndist = (int)ndist_u + 1;
            int ncode = (int)ncode_u + 4;
            if (nlen > 286 || ndist > 30) return -1;
            int cl_lens[19];
            memset(cl_lens, 0, sizeof(cl_lens));
            for (int i = 0; i < ncode; i++) {
                uint32_t v = 0;
                if (zi_bits(&s, 3, &v) != 0) return -1;
                cl_lens[cl_order[i]] = (int)v;
            }
            zi_huff clh;
            if (zi_build_huff(&clh, cl_lens, 19) != 0) return -1;
            int lens[320];
            memset(lens, 0, sizeof(lens));
            int total = nlen + ndist;
            int idx = 0;
            while (idx < total) {
                int sym = 0;
                if (zi_decode(&s, &clh, &sym) != 0) return -1;
                if (sym < 16) {
                    lens[idx++] = sym;
                } else {
                    int rep = 0, val = 0;
                    uint32_t ex = 0;
                    if (sym == 16) {
                        if (idx == 0 || zi_bits(&s, 2, &ex) != 0) return -1;
                        val = lens[idx - 1];
                        rep = 3 + (int)ex;
                    } else if (sym == 17) {
                        if (zi_bits(&s, 3, &ex) != 0) return -1;
                        rep = 3 + (int)ex;
                    } else if (sym == 18) {
                        if (zi_bits(&s, 7, &ex) != 0) return -1;
                        rep = 11 + (int)ex;
                    } else {
                        return -1;
                    }
                    if (idx + rep > total) return -1;
                    for (int k = 0; k < rep; k++) lens[idx++] = val;
                }
            }
            zi_huff lh, dh;
            if (zi_build_huff(&lh, lens, nlen) != 0 ||
                zi_build_huff(&dh, lens + nlen, ndist) != 0) return -1;
            if (zi_inflate_block_huff(&s, &lh, &dh) != 0) return -1;
        } else {
            return -1;
        }
    } while (!bfinal);

    if (out_len) *out_len = s.dst_pos;
    return 0;
}

/* ---------------- minimal read-only SQLite3 reader ---------------- */

typedef struct {
    FILE *fp;
    uint32_t page_size;
    uint32_t usable_size;
    uint32_t num_pages;
    uint8_t *page_cache;
} sq_db;

#define SQ_MAX_COLS 128

typedef struct {
    char name[64];
    uint32_t rootpage;
    char sql[8192];
    char cols[SQ_MAX_COLS][64];
    int ncols;
} sq_table_info;

typedef enum {
    SQ_NULL = 0,
    SQ_INT,
    SQ_REAL,
    SQ_TEXT,
    SQ_BLOB
} sq_val_type;

typedef struct {
    sq_val_type type;
    int64_t i;
    double d;
    const uint8_t *ptr;
    size_t len;
} sq_val;

typedef int (*sq_row_cb)(int64_t rowid, const sq_val *vals, int ncols, void *ctx);

static void sq_close(sq_db *db)
{
    if (!db) return;
    if (db->fp) fclose(db->fp);
    free(db->page_cache);
    memset(db, 0, sizeof(*db));
}

static int sq_open(sq_db *db, const char *path)
{
    memset(db, 0, sizeof(*db));
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    uint8_t hdr[100];
    if (fread(hdr, 1, 100, fp) != 100) {
        fclose(fp);
        return -1;
    }
    if (memcmp(hdr, "SQLite format 3\0", 16) != 0) {
        fclose(fp);
        return -1;
    }
    uint32_t ps = sq_u16be(hdr + 16);
    if (ps == 1) ps = 65536;
    if (ps < 512 || ps > 65536 || (ps & (ps - 1)) != 0) {
        fclose(fp);
        return -1;
    }
    uint8_t reserved = hdr[20];
    if (reserved >= ps - 100) {
        fclose(fp);
        return -1;
    }
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    if (fsz < (long)ps) {
        fclose(fp);
        return -1;
    }
    db->fp = fp;
    db->page_size = ps;
    db->usable_size = ps - reserved;
    db->num_pages = (uint32_t)((uint64_t)fsz / ps);
    db->page_cache = (uint8_t *)malloc(ps);
    if (!db->page_cache) {
        fclose(fp);
        db->fp = NULL;
        return -1;
    }
    return 0;
}

static int sq_read_page(sq_db *db, uint32_t pno, uint8_t *out)
{
    if (pno == 0 || pno > db->num_pages) return -1;
    uint64_t off = (uint64_t)(pno - 1) * db->page_size;
    if (fseek(db->fp, (long)off, SEEK_SET) != 0) return -1;
    if (fread(out, 1, db->page_size, db->fp) != db->page_size) return -1;
    return 0;
}

static uint8_t *sq_read_payload(sq_db *db, const uint8_t *inline_ptr, size_t inline_len,
                                size_t total_len, uint32_t first_ovf)
{
    if (total_len > 8u * 1024u * 1024u) return NULL; /* safety cap: 8 MB per row */
    uint8_t *buf = (uint8_t *)malloc(total_len + 1);
    if (!buf) return NULL;
    size_t copied = inline_len < total_len ? inline_len : total_len;
    memcpy(buf, inline_ptr, copied);
    uint32_t ovf = first_ovf;
    uint32_t guard = 0;
    while (copied < total_len && ovf != 0 && ovf <= db->num_pages && guard++ < 4096) {
        if (sq_read_page(db, ovf, db->page_cache) != 0) {
            free(buf);
            return NULL;
        }
        uint32_t next_ovf = sq_u32be(db->page_cache);
        size_t chunk = db->usable_size - 4;
        if (chunk > total_len - copied) chunk = total_len - copied;
        memcpy(buf + copied, db->page_cache + 4, chunk);
        copied += chunk;
        ovf = next_ovf;
    }
    if (copied < total_len) {
        free(buf);
        return NULL;
    }
    buf[total_len] = 0;
    return buf;
}

static int sq_decode_record(const uint8_t *payload, size_t plen, sq_val *vals, int max_vals, int *out_ncols)
{
    size_t hpos = 0;
    uint64_t hlen = 0;
    if (sq_read_varint(payload, plen, &hpos, &hlen) != 0 || hlen > plen) return -1;
    size_t dpos = (size_t)hlen;
    int col = 0;
    while (hpos < (size_t)hlen && col < max_vals) {
        uint64_t st = 0;
        if (sq_read_varint(payload, (size_t)hlen, &hpos, &st) != 0) return -1;
        sq_val *v = &vals[col++];
        memset(v, 0, sizeof(*v));
        if (st == 0) {
            v->type = SQ_NULL;
        } else if (st == 1) {
            if (dpos + 1 > plen) return -1;
            v->type = SQ_INT;
            v->i = (int8_t)payload[dpos];
            dpos += 1;
        } else if (st == 2) {
            if (dpos + 2 > plen) return -1;
            v->type = SQ_INT;
            v->i = (int16_t)sq_u16be(payload + dpos);
            dpos += 2;
        } else if (st == 3) {
            if (dpos + 3 > plen) return -1;
            int32_t x = ((int32_t)payload[dpos] << 16) |
                        ((int32_t)payload[dpos + 1] << 8) | payload[dpos + 2];
            if (x & 0x800000) x |= ~0xFFFFFF;
            v->type = SQ_INT;
            v->i = x;
            dpos += 3;
        } else if (st == 4) {
            if (dpos + 4 > plen) return -1;
            v->type = SQ_INT;
            v->i = (int32_t)sq_u32be(payload + dpos);
            dpos += 4;
        } else if (st == 5) {
            if (dpos + 6 > plen) return -1;
            int64_t x = ((int64_t)payload[dpos] << 40) |
                        ((int64_t)payload[dpos + 1] << 32) |
                        ((int64_t)payload[dpos + 2] << 24) |
                        ((int64_t)payload[dpos + 3] << 16) |
                        ((int64_t)payload[dpos + 4] << 8) |
                        payload[dpos + 5];
            if (x & ((int64_t)1 << 47)) x |= ~(((int64_t)1 << 48) - 1);
            v->type = SQ_INT;
            v->i = x;
            dpos += 6;
        } else if (st == 6) {
            if (dpos + 8 > plen) return -1;
            v->type = SQ_INT;
            v->i = (int64_t)sq_u64be(payload + dpos);
            dpos += 8;
        } else if (st == 7) {
            if (dpos + 8 > plen) return -1;
            uint64_t bits = sq_u64be(payload + dpos);
            double dv = 0.0;
            memcpy(&dv, &bits, 8);
            v->type = SQ_REAL;
            v->d = dv;
            dpos += 8;
        } else if (st == 8) {
            v->type = SQ_INT;
            v->i = 0;
        } else if (st == 9) {
            v->type = SQ_INT;
            v->i = 1;
        } else if (st >= 12 && (st & 1) == 0) {
            size_t blen = (size_t)((st - 12) / 2);
            if (dpos + blen > plen) return -1;
            v->type = SQ_BLOB;
            v->ptr = payload + dpos;
            v->len = blen;
            dpos += blen;
        } else if (st >= 13 && (st & 1) == 1) {
            size_t tlen = (size_t)((st - 13) / 2);
            if (dpos + tlen > plen) return -1;
            v->type = SQ_TEXT;
            v->ptr = payload + dpos;
            v->len = tlen;
            dpos += tlen;
        } else {
            v->type = SQ_NULL;
        }
    }
    *out_ncols = col;
    return 0;
}

static int sq_walk_btree(sq_db *db, uint32_t pno, int depth, sq_row_cb cb, void *ctx)
{
    if (depth > 16 || pno == 0 || pno > db->num_pages) return 0;
    uint8_t *page = (uint8_t *)malloc(db->page_size);
    if (!page) return -1;
    if (sq_read_page(db, pno, page) != 0) {
        free(page);
        return -1;
    }
    size_t hdr_off = (pno == 1) ? 100 : 0;
    uint8_t ptype = page[hdr_off];
    uint16_t ncells = sq_u16be(page + hdr_off + 3);
    if (ptype == 0x05) {
        /* Interior table b-tree */
        uint32_t right_child = sq_u32be(page + hdr_off + 8);
        size_t ptr_base = hdr_off + 12;
        for (uint16_t i = 0; i < ncells; i++) {
            if (ptr_base + (size_t)i * 2 + 2 > db->usable_size) break;
            uint16_t coff = sq_u16be(page + ptr_base + (size_t)i * 2);
            if ((uint32_t)coff + 4u > db->usable_size) continue;
            uint32_t child = sq_u32be(page + coff);
            int rc = sq_walk_btree(db, child, depth + 1, cb, ctx);
            if (rc != 0) {
                free(page);
                return rc;
            }
        }
        int rc = sq_walk_btree(db, right_child, depth + 1, cb, ctx);
        free(page);
        return rc;
    } else if (ptype == 0x0D) {
        /* Leaf table b-tree */
        size_t ptr_base = hdr_off + 8;
        uint32_t U = db->usable_size;
        uint32_t X = U - 35;
        uint32_t M = ((U - 12) * 32 / 255) - 23;
        for (uint16_t i = 0; i < ncells; i++) {
            if (ptr_base + (size_t)i * 2 + 2 > U) break;
            uint16_t coff = sq_u16be(page + ptr_base + (size_t)i * 2);
            if (coff >= U) continue;
            size_t pos = coff;
            uint64_t plen_u = 0, rowid_u = 0;
            if (sq_read_varint(page, U, &pos, &plen_u) != 0) continue;
            if (sq_read_varint(page, U, &pos, &rowid_u) != 0) continue;
            if (plen_u > 8u * 1024u * 1024u) continue;
            size_t P = (size_t)plen_u;
            size_t local = P;
            uint32_t first_ovf = 0;
            if (P > X) {
                size_t K = M + ((P - M) % (U - 4));
                local = (K <= X) ? K : M;
                if (pos + local + 4 > U) continue;
                first_ovf = sq_u32be(page + pos + local);
            } else {
                if (pos + local > U) continue;
            }
            uint8_t *payload = NULL;
            const uint8_t *pp = page + pos;
            if (first_ovf != 0) {
                payload = sq_read_payload(db, page + pos, local, P, first_ovf);
                if (!payload) continue;
                pp = payload;
            }
            sq_val vals[SQ_MAX_COLS];
            int ncols = 0;
            if (sq_decode_record(pp, P, vals, SQ_MAX_COLS, &ncols) == 0) {
                int rc = cb((int64_t)rowid_u, vals, ncols, ctx);
                if (rc != 0) {
                    free(payload);
                    free(page);
                    return rc;
                }
            }
            free(payload);
        }
    }
    free(page);
    return 0;
}

static void sq_parse_create_cols(sq_table_info *ti)
{
    ti->ncols = 0;
    const char *p = strchr(ti->sql, '(');
    if (!p) return;
    p++;
    int depth = 1;
    while (*p && depth > 0 && ti->ncols < SQ_MAX_COLS) {
        /* Skip whitespace and SQL line/block comments */
        for (;;) {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (p[0] == '-' && p[1] == '-') {
                p += 2;
                while (*p && *p != '\n') p++;
                continue;
            }
            if (p[0] == '/' && p[1] == '*') {
                p += 2;
                while (*p && !(p[0] == '*' && p[1] == '/')) p++;
                if (*p) p += 2;
                continue;
            }
            break;
        }
        if (*p == ')') break;
        /* Skip table constraints like PRIMARY KEY, UNIQUE, FOREIGN KEY, CHECK, CONSTRAINT */
        const char *start = p;
        char kw[32];
        int k = 0;
        while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_') {
            if (k < 31) kw[k++] = (char)((*p >= 'a' && *p <= 'z') ? (*p - 32) : *p);
            p++;
        }
        kw[k] = 0;
        int is_constraint = (strcmp(kw, "PRIMARY") == 0 || strcmp(kw, "UNIQUE") == 0 ||
                             strcmp(kw, "FOREIGN") == 0 || strcmp(kw, "CHECK") == 0 ||
                             strcmp(kw, "CONSTRAINT") == 0);
        if (!is_constraint && (start[0] == '"' || start[0] == '`' || start[0] == '[')) {
            char endch = (start[0] == '[') ? ']' : start[0];
            p = start + 1;
            int n = 0;
            while (*p && *p != endch && n < 63) ti->cols[ti->ncols][n++] = *p++;
            ti->cols[ti->ncols][n] = 0;
            if (*p == endch) p++;
            ti->ncols++;
        } else if (!is_constraint && k > 0) {
            int n = k < 63 ? k : 63;
            memcpy(ti->cols[ti->ncols], start, (size_t)n);
            ti->cols[ti->ncols][n] = 0;
            ti->ncols++;
        }
        /* Advance to comma at depth 1 or closing paren */
        while (*p && depth > 0) {
            if (p[0] == '-' && p[1] == '-') {
                p += 2;
                while (*p && *p != '\n') p++;
                continue;
            }
            if (p[0] == '/' && p[1] == '*') {
                p += 2;
                while (*p && !(p[0] == '*' && p[1] == '/')) p++;
                if (*p) p += 2;
                continue;
            }
            if (*p == '(') depth++;
            else if (*p == ')') {
                depth--;
                if (depth == 0) break;
            } else if (*p == ',' && depth == 1) {
                p++;
                break;
            } else if (*p == '\'' || *p == '"' || *p == '`') {
                char q = *p++;
                while (*p) {
                    if (*p == q) {
                        p++;
                        if (*p == q) { p++; continue; }
                        break;
                    }
                    p++;
                }
                continue;
            }
            p++;
        }
    }
}

static int sq_find_col(const sq_table_info *ti, const char *col_name)
{
    for (int i = 0; i < ti->ncols; i++) {
        if (strcasecmp(ti->cols[i], col_name) == 0) return i;
    }
    return -1;
}

typedef struct {
    sq_table_info *tables;
    int count;
    int max_tables;
} sq_schema_ctx;

static int sq_schema_cb(int64_t rowid, const sq_val *vals, int ncols, void *ctx)
{
    (void)rowid;
    sq_schema_ctx *sc = (sq_schema_ctx *)ctx;
    if (ncols < 5 || sc->count >= sc->max_tables) return 0;
    if (vals[0].type != SQ_TEXT || vals[1].type != SQ_TEXT ||
        vals[3].type != SQ_INT || vals[4].type != SQ_TEXT) return 0;
    if (vals[0].len != 5 || memcmp(vals[0].ptr, "table", 5) != 0) return 0;
    sq_table_info *ti = &sc->tables[sc->count++];
    memset(ti, 0, sizeof(*ti));
    size_t nl = vals[1].len < 63 ? vals[1].len : 63;
    memcpy(ti->name, vals[1].ptr, nl);
    ti->name[nl] = 0;
    ti->rootpage = (uint32_t)vals[3].i;
    size_t sl = vals[4].len < sizeof(ti->sql) - 1 ? vals[4].len : sizeof(ti->sql) - 1;
    memcpy(ti->sql, vals[4].ptr, sl);
    ti->sql[sl] = 0;
    sq_parse_create_cols(ti);
    return 0;
}

static int sq_load_schema(sq_db *db, sq_table_info *tables, int max_tables)
{
    sq_schema_ctx sc = { tables, 0, max_tables };
    if (sq_walk_btree(db, 1, 0, sq_schema_cb, &sc) != 0) return -1;
    return sc.count;
}

static const sq_table_info *sq_find_table(const sq_table_info *tables, int n, const char *name)
{
    for (int i = 0; i < n; i++) {
        if (strcasecmp(tables[i].name, name) == 0) return &tables[i];
    }
    return NULL;
}

static void sq_copy_text(const sq_val *v, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!v || v->type != SQ_TEXT || !v->ptr || v->len == 0) return;
    size_t n = v->len < cap - 1 ? v->len : cap - 1;
    memcpy(out, v->ptr, n);
    out[n] = 0;
}

static double sq_as_double(const sq_val *v)
{
    if (!v) return 0.0;
    if (v->type == SQ_REAL) return v->d;
    if (v->type == SQ_INT) return (double)v->i;
    return 0.0;
}

static int64_t sq_as_int(const sq_val *v)
{
    if (!v) return 0;
    if (v->type == SQ_INT) return v->i;
    if (v->type == SQ_REAL) return (int64_t)v->d;
    return 0;
}

/* ---------------- Denon Engine OS blob helpers ---------------- */

typedef struct {
    int is_hot;      /* 1 = hot cue (slot 0..7 -> A..H), 0 = memory cue */
    int slot;        /* 0..7 for hot cue, -1 for memory cue */
    uint32_t ms;     /* cue position in ms */
    uint32_t end_ms; /* >0 for loop */
    uint8_t r, g, b;
    char name[48];
} eng_cue;

/* Read big-endian float/double helpers for Engine PerformanceData blobs */
static inline double eng_f64be(const uint8_t *p)
{
    uint64_t bits = sq_u64be(p);
    double d = 0.0;
    memcpy(&d, &bits, 8);
    return d;
}

/* Parse Denon Engine OS quickCues / loops zlib blob (from PerformanceData/Track). */
static int eng_parse_quick_cues(const uint8_t *blob, size_t blen, uint32_t sample_rate,
                                eng_cue *cues, int max_cues, int start_count)
{
    if (!blob || blen < 10 || sample_rate == 0) return start_count;
    uint32_t uncomp = sq_u32be(blob);
    if (uncomp == 0 || uncomp > 65536) return start_count;
    uint8_t *raw = (uint8_t *)malloc(uncomp);
    if (!raw) return start_count;
    size_t got = 0;
    if (eng_zlib_inflate(blob + 4, blen - 4, raw, uncomp, &got) != 0 || got < 8) {
        free(raw);
        return start_count;
    }
    size_t pos = 0;
    uint64_t cnt = sq_u64be(raw + pos);
    pos += 8;
    int out_n = start_count;
    if (cnt > 8) cnt = 8;
    for (uint64_t i = 0; i < cnt && out_n < max_cues; i++) {
        if (pos + 4 > got) break;
        uint32_t name_len = sq_u32be(raw + pos);
        pos += 4;
        if (name_len > 256 || pos + name_len + 8 + 4 > got) break;
        char cname[48];
        memset(cname, 0, sizeof(cname));
        if (name_len > 0) {
            size_t copy = name_len < 47 ? name_len : 47;
            memcpy(cname, raw + pos, copy);
        }
        pos += name_len;
        double sample_off = eng_f64be(raw + pos);
        pos += 8;
        uint8_t a = raw[pos], r = raw[pos + 1], g = raw[pos + 2], b = raw[pos + 3];
        (void)a;
        pos += 4;
        if (sample_off >= 0.0 && isfinite(sample_off)) {
            uint32_t ms = (uint32_t)(sample_off * 1000.0 / (double)sample_rate);
            eng_cue *c = &cues[out_n++];
            memset(c, 0, sizeof(*c));
            c->is_hot = 1;
            c->slot = (int)i;
            c->ms = ms;
            c->r = r;
            c->g = g;
            c->b = b;
            sq_copy_str(c->name, sizeof(c->name), cname);
        }
    }
    free(raw);
    return out_n;
}

static int eng_parse_loops(const uint8_t *blob, size_t blen, uint32_t sample_rate,
                           eng_cue *cues, int max_cues, int start_count)
{
    if (!blob || blen < 10 || sample_rate == 0) return start_count;
    uint32_t uncomp = sq_u32be(blob);
    if (uncomp == 0 || uncomp > 65536) return start_count;
    uint8_t *raw = (uint8_t *)malloc(uncomp);
    if (!raw) return start_count;
    size_t got = 0;
    if (eng_zlib_inflate(blob + 4, blen - 4, raw, uncomp, &got) != 0 || got < 8) {
        free(raw);
        return start_count;
    }
    size_t pos = 0;
    uint64_t cnt = sq_u64be(raw + pos);
    pos += 8;
    int out_n = start_count;
    if (cnt > 8) cnt = 8;
    for (uint64_t i = 0; i < cnt && out_n < max_cues; i++) {
        if (pos + 4 > got) break;
        uint32_t name_len = sq_u32be(raw + pos);
        pos += 4;
        if (name_len > 256 || pos + name_len + 16 + 2 + 4 > got) break;
        char cname[48];
        memset(cname, 0, sizeof(cname));
        if (name_len > 0) {
            size_t copy = name_len < 47 ? name_len : 47;
            memcpy(cname, raw + pos, copy);
        }
        pos += name_len;
        double start_off = eng_f64be(raw + pos);
        double end_off = eng_f64be(raw + pos + 8);
        pos += 16;
        uint8_t start_set = raw[pos], end_set = raw[pos + 1];
        pos += 2;
        uint8_t a = raw[pos], r = raw[pos + 1], g = raw[pos + 2], b = raw[pos + 3];
        (void)a;
        pos += 4;
        if (start_set && end_set && start_off >= 0.0 && end_off > start_off &&
            isfinite(start_off) && isfinite(end_off)) {
            eng_cue *c = &cues[out_n++];
            memset(c, 0, sizeof(*c));
            c->is_hot = 0;
            c->slot = -1;
            c->ms = (uint32_t)(start_off * 1000.0 / (double)sample_rate);
            c->end_ms = (uint32_t)(end_off * 1000.0 / (double)sample_rate);
            c->r = r;
            c->g = g;
            c->b = b;
            sq_copy_str(c->name, sizeof(c->name), cname);
        }
    }
    free(raw);
    return out_n;
}

/* Parse Engine beatData blob to extract first beat anchor (ms) and BPM. */
static int eng_parse_beat_data(const uint8_t *blob, size_t blen, uint32_t sample_rate,
                               double *out_bpm, uint32_t *out_first_beat_ms)
{
    if (!blob || blen < 10 || sample_rate == 0) return -1;
    uint32_t uncomp = sq_u32be(blob);
    if (uncomp == 0 || uncomp > 65536) return -1;
    uint8_t *raw = (uint8_t *)malloc(uncomp);
    if (!raw) return -1;
    size_t got = 0;
    if (eng_zlib_inflate(blob + 4, blen - 4, raw, uncomp, &got) != 0 || got < 32) {
        free(raw);
        return -1;
    }
    /* Engine beatData format:
     *   0x00: f64be sample_rate
     *   0x08: f64be total_samples
     *   0x10: u8 is_analyzed
     *   0x11: u64be default_grid_count
     *   ... markers: (f64be position, i64be beat_number, u32be num_beats, f64be bpm_ignored/etc)
     * Wait: markers have 24 bytes each after header (position, beat_num, num_beats, unknown).
     */
    size_t pos = 0;
    double sr = eng_f64be(raw + pos); pos += 8;
    double tot = eng_f64be(raw + pos); pos += 8;
    (void)tot;
    if (sr < 8000.0 || sr > 384000.0) sr = (double)sample_rate;
    uint8_t analyzed = raw[pos++];
    (void)analyzed;
    if (pos + 8 > got) { free(raw); return -1; }
    uint64_t def_cnt = sq_u64be(raw + pos); pos += 8;
    if (def_cnt >= 2 && pos + 48 <= got) {
        double p0 = eng_f64be(raw + pos);
        int64_t b0 = (int64_t)sq_u64be(raw + pos + 8);
        double p1 = eng_f64be(raw + pos + 24);
        int64_t b1 = (int64_t)sq_u64be(raw + pos + 32);
        if (b1 > b0 && p1 > p0 && isfinite(p0) && isfinite(p1)) {
            double sec_per_beat = ((p1 - p0) / (double)(b1 - b0)) / sr;
            if (sec_per_beat > 0.25 && sec_per_beat < 1.2) {
                double bpm = 60.0 / sec_per_beat;
                if (out_bpm && *out_bpm <= 0.0) *out_bpm = bpm;
                /* Anchor beat 1 back near t=0 */
                double beat_pos = p0;
                double spb_samp = sec_per_beat * sr;
                while (beat_pos >= spb_samp) beat_pos -= spb_samp;
                while (beat_pos < 0.0) beat_pos += spb_samp;
                if (out_first_beat_ms) {
                    *out_first_beat_ms = (uint32_t)(beat_pos * 1000.0 / sr);
                }
                free(raw);
                return 0;
            }
        }
    }
    free(raw);
    return -1;
}

#endif /* ENG2RB_SQLITE_H */
