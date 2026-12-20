#include "runtime/brute.h"

#include "runtime/observation.h"
#include "runtime/scalar.h"
#include "runtime/savestate.h"
#include "runtime/context.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(MSL_CORE_NATIVE) && !defined(MSL_CORE_WASM) && \
    (defined(__linux__) || defined(__APPLE__))

#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#if defined(__AES__)
#include <immintrin.h>
#elif defined(__ARM_FEATURE_AES) || defined(__ARM_FEATURE_CRYPTO)
#define BRUTE_ARM_AES 1
#endif
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

// Take-back without copying the match: its memory is write-protected, the
// first write to a page faults, and the handler keeps the page's content from
// before that write and lets the write through. A page that never faulted
// still holds what it held when protection began, so a checkpoint is a copy
// of the written pages alone and a rollback is exact by construction.
//
// Pages are numbered in the order they were first written. A checkpoint taken
// when `n` pages had been written holds pages 0..n; a page written later had,
// at the time of that checkpoint, the content the handler kept.

// The protection granule is the VM page: 16 KiB on Apple Silicon.
#if defined(__APPLE__) && defined(__aarch64__)
#define BRUTE_PAGE_SIZE 16384
#else
#define BRUTE_PAGE_SIZE 4096
#endif

enum {
    BRUTE_PAGE = BRUTE_PAGE_SIZE,
    BRUTE_REGISTRY = 256,
    BRUTE_LEVEL_UNSET = UINT32_MAX,
    BRUTE_TABLE_WAYS = 4,
    BRUTE_NO_WIN = 0xFFF,
    BRUTE_SCAN_FRAMES = 3,
    BRUTE_BUSY_WAYS = 4,
};

typedef struct BruteSpan {
    uint8_t* base;
    uint32_t pages;
    uint32_t first_unit;
} BruteSpan;

// The bytes of a region outside its whole pages share those pages with other
// owners, so they stay unprotected and every checkpoint copies them.
typedef struct BruteFragment {
    uint8_t* base;
    uint32_t size;
} BruteFragment;

typedef struct BruteEntry {
    uint64_t lock; // key ^ data: a torn or foreign entry fails the check
    uint64_t data; // win:12 | safe:12 | cost:6 | check:32
} BruteEntry;

// A position on the way down that is shared with other processes.
typedef struct BrutePath {
    uint64_t key[2];
    uint64_t move[2]; // the move in hand there, as a table key
    int frames;       // 0: not shared
} BrutePath;

typedef struct BruteRecord {
    uint32_t tries;
    uint32_t wins;
    uint64_t positions; // spent on the tries
} BruteRecord;

struct MslCoreBrute {
    MslCoreMatch* match;
    BruteSpan spans[2];
    uint32_t span_count;
    BruteFragment fragments[4];
    uint32_t fragment_count;
    uint32_t fragment_bytes;
    uint32_t unit_count;
    uint8_t* written; // by unit
    uint8_t** dirty;  // page addresses, in the order they were first written
    volatile uint32_t dirty_count;
    uint8_t* original; // dirty[i]'s content before its first write
    uint64_t (*original_hash)[2];
    uint8_t* levels;
    size_t level_stride;
    uint32_t level_count;
    uint32_t* level_dirty;
    int registry_slot;
    int opened;

    MslBruteRules rules;
    int has_rules;
    double base_percent[2];
    int base_stocks[2];
    uint64_t salt;
    BruteEntry* table;
    uint64_t table_mask; // of buckets
    int exact;
    // Lines being searched right now, by any process that shares the table
    // (ABDADA): one that finds a line taken looks at the others first.
    uint64_t* busy;
    uint64_t busy_mask; // of buckets
    const volatile uint64_t* stop; // nonzero: every search gives up
    BrutePath* path;     // by level
    uint32_t root_level; // of the search under way
    uint32_t cut;        // the level a pointless search is giving up to
    int cut_value;       // the answer found there, or -1: its move is refuted
    int failed;
    MslBruteStats stats;
    // Move ordering, by question asked: how often a move held, how often an
    // answer refuted any move, and how often it refuted this particular one.
    BruteRecord held[2][MSL_BRUTE_MAX_MOVES];
    BruteRecord refuted[2][MSL_BRUTE_MAX_MOVES];
    BruteRecord countered[2][MSL_BRUTE_MAX_MOVES][MSL_BRUTE_MAX_MOVES];
};

static MslCoreBrute* volatile registry[BRUTE_REGISTRY];
static pthread_mutex_t registry_mutex = PTHREAD_MUTEX_INITIALIZER;
// A write to a read-only page raises SIGSEGV on Linux and SIGBUS on macOS.
#if defined(__APPLE__)
#define BRUTE_SIGNAL_COUNT 2
static const int brute_signals[BRUTE_SIGNAL_COUNT] = { SIGSEGV, SIGBUS };
#else
#define BRUTE_SIGNAL_COUNT 1
static const int brute_signals[BRUTE_SIGNAL_COUNT] = { SIGSEGV };
#endif
static struct sigaction previous_actions[BRUTE_SIGNAL_COUNT];
static int previous_action_saved;

// --- hashing

static inline uint64_t mix64(uint64_t a, uint64_t b)
{
    __uint128_t product = (__uint128_t) a * b;
    return (uint64_t) product ^ (uint64_t) (product >> 64);
}

// `size` is a multiple of 64.
static void hash_blocks(const uint8_t* bytes, size_t size, uint64_t tweak,
                       uint64_t out[2])
{
#if defined(__AES__)
    __m128i s0 = _mm_set_epi64x((long long) tweak, 0x243F6A8885A308D3LL);
    __m128i s1 = _mm_set_epi64x(0x13198A2E03707344LL, (long long) tweak);
    __m128i s2 = _mm_set_epi64x((long long) ~tweak, 0xA4093822299F31D0LL);
    __m128i s3 = _mm_set_epi64x(0x082EFA98EC4E6C89LL, (long long) ~tweak);
    const __m128i k = _mm_set_epi64x(0x452821E638D01377LL, 0xBE5466CF34E90C6CLL);
    size_t i;
    for (i = 0; i < size; i += 64) {
        s0 = _mm_aesenc_si128(s0, _mm_loadu_si128((const void*) (bytes + i)));
        s1 = _mm_aesenc_si128(s1, _mm_loadu_si128((const void*) (bytes + i + 16)));
        s2 = _mm_aesenc_si128(s2, _mm_loadu_si128((const void*) (bytes + i + 32)));
        s3 = _mm_aesenc_si128(s3, _mm_loadu_si128((const void*) (bytes + i + 48)));
    }
    s0 = _mm_aesenc_si128(s0, s1);
    s2 = _mm_aesenc_si128(s2, s3);
    s0 = _mm_aesenc_si128(s0, s2);
    s0 = _mm_aesenc_si128(s0, k);
    s0 = _mm_aesenc_si128(s0, k);
    s0 = _mm_aesenc_si128(s0, k);
    _mm_storeu_si128((void*) out, s0);
#elif defined(BRUTE_ARM_AES)
    // ARM's AES round over 16 independent lanes, which keeps the AES units
    // busy (4 lanes run at a third of the speed): aese+aesmc is
    // MixColumns(SubBytes(ShiftRows(s ^ 0))), and the block is folded in after,
    // which is what x86's aesenc(s, block) computes. A tail of 64-byte blocks
    // goes into the first four lanes.
    const uint8x16_t zero = vdupq_n_u8(0);
    uint64x2_t tk = { 0xBE5466CF34E90C6CULL, 0x452821E638D01377ULL };
    const uint8x16_t k = vreinterpretq_u8_u64(tk);
    uint8x16_t s[16];
    size_t i = 0;
    int j;
#define BRUTE_AESENC(state, b) \
    veorq_u8(vaesmcq_u8(vaeseq_u8((state), zero)), (b))
    for (j = 0; j < 16; ++j) {
        uint64x2_t t = { tweak + (uint64_t) j * 0x9E3779B97F4A7C15ULL,
                         ~tweak ^ ((uint64_t) j * 0x243F6A8885A308D3ULL) };
        s[j] = vreinterpretq_u8_u64(t);
    }
    for (; i + 256 <= size; i += 256) {
        s[0] = BRUTE_AESENC(s[0], vld1q_u8(bytes + i));
        s[1] = BRUTE_AESENC(s[1], vld1q_u8(bytes + i + 16));
        s[2] = BRUTE_AESENC(s[2], vld1q_u8(bytes + i + 32));
        s[3] = BRUTE_AESENC(s[3], vld1q_u8(bytes + i + 48));
        s[4] = BRUTE_AESENC(s[4], vld1q_u8(bytes + i + 64));
        s[5] = BRUTE_AESENC(s[5], vld1q_u8(bytes + i + 80));
        s[6] = BRUTE_AESENC(s[6], vld1q_u8(bytes + i + 96));
        s[7] = BRUTE_AESENC(s[7], vld1q_u8(bytes + i + 112));
        s[8] = BRUTE_AESENC(s[8], vld1q_u8(bytes + i + 128));
        s[9] = BRUTE_AESENC(s[9], vld1q_u8(bytes + i + 144));
        s[10] = BRUTE_AESENC(s[10], vld1q_u8(bytes + i + 160));
        s[11] = BRUTE_AESENC(s[11], vld1q_u8(bytes + i + 176));
        s[12] = BRUTE_AESENC(s[12], vld1q_u8(bytes + i + 192));
        s[13] = BRUTE_AESENC(s[13], vld1q_u8(bytes + i + 208));
        s[14] = BRUTE_AESENC(s[14], vld1q_u8(bytes + i + 224));
        s[15] = BRUTE_AESENC(s[15], vld1q_u8(bytes + i + 240));
    }
    for (; i < size; i += 64) {
        s[0] = BRUTE_AESENC(s[0], vld1q_u8(bytes + i));
        s[1] = BRUTE_AESENC(s[1], vld1q_u8(bytes + i + 16));
        s[2] = BRUTE_AESENC(s[2], vld1q_u8(bytes + i + 32));
        s[3] = BRUTE_AESENC(s[3], vld1q_u8(bytes + i + 48));
    }
    for (j = 0; j < 8; ++j) {
        s[j] = BRUTE_AESENC(s[j], s[j + 8]);
    }
    for (j = 0; j < 4; ++j) {
        s[j] = BRUTE_AESENC(s[j], s[j + 4]);
    }
    s[0] = BRUTE_AESENC(s[0], s[1]);
    s[2] = BRUTE_AESENC(s[2], s[3]);
    s[0] = BRUTE_AESENC(s[0], s[2]);
    s[0] = BRUTE_AESENC(s[0], k);
    s[0] = BRUTE_AESENC(s[0], k);
    s[0] = BRUTE_AESENC(s[0], k);
#undef BRUTE_AESENC
    vst1q_u8((uint8_t*) out, s[0]);
#else
    uint64_t a = tweak ^ 0x243F6A8885A308D3ULL;
    uint64_t b = ~tweak ^ 0x13198A2E03707344ULL;
    size_t i;
    for (i = 0; i < size; i += 16) {
        uint64_t x;
        uint64_t y;
        memcpy(&x, bytes + i, 8);
        memcpy(&y, bytes + i + 8, 8);
        a = mix64(a ^ x, 0xA4093822299F31D0ULL ^ y);
        b = mix64(b ^ y, 0x082EFA98EC4E6C89ULL ^ x) + a;
    }
    out[0] = mix64(a, 0x452821E638D01377ULL ^ b);
    out[1] = mix64(b, 0xBE5466CF34E90C6CULL ^ a);
#endif
}

