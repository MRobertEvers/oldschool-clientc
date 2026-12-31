/* micro-bunzip: http://www.landley.net/code/ */

/*  Small bzip2 deflate implementation, by Rob Landley (rob@landley.net).
    Based on bzip2 decompression code by Julian R Seward (jseward@acm.org),
    which also acknowledges contributions by Mike Burrows, David Wheeler,
    Peter Fenwick, Alistair Moffat, Radford Neal, Ian H. Witten,
    Robert Sedgewick, and Jon L. Bentley.

    This code is licensed under the LGPLv2:
    LGPL (http://www.gnu.org/copyleft/lgpl.html
*/

/*
    Size and speed optimizations by Manuel Novoa III  (mjn3@codepoet.org).

    More efficient reading of huffman codes, a streamlined read_bunzip()
    function, and various other tweaks.  In (limited) tests, approximately
    20% faster than bzcat on x86 and about 10% faster on arm.

    Note that about 2/3 of the time is spent in read_unzip() reversing
    the Burrows-Wheeler transformation.  Much of that time is delay
    resulting from cache misses.

    I would ask that anyone benefiting from this work, especially those
    using it in commercial products, consider making a donation to my local
    non-profit hospice organization (see www.hospiceacadiana.com) in the
    name of the woman I loved, Toni W. Hagan, who passed away Feb. 12, 2003.

    Manuel
*/

#include "bzip.h"

#include <assert.h>
#include <stdlib.h>

static void*
bzip_libc_malloc(
    size_t size,
    void* user)
{
    (void)user;
    return malloc(size);
}

static void*
bzip_libc_calloc(
    size_t count,
    size_t size,
    void* user)
{
    (void)user;
    return calloc(count, size);
}

static void*
bzip_libc_realloc(
    void* ptr,
    size_t size,
    void* user)
{
    (void)user;
    return realloc(ptr, size);
}

static void
bzip_libc_free(
    void* ptr,
    void* user)
{
    (void)user;
    free(ptr);
}

struct BZip_Allocator g_bzip_allocator = {
    bzip_libc_malloc, bzip_libc_calloc, bzip_libc_realloc, bzip_libc_free, NULL,
};

void
bzip_set_allocator(const struct BZip_Allocator* allocator)
{
    assert(allocator);
    assert(allocator->malloc_fn);
    assert(allocator->calloc_fn);
    assert(allocator->realloc_fn);
    assert(allocator->free_fn);
    g_bzip_allocator = *allocator;
}

/* What the reports of a failed decode say, by -RETVAL_*. */
static const char *const bunzip_errors[] = {NULL,
                                            NULL,
                                            "Not bzip data",
                                            "Unexpected input EOF",
                                            "Unexpected output EOF",
                                            "Data error",
                                            "Out of memory",
                                            "Obsolete (pre 0.9.5) bzip format not supported."};

/* A cache's payloads are blocks of 100,000: their "BZh1" is left out. */
#define BLOCK_SIZE 100000u
/* Codes this long and shorter are read with one look into a table. */
#define FAST_BITS 10
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#define LITTLE_ENDIAN_WORDS 0
#else
#define LITTLE_ENDIAN_WORDS 1
#endif
#define MAX_SELECTORS 32768 /* 15 bits of them */

/* What a byte costs in each stage, in nanoseconds on an Apple M4: only their
 * proportions matter (bzip_stream_step's `work`). */
#define COST_HUFFMAN 5u
#define COST_SORT 2u
#define COST_OUTPUT 4u
/* A block's tables, whatever is in the block. */
#define COST_TABLES 20000u

/* This is what we know about each huffman coding group */
struct group_data {
    /* The first code that is longer than this many bits, among codes cut to
     * this many bits; and what to take from a code to get its symbol's place
     * in permute[]. */
    uint32_t end[MAX_HUFCODE_BITS + 1], base[MAX_HUFCODE_BITS + 1];
    uint16_t permute[MAX_SYMBOLS];
    /* By the next FAST_BITS bits: symbol << 5 | code length, or 0: the code is
     * longer than that, or is none. */
    uint16_t fast[1 << FAST_BITS];
    uint32_t minLen, maxLen;
};

