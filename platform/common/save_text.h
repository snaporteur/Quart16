/*
 * save_text.h - the saved game as text, for a platform that keeps it where
 * people can see it (the NumWorks keeps it as a Python script: main_numworks.c).
 *
 * The text is a Python script that runs:
 *
 *   print("Save file for <game>")
 *   # eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.<the blob in base64url>.<signature>
 *   # ...the token goes on, 64 characters a line...
 *
 * The token is a JWS in compact form, with the header of a JWT
 * ({"alg":"HS256","typ":"JWT"}): HMAC-SHA-256 of "header.payload". Its payload
 * is the blob of e_save.h itself, not JSON claims. The key is
 * "tinyengine save <game>": it is no secret (it is in the program), the
 * signature only refuses a script changed by accident, or the save of another
 * game. The blob keeps its own checks (magic, data hash, CRC: e_save.h).
 *
 * Reading keeps, after the first line, only the characters of the token
 * (A-Z a-z 0-9 - _ .): the "# " and the line ends go; any other change breaks
 * the signature. Nothing is allocated: the caller gives the room, the
 * signature is computed as the text goes. No libc beyond <string.h>.
 */
#ifndef TINYENGINE_SAVE_TEXT_H
#define TINYENGINE_SAVE_TEXT_H

#include <stdint.h>

/* Characters of the token on each line, after "# ". */
#define FE_SAVE_TEXT_LINE 64u

/* The length of the text for a blob of `len` bytes and the game `game` (its
 * project "name": letters, digits, '_' and '-'), without a terminator. */
uint32_t fe_save_text_size(const char *game, uint32_t len);

/* Writes the text at out (fe_save_text_size bytes; no terminator). */
void fe_save_text_encode(char *out, const char *game, const void *blob, uint32_t len);

/* Reads the text (`size` bytes, a 0 also ends it) back into buf, at most `max`
 * bytes: how many, or -1 when it is not the save of `game` (no token, a
 * header that is not ours, a bad signature, a payload over max). */
int32_t fe_save_text_decode(const char *text, uint32_t size, const char *game, void *buf,
                            uint32_t max);

#endif /* TINYENGINE_SAVE_TEXT_H */