static void hash_bytes(const uint8_t* bytes, size_t size, uint64_t tweak,
                       uint64_t out[2])
{
    size_t whole = size & ~(size_t) 63;
    uint8_t tail[64] = { 0 };
    uint64_t part[2];
    hash_blocks(bytes, whole, tweak, out);
    if (whole != size) {
        memcpy(tail, bytes + whole, size - whole);
        hash_blocks(tail, sizeof(tail), ~tweak + size, part);
        out[0] ^= part[0];
        out[1] ^= part[1];
    }
}

// --- write protection

static void brute_fault(int signal_number, siginfo_t* info, void* context)
{
    uint8_t* address = (uint8_t*) info->si_addr;
    int slot;
    for (slot = 0; slot < BRUTE_REGISTRY; ++slot) {
        MslCoreBrute* brute = registry[slot];
        uint32_t s;
        if (brute == NULL) {
            continue;
        }
        for (s = 0; s < brute->span_count; ++s) {
            const BruteSpan* span = &brute->spans[s];
            size_t offset = (size_t) (address - span->base);
            if (address >= span->base &&
                offset < (size_t) span->pages * BRUTE_PAGE)
            {
                uint32_t page = (uint32_t) (offset / BRUTE_PAGE);
                uint32_t unit = span->first_unit + page;
                uint8_t* start = span->base + (size_t) page * BRUTE_PAGE;
                uint32_t index = brute->dirty_count;
                if (brute->written[unit]) {
                    return;
                }
                brute->written[unit] = 1;
                brute->dirty[index] = start;
                memcpy(brute->original + (size_t) index * BRUTE_PAGE, start,
                       BRUTE_PAGE);
                hash_blocks(start, BRUTE_PAGE, (uint64_t) (uintptr_t) start,
                            brute->original_hash[index]);
                brute->dirty_count = index + 1;
                mprotect(start, BRUTE_PAGE, PROT_READ | PROT_WRITE);
                return;
            }
        }
    }
    // Not a protected page: hand the fault to whoever had the signal before.
    {
        const struct sigaction* previous = &previous_actions[0];
        int i;
        for (i = 0; i < BRUTE_SIGNAL_COUNT; ++i) {
            if (brute_signals[i] == signal_number) {
                previous = &previous_actions[i];
            }
        }
        if (previous->sa_flags & SA_SIGINFO) {
            previous->sa_sigaction(signal_number, info, context);
        } else if (previous->sa_handler != SIG_DFL &&
                   previous->sa_handler != SIG_IGN)
        {
            previous->sa_handler(signal_number);
        } else {
            signal(signal_number, SIG_DFL);
        }
    }
}

static void install_handler(void)
{
    struct sigaction action;
    int i;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = brute_fault;
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    pthread_mutex_lock(&registry_mutex);
    for (i = 0; i < BRUTE_SIGNAL_COUNT; ++i) {
        struct sigaction current;
        sigaction(brute_signals[i], NULL, &current);
        if (!(current.sa_flags & SA_SIGINFO) ||
            current.sa_sigaction != brute_fault)
        {
            previous_actions[i] = current;
            previous_action_saved = 1;
            sigaction(brute_signals[i], &action, NULL);
        }
    }
    pthread_mutex_unlock(&registry_mutex);
}

static void protect(MslCoreBrute* brute, int protection)
{
    uint32_t s;
    for (s = 0; s < brute->span_count; ++s) {
        mprotect(brute->spans[s].base,
                 (size_t) brute->spans[s].pages * BRUTE_PAGE, protection);
    }
}

static void add_region(MslCoreBrute* brute, uint8_t* start, size_t size)
{
    uint8_t* end = start + size;
    uint8_t* first =
        (uint8_t*) (((uintptr_t) start + BRUTE_PAGE - 1) & ~(uintptr_t) (BRUTE_PAGE - 1));
    uint8_t* last = (uint8_t*) ((uintptr_t) end & ~(uintptr_t) (BRUTE_PAGE - 1));
    if (first >= last) {
        first = last = end;
    } else {
        BruteSpan* span = &brute->spans[brute->span_count++];
        span->base = first;
        span->pages = (uint32_t) ((size_t) (last - first) / BRUTE_PAGE);
        span->first_unit = brute->unit_count;
        brute->unit_count += span->pages;
    }
    if (first > start) {
        BruteFragment* fragment = &brute->fragments[brute->fragment_count++];
        fragment->base = start;
        fragment->size = (uint32_t) (first - start);
        brute->fragment_bytes += fragment->size;
    }
    if (end > last) {
        BruteFragment* fragment = &brute->fragments[brute->fragment_count++];
        fragment->base = last;
        fragment->size = (uint32_t) (end - last);
        brute->fragment_bytes += fragment->size;
    }
}

static void* map_lazy(size_t bytes)
{
    void* mapping = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return mapping == MAP_FAILED ? NULL : mapping;
}

MslCoreResult msl_core_brute_create(MslCoreBatch* batch, uint32_t match_index,
                                    uint32_t level_count,
                                    MslCoreBrute** out_brute)
{
    MslCoreBrute* brute;
    MslCoreMatch* match;
    uint32_t i;
    int slot;
    if (out_brute == NULL || level_count == 0) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    *out_brute = NULL;
    match = msl_core_batch_match(batch, match_index);
    if (match == NULL) {
        return MSL_CORE_INVALID_STATE;
    }
    brute = calloc(1, sizeof(*brute));
    if (brute == NULL) {
        return MSL_CORE_OUT_OF_MEMORY;
    }
    brute->match = match;
    brute->registry_slot = -1;
    add_region(brute, (uint8_t*) match, sizeof(*match));
    add_region(brute, match->memory.arena, match->memory.capacity);
    brute->fragment_bytes = (brute->fragment_bytes + 63u) & ~63u;
    brute->level_count = level_count;
    brute->level_stride =
        ((size_t) brute->fragment_bytes + (size_t) brute->unit_count * BRUTE_PAGE +
         BRUTE_PAGE - 1) & ~(size_t) (BRUTE_PAGE - 1);
    brute->written = calloc(brute->unit_count, 1);
    brute->dirty = calloc(brute->unit_count, sizeof(*brute->dirty));
    brute->original_hash =
        calloc(brute->unit_count, sizeof(*brute->original_hash));
    brute->level_dirty = malloc(level_count * sizeof(*brute->level_dirty));
    brute->path = calloc(level_count, sizeof(*brute->path));
    brute->original = map_lazy((size_t) brute->unit_count * BRUTE_PAGE);
    brute->levels = map_lazy(brute->level_stride * level_count);
    if (brute->written == NULL || brute->dirty == NULL ||
        brute->original_hash == NULL || brute->level_dirty == NULL ||
        brute->path == NULL ||
        brute->original == NULL || brute->levels == NULL)
    {
        msl_core_brute_destroy(brute);
        return MSL_CORE_OUT_OF_MEMORY;
    }
    for (i = 0; i < level_count; ++i) {
        brute->level_dirty[i] = BRUTE_LEVEL_UNSET;
    }
    install_handler();
    pthread_mutex_lock(&registry_mutex);
    for (slot = 0; slot < BRUTE_REGISTRY; ++slot) {
        if (registry[slot] == NULL) {
            registry[slot] = brute;
            brute->registry_slot = slot;
            break;
        }
    }
    pthread_mutex_unlock(&registry_mutex);
    if (brute->registry_slot < 0) {
        msl_core_brute_destroy(brute);
        return MSL_CORE_OUT_OF_MEMORY;
    }
    protect(brute, PROT_READ);
    *out_brute = brute;
    return MSL_CORE_OK;
}

void msl_core_brute_destroy(MslCoreBrute* brute)
{
    if (brute == NULL) {
        return;
    }
    if (brute->registry_slot >= 0) {
        protect(brute, PROT_READ | PROT_WRITE);
        pthread_mutex_lock(&registry_mutex);
        registry[brute->registry_slot] = NULL;
        pthread_mutex_unlock(&registry_mutex);
    }
    if (brute->original != NULL) {
        munmap(brute->original, (size_t) brute->unit_count * BRUTE_PAGE);
    }
    if (brute->levels != NULL) {
        munmap(brute->levels, brute->level_stride * brute->level_count);
    }
    free(brute->written);
    free(brute->dirty);
    free(brute->original_hash);
    free(brute->level_dirty);
    free(brute->path);
    free(brute);
}