enum bunzip_stage {
    STAGE_BLOCK,   /* a block's header is next */
    STAGE_HUFFMAN, /* its symbols, into dbuf */
    STAGE_SORT,    /* dbuf becomes the inverse transform's chain */
    STAGE_OUTPUT,  /* the chain followed, the first run length coding undone */
    STAGE_END,
};

struct bzip_stream {
    enum bunzip_stage stage;
    /* STAGE_END: RETVAL_OK, or what was wrong. */
    int result;

    /* The input, not owned. Bits are taken from the top of `bits`, of which
     * `bitCount` are there; past the end it is zeros, and `missing` counts them. */
    const uint8_t *in, *inEnd;
    uint32_t bits, bitCount, missing;

    uint32_t dbufCount, origPtr;
    /* STAGE_HUFFMAN: symbols left of the group's 50, and the run being read. */
    uint32_t symTotal, symbolsLeft, selector, nSelectors, runPos, runLength;
    /* STAGE_SORT: the next entry. */
    uint32_t sorted;
    /* STAGE_OUTPUT: the chain's place, entries left, the last byte, how many of
     * it in a row (the fifth is a count of more), and copies still to write. */
    uint32_t writePos, writeCount;
    uint32_t last, repeats, copies;
    uint32_t headerCRC, writeCRC;

    uint32_t byteCount[256];
    uint8_t symToByte[256], mtf[256];
    uint32_t crc32Table[256];
    struct group_data groups[MAX_GROUPS];
    uint8_t selectors[MAX_SELECTORS];
    uint32_t dbuf[BLOCK_SIZE];
};

/* At least 24 bits are in `bits` after this. */
#define FILL_BITS(in, inEnd, bits, bitCount, missing)                          \
    do {                                                                       \
        if ((inEnd) - (in) >= 4) {                                             \
            (bits) |= ((uint32_t)(in)[0] << 24 | (uint32_t)(in)[1] << 16 |     \
                       (uint32_t)(in)[2] << 8 | (uint32_t)(in)[3]) >>          \
                      (bitCount);                                              \
            (in) += (31 - (bitCount)) >> 3;                                    \
            (bitCount) |= 24;                                                  \
        } else {                                                               \
            while ((bitCount) <= 24) {                                         \
                if ((in) < (inEnd)) {                                          \
                    (bits) |= (uint32_t) * (in)++ << (24 - (bitCount));        \
                } else {                                                       \
                    (missing) += 8;                                            \
                }                                                              \
                (bitCount) += 8;                                               \
            }                                                                  \
        }                                                                      \
    } while (0)

/* The next `wanted` bits, 1 to 24 of them. */
static uint32_t get_bits(struct bzip_stream *s, uint32_t wanted) {
    uint32_t value;

    if (s->bitCount < wanted) {
        FILL_BITS(s->in, s->inEnd, s->bits, s->bitCount, s->missing);
    }
    value = s->bits >> (32 - wanted);
    s->bits <<= wanted;
    s->bitCount -= wanted;
    return value;
}

/* Bits were taken that the input does not have. */
static int past_end(const struct bzip_stream *s) {
    return s->missing > s->bitCount;
}

/* The decoding tables of a group, from the length of each symbol's code. */
static void make_group(struct group_data *group, const uint8_t *length, uint32_t symCount) {
    uint32_t count[MAX_HUFCODE_BITS + 1] = {0}, begin[MAX_HUFCODE_BITS + 1];
    uint32_t minLen = length[0], maxLen = length[0], at = 0, code = 0, taken = 0, filled = 0;

    for (uint32_t i = 0; i < symCount; i++) {
        count[length[i]]++;
        if (length[i] > maxLen) {
            maxLen = length[i];
        }
        if (length[i] < minLen) {
            minLen = length[i];
        }
    }
    group->minLen = minLen;
    group->maxLen = maxLen;

    for (uint32_t bits = minLen; bits <= maxLen; bits++) {
        begin[bits] = at;
        at += count[bits];
    }
    for (uint32_t i = 0; i < symCount; i++) {
        group->permute[begin[length[i]]++] = (uint16_t)i;
    }

    /* Codes of one length are consecutive, and each length's begin where the
     * shorter ones, made as long, end. */
    memset(group->fast, 0, sizeof(group->fast));
    for (uint32_t bits = minLen; bits <= maxLen; bits++) {
        group->base[bits] = code - taken;
        code += count[bits];
        taken += count[bits];
        group->end[bits] = code;
        for (; bits <= FAST_BITS && filled < 1u << FAST_BITS && filled >> (FAST_BITS - bits) < code; filled++) {
            uint32_t const place = (filled >> (FAST_BITS - bits)) - group->base[bits];
            if (place < MAX_SYMBOLS) {
                group->fast[filled] = (uint16_t)(group->permute[place] << 5 | bits);
            }
        }
        code <<= 1;
    }
}

