/*
 * save_text.c - the saved game as a Python script holding a signed token
 * (save_text.h): base64url, SHA-256 (FIPS 180-4) and HMAC (RFC 2104).
 */
#include "save_text.h"

#include <stddef.h>
#include <string.h>

/* base64url of {"alg":"HS256","typ":"JWT"}. */
static const char fe_st_header[] = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9";
#define FE_ST_HEADER_LEN (sizeof(fe_st_header) - 1u)
static const char fe_st_print_a[] = "print(\"Save file for ";
static const char fe_st_print_b[] = "\")\n";
static const char fe_st_key[] = "tinyengine save ";
static const char fe_st_b64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
/* Characters of a 32-byte signature in base64url. */
#define FE_ST_SIG_CHARS 43u
/* Characters of the game's name in the key, at most. */
#define FE_ST_GAME_MAX 47u

/* ------------------------------------------------------------------------- */
/* SHA-256 and HMAC-SHA-256                                                  */
/* ------------------------------------------------------------------------- */

typedef struct fe_sha {
    uint32_t h[8];
    uint8_t buf[64];
    uint32_t n;     /* bytes in buf */
    uint32_t total; /* bytes hashed (a save is far below 512 MB) */
} fe_sha;

static const uint32_t fe_sha_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u,
};

static uint32_t fe_sha_ror(uint32_t x, unsigned r)
{
    return (x >> r) | (x << (32u - r));
}