// Lifts the write protection so the environment can be overwritten in bulk
// (a copy or a restore); msl_core_brute_reset puts it back.
MslCoreResult msl_core_brute_open(MslCoreBrute* brute)
{
    if (brute == NULL) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    protect(brute, PROT_READ | PROT_WRITE);
    brute->opened = 1;
    return MSL_CORE_OK;
}

MslCoreResult msl_core_brute_reset(MslCoreBrute* brute)
{
    uint32_t i;
    if (brute == NULL) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    install_handler();
    protect(brute, PROT_READ);
    brute->opened = 0;
    memset(brute->written, 0, brute->unit_count);
    brute->dirty_count = 0;
    for (i = 0; i < brute->level_count; ++i) {
        brute->level_dirty[i] = BRUTE_LEVEL_UNSET;
    }
    return MSL_CORE_OK;
}

static inline uint8_t* level_buffer(const MslCoreBrute* brute, uint32_t level)
{
    return brute->levels + brute->level_stride * level;
}

static inline void checkpoint(MslCoreBrute* brute, uint32_t level)
{
    uint8_t* buffer = level_buffer(brute, level);
    uint32_t count = brute->dirty_count;
    uint32_t i;
    for (i = 0; i < brute->fragment_count; ++i) {
        memcpy(buffer, brute->fragments[i].base, brute->fragments[i].size);
        buffer += brute->fragments[i].size;
    }
    buffer = level_buffer(brute, level) + brute->fragment_bytes;
    for (i = 0; i < count; ++i) {
        memcpy(buffer + (size_t) i * BRUTE_PAGE, brute->dirty[i], BRUTE_PAGE);
    }
    brute->level_dirty[level] = count;
}

static inline void rollback(MslCoreBrute* brute, uint32_t level)
{
    const uint8_t* buffer = level_buffer(brute, level);
    uint32_t saved = brute->level_dirty[level];
    uint32_t count = brute->dirty_count;
    uint32_t i;
    for (i = 0; i < brute->fragment_count; ++i) {
        memcpy(brute->fragments[i].base, buffer, brute->fragments[i].size);
        buffer += brute->fragments[i].size;
    }
    buffer = level_buffer(brute, level) + brute->fragment_bytes;
    for (i = 0; i < saved; ++i) {
        memcpy(brute->dirty[i], buffer + (size_t) i * BRUTE_PAGE, BRUTE_PAGE);
    }
    for (; i < count; ++i) {
        memcpy(brute->dirty[i], brute->original + (size_t) i * BRUTE_PAGE,
               BRUTE_PAGE);
    }
}

MslCoreResult msl_core_brute_checkpoint(MslCoreBrute* brute, uint32_t level)
{
    if (brute == NULL || level >= brute->level_count) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    checkpoint(brute, level);
    return MSL_CORE_OK;
}

MslCoreResult msl_core_brute_rollback(MslCoreBrute* brute, uint32_t level)
{
    if (brute == NULL || level >= brute->level_count) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    if (brute->level_dirty[level] == BRUTE_LEVEL_UNSET) {
        return MSL_CORE_INVALID_STATE;
    }
    rollback(brute, level);
    return MSL_CORE_OK;
}

// Keep protection on cold pages across a sequence of roots. Only write
// whole or partial pages that have actually changed. Any new writes take
// the normal first-write fault, so the dirty set stays exact across forks.
static void copy_changed(uint8_t* dest, const uint8_t* src, size_t size)
{
    while (size) {
        size_t block = BRUTE_PAGE - ((uintptr_t) dest & (BRUTE_PAGE - 1));
        if (block > size) {
            block = size;
        }
        if (memcmp(dest, src, block) != 0) {
            memcpy(dest, src, block);
        }
        dest += block;
        src += block;
        size -= block;
    }
}

MslCoreResult msl_core_brute_fork(MslCoreBrute* brute,
                                  struct MslCoreMatch* destination,
                                  const struct MslCoreMatch* source)
{
    uint32_t i;
    uint8_t* image;
    if (brute == NULL || destination == NULL || source == NULL ||
        destination != brute->match || destination == source)
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    if (brute->opened) {
        return MSL_CORE_INVALID_STATE;
    }
    // Reuse the space of level zero. A level has room for both the whole
    // pages and their boundary fragments, including the unused arena tail.
    for (i = 0; i < brute->level_count; ++i) {
        brute->level_dirty[i] = BRUTE_LEVEL_UNSET;
    }
    image = level_buffer(brute, 0);
    if (msl_core_match_stage_copy(destination, source, image) != 0) {
        return MSL_CORE_INCOMPATIBLE;
    }
    copy_changed(destination->memory.arena, image + sizeof(*destination),
                 source->memory.used);
    copy_changed((uint8_t*) destination, image, sizeof(*destination));
    msl_core_bind_match(destination);
    brute->has_rules = 0;
    checkpoint(brute, 0);
    return MSL_CORE_OK;
}

// A page that still holds its original content adds nothing, so the hash does
// not depend on which pages happen to have been written so far.
static void state_hash(MslCoreBrute* brute, uint64_t hash[2])
{
    uint64_t part[2];
    uint32_t count = brute->dirty_count;
    uint32_t i;
    hash[0] = 0;
    hash[1] = 0;
    for (i = 0; i < brute->fragment_count; ++i) {
        hash_bytes(brute->fragments[i].base, brute->fragments[i].size,
                   (uint64_t) (uintptr_t) brute->fragments[i].base, part);
        hash[0] ^= part[0];
        hash[1] ^= part[1];
    }
    for (i = 0; i < count; ++i) {
        hash_blocks(brute->dirty[i], BRUTE_PAGE,
                    (uint64_t) (uintptr_t) brute->dirty[i], part);
        hash[0] ^= part[0] ^ brute->original_hash[i][0];
        hash[1] ^= part[1] ^ brute->original_hash[i][1];
    }
}

MslCoreResult msl_core_brute_hash(MslCoreBrute* brute, uint64_t hash[2])
{
    if (brute == NULL || hash == NULL) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    state_hash(brute, hash);
    return MSL_CORE_OK;
}

// --- playing

static inline int step(MslCoreBrute* brute, const MslCoreInput* input)
{
    static const MslCoreStageEvents no_stage_events = { 0 };
    brute->stats.frames += 1;
    if (msl_core_match_step(brute->match, input, brute->match->random_seed,
                            &no_stage_events) != 0)
    {
        brute->failed = 1;
        return -1;
    }
    return 0;
}

static inline void set_pad(MslCoreInputPlayer* out, const MslInputPlayer* in,
                           int toward)
{
    out->buttons = in->buttons;
    out->main_x = (int8_t) (in->main_x * toward);
    out->main_y = in->main_y;
    out->c_x = (int8_t) (in->c_x * toward);
    out->c_y = in->c_y;
    out->l = in->l;
    out->r = in->r;
}

MslCoreResult msl_core_brute_step(MslCoreBrute* brute, const MslInput* input)
{
    MslCoreInput core;
    int player;
    if (brute == NULL || input == NULL) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    memset(&core, 0, sizeof(core));
    for (player = 0; player < MSL_CORE_MAX_PLAYERS; ++player) {
        set_pad(&core.p[player], &input->players[player], 1);
    }
    return step(brute, &core) == 0 ? MSL_CORE_OK : MSL_CORE_INVALID_STATE;
}

#define MOVE_ID(move) ((uint32_t) (move) & 0xFFu)
#define MOVE_FRAME(move) (((uint32_t) (move) >> 8) & 0xFFFFu)
#define MOVE_TOWARD(move) (((uint32_t) (move) >> 24) & 1u ? -1 : 1)
#define MOVE_PACK(id, frame, toward)                                          \
    ((int32_t) ((uint32_t) (id) | (uint32_t) (frame) << 8 |                   \
                ((toward) < 0 ? 1u << 24 : 0u)))

static inline uint32_t move_length(const MslBruteRules* rules, uint32_t id)
{
    return (uint32_t) rules->move_start[id + 1] - rules->move_start[id];
}

static inline int valid_move(const MslCoreBrute* brute, int32_t move)
{
    return move >= 0 && MOVE_ID(move) < brute->rules.move_count &&
           MOVE_FRAME(move) < move_length(&brute->rules, MOVE_ID(move)) &&
           ((uint32_t) move >> 25) == 0;
}

static inline void views(const MslCoreBrute* brute, MslCoreBruteView view[2])
{
    msl_core_match_brute_view(brute->match, 0, &view[0]);
    msl_core_match_brute_view(brute->match, 1, &view[1]);
}

static inline int first_hit(const MslCoreBrute* brute,
                            const MslCoreBruteView view[2])
{
    const uint8_t* caught = brute->rules.caught;
    double hurt1 = (double) view[0].percent - brute->base_percent[0] +
                   100.0 * (brute->base_stocks[0] - (int) view[0].stocks) +
                   (view[0].action_id < MSL_BRUTE_ACTIONS &&
                    caught[view[0].action_id]);
    double hurt2 = (double) view[1].percent - brute->base_percent[1] +
                   100.0 * (brute->base_stocks[1] - (int) view[1].stocks) +
                   (view[1].action_id < MSL_BRUTE_ACTIONS &&
                    caught[view[1].action_id]);
    return hurt1 == 0.0 && hurt2 == 0.0 ? 0 : hurt2 > hurt1 ? 1 : -1;
}