/* STAGE_BLOCK: the next block's header and tables. */
static int read_block_header(struct bzip_stream *s) {
    uint32_t signature[2], groupCount, used;
    uint8_t order[MAX_GROUPS];

    signature[0] = get_bits(s, 24);
    signature[1] = get_bits(s, 24);
    s->headerCRC = get_bits(s, 16) << 16;
    s->headerCRC |= get_bits(s, 16);
    if (past_end(s)) {
        return RETVAL_UNEXPECTED_INPUT_EOF;
    }
    if (signature[0] == 0x177245 && signature[1] == 0x385090) {
        return RETVAL_LAST_BLOCK;
    }
    if (signature[0] != 0x314159 || signature[1] != 0x265359) {
        return RETVAL_NOT_BZIP_DATA;
    }

    /* We can add support for blockRandomised if anybody complains.  There was
       some code for this in busybox 1.0.0-pre3, but nobody ever noticed that
       it didn't actually work. */
    if (get_bits(s, 1)) {
        return RETVAL_OBSOLETE_INPUT;
    }
    s->origPtr = get_bits(s, 24);
    if (s->origPtr > BLOCK_SIZE) {
        return RETVAL_DATA_ERROR;
    }

    /* mapping table: if some byte values are never used (encoding things
       like ascii text), the compression code removes the gaps to have fewer
       symbols to deal with, and writes a sparse bitfield indicating which
       values were present.  We make a translation table to convert the symbols
       back to the corresponding bytes. */
    used = get_bits(s, 16);
    s->symTotal = 0;
    for (uint32_t i = 0; i < 16; i++) {
        if (used & (1u << (15 - i))) {
            uint32_t const row = get_bits(s, 16);
            for (uint32_t j = 0; j < 16; j++) {
                if (row & (1u << (15 - j))) {
                    s->symToByte[s->symTotal++] = (uint8_t)(16 * i + j);
                }
            }
        }
    }

    groupCount = get_bits(s, 3);
    if (groupCount < 2 || groupCount > MAX_GROUPS) {
        return RETVAL_DATA_ERROR;
    }

    /* Every GROUP_SIZE many symbols we select a new huffman coding group.  The
       selectors are stored as MTF encoded bit runs.  (MTF=Move To Front, as
       each value is used it's moved to the start of the list.) */
    s->nSelectors = get_bits(s, 15);
    if (!s->nSelectors) {
        return RETVAL_DATA_ERROR;
    }
    for (uint32_t i = 0; i < groupCount; i++) {
        order[i] = (uint8_t)i;
    }
    for (uint32_t i = 0; i < s->nSelectors; i++) {
        uint32_t j = 0;
        uint8_t selected;

        while (get_bits(s, 1)) {
            if (++j >= groupCount) {
                return RETVAL_DATA_ERROR;
            }
        }
        selected = order[j];
        for (; j; j--) {
            order[j] = order[j - 1];
        }
        order[0] = s->selectors[i] = selected;
    }

    /* The length of the code of each literal symbol and of RUNA and RUNB, in
       each group: the first, and then each one's difference from the last. */
    for (uint32_t j = 0; j < groupCount; j++) {
        uint8_t length[MAX_SYMBOLS];
        uint32_t bits = get_bits(s, 5);

        for (uint32_t i = 0; i < s->symTotal + 2; i++) {
            for (;;) {
                if (bits - 1 > MAX_HUFCODE_BITS - 1) {
                    return RETVAL_DATA_ERROR;
                }
                if (!get_bits(s, 1)) {
                    break;
                }
                bits += get_bits(s, 1) ? UINT32_MAX : 1u;
            }
            length[i] = (uint8_t)bits;
        }
        make_group(&s->groups[j], length, s->symTotal + 2);
    }
    if (past_end(s)) {
        return RETVAL_UNEXPECTED_INPUT_EOF;
    }

    for (uint32_t i = 0; i < 256; i++) {
        s->byteCount[i] = 0;
        s->mtf[i] = (uint8_t)i;
    }
    s->runPos = s->runLength = s->dbufCount = s->symbolsLeft = s->selector = 0;
    return RETVAL_OK;
}

