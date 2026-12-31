/*
 * A chat line longer than the chatbox can type, through the server's own
 * handlers: MESSAGE_PRIVATE, MESSAGE_PUBLIC (said aloud) and MESSAGE_PUBLIC
 * type 2 (a friends-chat line). Only a modified client sends one; the server
 * must bound it where it is read, not abort on it where it is packed again.
 *
 * The packed length on the wire says nothing about the characters: 'e' costs
 * three bits, so 200 of them pack to 77 bytes -- under the private-message cap
 * (content's ^private_message_max_bytes, the var-byte frame's 255) and under
 * the public chat block -- and the encoder reserves 22
 * bits a character before it writes (net/chat_huffman.h), so re-packing them
 * into the old 512-byte buffers asserted at 186 characters.
 *
 * And the other way round: an 80-character line the chatbox CAN type, in a
 * character whose code is 22 bits ('\xe9', e-acute), packs to 221 bytes, which
 * the old 80-byte public chat block refused without a word, and content's old
 * 100-byte private-message cap dropped the same way.
 *
 * Included into torirs_server_world_selftest.c after friendchat_selftest.u.h,
 * whose helpers it uses. Run alone with TORIRSSERVER_SELFTEST_CHAT_BOUND_ONLY=1
 * under TORIRSSERVER_REV=osrs243 (friends chat is a 239+ wire's).
 */

/* The test's own buffers: room for the encoder's reservation for 201
 * characters (2 + (22 * 201 + 8) / 8 = 555 bytes). */
#define CB_SELFTEST_PACKED 640

/* jstr sender, p2 world, p3 counter, p1 crown, then the Huffman text
 * (ToriRSServer_WireMessagePrivateOsrs). */
static char*
cb_selftest_private_text(const struct ToriRSServerCapturedPacket* packet)
{
    int at = 0;

    while( at < packet->len && packet->data[at] != 0 )
        at++;
    at += 1 + 2 + 3 + 1;
    if( at >= packet->len )
        return NULL;
    return chat_huffman_unpack(packet->data + at, packet->len - at);
}

static void
cb_selftest_line(
    char* out,
    int size,
    int count,
    char c)
{
    assert(count < size);
    memset(out, c, (size_t)count);
    out[count] = '\0';
}