// Both moves run until one of them ends or someone is hit.
static void play(MslCoreBrute* brute, int32_t attacker, int32_t defender,
                 MslBrutePlay* out, MslCoreBruteView view[2])
{
    const MslBruteRules* rules = &brute->rules;
    uint32_t a_id = MOVE_ID(attacker);
    uint32_t d_id = MOVE_ID(defender);
    uint32_t a_frame = MOVE_FRAME(attacker);
    uint32_t d_frame = MOVE_FRAME(defender);
    uint32_t a_left = move_length(rules, a_id) - a_frame;
    uint32_t d_left = move_length(rules, d_id) - d_frame;
    uint32_t frames = a_left < d_left ? a_left : d_left;
    const MslInputPlayer* a_rows = &rules->frames[rules->move_start[a_id] + a_frame];
    const MslInputPlayer* d_rows = &rules->frames[rules->move_start[d_id] + d_frame];
    MslCoreInput input;
    uint32_t used = 0;
    int outcome = 0;
    brute->stats.positions += 1;
    memset(&input, 0, sizeof(input));
    while (used < frames) {
        set_pad(&input.p[0], &a_rows[used], MOVE_TOWARD(attacker));
        set_pad(&input.p[1], &d_rows[used], MOVE_TOWARD(defender));
        used += 1;
        if (step(brute, &input) != 0) {
            break;
        }
        views(brute, view);
        outcome = first_hit(brute, view);
        if (outcome != 0) {
            break;
        }
    }
    out->outcome = outcome;
    out->frames = (int32_t) used;
    out->attacker = used < a_left
                        ? MOVE_PACK(a_id, a_frame + used, MOVE_TOWARD(attacker))
                        : MSL_BRUTE_NO_MOVE;
    out->defender = used < d_left
                        ? MOVE_PACK(d_id, d_frame + used, MOVE_TOWARD(defender))
                        : MSL_BRUTE_NO_MOVE;
}

static inline uint32_t menu_of(const MslBruteRules* rules, uint16_t action)
{
    return rules->action_menu[action < MSL_BRUTE_ACTIONS
                                  ? action
                                  : MSL_BRUTE_ACTIONS - 1];
}

static void options(const MslCoreBrute* brute, const MslCoreBruteView view[2],
                    int32_t attacker, int32_t defender, int32_t attackers[],
                    uint32_t* attacker_count, int32_t defenders[],
                    uint32_t* defender_count)
{
    const MslBruteRules* rules = &brute->rules;
    int toward = view[1].pos_x >= view[0].pos_x ? 1 : -1;
    uint32_t i;
    if (attacker >= 0) {
        attackers[0] = attacker;
        *attacker_count = 1;
    } else {
        uint32_t menu = menu_of(rules, view[0].action_id);
        for (i = 0; i < rules->menu_size[menu]; ++i) {
            attackers[i] = MOVE_PACK(rules->menu_moves[menu][i], 0, toward);
        }
        *attacker_count = rules->menu_size[menu];
    }
    if (defender >= 0) {
        defenders[0] = defender;
        *defender_count = 1;
    } else {
        uint32_t menu = menu_of(rules, view[1].action_id);
        if (rules->defender_menus) {
            menu = rules->defender_menu[view[1].action_id < MSL_BRUTE_ACTIONS
                                            ? view[1].action_id
                                            : MSL_BRUTE_ACTIONS - 1];
        }
        for (i = 0; i < rules->menu_size[menu]; ++i) {
            defenders[i] = MOVE_PACK(rules->menu_moves[menu][i], 0, -toward);
        }
        *defender_count = rules->menu_size[menu];
    }
}

static inline int trapped(const MslCoreBrute* brute,
                          const MslCoreBruteView view[2])
{
    const MslBruteRules* rules = &brute->rules;
    float gap = view[1].pos_x - view[0].pos_x;
    return rules->trap && view[0].action_id < MSL_BRUTE_ACTIONS &&
           view[1].action_id < MSL_BRUTE_ACTIONS &&
           rules->trap_defender[view[1].action_id] &&
           rules->trap_attacker[view[0].action_id] &&
           (gap < 0 ? -gap : gap) <= rules->trap_reach &&
           (!rules->trap_same_y || view[0].pos_y == view[1].pos_y);
}

// --- decided positions
//
// For a key the table keeps the fewest frames in which the position is proven
// good for the attacker (more frames only help him) and the most frames for
// which it is proven good for the defender.

#define ENTRY_WIN(data) ((uint32_t) ((data) & 0xFFFu))
#define ENTRY_SAFE(data) ((uint32_t) (((data) >> 12) & 0xFFFu))
#define ENTRY_COST(data) ((uint32_t) (((data) >> 24) & 0x3Fu))
#define ENTRY_CHECK(data) ((uint32_t) ((data) >> 32))
#define ENTRY_PACK(win, safe, cost, check)                                    \
    ((uint64_t) (win) | (uint64_t) (safe) << 12 | (uint64_t) (cost) << 24 |   \
     (uint64_t) (check) << 32)

static inline BruteEntry* bucket_of(const MslCoreBrute* brute, uint64_t key)
{
    return brute->table + (key & brute->table_mask) * BRUTE_TABLE_WAYS;
}

static inline int table_find(const MslCoreBrute* brute, const uint64_t key[2],
                             uint32_t* win, uint32_t* safe)
{
    const BruteEntry* bucket = bucket_of(brute, key[0]);
    int way;
    for (way = 0; way < BRUTE_TABLE_WAYS; ++way) {
        uint64_t data = bucket[way].data;
        if ((bucket[way].lock ^ data) == key[0] &&
            ENTRY_CHECK(data) == (uint32_t) key[1] && data != 0)
        {
            *win = ENTRY_WIN(data);
            *safe = ENTRY_SAFE(data);
            return 1;
        }
    }
    return 0;
}

static void table_store(MslCoreBrute* brute, const uint64_t key[2], int frames,
                        int for_attacker, uint64_t positions)
{
    BruteEntry* bucket = bucket_of(brute, key[0]);
    uint32_t cost = 0;
    uint32_t win = BRUTE_NO_WIN;
    uint32_t safe = 0;
    int victim = 0;
    int way;
    while (positions > 1 && cost < 63) {
        positions >>= 1;
        cost += 1;
    }
    for (way = 0; way < BRUTE_TABLE_WAYS; ++way) {
        uint64_t data = bucket[way].data;
        if ((bucket[way].lock ^ data) == key[0] &&
            ENTRY_CHECK(data) == (uint32_t) key[1] && data != 0)
        {
            win = ENTRY_WIN(data);
            safe = ENTRY_SAFE(data);
            if (ENTRY_COST(data) > cost) {
                cost = ENTRY_COST(data);
            }
            victim = way;
            break;
        }
        if (data == 0) {
            if (bucket[victim].data != 0) {
                victim = way;
            }
        } else if (bucket[victim].data != 0 &&
                   ENTRY_COST(data) < ENTRY_COST(bucket[victim].data))
        {
            victim = way;
        }
    }
    if (for_attacker) {
        if ((uint32_t) frames < win) {
            win = (uint32_t) frames;
        }
    } else if ((uint32_t) frames > safe) {
        safe = (uint32_t) frames;
    }
    {
        uint64_t data = ENTRY_PACK(win, safe, cost, (uint32_t) key[1]);
        bucket[victim].data = data;
        bucket[victim].lock = key[0] ^ data;
    }
    brute->stats.table_stores += 1;
}

// Whose a position is by the rules alone, with `frames` left and nobody hit:
// 1 the attacker's, 0 the defender's, -1 it has to be played on.
static inline int ruled(const MslCoreBrute* brute,
                        const MslCoreBruteView view[2], int32_t attacker,
                        int32_t defender, int frames)
{
    const MslBruteRules* rules = &brute->rules;
    uint32_t z;
    if (attacker < 0 && defender < 0 && view[0].action_id < MSL_BRUTE_ACTIONS &&
        view[1].action_id < MSL_BRUTE_ACTIONS)
    {
        float gap = view[1].pos_x - view[0].pos_x;
        for (z = 0; z < rules->zone_count; ++z) {
            const MslBruteZone* zone = &rules->zones[z];
            float apart = zone->either_side && gap < 0 ? -gap : gap;
            if (zone->attacker[view[0].action_id] &&
                zone->defender[view[1].action_id] && apart >= zone->gap_min &&
                apart <= zone->gap_max && view[1].pos_x >= zone->x_min &&
                view[1].pos_x <= zone->x_max &&
                (!zone->attacker_frame_max ||
                 view[0].action_frame <= zone->attacker_frame_max) &&
                (!zone->defender_frame_max ||
                 view[1].action_frame <= zone->defender_frame_max) &&
                (!zone->same_y || view[0].pos_y == view[1].pos_y))
            {
                return zone->attacker_wins != 0;
            }
        }
    }
    if (frames <= 0) {
        return rules->timeout_attacker != 0;
    }
    if (attacker < 0 && trapped(brute, view)) {
        return 1;
    }
    return -1;
}

// What the search would answer in the state a joint move led to, when that
// needs no search: 1 or 0, or -1 when it has to be searched.
static inline int settle(const MslCoreBrute* brute, const MslBrutePlay* kid,
                         const MslCoreBruteView view[2], int frames,
                         int attacking)
{
    int whose;
    if (kid->outcome != 0) {
        return (kid->outcome > 0) == attacking;
    }
    whose = ruled(brute, view, kid->attacker, kid->defender,
                  frames - kid->frames);
    return whose < 0 ? -1 : whose == attacking;
}

// The chance a try succeeds per position it costs: trying in falling order of
// this finds a success for the least expected work. An untried move counts as
// an even chance at the cost of one position, so it is tried early.
static inline float record_score(const BruteRecord* record)
{
    return ((float) record->wins + 1.0F) * ((float) record->tries + 1.0F) /
           (((float) record->tries + 2.0F) * ((float) record->positions + 1.0F));
}

static inline void record_add(BruteRecord* record, int won, uint64_t positions)
{
    record->tries += 1;
    record->wins += won != 0;
    record->positions += positions;
}

// Indices of `moves`, best score first; equal scores keep the menu's order.
// `specific` is used for the moves it has seen tried, `general` otherwise.
static inline void order_moves(const int32_t moves[], uint32_t count,
                               const BruteRecord specific[],
                               const BruteRecord general[], uint8_t order[])
{
    float score[MSL_BRUTE_MAX_MENU_MOVES];
    uint32_t i;
    for (i = 0; i < count; ++i) {
        uint32_t id = MOVE_ID(moves[i]);
        float value = record_score(specific != NULL && specific[id].tries != 0
                                       ? &specific[id]
                                       : &general[id]);
        uint32_t j = i;
        while (j > 0 && score[j - 1] < value) {
            score[j] = score[j - 1];
            order[j] = order[j - 1];
            j -= 1;
        }
        score[j] = value;
        order[j] = (uint8_t) i;
    }
}