/* STAGE_HUFFMAN: symbols into dbuf until the block's end or about `most` more
 * bytes are there. RETVAL_OK: go on; RETVAL_LAST_BLOCK: the block is read. */
static int read_symbols(struct bzip_stream *s, uint32_t most) {
    uint32_t *const dbuf = s->dbuf;
    uint32_t *const byteCount = s->byteCount;
    uint8_t *const mtf = s->mtf;
    const uint8_t *const symToByte = s->symToByte;
    const uint8_t *in = s->in, *const inEnd = s->inEnd;
    uint32_t bits = s->bits, bitCount = s->bitCount, missing = s->missing;
    uint32_t count = s->dbufCount, left = s->symbolsLeft, selector = s->selector;
    uint32_t runPos = s->runPos, runLength = s->runLength;
    uint32_t const symTotal = s->symTotal;
    uint32_t const stop = most < BLOCK_SIZE - count ? count + most : BLOCK_SIZE + 1;
    const struct group_data *group = selector ? &s->groups[s->selectors[selector - 1]] : NULL;
    int result = RETVAL_DATA_ERROR;

    for (;;) {
        uint32_t symbol, length, i, entry;
        uint8_t moved;

        if (!left) {
            if (count >= stop) {
                result = RETVAL_OK;
                break;
            }
            if (selector >= s->nSelectors) {
                break;
            }
            group = &s->groups[s->selectors[selector++]];
            left = GROUP_SIZE;
        }
        left--;

        if (bitCount < MAX_HUFCODE_BITS) {
            FILL_BITS(in, inEnd, bits, bitCount, missing);
        }
        entry = group->fast[bits >> (32 - FAST_BITS)];
        if (entry) {
            length = entry & 31;
            symbol = entry >> 5;
        } else {
            length = group->minLen;
            while (length <= group->maxLen && bits >> (32 - length) >= group->end[length]) {
                length++;
            }
            if (length > group->maxLen) {
                break;
            }
            symbol = (bits >> (32 - length)) - group->base[length];
            if (symbol >= MAX_SYMBOLS) {
                break;
            }
            symbol = group->permute[symbol];
        }
        bits <<= length;
        bitCount -= length;

        /* RUNA and RUNB are the digits, 1 and 2, of how often the last
           literal is repeated. */
        if (symbol <= SYMBOL_RUNB) {
            if (!runPos) {
                runPos = 1;
                runLength = 0;
            }
            runLength += runPos << symbol;
            runPos <<= 1;
            continue;
        }
        if (runPos) {
            uint8_t const byte = symToByte[mtf[0]];

            runPos = 0;
            if (runLength >= BLOCK_SIZE - count) {
                break;
            }
            byteCount[byte] += runLength;
            for (; runLength; runLength--) {
                dbuf[count++] = byte;
            }
        }
        if (symbol > symTotal) {
            result = missing > bitCount ? RETVAL_UNEXPECTED_INPUT_EOF : RETVAL_LAST_BLOCK;
            break;
        }
        if (count >= BLOCK_SIZE) {
            break;
        }

        /* A literal, by its place in the list of the recently used: place 0
           would have been a run, so there is one symbol fewer than places. */
        i = symbol - 1;
        moved = mtf[i];
        if (LITTLE_ENDIAN_WORDS && i < 8) {
            /* Eight places at once: most moves are this short, and a loop over
               them ends where no processor foresees it. */
            uint64_t list;
            uint64_t const kept = ~(uint64_t)0 << 7 * (i + 1) << (i + 1);

            memcpy(&list, mtf, sizeof(list));
            list = (list & kept) | (list << 8 & ~kept) | moved;
            memcpy(mtf, &list, sizeof(list));
        } else {
            memmove(mtf + 1, mtf, i);
            mtf[0] = moved;
        }
        moved = symToByte[moved];
        byteCount[moved]++;
        dbuf[count++] = moved;
    }

    s->in = in;
    s->bits = bits;
    s->bitCount = bitCount;
    s->missing = missing;
    s->dbufCount = count;
    s->symbolsLeft = left;
    s->selector = selector;
    s->runPos = runPos;
    s->runLength = runLength;
    return result;
}

