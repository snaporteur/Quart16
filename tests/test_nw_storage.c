/*
 * test_nw_storage.c - tests of the record logic of
 * platform/numworks/storage/nw_storage.c (the calculator's storage) on a
 * FileSystem object laid out as Epsilon's (see that file): garbage after the
 * records, Epsilon's cache, the Python scripts of the user kept intact.
 */
#include "e_test.h"

#define NW_STORAGE_NO_DEVICE
#include "../platform/numworks/storage/nw_storage.c"

#define T_SIZE 512u
#define T_SAVE "game_save.py"

/* The object: magic, buffer, footer, the tail up to the cache. */
static uint32_t t_words[(4u + T_SIZE + NW_FS_TAIL + 3u) / 4u];
#define T_OBJ ((uint8_t *)t_words)
#define T_BUF (T_OBJ + 4)

/* A storage as Epsilon leaves it: `records` (name\0value pairs given as
 * whole records), then garbage, the cache pointing at the first record. */
static void t_make(void)
{
    memset(t_words, 0xA5, sizeof(t_words));   /* garbage everywhere */
    nw_put32(T_OBJ, NW_STORAGE_MAGIC);
    nw_put32(T_OBJ + 4u + T_SIZE, NW_STORAGE_MAGIC);
    nw_put32(T_OBJ + T_SIZE + NW_FS_ACCESSIBLE, T_SIZE);
    nw_put32(T_OBJ + T_SIZE + NW_FS_CACHE_CRC, 0x12345678u);
    nw_put32(T_OBJ + T_SIZE + NW_FS_CACHE_POINTER, (uint32_t)(uintptr_t)T_BUF);
    nw_put16(T_BUF, 0);
}

/* Appends a record as Epsilon's createRecord does: at the end, then size 0. */
static uint8_t *t_add(const char *name, const char *value)
{
    uint8_t *at = T_BUF;
    uint32_t n = (uint32_t)strlen(name) + 1u, v = (uint32_t)strlen(value) + 1u;
    while (nw_le16(at) != 0) at += nw_le16(at);
    memcpy(at + 2, name, n);
    memcpy(at + 2 + n, value, v);
    nw_put16(at, 2u + n + v);
    nw_put16(at + 2u + n + v, 0);
    return at;
}

/* The value of record `name` as Epsilon reads it, or NULL. */
static const char *t_value(const char *name)
{
    uint8_t *at = T_BUF;
    while (nw_le16(at) != 0) {
        if (strcmp((const char *)at + 2, name) == 0) return (const char *)at + 3 + strlen(name);
        at += nw_le16(at);
    }
    return NULL;
}

static int t_count(void)
{
    uint8_t *at = T_BUF;
    int n = 0;
    while (nw_le16(at) != 0) {
        n++;
        at += nw_le16(at);
    }
    return n;
}

E_TEST(binds_only_epsilon_objects)
{
    nw_store s;
    t_make();
    E_CHECK(nw_bind(&s, T_OBJ, T_SIZE));
    E_CHECK(s.start == T_BUF && s.end == T_BUF + T_SIZE && s.cache != NULL);
    E_CHECK(!nw_bind(&s, T_OBJ, T_SIZE - 4u));   /* footer not there */
    nw_put32(T_OBJ + T_SIZE + NW_FS_ACCESSIBLE, T_SIZE - 100u);   /* exam mode, or another layout */
    E_CHECK(nw_bind(&s, T_OBJ, T_SIZE) && s.cache == NULL);
    t_make();
    nw_put32(T_OBJ, 0);
    E_CHECK(!nw_bind(&s, T_OBJ, T_SIZE));
}

E_TEST(appends_after_garbage_and_ends_the_records)
{
    nw_store s;
    char back[16];
    t_make();
    t_add("pr.sys", "prefs");
    t_add("squares.py", "\001print(1)");
    E_CHECK(nw_bind(&s, T_OBJ, T_SIZE));
    E_CHECK(nw_store_write(&s, T_SAVE, "Sabc", 5u));
    E_CHECK_EQ_INT(t_count(), 3);
    E_CHECK(strcmp(t_value("squares.py"), "\001print(1)") == 0);
    E_CHECK_EQ_INT(nw_store_read(&s, T_SAVE, back, sizeof(back)), 5);
    E_CHECK(memcmp(back, "Sabc", 5) == 0);
    E_CHECK_EQ_INT(nw_store_read(&s, "none.py", back, sizeof(back)), -1);
}