// 1 or 0 when the table already answers for `key` with `frames` left, else -1.
static inline int decided(const MslCoreBrute* brute, const uint64_t key[2],
                          int frames, int attacking)
{
    uint32_t win;
    uint32_t safe;
    if (table_find(brute, key, &win, &safe)) {
        if ((uint32_t) frames >= win) {
            return attacking;
        }
        if ((uint32_t) frames <= safe) {
            return !attacking;
        }
    }
    return -1;
}

// The busy lines are a hint between processes: a lost or stale mark costs
// repeated work, never a wrong answer, so they are read and written unlocked.
static inline uint64_t busy_line(const uint64_t key[2], int32_t x, int32_t y)
{
    uint64_t line = key[0] ^ mix64((uint64_t) (uint32_t) x << 32 | (uint32_t) y,
                                   0x8CB92BA72F3D8DD7ULL);
    return line != 0 ? line : 1;
}

static inline int busy_find(const MslCoreBrute* brute, uint64_t line)
{
    const uint64_t* bucket =
        brute->busy + (line & brute->busy_mask) * BRUTE_BUSY_WAYS;
    int way;
    for (way = 0; way < BRUTE_BUSY_WAYS; ++way) {
        if (bucket[way] == line) {
            return 1;
        }
    }
    return 0;
}

static inline void busy_set(const MslCoreBrute* brute, uint64_t line,
                            uint64_t from, uint64_t to)
{
    uint64_t* bucket =
        brute->busy + (line & brute->busy_mask) * BRUTE_BUSY_WAYS;
    int way;
    for (way = 0; way < BRUTE_BUSY_WAYS; ++way) {
        if (bucket[way] == from) {
            bucket[way] = to;
            return;
        }
    }
}

static int search(MslCoreBrute* brute, int frames, int32_t attacker,
                  int32_t defender, uint32_t level, int attacking);

// After an answer at a shared position: has another process settled things
// meanwhile? Returns what to return at once, or -1 to go on, with `*refuted`
// set when the move in hand is refuted (by this answer or by another process).
static inline int overtaken(MslCoreBrute* brute, const BrutePath* path,
                            uint32_t level, int attacking, int* refuted)
{
    int known;
    if (brute->failed || brute->cut < level) {
        return 0;
    }
    if (brute->cut == level) {
        brute->cut = BRUTE_LEVEL_UNSET;
        if (brute->cut_value >= 0) {
            return brute->cut_value;
        }
        *refuted = 1;
        return -1;
    }
    known = decided(brute, path->key, path->frames, attacking);
    if (known >= 0) {
        return known;
    }
    if (decided(brute, path->move, path->frames, attacking) >= 0) {
        *refuted = 1;
    }
    return -1;
}

// Does the picker's move `x` hold against the answer `y`? `value` is what
// `settle` said of the line, or -2 when it has not been asked.
static int answer(MslCoreBrute* brute, int frames, int32_t x, int32_t y,
                  uint32_t level, int attacking, int value)
{
    BruteRecord* against = brute->countered[attacking][MOVE_ID(x)];
    uint64_t started = brute->stats.positions;
    MslCoreBruteView after[2];
    MslBrutePlay kid;
    play(brute, attacking ? x : y, attacking ? y : x, &kid, after);
    if (value == -2) {
        value = settle(brute, &kid, after, frames, attacking);
    }
    if (value < 0) {
        value = search(brute, frames - kid.frames, kid.attacker, kid.defender,
                       level + 1, attacking);
    }
    rollback(brute, level);
    if (brute->cut <= level) {
        return 0; // given up: not an answer
    }
    record_add(&against[MOVE_ID(y)], !value, brute->stats.positions - started);
    record_add(&brute->refuted[attacking][MOVE_ID(y)], !value,
               brute->stats.positions - started);
    return value;
}

static int search(MslCoreBrute* brute, int frames, int32_t attacker,
                  int32_t defender, uint32_t level, int attacking)
{
    MslCoreBruteView view[2];
    int32_t attackers[MSL_BRUTE_MAX_MENU_MOVES];
    int32_t defenders[MSL_BRUTE_MAX_MENU_MOVES];
    int8_t settled[MSL_BRUTE_MAX_MENU_MOVES];
    uint8_t mine_order[MSL_BRUTE_MAX_MENU_MOVES];
    uint8_t theirs_order[MSL_BRUTE_MAX_MENU_MOVES];
    int sharing = brute->busy != NULL && frames > BRUTE_SCAN_FRAMES;
    BrutePath* path = &brute->path[level < brute->level_count ? level : 0];
    const int32_t* mine;
    const int32_t* theirs;
    uint32_t attacker_count;
    uint32_t defender_count;
    uint32_t mine_count;
    uint32_t theirs_count;
    uint32_t i;
    uint64_t key[2];
    uint64_t started = brute->stats.positions;
    int whose;

    views(brute, view);
    whose = ruled(brute, view, attacker, defender, frames);
    if (whose >= 0) {
        return whose == attacking;
    }
    if (level >= brute->level_count || frames >= BRUTE_NO_WIN) {
        brute->failed = 1;
        return 0;
    }
    if (brute->stop != NULL && *brute->stop != 0) {
        brute->failed = 1;
        return 0;
    }
    brute->stats.nodes += 1;
    if (brute->table != NULL) {
        uint64_t moves = ((uint64_t) (uint32_t) attacker << 32 |
                          (uint32_t) defender) ^ brute->salt;
        int known;
        if (brute->exact) {
            state_hash(brute, key);
        } else {
            int64_t look[2 * MSL_CORE_BRUTE_LOOK_FIELDS];
            msl_core_match_brute_look(brute->match, 0, look);
            msl_core_match_brute_look(brute->match, 1,
                                      look + MSL_CORE_BRUTE_LOOK_FIELDS);
            hash_bytes((const uint8_t*) look, sizeof(look), 0, key);
        }
        // With the timeout the attacker's, more frames help the defender and
        // fewer the attacker, so an answer is kept for its own frame count.
        if (brute->rules.timeout_attacker) {
            moves ^= mix64((uint64_t) frames, 0xA24BAED4963EE407ULL);
        }
        key[0] ^= mix64(moves + (uint64_t) attacking, 0x9E3779B97F4A7C15ULL);
        key[1] ^= mix64(moves ^ 0xD1B54A32D192ED03ULL,
                        0xC2B2AE3D27D4EB4FULL + (uint64_t) attacking);
        known = decided(brute, key, frames, attacking);
        if (known >= 0) {
            brute->stats.table_hits += 1;
            return known;
        }
    }
    path->frames = sharing ? frames : 0;
    if (sharing) {
        int known;
        // A position further up that another process has decided, or a move
        // there it has refuted, makes this search pointless: give up to there.
        uint32_t l;
        for (l = brute->root_level; l < level; ++l) {
            const BrutePath* up = &brute->path[l];
            if (up->frames == 0) {
                continue;
            }
            known = decided(brute, up->key, up->frames, attacking);
            if (known >= 0 ||
                decided(brute, up->move, up->frames, attacking) >= 0)
            {
                brute->cut = l;
                brute->cut_value = known;
                return 0;
            }
        }
        path->key[0] = key[0];
        path->key[1] = key[1];
        path->move[0] = 0;
        path->move[1] = 0;
    }
    options(brute, view, attacker, defender, attackers, &attacker_count,
            defenders, &defender_count);
    if (attacking) {
        mine = attackers;
        mine_count = attacker_count;
        theirs = defenders;
        theirs_count = defender_count;
    } else {
        mine = defenders;
        mine_count = defender_count;
        theirs = attackers;
        theirs_count = attacker_count;
    }
    order_moves(mine, mine_count, NULL, brute->held[attacking], mine_order);
    checkpoint(brute, level);
    for (i = 0; i < mine_count; ++i) {
        int32_t x = mine[mine_order[i]];
        BruteRecord* against = brute->countered[attacking][MOVE_ID(x)];
        uint64_t move_started = brute->stats.positions;
        uint32_t later; // answers, by place in `theirs`, another process was on
        uint32_t j;
        int refuted = 0;
        int eldest = 1;
        int known;
        if (sharing) {
            // The move as a question of its own: refuted, it is kept in the
            // table, where the processes searching its other answers find out.
            path->move[0] = key[0] ^ mix64((uint32_t) x, 0x8CB92BA72F3D8DD7ULL);
            path->move[1] = key[1] ^ mix64((uint32_t) x, 0xA0761D6478BD642FULL);
            if (decided(brute, path->move, frames, attacking) >= 0) {
                continue;
            }
        }
        order_moves(theirs, theirs_count, against, brute->refuted[attacking],
                    theirs_order);
        // Every answer is looked at first: one that settles the line at once
        // for the other side refutes the move, and the lines that are settled
        // either way need no second look.
        // With many frames left, every answer is played before any is
        // searched: finding one that settles the line at once costs a few
        // positions, against a whole search if it waited its turn. Near the
        // end searches are small, and playing only as far as the refutation
        // is cheaper.
        for (j = 0; j < theirs_count; ++j) {
            settled[j] = -2;
        }
        for (j = 0; j < theirs_count && !refuted && frames > BRUTE_SCAN_FRAMES;
             ++j)
        {
            int32_t y = theirs[theirs_order[j]];
            MslCoreBruteView after[2];
            MslBrutePlay kid;
            play(brute, attacking ? x : y, attacking ? y : x, &kid, after);
            settled[j] = (int8_t) settle(brute, &kid, after, frames, attacking);
            rollback(brute, level);
            if (settled[j] == 0) {
                refuted = 1;
                record_add(&against[MOVE_ID(y)], 1, 1);
                record_add(&brute->refuted[attacking][MOVE_ID(y)], 1, 1);
            }
        }
        later = 0;
        for (j = 0; j < theirs_count && !refuted && !brute->failed; ++j) {
            int32_t y = theirs[theirs_order[j]];
            uint64_t line;
            if (settled[j] >= 0) {
                continue;
            }
            if (!sharing) {
                refuted = !answer(brute, frames, x, y, level, attacking,
                                  settled[j]);
                if (brute->cut < level) {
                    return 0;
                }
                continue;
            }
            // A move holds only against every answer, so its answers are work
            // to share out: one that another process is on is left for later.
            // The first is searched whoever else is on it, since it is the
            // likeliest to refute the move.
            line = busy_line(key, x, y);
            if (!eldest && busy_find(brute, line)) {
                later |= 1u << theirs_order[j];
                continue;
            }
            eldest = 0;
            busy_set(brute, line, 0, line);
            refuted = !answer(brute, frames, x, y, level, attacking,
                              settled[j]);
            busy_set(brute, line, line, 0);
            known = overtaken(brute, path, level, attacking, &refuted);
            if (known >= 0) {
                return known;
            }
        }
        // What was left to others: most of it is in the table by now, and the
        // rest is shared out again further down.
        for (j = 0; j < theirs_count && !refuted && !brute->failed; ++j) {
            if (!(later >> j & 1u)) {
                continue;
            }
            refuted = !answer(brute, frames, x, theirs[j], level, attacking, -1);
            known = overtaken(brute, path, level, attacking, &refuted);
            if (known >= 0) {
                return known;
            }
        }
        if (brute->failed) {
            return 0;
        }
        record_add(&brute->held[attacking][MOVE_ID(x)], !refuted,
                   brute->stats.positions - move_started);
        if (!refuted) {
            if (brute->table != NULL) {
                table_store(brute, key, frames, attacking,
                            brute->stats.positions - started);
            }
            return 1;
        }
        if (sharing) {
            table_store(brute, path->move, frames, !attacking,
                        brute->stats.positions - move_started);
        }
    }
    if (brute->table != NULL) {
        table_store(brute, key, frames, !attacking,
                    brute->stats.positions - started);
    }
    return 0;
}