/* Between STAGE_HUFFMAN and STAGE_SORT: where each byte's entries begin. */
static void begin_sort(struct bzip_stream *s) {
    uint32_t at = 0;

    for (uint32_t i = 0; i < 256; i++) {
        uint32_t const next = at + s->byteCount[i];
        s->byteCount[i] = at;
        at = next;
    }
    s->sorted = 0;
}

/* STAGE_SORT: what order dbuf would be in if we sorted it, for `count` more
 * entries. See http://dogma.net/markn/articles/bwt/bwt.htm */
static void sort_entries(struct bzip_stream *s, uint32_t count) {
    uint32_t *const dbuf = s->dbuf;
    uint32_t *const byteCount = s->byteCount;
    uint32_t i = s->sorted;
    uint32_t const end = i + count;

    for (; i < end; i++) {
        dbuf[byteCount[(uint8_t)dbuf[i]]++] |= i << 8;
    }
    s->sorted = end;
}

/* Between STAGE_SORT and STAGE_OUTPUT. The entry the chain starts at is the
 * block's last byte: only its place is used. */
static int begin_output(struct bzip_stream *s) {
    if (s->dbufCount) {
        if (s->origPtr >= s->dbufCount) {
            return RETVAL_DATA_ERROR;
        }
        s->writePos = s->dbuf[s->origPtr] >> 8;
    }
    s->writeCount = s->dbufCount;
    s->last = s->repeats = s->copies = 0;
    s->writeCRC = 0xffffffffu;
    return RETVAL_OK;
}

/* STAGE_OUTPUT: follow the chain for at most `most` entries, or until the
 * block's end, or until a byte is due and `out` is at `outEnd`. */
static uint8_t *write_output(struct bzip_stream *s, uint8_t *out, uint8_t *outEnd, uint32_t most) {
    const uint32_t *const dbuf = s->dbuf;
    const uint32_t *const table = s->crc32Table;
    uint32_t pos = s->writePos, crc = s->writeCRC, last = s->last, repeats = s->repeats;
    uint32_t left = most < s->writeCount ? most : s->writeCount;
    uint32_t const begun = left;

    for (;;) {
        uint32_t run;

        while (s->copies && out < outEnd) {
            *out++ = (uint8_t)last;
            crc = (crc << 8) ^ table[(crc >> 24) ^ last];
            s->copies--;
        }
        if (s->copies || !left || (out == outEnd && repeats != 4)) {
            break;
        }

        /* Every entry but a count gives one byte, so this many need no test. */
        run = (uint32_t)(outEnd - out) < left ? (uint32_t)(outEnd - out) : left;
        left -= run;
        while (run && repeats != 4) {
            uint32_t const entry = dbuf[pos];
            uint32_t const byte = entry & 0xff;

            pos = entry >> 8;
            repeats = byte == last && repeats ? repeats + 1 : 1;
            last = byte;
            *out++ = (uint8_t)byte;
            crc = (crc << 8) ^ table[(crc >> 24) ^ byte];
            run--;
        }
        left += run;
        if (repeats == 4 && left) {
            uint32_t const entry = dbuf[pos];

            pos = entry >> 8;
            s->copies = entry & 0xff;
            repeats = 0;
            left--;
        }
    }

    s->writeCount -= begun - left;
    s->writePos = pos;
    s->writeCRC = crc;
    s->last = last;
    s->repeats = repeats;
    return out;
}

