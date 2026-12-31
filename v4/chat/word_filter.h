#ifndef V4_CHAT_WORD_FILTER_H
#define V4_CHAT_WORD_FILTER_H

/*
 * The word filter of 2004: in what players say, words of a list become stars, and so do web
 * addresses and IP addresses ("10.0.0.1"). It is always on, for everybody: there is no setting. The
 * lists come out of the cache (its archive "wordenc"), and the rules are the original's
 * (WordFilter.java of 225, 245.2, 254 and 289, which differ a little: enum WordFilterRevision).
 *
 * A text has one byte for a letter, windows-1252, as it comes over the wire.
 */
struct WordFilter;

struct WordFilterFile
{
    void const* bytes;
    int size;
};

/* The archive's files, unpacked. They are copied. */
struct WordFilterFiles
{
    struct WordFilterFile bad_words; /* badenc.txt */
    struct WordFilterFile domains;   /* domainenc.txt */
    struct WordFilterFile tlds;      /* tldlist.txt: top-level domains, "com" */
    struct WordFilterFile
        word_prefixes; /* fragmentsenc.txt: the first three letters of harmless words */
};

/* Whose rules. */
enum WordFilterRevision
{
    WORD_FILTER_REV_225,
    WORD_FILTER_REV_245,
    WORD_FILTER_REV_254,
    WORD_FILTER_REV_289
};

/* NULL: a file is truncated. */
struct WordFilter*
WordFilter_New(
    struct WordFilterFiles const* files,
    enum WordFilterRevision revision);
void
WordFilter_Free(struct WordFilter* filter);

/* Changes `text` into what everybody sees. It never gets longer. */
void
WordFilter_CensorText(
    struct WordFilter const* filter,
    char* text);

#endif
