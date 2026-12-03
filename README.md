# An internal page marked evict-soon keeps the mark once a child is back in memory, so every search through it fails a forced eviction

When a tree walk finds every child of an internal page deleted, `__tree_walk_internal` (`src/btree/bt_walk.c`) marks the
page for eviction with `__wt_evict_page_soon`. If inserts or searches bring a child back into memory before the page is
evicted, the page keeps the mark: `__wti_evict_read_gen_bump` skips pages marked evict-soon, and nothing else clears it.
From then on, every operation that releases the page (`__wt_page_release` → `__wt_evict_page_soon_check` →
`__wt_page_release_evict`) tries a forced eviction, which `__evict_child_check` fails with `EBUSY` because the page has
active children. Nothing backs off forced eviction on release, so a search fails a forced eviction every time it passes
through the page, until all of the page's children leave memory or the table is closed.

In an application, the page was the root's only child, after a collection was emptied and refilled, and a replica
set member failed up to 66,000 forced evictions a second, slowing every operation on the table.

## Run

Needs Docker. Builds WiredTiger `develop` and runs the program:

```
docker build -t wt-evict-soon-repro . && docker run --rm wt-evict-soon-repro
```

Add `--build-arg WT_REF=<commit>` to `docker build` for another version. Add `no-insert` to `docker run` to skip
step 3: the searches alone bring deleted leaves back into memory, with the same effect.

`evict_soon_stuck.c`:

1. Fills a table of 200,000 rows, checkpoints and reopens it, so every page below the root is on disk.
2. Truncates the middle 80% of keys. The truncate deletes on-disk leaf pages without reading them, so its walk finds
   internal pages whose children are all deleted, and marks them evict-soon.
3. Inserts one new key per leaf page into the truncated range, before the marked pages are evicted.
4. Runs 100,000 searches in that range, and prints the forced eviction failures they cause. It exits 1 if there is at
   least one failure for every two searches.

## Expected

The searches cause no failed forced evictions, and the program exits 0.

## Actual

About 91% of searches fail a forced eviction, all because of active children on an internal page, and the program
exits 1:

```
searches: 100000
forced evictions failed: 91468
evictions failed, active children on an internal page: 91468
```

The other searches land under an internal page that the truncate covered only in part, which isn't marked.

With `no-insert`:

```
searches: 100000
forced evictions failed: 91468
evictions failed, active children on an internal page: 91468
```

## Versions

Reproduces on the WiredTiger in the latest patch release of each MongoDB line tested, and on `develop`:

| MongoDB                    | WiredTiger commit                          | Failed forced evictions (default / `no-insert`) |
|----------------------------|--------------------------------------------|-------------------------------------------------|
| 9.0.8                      | `0e87e9f8b7baffe01b2c027ab03983c112e112c7` | 91,436 / 91,405                                 |
| 8.3.17                     | `267448c4e73b4d2b1d584a81d02bd07ef9e1a0df` | 91,405 / 91,405                                 |
| 8.0.38                     | `8fe336e146fabe835221d54814cc96d2df96262f` | 91,405 / 91,405                                 |
| `develop`, 7 December 2026 | `f1aee431db5b06e57e305459612172c5152c595e` | 91,468 / 91,468                                 |

Built with gcc 13 on Ubuntu 24.04, with `ENABLE_STRICT=0`, as gcc 13 reports a false array-bounds warning in
`intpack_inline.h`.