static void end_stream(struct bzip_stream *s, int result) {
    s->stage = STAGE_END;
    s->result = result;
    if (result != RETVAL_OK) {
        fprintf(stderr, "bzip error: %s\n", bunzip_errors[-result]);
    }
}

size_t bzip_stream_bytes(void) {
    return sizeof(struct bzip_stream);
}

struct bzip_stream *bzip_stream_open(const uint8_t *payload, size_t size) {
    struct bzip_stream *s;

    assert(payload);
    s = BZIP_MALLOC(sizeof(*s));
    assert(s);
    /* Not dbuf: a block writes an entry before it reads it. */
    memset(s, 0, offsetof(struct bzip_stream, dbuf));
    s->stage = STAGE_BLOCK;
    s->in = payload;
    s->inEnd = payload + size;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t crc = i << 24;
        for (int bit = 0; bit < 8; bit++) {
            crc = crc & 0x80000000u ? (crc << 1) ^ 0x04c11db7u : crc << 1;
        }
        s->crc32Table[i] = crc;
    }
    return s;
}

void bzip_stream_close(struct bzip_stream *s) {
    if (!s) {
        return;
    }
    BZIP_FREE(s);
}

/* How many bytes of a stage `*work` allows, at least one. */
static uint32_t allowed(uint64_t work, uint32_t cost) {
    uint64_t const bytes = work / cost;
    return bytes > UINT32_MAX ? UINT32_MAX : bytes ? (uint32_t)bytes : 1u;
}

int bzip_stream_step(struct bzip_stream *s, uint8_t *out, size_t capacity, uint64_t *work, size_t *written) {
    uint8_t *at = out;
    int result;

    assert(s);
    assert(out || capacity == 0);
    assert(work);
    assert(written);
    *written = 0;
    while (s->stage != STAGE_END) {
        uint64_t cost;

        if (!*work) {
            *written = (size_t)(at - out);
            return BZIP_STREAM_MORE;
        }
        if (s->stage == STAGE_BLOCK) {
            result = read_block_header(s);
            if (result == RETVAL_OK) {
                s->stage = STAGE_HUFFMAN;
            } else {
                end_stream(s, result == RETVAL_LAST_BLOCK ? RETVAL_OK : result);
            }
            cost = COST_TABLES;
        } else if (s->stage == STAGE_HUFFMAN) {
            uint32_t const before = s->dbufCount;
            result = read_symbols(s, allowed(*work, COST_HUFFMAN));
            cost = (uint64_t)(s->dbufCount - before) * COST_HUFFMAN;
            if (result == RETVAL_LAST_BLOCK) {
                begin_sort(s);
                s->stage = STAGE_SORT;
            } else if (result != RETVAL_OK) {
                end_stream(s, result);
            }
        } else if (s->stage == STAGE_SORT) {
            uint32_t const left = s->dbufCount - s->sorted;
            uint32_t const most = allowed(*work, COST_SORT);
            uint32_t const count = most < left ? most : left;
            sort_entries(s, count);
            cost = (uint64_t)count * COST_SORT;
            if (s->sorted == s->dbufCount) {
                result = begin_output(s);
                s->stage = STAGE_OUTPUT;
                if (result != RETVAL_OK) {
                    end_stream(s, result);
                }
            }
        } else {
            uint8_t *const before = at;
            at = write_output(s, at, out + capacity, allowed(*work, COST_OUTPUT));
            cost = (uint64_t)(at - before) * COST_OUTPUT;
            if (!s->writeCount && !s->copies) {
                /* A block whose checksum is not its header's ends the stream,
                 * without an error: what it gave stands. */
                s->stage = STAGE_BLOCK;
                if (~s->writeCRC != s->headerCRC) {
                    end_stream(s, RETVAL_OK);
                }
            } else if (at == out + capacity && (s->copies || s->repeats != 4)) {
                /* (After four of a byte comes a count, which may be 0.) */
                *work -= cost < *work ? cost : *work;
                *written = capacity;
                return BZIP_STREAM_FULL;
            }
        }
        *work -= cost < *work ? cost : *work;
    }
    *written = (size_t)(at - out);
    return s->result == RETVAL_OK ? BZIP_STREAM_END : s->result;
}
