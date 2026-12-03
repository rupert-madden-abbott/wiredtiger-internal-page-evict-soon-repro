/*
 * An internal page marked "evict soon" while every child is deleted, then refilled before it is evicted, keeps the
 * mark. Every later search that releases it tries a forced eviction, which fails because it has children in memory.
 *
 * With "no-insert" as the second argument, nothing is inserted: the searches alone bring deleted children back into
 * memory, with the same effect.
 *
 * Exits 1 if the bug reproduces: at least one failed forced eviction for every two searches.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wiredtiger.h>

/* Versions before MongoDB 8.3, such as 8.0, prefix these statistics with CACHE_. */
#ifndef WT_STAT_CONN_EVICTION_FORCE_FAIL
#define WT_STAT_CONN_EVICTION_FORCE_FAIL WT_STAT_CONN_CACHE_EVICTION_FORCE_FAIL
#define WT_STAT_CONN_EVICTION_FAIL_ACTIVE_CHILDREN_ON_AN_INTERNAL_PAGE \
    WT_STAT_CONN_CACHE_EVICTION_FAIL_ACTIVE_CHILDREN_ON_AN_INTERNAL_PAGE
#endif

#define CHECK(call)                                                                                    \
    do {                                                                                               \
        int ret_ = (call);                                                                             \
        if (ret_ != 0) {                                                                               \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call, wiredtiger_strerror(ret_)); \
            exit(2);                                                                                   \
        }                                                                                              \
    } while (0)

#define TABLE "table:a"
#define CONN_CONFIG "create,cache_size=1GB,statistics=(fast)"
#define TABLE_CONFIG "key_format=q,value_format=S,internal_page_max=4KB,leaf_page_max=32KB"

static const int64_t ROWS = 200000;
static const int64_t SEARCHES = 100000;
static const int64_t STEP = 100; /* one new key per ~leaf page in the truncated range */

static int64_t
stat_get(WT_SESSION *session, int key)
{
    WT_CURSOR *c;
    const char *desc, *pvalue;
    int64_t value;

    CHECK(session->open_cursor(session, "statistics:", NULL, NULL, &c));
    c->set_key(c, key);
    CHECK(c->search(c));
    CHECK(c->get_value(c, &desc, &pvalue, &value));
    CHECK(c->close(c));
    return (value);
}

int
main(int argc, char *argv[])
{
    WT_CONNECTION *conn;
    WT_CURSOR *c, *start, *stop;
    WT_SESSION *session;
    int64_t active0, active1, force0, force1, i, k;
    int insert, ret;
    char value[501];
    const char *home;

    home = argc > 1 ? argv[1] : "WT_HOME";
    insert = !(argc > 2 && strcmp(argv[2], "no-insert") == 0);
    memset(value, 'x', sizeof(value) - 1);
    value[sizeof(value) - 1] = '\0';

    /* Fill the table with even keys, checkpoint and reopen, so every page below the root is on disk. */
    CHECK(wiredtiger_open(home, NULL, CONN_CONFIG, &conn));
    CHECK(conn->open_session(conn, NULL, NULL, &session));
    CHECK(session->create(session, TABLE, TABLE_CONFIG));
    CHECK(session->open_cursor(session, TABLE, NULL, NULL, &c));
    for (k = 1; k <= ROWS; ++k) {
        c->set_key(c, 2 * k);
        c->set_value(c, value);
        CHECK(c->insert(c));
    }
    CHECK(c->close(c));
    CHECK(session->checkpoint(session, NULL));
    CHECK(conn->close(conn, NULL));
    CHECK(wiredtiger_open(home, NULL, CONN_CONFIG, &conn));
    CHECK(conn->open_session(conn, NULL, NULL, &session));

    /*
     * Truncate the middle of the table. Leaf pages wholly in the range are deleted without being read, so internal
     * pages wholly in the range end up with every child deleted, and the truncate's tree walk marks them evict-soon as
     * it ascends from each.
     */
    CHECK(session->open_cursor(session, TABLE, NULL, NULL, &start));
    CHECK(session->open_cursor(session, TABLE, NULL, NULL, &stop));
    start->set_key(start, 2 * (ROWS / 10));
    stop->set_key(stop, 2 * (ROWS - ROWS / 10));
    CHECK(session->truncate(session, NULL, start, stop, NULL));
    CHECK(start->close(start));
    CHECK(stop->close(stop));

    /*
     * Insert odd keys into the truncated range. The first insert under each marked internal page instantiates a
     * deleted child, then releases the internal page, whose forced eviction fails because that child is in memory.
     */
    if (insert) {
        CHECK(session->open_cursor(session, TABLE, NULL, NULL, &c));
        for (k = ROWS / 5; k < 2 * ROWS - ROWS / 5; k += STEP) {
            c->set_key(c, k + 1);
            c->set_value(c, value);
            CHECK(c->insert(c));
        }
        CHECK(c->close(c));
    }

    /* Search the range: every release of a marked internal page tries a forced eviction, which fails. */
    force0 = stat_get(session, WT_STAT_CONN_EVICTION_FORCE_FAIL);
    active0 = stat_get(session, WT_STAT_CONN_EVICTION_FAIL_ACTIVE_CHILDREN_ON_AN_INTERNAL_PAGE);
    CHECK(session->open_cursor(session, TABLE, NULL, NULL, &c));
    for (i = 0; i < SEARCHES; ++i) {
        k = ROWS / 5 + STEP * ((i * 7919) % ((2 * ROWS - 2 * (ROWS / 5)) / STEP));
        c->set_key(c, k + 1);
        ret = c->search(c);
        if (ret != WT_NOTFOUND || insert)
            CHECK(ret);
        CHECK(c->reset(c));
    }
    CHECK(c->close(c));
    force1 = stat_get(session, WT_STAT_CONN_EVICTION_FORCE_FAIL);
    active1 = stat_get(session, WT_STAT_CONN_EVICTION_FAIL_ACTIVE_CHILDREN_ON_AN_INTERNAL_PAGE);

    printf("searches: %" PRId64 "\n", SEARCHES);
    printf("forced evictions failed: %" PRId64 "\n", force1 - force0);
    printf("evictions failed, active children on an internal page: %" PRId64 "\n", active1 - active0);
    CHECK(conn->close(conn, NULL));
    return (force1 - force0 >= SEARCHES / 2 ? 1 : 0);
}