static void fe_sha_block(fe_sha *s, const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h, t1, t2;
    unsigned i;
    for (i = 0; i < 16u; i++) {
        w[i] = ((uint32_t)p[4u * i] << 24) | ((uint32_t)p[4u * i + 1u] << 16) |
               ((uint32_t)p[4u * i + 2u] << 8) | (uint32_t)p[4u * i + 3u];
    }
    for (i = 16; i < 64u; i++) {
        uint32_t s0 = fe_sha_ror(w[i - 15u], 7) ^ fe_sha_ror(w[i - 15u], 18) ^ (w[i - 15u] >> 3);
        uint32_t s1 = fe_sha_ror(w[i - 2u], 17) ^ fe_sha_ror(w[i - 2u], 19) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64u; i++) {
        t1 = h + (fe_sha_ror(e, 6) ^ fe_sha_ror(e, 11) ^ fe_sha_ror(e, 25)) + ((e & f) ^ (~e & g)) +
             fe_sha_k[i] + w[i];
        t2 = (fe_sha_ror(a, 2) ^ fe_sha_ror(a, 13) ^ fe_sha_ror(a, 22)) +
             ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void fe_sha_init(fe_sha *s)
{
    static const uint32_t h0[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
    memcpy(s->h, h0, sizeof(h0));
    s->n = 0;
    s->total = 0;
}

static void fe_sha_byte(fe_sha *s, uint8_t b)
{
    s->buf[s->n++] = b;
    s->total++;
    if (s->n == 64u) {
        fe_sha_block(s, s->buf);
        s->n = 0;
    }
}

static void fe_sha_bytes(fe_sha *s, const uint8_t *p, uint32_t len)
{
    uint32_t i;
    for (i = 0; i < len; i++) fe_sha_byte(s, p[i]);
}

static void fe_sha_final(fe_sha *s, uint8_t out[32])
{
    uint32_t bits_hi = s->total >> 29, bits_lo = s->total << 3;
    unsigned i;
    fe_sha_byte(s, 0x80u);
    while (s->n != 56u) fe_sha_byte(s, 0);
    for (i = 0; i < 4u; i++) fe_sha_byte(s, (uint8_t)(bits_hi >> (24u - 8u * i)));
    for (i = 0; i < 4u; i++) fe_sha_byte(s, (uint8_t)(bits_lo >> (24u - 8u * i)));
    for (i = 0; i < 32u; i++) out[i] = (uint8_t)(s->h[i / 4u] >> (24u - 8u * (i % 4u)));
}

/* Starts the inner (pad 0x36) or outer (0x5c) hash of HMAC with the key of
 * `game`. */
static void fe_hmac_start(fe_sha *s, const char *game, uint8_t pad)
{
    uint8_t block[64];
    size_t k = sizeof(fe_st_key) - 1u, g = strlen(game), i;
    if (g > FE_ST_GAME_MAX) g = FE_ST_GAME_MAX;
    memset(block, 0, sizeof(block));
    memcpy(block, fe_st_key, k);
    memcpy(block + k, game, g);
    for (i = 0; i < sizeof(block); i++) block[i] ^= pad;
    fe_sha_init(s);
    fe_sha_bytes(s, block, (uint32_t)sizeof(block));
}

/* Ends HMAC: `inner` (started by fe_hmac_start 0x36) gives the signature. */
static void fe_hmac_final(fe_sha *inner, const char *game, uint8_t out[32])
{
    fe_sha outer;
    uint8_t digest[32];
    fe_sha_final(inner, digest);
    fe_hmac_start(&outer, game, 0x5cu);
    fe_sha_bytes(&outer, digest, 32u);
    fe_sha_final(&outer, out);
}

/* ------------------------------------------------------------------------- */
/* Writing                                                                   */
/* ------------------------------------------------------------------------- */

static uint32_t fe_st_b64_len(uint32_t len)
{
    return (len / 3u) * 4u + (len % 3u == 0 ? 0u : len % 3u + 1u);
}

static uint32_t fe_st_token_len(uint32_t len)
{
    return (uint32_t)FE_ST_HEADER_LEN + 1u + fe_st_b64_len(len) + 1u + FE_ST_SIG_CHARS;
}

uint32_t fe_save_text_size(const char *game, uint32_t len)
{
    uint32_t token = fe_st_token_len(len);
    uint32_t lines = (token + FE_SAVE_TEXT_LINE - 1u) / FE_SAVE_TEXT_LINE;
    return (uint32_t)(sizeof(fe_st_print_a) - 1u + strlen(game) + sizeof(fe_st_print_b) - 1u) +
           token + 3u * lines;
}

/* Writes the token a character at a time, "# " before each line. */
typedef struct fe_st_writer {
    char *out;
    uint32_t col;
} fe_st_writer;

static void fe_st_put(fe_st_writer *w, char c)
{
    if (w->col == 0) {
        *w->out++ = '#';
        *w->out++ = ' ';
    }
    *w->out++ = c;
    if (++w->col == FE_SAVE_TEXT_LINE) {
        *w->out++ = '\n';
        w->col = 0;
    }
}

/* Writes bytes in base64url, without padding; signs the characters when sha. */
static void fe_st_put_b64(fe_st_writer *w, const uint8_t *p, uint32_t len, fe_sha *sha)
{
    uint32_t i, v = 0, bits = 0;
    for (i = 0; i < len; i++) {
        v = ((v << 8) | p[i]) & 0xFFFFu;
        bits += 8u;
        while (bits >= 6u) {
            char c = fe_st_b64[(v >> (bits - 6u)) & 63u];
            bits -= 6u;
            fe_st_put(w, c);
            if (sha != NULL) fe_sha_byte(sha, (uint8_t)c);
        }
    }
    if (bits > 0) {
        char c = fe_st_b64[(v << (6u - bits)) & 63u];
        fe_st_put(w, c);
        if (sha != NULL) fe_sha_byte(sha, (uint8_t)c);
    }
}

void fe_save_text_encode(char *out, const char *game, const void *blob, uint32_t len)
{
    fe_st_writer w;
    fe_sha sha;
    uint8_t sig[32];
    size_t i;
    memcpy(out, fe_st_print_a, sizeof(fe_st_print_a) - 1u);
    out += sizeof(fe_st_print_a) - 1u;
    memcpy(out, game, strlen(game));
    out += strlen(game);
    memcpy(out, fe_st_print_b, sizeof(fe_st_print_b) - 1u);
    w.out = out + sizeof(fe_st_print_b) - 1u;
    w.col = 0;
    fe_hmac_start(&sha, game, 0x36u);
    for (i = 0; i < FE_ST_HEADER_LEN; i++) fe_st_put(&w, fe_st_header[i]);
    fe_st_put(&w, '.');
    fe_sha_bytes(&sha, (const uint8_t *)fe_st_header, (uint32_t)FE_ST_HEADER_LEN);
    fe_sha_byte(&sha, '.');
    fe_st_put_b64(&w, (const uint8_t *)blob, len, &sha);
    fe_st_put(&w, '.');
    fe_hmac_final(&sha, game, sig);
    fe_st_put_b64(&w, sig, 32u, NULL);
    if (w.col != 0) *w.out++ = '\n';
}

/* ------------------------------------------------------------------------- */
/* Reading                                                                   */
/* ------------------------------------------------------------------------- */

/* The value of a base64url character, or -1. */
static int fe_st_b64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}

/* Decodes base64url a character at a time into [out, out + max). */
typedef struct fe_st_reader {
    uint8_t *out;
    uint32_t max, n, v, bits;
    int bad;
} fe_st_reader;

static void fe_st_take(fe_st_reader *r, int value)
{
    r->v = ((r->v << 6) | (uint32_t)value) & 0x3FFFu;
    r->bits += 6u;
    if (r->bits >= 8u) {
        r->bits -= 8u;
        if (r->n >= r->max) {
            r->bad = 1;
        } else {
            r->out[r->n++] = (uint8_t)(r->v >> r->bits);
        }
    }
}

/* Whether the characters ended on a whole number of bytes, the bits left 0. */
static int fe_st_done(const fe_st_reader *r)
{
    return !r->bad && r->bits != 6u && (r->v & ((1u << r->bits) - 1u)) == 0;
}

int32_t fe_save_text_decode(const char *text, uint32_t size, const char *game, void *buf,
                            uint32_t max)
{
    fe_sha sha;
    fe_st_reader payload, sig;
    uint8_t want[32], got[32];
    uint32_t i = 0, header = 0;
    int part = 0, diff = 0;
    unsigned k;
    /* The first line is the print. */
    while (i < size && text[i] != '\0' && text[i] != '\n') i++;
    if (i >= size || text[i] != '\n') return -1;
    memset(&payload, 0, sizeof(payload));
    payload.out = (uint8_t *)buf;
    payload.max = max;
    memset(&sig, 0, sizeof(sig));
    sig.out = got;
    sig.max = sizeof(got);
    fe_hmac_start(&sha, game, 0x36u);
    for (i++; i < size && text[i] != '\0'; i++) {
        char c = text[i];
        int value = fe_st_b64_value(c);
        if (value < 0 && c != '.') continue;   /* "# ", line ends */
        if (c == '.') {
            if (part == 0 && header != FE_ST_HEADER_LEN) return -1;
            if (part == 2) return -1;
            if (part == 0) fe_sha_byte(&sha, '.');
            part++;
            continue;
        }
        if (part == 0) {
            if (header >= FE_ST_HEADER_LEN || c != fe_st_header[header]) return -1;
            header++;
            fe_sha_byte(&sha, (uint8_t)c);
        } else if (part == 1) {
            fe_st_take(&payload, value);
            fe_sha_byte(&sha, (uint8_t)c);
        } else {
            fe_st_take(&sig, value);
        }
        if (payload.bad || sig.bad) return -1;
    }
    if (part != 2 || !fe_st_done(&payload) || !fe_st_done(&sig) || sig.n != 32u) return -1;
    fe_hmac_final(&sha, game, want);
    for (k = 0; k < 32u; k++) diff |= want[k] ^ got[k];
    return diff == 0 ? (int32_t)payload.n : -1;
}
