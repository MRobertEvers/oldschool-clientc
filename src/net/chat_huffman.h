#ifndef CHAT_HUFFMAN_H
#define CHAT_HUFFMAN_H

#include <stdint.h>

/**
 * OldSchool chat text: the cache's Huffman code (deob class318, built at boot
 * from the binary table's "huffman" file, Statics ~32220), as every OldSchool
 * chat packet carries it -- MESSAGE_PUBLIC and MESSAGE_PRIVATE both ways, the
 * player-info chat block, the clan and friend channels.
 *
 * The 256 bit lengths are compiled in rather than loaded: they are the same
 * bytes in every OldSchool cache this project carries (184 and 222-241, sha1
 * 664e89cf25a0...), and a table in the binary is one the client, the server and
 * every test share without a cache read before the first line of chat.
 * test-chat-huffman checks it against cache.osrs241's file.
 *
 * The LostCity revisions carry chat as wordpack (net/wordpack.h); a revision
 * states which through GameProtoRevTable.chat_unpack / chat_pack.
 */

/** The longest line the client sends (the chatbox input's limit), and so the
 *  longest a server reads: chat_huffman_unpack_max cuts a received line here.
 *  The client's packet writer itself has no limit (deob Statics.method9040,
 *  called by CHAT_SENDPUBLIC 5008 and CHAT_SENDPRIVATE 5009 with what the
 *  script passes), so a longer line is one only a modified client sends. */
#define CHAT_HUFFMAN_TEXT_MAX 80

/** The most characters a client reads from one line (deob Statics.method6719:
 *  `if (var2 > 32767) var2 = 32767;`), which pSmart1or2's count reaches. */
#define CHAT_HUFFMAN_DECODE_MAX 32767

/** The table's longest code in bits (the 22s in g_chat_huffman_osrs). */
#define CHAT_HUFFMAN_CODE_BITS_MAX 22

/** The bytes chat_huffman_pack must be given for `chars` characters: the
 *  count's two bytes and every character at the longest code, which is what
 *  the encoder reserves before it writes (rsprot_huffman_encode). 223 for
 *  CHAT_HUFFMAN_TEXT_MAX. */
#define CHAT_HUFFMAN_PACK_CAP(chars) (2 + (CHAT_HUFFMAN_CODE_BITS_MAX * (chars) + 8) / 8)

/** The cache's table: one code length in bits per byte value. */
extern uint8_t const g_chat_huffman_osrs[256];

/**
 * The text a chat packet carries -- pSmart1or2 byte count, then the codes
 * (deob Statics.method6719) -- as a ToriMem_Net string. Bits that run out
 * before the count read "Cabbage", which is what the deob's catch makes of
 * them.
 */
char*
chat_huffman_unpack(
    uint8_t const* data,
    int length);

/** chat_huffman_unpack reading at most `max_chars` characters: a longer count
 *  is cut to `max_chars` and the rest of the codes are not read, as the
 *  client's reader cuts at CHAT_HUFFMAN_DECODE_MAX. A server reads what a
 *  client sends at CHAT_HUFFMAN_TEXT_MAX, so nothing it packs again is longer.
 *  chat_huffman_unpack is this at CHAT_HUFFMAN_DECODE_MAX. */
char*
chat_huffman_unpack_max(
    uint8_t const* data,
    int length,
    int max_chars);

/** `text` encoded as above into `out`; returns the bytes written. `cap` must
 *  hold the WORST case, not the result: the encoder reserves the count's two
 *  bytes and then every character at the table's longest code (22 bits) before
 *  it writes (rsprot_huffman_encode, as Netty's ensureWritable). Size `out`
 *  with CHAT_HUFFMAN_PACK_CAP from the text's bound; a `cap` under
 *  CHAT_HUFFMAN_PACK_CAP(strlen(text)) is the caller's bug and asserts, even
 *  when the packed text would fit. */
int
chat_huffman_pack(
    uint8_t* out,
    int cap,
    char const* text);

/** 1 when `text` is a line the chatbox would send: 1 to CHAT_HUFFMAN_TEXT_MAX
 *  bytes. Every byte has a code. */
int
chat_huffman_says(char const* text);

#endif