MslCoreResult msl_core_brute_begin(MslCoreBrute* brute,
                                   const MslBruteRules* rules, void* table,
                                   size_t table_bytes, int exact)
{
    MslCoreBruteView view[2];
    uint64_t rules_hash[2];
    uint32_t i;
    if (brute == NULL || rules == NULL || rules->move_count == 0 ||
        rules->move_count > MSL_BRUTE_MAX_MOVES || rules->menu_count == 0 ||
        rules->menu_count > MSL_BRUTE_MAX_MENUS ||
        rules->move_start[rules->move_count] > MSL_BRUTE_MAX_MOVE_FRAMES)
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    for (i = 0; i < rules->move_count; ++i) {
        if (rules->move_start[i] >= rules->move_start[i + 1]) {
            return MSL_CORE_INVALID_ARGUMENT;
        }
    }
    for (i = 0; i < rules->menu_count; ++i) {
        uint32_t j;
        if (rules->menu_size[i] == 0 ||
            rules->menu_size[i] > MSL_BRUTE_MAX_MENU_MOVES)
        {
            return MSL_CORE_INVALID_ARGUMENT;
        }
        for (j = 0; j < rules->menu_size[i]; ++j) {
            if (rules->menu_moves[i][j] >= rules->move_count) {
                return MSL_CORE_INVALID_ARGUMENT;
            }
        }
    }
    for (i = 0; i < MSL_BRUTE_ACTIONS; ++i) {
        if (rules->action_menu[i] >= rules->menu_count ||
            (rules->defender_menus &&
             rules->defender_menu[i] >= rules->menu_count))
        {
            return MSL_CORE_INVALID_ARGUMENT;
        }
    }
    brute->rules = *rules;
    brute->has_rules = 1;
    views(brute, view);
    for (i = 0; i < 2; ++i) {
        brute->base_percent[i] = (double) view[i].percent;
        brute->base_stocks[i] = (int) view[i].stocks;
    }
    // Entries from other rules or another base must not answer for these.
    hash_bytes((const uint8_t*) rules, sizeof(*rules), 0, rules_hash);
    brute->salt = rules_hash[0] ^
                  mix64((uint64_t) view[0].stocks << 8 | view[1].stocks,
                        0x9E3779B97F4A7C15ULL);
    memcpy(rules_hash, &view[0].percent, sizeof(float));
    memcpy((uint8_t*) rules_hash + 4, &view[1].percent, sizeof(float));
    brute->salt ^= mix64(rules_hash[0], 0xD1B54A32D192ED03ULL) + (uint64_t) (exact != 0);
    brute->exact = exact != 0;
    brute->table = NULL;
    brute->table_mask = 0;
    brute->busy = NULL;
    brute->busy_mask = 0;
    brute->stop = NULL;
    brute->cut = BRUTE_LEVEL_UNSET;
    if (table != NULL) {
        uint64_t buckets = 1;
        size_t bucket_bytes = sizeof(BruteEntry) * BRUTE_TABLE_WAYS;
        if (table_bytes < bucket_bytes || ((uintptr_t) table & 15u) != 0) {
            return MSL_CORE_INVALID_ARGUMENT;
        }
        while (buckets * 2 * bucket_bytes <= table_bytes) {
            buckets *= 2;
        }
        brute->table = table;
        brute->table_mask = buckets - 1;
    }
    brute->failed = 0;
    memset(&brute->stats, 0, sizeof(brute->stats));
    memset(brute->held, 0, sizeof(brute->held));
    memset(brute->refuted, 0, sizeof(brute->refuted));
    memset(brute->countered, 0, sizeof(brute->countered));
    return MSL_CORE_OK;
}

MslCoreResult msl_core_brute_share(MslCoreBrute* brute, void* busy,
                                   size_t busy_bytes)
{
    uint64_t buckets = 1;
    size_t bucket_bytes = sizeof(uint64_t) * BRUTE_BUSY_WAYS;
    if (brute == NULL || !brute->has_rules || brute->table == NULL ||
        busy == NULL || busy_bytes < sizeof(uint64_t) + bucket_bytes ||
        ((uintptr_t) busy & 7u) != 0)
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    while (buckets * 2 * bucket_bytes <= busy_bytes - sizeof(uint64_t)) {
        buckets *= 2;
    }
    brute->stop = busy;
    brute->busy = (uint64_t*) busy + 1;
    brute->busy_mask = buckets - 1;
    return MSL_CORE_OK;
}

MslCoreResult msl_core_brute_play(MslCoreBrute* brute, int32_t attacker,
                                  int32_t defender, MslBrutePlay* out)
{
    MslCoreBruteView view[2];
    if (brute == NULL || out == NULL || !brute->has_rules ||
        !valid_move(brute, attacker) || !valid_move(brute, defender))
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    play(brute, attacker, defender, out, view);
    return brute->failed ? MSL_CORE_INVALID_STATE : MSL_CORE_OK;
}

MslCoreResult msl_core_brute_options(MslCoreBrute* brute, int32_t attacker,
                                     int32_t defender, int32_t attackers[],
                                     uint32_t* attacker_count,
                                     int32_t defenders[],
                                     uint32_t* defender_count)
{
    MslCoreBruteView view[2];
    if (brute == NULL || attackers == NULL || attacker_count == NULL ||
        defenders == NULL || defender_count == NULL || !brute->has_rules ||
        (attacker >= 0 && !valid_move(brute, attacker)) ||
        (defender >= 0 && !valid_move(brute, defender)))
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    views(brute, view);
    options(brute, view, attacker, defender, attackers, attacker_count,
            defenders, defender_count);
    return MSL_CORE_OK;
}

MslCoreResult msl_core_brute_trapped(MslCoreBrute* brute, int32_t* out_trapped)
{
    MslCoreBruteView view[2];
    if (brute == NULL || out_trapped == NULL || !brute->has_rules) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    views(brute, view);
    *out_trapped = trapped(brute, view);
    return MSL_CORE_OK;
}

MslCoreResult msl_core_brute_ruled(MslCoreBrute* brute, int32_t frames,
                                   int32_t attacker, int32_t defender,
                                   int32_t* out_whose)
{
    MslCoreBruteView view[2];
    if (brute == NULL || out_whose == NULL || !brute->has_rules) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    views(brute, view);
    *out_whose = ruled(brute, view, attacker, defender, frames);
    return MSL_CORE_OK;
}

MslCoreResult msl_core_brute_search(MslCoreBrute* brute, int32_t frames,
                                    int32_t attacker, int32_t defender,
                                    uint32_t level, int attacking,
                                    int32_t* out_holds)
{
    if (brute == NULL || out_holds == NULL || !brute->has_rules ||
        (attacker >= 0 && !valid_move(brute, attacker)) ||
        (defender >= 0 && !valid_move(brute, defender)))
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    brute->root_level = level;
    brute->cut = BRUTE_LEVEL_UNSET;
    *out_holds = search(brute, frames, attacker, defender, level,
                        attacking != 0);
    return brute->failed ? MSL_CORE_INVALID_STATE : MSL_CORE_OK;
}

MslCoreResult msl_core_brute_stats(const MslCoreBrute* brute,
                                   MslBruteStats* out)
{
    if (brute == NULL || out == NULL) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    *out = brute->stats;
    out->dirty_pages = brute->dirty_count;
    return MSL_CORE_OK;
}


// --- line search: single-player input lines toward a target action (a ledge grab)

static void to_core_menu(const MslInput* menu, uint32_t menu_count,
                         MslCoreInput* out)
{
    uint32_t k;
    int player;
    for (k = 0; k < menu_count; ++k) {
        memset(&out[k], 0, sizeof(out[k]));
        for (player = 0; player < MSL_CORE_MAX_PLAYERS; ++player) {
            set_pad(&out[k].p[player], &menu[k].players[player], 1);
        }
    }
}

static const uint8_t* line_sort_base;
static const uint16_t* line_sort_lengths;
static uint32_t line_sort_stride;

static int line_compare(const void* a, const void* b)
{
    uint32_t i = *(const uint32_t*) a;
    uint32_t j = *(const uint32_t*) b;
    const uint8_t* x = line_sort_base + (size_t) i * line_sort_stride;
    const uint8_t* y = line_sort_base + (size_t) j * line_sort_stride;
    uint32_t n = line_sort_lengths[i] < line_sort_lengths[j] ? line_sort_lengths[i]
                                                             : line_sort_lengths[j];
    int c = memcmp(x, y, n);
    if (c != 0) {
        return c;
    }
    return (int) line_sort_lengths[i] - (int) line_sort_lengths[j];
}

