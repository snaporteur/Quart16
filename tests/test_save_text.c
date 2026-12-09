/*
 * test_save_text.c - tests of platform/common/save_text.c: the saved game as
 * a Python script holding a signed token (the NumWorks save). The expected
 * text was made with Python's base64, hmac and hashlib.
 */
#include "e_test.h"

#include "../platform/common/save_text.c"

#include <stdlib.h>

static const char st_expected[] =
    "print(\"Save file for TinyCity\")\n"
    "# eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.AAECAwQFBgcICQ.n7lE-_ywHgJe\n"
    "# SsqkgjB9mDMxc4sXRUYwt9VBe-87pjE\n";

E_TEST(sha256_abc)
{
    static const uint8_t want[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    fe_sha s;
    uint8_t got[32];
    fe_sha_init(&s);
    fe_sha_bytes(&s, (const uint8_t *)"abc", 3u);
    fe_sha_final(&s, got);
    E_CHECK(memcmp(got, want, 32) == 0);
}

E_TEST(encode_matches_python)
{
    uint8_t blob[10], back[16];
    char text[sizeof(st_expected)];
    int k;
    for (k = 0; k < 10; k++) blob[k] = (uint8_t)k;
    E_CHECK_EQ_INT((int)fe_save_text_size("TinyCity", 10u), (int)sizeof(st_expected) - 1);
    fe_save_text_encode(text, "TinyCity", blob, 10u);
    E_CHECK(memcmp(text, st_expected, sizeof(st_expected) - 1u) == 0);
    E_CHECK_EQ_INT(fe_save_text_decode(st_expected, sizeof(st_expected) - 1u, "TinyCity", back,
                                       sizeof(back)),
                   10);
    E_CHECK(memcmp(back, blob, 10) == 0);
}

E_TEST(round_trip_every_length)
{
    uint8_t blob[200], back[200];
    char *text = (char *)malloc(fe_save_text_size("game-1", 200u) + 1u);
    uint32_t len, i;
    for (i = 0; i < 200u; i++) blob[i] = (uint8_t)(i * 37u + 11u);
    for (len = 0; len <= 200u; len++) {
        uint32_t size = fe_save_text_size("game-1", len);
        fe_save_text_encode(text, "game-1", blob, len);
        text[size] = '\0';
        E_CHECK_EQ_INT((int)strlen(text), (int)size);
        E_CHECK_EQ_INT(fe_save_text_decode(text, size + 1u, "game-1", back, 200u), (int)len);
        E_CHECK(memcmp(back, blob, len) == 0);
    }
    free(text);
}

E_TEST(refuses_changes)
{
    uint8_t back[16];
    char text[sizeof(st_expected)];
    uint32_t n = sizeof(st_expected) - 1u, i;
    /* Another game, a payload too big for the room. */
    E_CHECK_EQ_INT(fe_save_text_decode(st_expected, n, "OtherCity", back, sizeof(back)), -1);
    E_CHECK_EQ_INT(fe_save_text_decode(st_expected, n, "TinyCity", back, 9u), -1);
    /* Any token character changed. */
    for (i = 32u; i < n; i++) {
        if (fe_st_b64_value(st_expected[i]) < 0) continue;
        memcpy(text, st_expected, n);
        text[i] = text[i] == 'A' ? 'B' : 'A';
        E_CHECK_EQ_INT(fe_save_text_decode(text, n, "TinyCity", back, sizeof(back)), -1);
    }
    /* A comment added inside the token, no first line, an empty text. */
    E_CHECK_EQ_INT(fe_save_text_decode("print()\n# x eyJ", 15u, "TinyCity", back, 16u), -1);
    E_CHECK_EQ_INT(fe_save_text_decode(st_expected + 32, n - 32u, "TinyCity", back, 16u), -1);
    E_CHECK_EQ_INT(fe_save_text_decode("", 0u, "TinyCity", back, 16u), -1);
}

E_TEST(line_ends_and_spaces_do_not_matter)
{
    uint8_t back[16];
    char text[sizeof(st_expected) + 8];
    /* The same script with CR LF line ends after a transfer. */
    static const char crlf[] =
        "print(\"Save file for TinyCity\")\r\n"
        "#  eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.AAECAwQFBgcICQ.n7lE-_ywHgJe\r\n"
        "# SsqkgjB9mDMxc4sXRUYwt9VBe-87pjE\r\n";
    memcpy(text, crlf, sizeof(crlf));
    E_CHECK_EQ_INT(fe_save_text_decode(text, sizeof(crlf) - 1u, "TinyCity", back, 16u), 10);
}