E_TEST(same_size_in_place_moves_nothing)
{
    nw_store s;
    uint8_t *ours, *after;
    t_make();
    t_add("a.py", "\001x=1");
    ours = t_add(T_SAVE, "Saaaa");
    after = t_add("b.py", "\001y=2");
    E_CHECK(nw_bind(&s, T_OBJ, T_SIZE));
    E_CHECK(nw_store_write(&s, T_SAVE, "Sbbbb", 6u));
    E_CHECK(t_value(T_SAVE) == (const char *)ours + 2 + sizeof(T_SAVE));
    E_CHECK(strcmp(t_value(T_SAVE) + 1, "bbbb") == 0);
    E_CHECK(t_value("b.py") == (const char *)after + 2 + sizeof("b.py"));
    E_CHECK_EQ_INT((int)nw_le32(T_OBJ + T_SIZE + NW_FS_CACHE_CRC), 0x12345678);
}

E_TEST(last_record_is_resized_where_it_is)
{
    nw_store s;
    char back[32];
    t_make();
    t_add("a.py", "\001x=1");
    t_add(T_SAVE, "Saaaaaaaaaa");
    E_CHECK(nw_bind(&s, T_OBJ, T_SIZE));
    E_CHECK(nw_store_write(&s, T_SAVE, "Sbb", 4u));   /* shorter */
    E_CHECK_EQ_INT(t_count(), 2);
    E_CHECK_EQ_INT(nw_store_read(&s, T_SAVE, back, sizeof(back)), 4);
    E_CHECK(nw_store_write(&s, T_SAVE, "Scccccccccccccccc", 18u));   /* longer */
    E_CHECK_EQ_INT(t_count(), 2);
    E_CHECK_EQ_INT(nw_store_read(&s, T_SAVE, back, sizeof(back)), 18);
    E_CHECK(strcmp(back + 1, "cccccccccccccccc") == 0);
    E_CHECK(strcmp(t_value("a.py"), "\001x=1") == 0);
}

E_TEST(moving_others_clears_epsilons_cache)
{
    nw_store s;
    char back[32];
    t_make();
    t_add("a.py", "\001x=1");
    t_add(T_SAVE, "Saaaa");
    t_add("b.py", "\001y=2");
    t_add("c.func", "f");
    E_CHECK(nw_bind(&s, T_OBJ, T_SIZE));
    E_CHECK(nw_store_write(&s, T_SAVE, "Sbbbbbbbb", 10u));
    E_CHECK_EQ_INT(t_count(), 4);
    E_CHECK(strcmp(t_value("a.py"), "\001x=1") == 0);
    E_CHECK(strcmp(t_value("b.py"), "\001y=2") == 0);
    E_CHECK(strcmp(t_value("c.func"), "f") == 0);
    E_CHECK_EQ_INT(nw_store_read(&s, T_SAVE, back, sizeof(back)), 10);
    E_CHECK_EQ_INT((int)nw_le32(T_OBJ + T_SIZE + NW_FS_CACHE_CRC), 0);
    E_CHECK_EQ_INT((int)nw_le32(T_OBJ + T_SIZE + NW_FS_CACHE_POINTER), 0);
    /* Now last: a second write of another size moves nothing. */
    E_CHECK(nw_store_write(&s, T_SAVE, "Sb", 3u));
    E_CHECK_EQ_INT(t_count(), 4);
}

E_TEST(refuses_without_the_cache_or_the_room)
{
    nw_store s;
    static uint32_t before[sizeof(t_words) / 4u];
    char big[T_SIZE];
    t_make();
    t_add(T_SAVE, "Saaaa");
    t_add("b.py", "\001y=2");
    nw_put32(T_OBJ + T_SIZE + NW_FS_ACCESSIBLE, 0);   /* the layout is not the one expected */
    E_CHECK(nw_bind(&s, T_OBJ, T_SIZE));
    memcpy(before, t_words, sizeof(t_words));
    E_CHECK(!nw_store_write(&s, T_SAVE, "Sbbbbbb", 8u));
    E_CHECK(memcmp(before, t_words, sizeof(t_words)) == 0);
    /* Same size: still fine without the cache. */
    E_CHECK(nw_store_write(&s, T_SAVE, "Scccc", 6u));
    /* No room for a new record. */
    memset(big, 'x', sizeof(big));
    memcpy(before, t_words, sizeof(t_words));
    E_CHECK(!nw_store_write(&s, "other.py", big, T_SIZE - 40u));
    E_CHECK(memcmp(before, t_words, sizeof(t_words)) == 0);
}

E_TEST(refuses_a_broken_storage)
{
    nw_store s;
    char back[8];
    t_make();
    t_add("a.py", "\001x=1");
    nw_put16(T_BUF, T_SIZE + 10u);   /* runs past the end */
    E_CHECK(nw_bind(&s, T_OBJ, T_SIZE));
    E_CHECK(!nw_store_write(&s, T_SAVE, "Sa", 3u));
    E_CHECK_EQ_INT(nw_store_read(&s, T_SAVE, back, sizeof(back)), -1);
}