static uint32_t* sorted_lines(const uint8_t* lines, const uint16_t* lengths,
                              uint32_t count, uint32_t stride)
{
    uint32_t* order = malloc((size_t) (count ? count : 1) * sizeof(*order));
    uint32_t i;
    if (order == NULL) {
        return NULL;
    }
    for (i = 0; i < count; ++i) {
        order[i] = i;
    }
    line_sort_base = lines;
    line_sort_lengths = lengths;
    line_sort_stride = stride;
    qsort(order, count, sizeof(*order), line_compare);
    return order;
}

typedef struct LinePlayer {
    MslCoreBrute* brute;
    const MslCoreInput* menu;
    const MslLineParams* params;
    uint32_t level;
    uint32_t levels; // usable levels from `level`
    uint8_t path[1024];
    uint32_t played;  // path[0..played) is the state now; levels level..level+played saved
    int32_t reached;  // frame the target was reached on the path, or -1
    int32_t lost;     // frame the path was lost on, or -1
} LinePlayer;

static inline int line_target(const LinePlayer* lp, MslCoreLedgeLook* look)
{
    msl_core_match_ledge_look(lp->brute->match, (int) lp->params->player, look);
    return look->action == (int32_t) lp->params->target_action;
}

// Brings the state to the end of `line` (at most `upto` inputs), reusing the shared prefix with the
// path played before. Returns the frame the target was reached on (1-based), 0 if not, -1 if lost.
static int play_line(LinePlayer* lp, const uint8_t* line, uint32_t upto)
{
    uint32_t c = 0;
    MslCoreLedgeLook look;
    while (c < lp->played && c < upto && line[c] == lp->path[c]) {
        ++c;
    }
    if (lp->reached >= 0 && c >= (uint32_t) lp->reached) {
        return lp->reached;
    }
    if (lp->lost >= 0 && c >= (uint32_t) lp->lost) {
        return -1;
    }
    rollback(lp->brute, lp->level + c);
    lp->played = c;
    lp->reached = -1;
    lp->lost = -1;
    for (; c < upto && c + 1 < lp->levels; ++c) {
        if (step(lp->brute, &lp->menu[line[c]]) != 0) {
            return -1;
        }
        lp->path[c] = line[c];
        lp->played = c + 1;
        if (line_target(lp, &look)) {
            lp->reached = (int32_t) c + 1;
            return lp->reached;
        }
        if (look.y < lp->params->lose_below) {
            lp->lost = (int32_t) c + 1;
            return -1;
        }
        checkpoint(lp->brute, lp->level + c + 1);
    }
    return 0;
}

static int line_player_init(LinePlayer* lp, MslCoreBrute* brute, const MslCoreInput* menu,
                            const MslLineParams* params, uint32_t level)
{
    if (level + 2 > brute->level_count) {
        return 0;
    }
    lp->brute = brute;
    lp->menu = menu;
    lp->params = params;
    lp->level = level;
    lp->levels = brute->level_count - level;
    if (lp->levels > sizeof(lp->path)) {
        lp->levels = sizeof(lp->path);
    }
    lp->played = 0;
    lp->reached = -1;
    lp->lost = -1;
    checkpoint(brute, level);
    return 1;
}

MslCoreResult msl_core_brute_eval_lines(MslCoreBrute* brute, const MslInput* menu,
                                        uint32_t menu_count, const uint8_t* lines,
                                        const uint16_t* lengths, uint32_t count,
                                        uint32_t stride, uint32_t cap,
                                        const MslLineParams* params, uint32_t level,
                                        int16_t* out_frame)
{
    MslCoreInput core_menu[256];
    LinePlayer lp;
    uint32_t* order;
    uint32_t n;
    if (brute == NULL || menu == NULL || lines == NULL || lengths == NULL ||
        params == NULL || out_frame == NULL || menu_count == 0 || menu_count > 256)
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    to_core_menu(menu, menu_count, core_menu);
    if (!line_player_init(&lp, brute, core_menu, params, level)) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    order = sorted_lines(lines, lengths, count, stride);
    if (order == NULL) {
        return MSL_CORE_OUT_OF_MEMORY;
    }
    for (n = 0; n < count; ++n) {
        uint32_t i = order[n];
        uint32_t len = lengths[i] < cap ? lengths[i] : cap;
        int r = play_line(&lp, lines + (size_t) i * stride, len);
        out_frame[i] = (int16_t) (r > 0 && (uint32_t) r <= len ? r : -1);
    }
    free(order);
    rollback(brute, level);
    return MSL_CORE_OK;
}

static inline int stick_zone(int v)
{
    int a = v < 0 ? -v : v;
    int z = a < 23 ? 0 : a < 53 ? 1 : a < 64 ? 2 : 3;
    return v < 0 ? -z : z;
}

static inline uint64_t key_mix(uint64_t h, int64_t v)
{
    return mix64(h ^ (uint64_t) v, 0x9E3779B97F4A7C15ULL);
}

static inline int64_t hundredths(float v)
{
    return (int64_t) llroundf(v * 100.0f);
}

MslCoreResult msl_core_brute_expand(MslCoreBrute* brute, const MslInput* menu,
                                    uint32_t menu_count, const uint8_t* lines,
                                    const uint16_t* lengths, uint32_t count,
                                    uint32_t stride, uint32_t limit,
                                    const MslLineParams* params, uint32_t level,
                                    uint64_t* out_key, float* out_score,
                                    uint8_t* out_status)
{
    MslCoreInput core_menu[256];
    uint64_t input_class[256];
    LinePlayer lp;
    uint32_t* order;
    uint32_t n, k;
    if (brute == NULL || menu == NULL || lines == NULL || lengths == NULL ||
        params == NULL || out_key == NULL || out_score == NULL || out_status == NULL ||
        menu_count == 0 || menu_count > 256)
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    to_core_menu(menu, menu_count, core_menu);
    for (k = 0; k < menu_count; ++k) {
        const MslInputPlayer* in = &menu[k].players[params->player];
        input_class[k] = ((uint64_t) in->buttons << 16) ^
                         ((uint64_t) (stick_zone(in->main_x) + 4) << 8) ^
                         ((uint64_t) (stick_zone(in->main_y) + 4) << 4) ^ (uint64_t) (in->r > 42);
    }
    if (!line_player_init(&lp, brute, core_menu, params, level)) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    order = sorted_lines(lines, lengths, count, stride);
    if (order == NULL) {
        return MSL_CORE_OUT_OF_MEMORY;
    }
    for (n = 0; n < count; ++n) {
        uint32_t i = order[n];
        uint32_t len = lengths[i];
        int r = play_line(&lp, lines + (size_t) i * stride, len);
        uint32_t child_level = lp.level + len;
        if (r != 0 || lp.played != len || child_level + 1 >= brute->level_count) {
            // the parent itself already ended (reached, lost, or out of levels): drop its children
            for (k = 0; k < menu_count; ++k) {
                out_status[(size_t) i * menu_count + k] = 0;
            }
            continue;
        }
        for (k = 0; k < menu_count; ++k) {
            size_t o = (size_t) i * menu_count + k;
            MslCoreLedgeLook look;
            if (step(brute, &core_menu[k]) != 0) {
                out_status[o] = 0;
                rollback(brute, child_level);
                continue;
            }
            msl_core_match_ledge_look(brute->match, (int) params->player, &look);
            if (look.action == (int32_t) params->target_action) {
                out_status[o] = 2;
                out_key[o] = 0;
                out_score[o] = 0.0f;
            } else if (look.y < params->lose_below) {
                out_status[o] = 0;
            } else {
                float dx = look.x - params->ledge_x;
                float adx = dx < 0 ? -dx : dx;
                float need = (adx - params->reach) / params->vmax;
                uint32_t depth = len + 1;
                int lb = need > 1.0f ? (int) ceilf(need) : 1;
                if (depth + (uint32_t) lb > limit) {
                    out_status[o] = 0;
                } else {
                    // inside: positive toward the stage from the ledge
                    float inside = params->facing_sign > 0 ? dx : -dx;
                    float sc = (inside > 0 ? inside : 0) / 1.8f;
                    float over = -inside - 4.0f;
                    float above = look.y - (params->ledge_y - 8.0f);
                    int facing_ok = params->facing_sign > 0 ? look.facing_right : !look.facing_right;
                    uint64_t h = 0x243F6A8885A308D3ULL;
                    sc += over > 0 ? over : 0;
                    sc += look.on_ground ? 3.0f : 0.0f;
                    sc += above > 0 ? above / 2.5f : 0;
                    if (!look.on_ground && !facing_ok) {
                        sc += 4.0f;
                    }
                    h = key_mix(h, look.action);
                    h = key_mix(h, look.frame);
                    h = key_mix(h, hundredths(look.x));
                    h = key_mix(h, hundredths(look.y));
                    h = key_mix(h, hundredths(look.vx_air));
                    h = key_mix(h, hundredths(look.vx_ground));
                    h = key_mix(h, hundredths(look.vy));
                    h = key_mix(h, look.facing_right);
                    h = key_mix(h, look.on_ground);
                    h = key_mix(h, look.jumps);
                    h = key_mix(h, look.hitlag);
                    h = key_mix(h, (int64_t) input_class[k]);
                    out_status[o] = 1;
                    out_key[o] = h;
                    out_score[o] = sc;
                }
            }
            rollback(brute, child_level);
        }
    }
    free(order);
    rollback(brute, level);
    lp.played = 0;
    return MSL_CORE_OK;
}


#else

MslCoreResult msl_core_brute_create(MslCoreBatch* batch, uint32_t match_index,
                                    uint32_t level_count,
                                    MslCoreBrute** out_brute)
{
    (void) batch;
    (void) match_index;
    (void) level_count;
    (void) out_brute;
    return MSL_CORE_INVALID_STATE;
}

void msl_core_brute_destroy(MslCoreBrute* brute)
{
    (void) brute;
}