static void
selftest_chat_bound(struct ToriRSServer* srv)
{
    static struct ToriRSServerCapture cap;
    struct ToriRSServerPlayer* owner;
    struct ToriRSServerPlayer* guest;
    char long_line[201];
    char want[CHAT_HUFFMAN_TEXT_MAX + 1];
    char accented[CHAT_HUFFMAN_TEXT_MAX + 1];
    int loaded;
    int owned;
    int index;

    fprintf(stderr, "ToriRSServer selftest: chat lines over the chatbox's length\n");
    if( !srv->wire || srv->wire->revision < 239 )
    {
        fprintf(stderr, "  SKIP  friends chat is a 239+ wire's (TORIRSSERVER_REV=osrs243)\n");
        return;
    }
    owned = !srv->scripts_ok;
    loaded = srv->scripts_ok;
    if( owned )
        loaded = ToriRSServer_ScriptsLoad(srv, selftest_scripts_dir());
    if( !loaded )
        loaded = ToriRSServer_ScriptsLoad(srv, selftest_scripts_dir_from_src());
    if( !loaded )
    {
        fprintf(stderr, "  SKIP  no compiled script pack\n");
        return;
    }

    cb_selftest_line(long_line, (int)sizeof(long_line), 200, 'e');
    cb_selftest_line(want, (int)sizeof(want), CHAT_HUFFMAN_TEXT_MAX, 'e');
    cb_selftest_line(accented, (int)sizeof(accented), CHAT_HUFFMAN_TEXT_MAX, (char)0xe9);

    owner = srv->active_player;
    assert(owner);
    guest = ToriRSServer_WorldAddPlayer(srv, NULL);
    SELFTEST_CHECK(guest != NULL, "a second player to talk to");
    if( !guest )
        return;
    ToriRSServer_WorldPlayerInit(guest);
    ToriRSServer_WorldSetDisplayName(owner, "Cb Owner");
    ToriRSServer_WorldSetDisplayName(guest, "Cb Guest");
    ToriRSServer_FriendsReset();
    ToriRSServer_FriendchatReset();
    ToriRSServer_FriendsLogin(owner->name37, 0, TORIRSSERVER_CHAT_PRIVATE_ON, 0, 0);
    ToriRSServer_FriendsLogin(guest->name37, 0, TORIRSSERVER_CHAT_PRIVATE_ON, 0, 0);
    owner->friendchat_owner37 = 0;
    guest->friendchat_owner37 = 0;

    /* MESSAGE_PUBLIC said aloud: the chat block carries what the server read. */
    {
        uint8_t body[3 + CB_SELFTEST_PACKED];
        int packed;
        char* text;

        body[0] = 0;
        body[1] = 0;
        body[2] = 0;
        packed = chat_huffman_pack(body + 3, (int)sizeof(body) - 3, long_line);
        selftest_handle(guest, PKTOUT_NAME_MESSAGE_PUBLIC, body, 3 + packed);
        text = chat_huffman_unpack(guest->chat_data, guest->chat_len);
        SELFTEST_CHECK(strcmp(text, want) == 0, "a public line is said cut to %d characters, got %d",
                       CHAT_HUFFMAN_TEXT_MAX, (int)strlen(text));
        ToriMem_Free(ToriMem_Net(), text);
        fc_selftest_ticks(srv, 1);

        packed = chat_huffman_pack(body + 3, (int)sizeof(body) - 3, accented);
        guest->chat_len = 0;
        selftest_handle(guest, PKTOUT_NAME_MESSAGE_PUBLIC, body, 3 + packed);
        text = chat_huffman_unpack(guest->chat_data, guest->chat_len);
        SELFTEST_CHECK(strcmp(text, accented) == 0,
                       "an 80-character public line of 22-bit codes (%d bytes) is said, not dropped",
                       packed);
        ToriMem_Free(ToriMem_Net(), text);
        fc_selftest_ticks(srv, 1);
    }

    /* "pattern07:wave:Hi" of the client: colour 14 and its two bytes, effect 1.
     * All of it is what the speaker's player-info block then carries. */
    {
        uint8_t body[5 + CB_SELFTEST_PACKED] = { 0, 14, 1, 0, 7 };
        int const packed = chat_huffman_pack(body + 5, (int)sizeof(body) - 5, "Hi");
        char* text;

        selftest_handle(guest, PKTOUT_NAME_MESSAGE_PUBLIC, body, 5 + packed);
        text = chat_huffman_unpack(guest->chat_data, guest->chat_len);
        SELFTEST_CHECK(
            strcmp(text, "Hi") == 0 && guest->chat_colour_effect == (14 << 8 | 1) &&
                guest->chat_pattern[0] == 0 && guest->chat_pattern[1] == 7,
            "a patterned, waving line keeps its text, colours and effect (0x%x \"%s\")",
            guest->chat_colour_effect,
            text);
        ToriMem_Free(ToriMem_Net(), text);
        fc_selftest_ticks(srv, 1);
        guest->chat_len = 0;
        selftest_handle(guest, PKTOUT_NAME_MESSAGE_PUBLIC, body, 5);
        SELFTEST_CHECK(guest->chat_len == 0, "one that ends with its pattern is nothing");
        fc_selftest_ticks(srv, 1);
    }

    /* MESSAGE_PUBLIC type 2: the friends-chat line, packed again per member. */
    {
        char slashed[202];
        char channel_want[CHAT_HUFFMAN_TEXT_MAX + 1];
        uint8_t body[3 + CB_SELFTEST_PACKED];
        const char* said;
        int packed;

        SELFTEST_CHECK(ToriRSServer_FriendchatSetPrefix(owner, "Cb Chan") ==
                           TORIRSSERVER_FRIENDCHAT_CHANGE_ENABLED,
                       "the owner's channel is enabled");
        fc_selftest_name_packet(guest, PKTOUT_NAME_FRIENDCHAT_JOIN_LEAVE, "Cb Owner");
        fc_selftest_ticks(srv, 1);
        SELFTEST_CHECK(strcmp(ToriRSServer_FriendchatCurrent(guest), "Cb Owner") == 0,
                       "the guest is in the channel");
        slashed[0] = '/';
        memcpy(slashed + 1, long_line, sizeof(long_line));
        /* Cut to 80 with its slash, the slash gone, the first letter raised. */
        cb_selftest_line(channel_want, (int)sizeof(channel_want), CHAT_HUFFMAN_TEXT_MAX - 1, 'e');
        channel_want[0] = 'E';
        body[0] = 2;
        body[1] = 0;
        body[2] = 0;
        packed = chat_huffman_pack(body + 3, (int)sizeof(body) - 3, slashed);
        ToriRSServer_CaptureBegin(srv, &cap);
        selftest_handle(guest, PKTOUT_NAME_MESSAGE_PUBLIC, body, 3 + packed);
        ToriRSServer_CaptureEnd(srv);
        said = fc_selftest_channel_text(&cap, 0, &index);
        SELFTEST_CHECK(index >= 0 && strcmp(said, channel_want) == 0,
                       "the channel line is cut to %d characters, got %d", CHAT_HUFFMAN_TEXT_MAX - 1,
                       (int)strlen(said));
    }

    /* MESSAGE_PRIVATE: p8 to37, then the 200 characters. */
    {
        uint8_t body[8 + CB_SELFTEST_PACKED];
        int64_t to = guest->name37;
        int packed;
        char* text;

        for( int i = 0; i < 8; i++ )
            body[i] = (uint8_t)(to >> (56 - 8 * i));
        packed = chat_huffman_pack(body + 8, (int)sizeof(body) - 8, long_line);
        SELFTEST_CHECK(packed <= ToriRSServer_FriendsCapPmBytes(),
                       "200 'e' pack to %d bytes, inside the private-message cap", packed);
        ToriRSServer_CaptureBegin(srv, &cap);
        selftest_handle(owner, PKTOUT_NAME_MESSAGE_PRIVATE, body, 8 + packed);
        ToriRSServer_CaptureEnd(srv);
        index = ToriRSServer_CaptureFindNamed(&cap, PKT_NAME_MESSAGE_PRIVATE, 0);
        SELFTEST_CHECK(index >= 0, "the over-long private message is delivered");
        text = index >= 0 ? cb_selftest_private_text(&cap.packets[index]) : NULL;
        SELFTEST_CHECK(text && strcmp(text, want) == 0,
                       "the private message arrives cut to %d characters, got %d",
                       CHAT_HUFFMAN_TEXT_MAX, text ? (int)strlen(text) : -1);
        ToriMem_Free(ToriMem_Net(), text);
        fc_selftest_ticks(srv, 1);

        /* An 80-character line the chatbox can type, in 22-bit codes: 221
         * packed bytes. Content's ^private_message_max_bytes was 100 (the
         * LostCity wordpack number) and dropped it without a word -- DEFECTS
         * row SERVER-PM-CAP-WORDPACK-100. */
        packed = chat_huffman_pack(body + 8, (int)sizeof(body) - 8, accented);
        ToriRSServer_CaptureBegin(srv, &cap);
        selftest_handle(owner, PKTOUT_NAME_MESSAGE_PRIVATE, body, 8 + packed);
        ToriRSServer_CaptureEnd(srv);
        index = ToriRSServer_CaptureFindNamed(&cap, PKT_NAME_MESSAGE_PRIVATE, 0);
        SELFTEST_CHECK(index >= 0,
                       "an 80-character private message of 22-bit codes (%d bytes) is delivered, "
                       "not dropped",
                       packed);
        text = index >= 0 ? cb_selftest_private_text(&cap.packets[index]) : NULL;
        SELFTEST_CHECK(text && strcmp(text, accented) == 0,
                       "the 22-bit private message arrives whole, %d characters, got %d",
                       CHAT_HUFFMAN_TEXT_MAX, text ? (int)strlen(text) : -1);
        ToriMem_Free(ToriMem_Net(), text);
        fc_selftest_ticks(srv, 1);
    }

    ToriRSServer_FriendchatLogout(guest);
    ToriRSServer_WorldPlayerFree(srv, guest->pid);
    ToriRSServer_WorldSetActive(srv, owner);
    ToriRSServer_FriendchatReset();
    ToriRSServer_FriendsReset();
    if( owned )
        ToriRSServer_ScriptsFree(srv);
}
