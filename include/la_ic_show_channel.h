/* LA_IndoorCulling change channel, ABI 1 - public header (MIT, see LICENSE). Plain C, no other headers needed
 * besides <stdint.h> (and <windows.h> only for the optional GetModuleHandle lookup below).
 *
 * LA_IndoorCulling hides and shows objects by switching their "show visual" bit (zCVob +0x104 bit 0). Every switch the
 * plugin makes is also published here, so that another module in the same process (a renderer replacement, a tool)
 * can follow the changes without reading the bit of every object every frame.
 *
 * Finding the channel (32-bit, same process):
 *     HMODULE m = GetModuleHandleA("LA_IndoorCulling.dll");
 *     LA_IC_GetShowChannelFn get = m ? (LA_IC_GetShowChannelFn)GetProcAddress(m, LA_IC_EXPORT_NAME) : NULL;
 *     const LA_IC_ShowChannel* ch = get ? get(LA_IC_ABI) : NULL;   // NULL: plugin missing or ABI not supported
 * The pointer stays valid until the process ends (the DLL pins itself and is never unloaded).
 *
 * Rules for readers:
 *  - Check magic, abi, size and capacity once. Use the channel only while (state & LA_IC_STATE_ACTIVE) is set.
 *  - The entries are hints, not facts. An address is the object the plugin wrote to at that time. Check it against
 *    your own list of objects before you touch it. Other code (scripts, other plugins) changes the same bit without
 *    publishing anything, so keep your own slow full check.
 *  - When the generation changes, every address published before may be gone. Do a full resync, then continue from
 *    the current writeCount.
 *  - LA_IC_Poll below implements the reading protocol and may be copied.
 *
 * Writer protocol (one writer, the game thread): store ring[writeCount & (capacity - 1)], then increment writeCount
 * with a full barrier (InterlockedIncrement). Before the plugin drops the objects it holds, it increments generation.
 */
#ifndef LA_IC_SHOW_CHANNEL_H
#define LA_IC_SHOW_CHANNEL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LA_IC_MAGIC 0x4349414Cu /* "LAIC" in memory */
#define LA_IC_ABI 1u
#define LA_IC_CAPACITY 8192u /* entries, power of two */
#define LA_IC_EXPORT_NAME "LA_IndoorCulling_GetShowChannel"

#define LA_IC_STATE_ACTIVE 0x1u /* the plugin runs and publishes every bit it writes */
#define LA_IC_STATE_DRYRUN 0x2u /* DryRun=1: the plugin writes nothing, so nothing is published */

typedef struct LA_IC_ShowEntry {
    uint32_t vob;  /* address of the object (zCVob*) */
    uint32_t show; /* bit 0 = the value the plugin wrote to the show-visual bit; other bits 0 (reserved) */
} LA_IC_ShowEntry;

typedef struct LA_IC_ShowChannel {
    uint32_t magic;               /* +0x00 LA_IC_MAGIC */
    uint32_t abi;                 /* +0x04 LA_IC_ABI; a new major layout gets a new number */
    uint32_t size;                /* +0x08 sizeof(LA_IC_ShowChannel) */
    uint32_t capacity;            /* +0x0C number of ring entries (power of two) */
    volatile uint32_t state;      /* +0x10 LA_IC_STATE_* */
    volatile uint32_t generation; /* +0x14 changes whenever earlier addresses may have become invalid */
    volatile uint32_t writeCount; /* +0x18 entries published so far (wraps at 2^32) */
    volatile uint32_t frame;      /* +0x1C the plugin's frame counter at the last publish */
    uint32_t reserved[8];         /* +0x20 0 */
    LA_IC_ShowEntry ring[LA_IC_CAPACITY]; /* +0x40 */
} LA_IC_ShowChannel;

typedef const LA_IC_ShowChannel*(__cdecl* LA_IC_GetShowChannelFn)(uint32_t abi);

/* reader position; start with LA_IC_CursorInit */
typedef struct LA_IC_Cursor {
    uint32_t generation;
    uint32_t next; /* next writeCount value to read */
} LA_IC_Cursor;

enum LA_IC_PollResult {
    LA_IC_POLL_OK = 0,       /* *count new entries in out[] (0 = nothing new); call again if *count == maxOut */
    LA_IC_POLL_RESYNC = 1,   /* missed or invalidated entries: do a full check, the cursor now points to the present */
    LA_IC_POLL_INACTIVE = 2, /* channel off (plugin inactive, fail-safe, unloaded): do not rely on it */
    LA_IC_POLL_BAD = 3       /* NULL or wrong layout */
};

static __inline int LA_IC_Valid(const LA_IC_ShowChannel* ch) {
    return ch && ch->magic == LA_IC_MAGIC && ch->abi == LA_IC_ABI && ch->size == sizeof(LA_IC_ShowChannel) &&
           ch->capacity == LA_IC_CAPACITY;
}

/* Starts at the present. The caller does a full check of its own right after this (nothing before it is replayed). */
static __inline void LA_IC_CursorInit(const LA_IC_ShowChannel* ch, LA_IC_Cursor* cur) {
    cur->generation = ch->generation;
    cur->next = ch->writeCount;
}

/* Copies at most maxOut new entries to out[]. Safe from any thread. A reader may fall at most capacity - 1 entries
 * behind (the slot of entry k is reused while entry k + capacity is being written); further behind = RESYNC. Depends on x86 load ordering: volatile loads are
 * not reordered with each other on x86 and MSVC does not reorder volatile accesses at compile time. */
static __inline int LA_IC_Poll(const LA_IC_ShowChannel* ch, LA_IC_Cursor* cur, LA_IC_ShowEntry* out, uint32_t maxOut,
                               uint32_t* count) {
    uint32_t gen, written, n, i, written2;
    *count = 0;
    if (!LA_IC_Valid(ch)) return LA_IC_POLL_BAD;
    gen = ch->generation;
    if (!(ch->state & LA_IC_STATE_ACTIVE)) {
        cur->generation = gen;
        cur->next = ch->writeCount;
        return LA_IC_POLL_INACTIVE;
    }
    written = ch->writeCount;
    if (gen != cur->generation || written - cur->next >= LA_IC_CAPACITY) {
        cur->generation = gen;
        cur->next = written;
        return LA_IC_POLL_RESYNC;
    }
    n = written - cur->next;
    if (n > maxOut) n = maxOut;
    for (i = 0; i < n; ++i) {
        const volatile LA_IC_ShowEntry* e = &ch->ring[(cur->next + i) & (LA_IC_CAPACITY - 1u)];
        out[i].vob = e->vob;
        out[i].show = e->show;
    }
    /* the writer stores entry k while writeCount == k: our oldest copied entry (cur->next) was safe only if the
     * writer has not reached cur->next + capacity yet */
    written2 = ch->writeCount;
    if (written2 - cur->next >= LA_IC_CAPACITY || ch->generation != gen) {
        cur->generation = ch->generation;
        cur->next = ch->writeCount;
        return LA_IC_POLL_RESYNC;
    }
    cur->next += n;
    *count = n;
    return LA_IC_POLL_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* LA_IC_SHOW_CHANNEL_H */