MslCoreResult msl_core_brute_fork(MslCoreBrute* brute,
                                  struct MslCoreMatch* destination,
                                  const struct MslCoreMatch* source)
{
    (void) brute;
    (void) destination;
    (void) source;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_open(MslCoreBrute* brute)
{
    (void) brute;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_reset(MslCoreBrute* brute)
{
    (void) brute;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_checkpoint(MslCoreBrute* brute, uint32_t level)
{
    (void) brute;
    (void) level;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_rollback(MslCoreBrute* brute, uint32_t level)
{
    (void) brute;
    (void) level;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_hash(MslCoreBrute* brute, uint64_t hash[2])
{
    (void) brute;
    (void) hash;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_step(MslCoreBrute* brute, const MslInput* input)
{
    (void) brute;
    (void) input;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_begin(MslCoreBrute* brute,
                                   const MslBruteRules* rules, void* table,
                                   size_t table_bytes, int exact)
{
    (void) exact;
    (void) brute;
    (void) rules;
    (void) table;
    (void) table_bytes;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_share(MslCoreBrute* brute, void* busy,
                                   size_t busy_bytes)
{
    (void) brute;
    (void) busy;
    (void) busy_bytes;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_play(MslCoreBrute* brute, int32_t attacker,
                                  int32_t defender, MslBrutePlay* out)
{
    (void) brute;
    (void) attacker;
    (void) defender;
    (void) out;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_options(MslCoreBrute* brute, int32_t attacker,
                                     int32_t defender, int32_t attackers[],
                                     uint32_t* attacker_count,
                                     int32_t defenders[],
                                     uint32_t* defender_count)
{
    (void) brute;
    (void) attacker;
    (void) defender;
    (void) attackers;
    (void) attacker_count;
    (void) defenders;
    (void) defender_count;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_trapped(MslCoreBrute* brute, int32_t* out_trapped)
{
    (void) brute;
    (void) out_trapped;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_ruled(MslCoreBrute* brute, int32_t frames,
                                   int32_t attacker, int32_t defender,
                                   int32_t* out_whose)
{
    (void) brute;
    (void) frames;
    (void) attacker;
    (void) defender;
    (void) out_whose;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_search(MslCoreBrute* brute, int32_t frames,
                                    int32_t attacker, int32_t defender,
                                    uint32_t level, int attacking,
                                    int32_t* out_holds)
{
    (void) brute;
    (void) frames;
    (void) attacker;
    (void) defender;
    (void) level;
    (void) attacking;
    (void) out_holds;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_stats(const MslCoreBrute* brute,
                                   MslBruteStats* out)
{
    (void) brute;
    (void) out;
    return MSL_CORE_INVALID_STATE;
}


MslCoreResult msl_core_brute_eval_lines(MslCoreBrute* brute, const MslInput* menu,
                                        uint32_t menu_count, const uint8_t* lines,
                                        const uint16_t* lengths, uint32_t count,
                                        uint32_t stride, uint32_t cap,
                                        const MslLineParams* params, uint32_t level,
                                        int16_t* out_frame)
{
    (void) brute; (void) menu; (void) menu_count; (void) lines; (void) lengths;
    (void) count; (void) stride; (void) cap; (void) params; (void) level; (void) out_frame;
    return MSL_CORE_INVALID_STATE;
}

MslCoreResult msl_core_brute_expand(MslCoreBrute* brute, const MslInput* menu,
                                    uint32_t menu_count, const uint8_t* lines,
                                    const uint16_t* lengths, uint32_t count,
                                    uint32_t stride, uint32_t limit,
                                    const MslLineParams* params, uint32_t level,
                                    uint64_t* out_key, float* out_score,
                                    uint8_t* out_status)
{
    (void) brute; (void) menu; (void) menu_count; (void) lines; (void) lengths;
    (void) count; (void) stride; (void) limit; (void) params; (void) level;
    (void) out_key; (void) out_score; (void) out_status;
    return MSL_CORE_INVALID_STATE;
}

#endif


// --- line search: shorter variants of a line (platform independent)

typedef struct VariantOut {
    uint8_t* lines;
    uint16_t* lengths;
    uint32_t stride, limit, count;
} VariantOut;

static int variant_emit(VariantOut* o, const uint8_t* v, uint32_t n)
{
    if (o->count >= o->limit) {
        return 0;
    }
    if (n == 0 || n > o->stride) {
        return 1;
    }
    memcpy(o->lines + (size_t) o->count * o->stride, v, n);
    o->lengths[o->count] = (uint16_t) n;
    o->count += 1;
    return 1;
}

static inline uint64_t variant_rand(uint64_t* s)
{
    uint64_t x = *s;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *s = x;
    return x;
}

MslCoreResult msl_core_brute_hitboxes(MslCoreBrute* brute, uint32_t player, float* out)
{
    if (brute == NULL || out == NULL || player > 1) {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    msl_core_match_hitboxes(brute->match, (int) player, out);
    return MSL_CORE_OK;
}

MslCoreResult msl_core_brute_variants(const uint8_t* best, uint32_t length,
                                      uint32_t menu_count, uint64_t rng_seed,
                                      uint32_t limit, uint8_t* out_lines,
                                      uint16_t* out_lengths, uint32_t stride,
                                      uint32_t* out_count)
{
    VariantOut o;
    uint8_t v[1024];
    uint8_t run_value[1024];
    int run_length[1024];
    uint32_t runs = 0;
    uint32_t i, j, k, c, n;
    uint64_t rng = rng_seed * 0x9E3779B97F4A7C15ULL + 1;
    if (best == NULL || out_lines == NULL || out_lengths == NULL || out_count == NULL ||
        length == 0 || length > 1000 || stride < length || menu_count == 0 || menu_count > 256)
    {
        return MSL_CORE_INVALID_ARGUMENT;
    }
    o.lines = out_lines;
    o.lengths = out_lengths;
    o.stride = stride;
    o.limit = limit;
    o.count = 0;
    // runs of equal inputs
    for (i = 0; i < length; ++i) {
        if (runs > 0 && run_value[runs - 1] == best[i]) {
            run_length[runs - 1] += 1;
        } else {
            run_value[runs] = best[i];
            run_length[runs] = 1;
            runs += 1;
        }
    }
    // 1. run-length edits of one, two or three runs by -3..+3, shorter overall
    {
        uint32_t a, b, d;
        int da, db, dd;
        for (a = 0; a < runs; ++a) {
            for (b = a; b < runs; ++b) {
                for (d = b; d < runs; ++d) {
                    for (da = -3; da <= 3; ++da) {
                        for (db = (b == a ? 0 : -3); db <= (b == a ? 0 : 3); ++db) {
                            for (dd = (d == b ? 0 : -3); dd <= (d == b ? 0 : 3); ++dd) {
                                uint32_t r;
                                if (da + db + dd >= 0) {
                                    continue;
                                }
                                n = 0;
                                for (r = 0; r < runs; ++r) {
                                    int len = run_length[r] + (r == a ? da : 0) +
                                              (r == b && b != a ? db : 0) +
                                              (r == d && d != b ? dd : 0);
                                    int t;
                                    if (len < 0) {
                                        n = 0;
                                        break;
                                    }
                                    for (t = 0; t < len; ++t) {
                                        v[n++] = run_value[r];
                                    }
                                }
                                if (n > 0 && n < length && !variant_emit(&o, v, n)) {
                                    goto done;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    // 2. deletions of 1..4 consecutive frames; delete one and insert a copy of a neighbour elsewhere
    for (i = 0; i < length; ++i) {
        for (k = 1; k <= 4 && i + k <= length; ++k) {
            n = 0;
            for (j = 0; j < length; ++j) {
                if (j < i || j >= i + k) {
                    v[n++] = best[j];
                }
            }
            if (!variant_emit(&o, v, n)) {
                goto done;
            }
        }
    }
    for (i = 0; i < length; ++i) {
        uint8_t d[1024];
        uint32_t dn = 0;
        for (j = 0; j < length; ++j) {
            if (j != i) {
                d[dn++] = best[j];
            }
        }
        for (j = 0; j + 1 < dn; ++j) {
            uint8_t ins[2] = { j ? d[j - 1] : d[0], d[j] };
            for (c = 0; c < 2; ++c) {
                n = 0;
                memcpy(v, d, j);
                n = j;
                v[n++] = ins[c];
                memcpy(v + n, d + j, dn - 1 - j);
                n += dn - 1 - j;
                if (!variant_emit(&o, v, n)) {
                    goto done;
                }
            }
        }
        // 3. delete one and replace one, every way
        for (j = 0; j < dn; ++j) {
            for (c = 0; c < menu_count; ++c) {
                if (c == d[j]) {
                    continue;
                }
                memcpy(v, d, dn);
                v[j] = (uint8_t) c;
                if (!variant_emit(&o, v, dn)) {
                    goto done;
                }
            }
        }
    }
    // 4. random edits: 1-3 of replace / delete / insert / duplicate, cut to shorter than the line
    while (o.count < o.limit) {
        uint32_t edits = 1 + (uint32_t) (variant_rand(&rng) % 3);
        memcpy(v, best, length);
        n = length;
        for (k = 0; k < edits && n > 0; ++k) {
            uint32_t op = (uint32_t) (variant_rand(&rng) % 100);
            uint32_t at = (uint32_t) (variant_rand(&rng) % n);
            if (op < 45) {
                v[at] = (uint8_t) (variant_rand(&rng) % menu_count);
            } else if (op < 80 && n > 1) {
                memmove(v + at, v + at + 1, n - at - 1);
                n -= 1;
            } else if (n < sizeof(v) - 1) {
                uint8_t x = op < 90 ? (uint8_t) (variant_rand(&rng) % menu_count) : v[at];
                memmove(v + at + 1, v + at, n - at);
                v[at] = x;
                n += 1;
            }
        }
        if (n >= length) {
            n = length - 1;
        }
        if (n == 0) {
            continue;
        }
        variant_emit(&o, v, n);
    }
done:
    *out_count = o.count;
    return MSL_CORE_OK;
}
