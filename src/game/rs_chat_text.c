#include "game/rs_chat_text.h"

#include "game/rs_chat.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* deob class278: (index, field3451 image, field3430 staff, field3449
 * ignorable), in index order. */
static struct
{
    int image;
    int ignorable;
    int staff;
} const k_chat_crowns[] = {
    { -1, 1, 0 }, { 0, 1, 1 },  { 1, 0, 1 },  { 2, 1, 0 },  { 3, 1, 0 },  { 10, 1, 0 },
    { 22, 1, 0 }, { 41, 1, 0 }, { 42, 1, 0 }, { 43, 1, 0 }, { 44, 1, 0 }, { 45, 1, 0 },
    { 46, 1, 0 }, { 47, 1, 0 }, { 48, 1, 0 }, { 49, 1, 0 }, { 52, 1, 0 },
};

int
RS_Chat_CrownIsStaff(int crown)
{
    int const count = (int)(sizeof(k_chat_crowns) / sizeof(k_chat_crowns[0]));

    if( crown < 0 || crown >= count )
        return 0;
    return k_chat_crowns[crown].staff;
}

int
RS_Chat_InTutorialArea(
    int world_x,
    int world_z)
{
    int inside = 0;

    /* deob Statics.method6894, in its order: the island, the cave under it,
     * and then the mainland corner the island's box overlaps is taken out. */
    if( world_x >= 3053 && world_x <= 3156 && world_z >= 3056 && world_z <= 3136 )
        inside = 1;
    if( world_x >= 3072 && world_x <= 3118 && world_z >= 9492 && world_z <= 9535 )
        inside = 1;
    if( inside && world_x >= 3139 && world_x <= 3199 && world_z >= 3008 && world_z <= 3062 )
        inside = 0;
    return inside;
}

int
RS_Chat_CrownImage(
    int crown,
    int* out_ignorable)
{
    int const count = (int)(sizeof(k_chat_crowns) / sizeof(k_chat_crowns[0]));

    if( out_ignorable )
        *out_ignorable = 1;
    if( crown < 0 || crown >= count )
        return -1;
    if( out_ignorable )
        *out_ignorable = k_chat_crowns[crown].ignorable;
    return k_chat_crowns[crown].image;
}

void
RS_Chat_CrownedName(
    int crown,
    char const* name,
    char* out,
    size_t cap)
{
    int const image = RS_Chat_CrownImage(crown, NULL);

    assert(name);
    assert(out);
    assert(cap > 0);
    if( image >= 0 )
        snprintf(out, cap, "<img=%d>%s", image, name);
    else
        snprintf(out, cap, "%s", name);
}

int
RS_Chat_PublicType(
    int crown,
    int autotyper)
{
    if( RS_Chat_CrownIsStaff(crown) )
        return autotyper ? 91 : RS_CHAT_TYPE_PUBLIC_MOD;
    return autotyper ? 90 : RS_CHAT_TYPE_PUBLIC;
}

/* Java's Character tests over the cp1252 bytes a line is made of: ASCII, the
 * Latin-1 letters, and cp1252's own S/Z/OE/Y-diaeresis pairs and f-hook. */
static int
cp1252_is_upper(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) || c == 0x8a || c == 0x8c ||
           c == 0x8e || c == 0x9f;
}

static int
cp1252_is_lower(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 0xdf && c != 0xf7) || c == 0x9a || c == 0x9c || c == 0x9e ||
           c == 0x83 || c == 0xb5;
}

static int
cp1252_is_letter(unsigned char c)
{
    return cp1252_is_upper(c) || cp1252_is_lower(c) || c == 0xaa || c == 0xba;
}

static unsigned char
cp1252_lower(unsigned char c)
{
    if( (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) )
        return (unsigned char)(c + 0x20);
    if( c == 0x8a || c == 0x8c || c == 0x8e )
        return (unsigned char)(c + 0x10);
    if( c == 0x9f )
        return 0xff;
    return c;
}

/* Character.toTitleCase, less the two the reference leaves alone (181, the
 * micro sign, and 402, f-hook: cp1252 0x83). */
static unsigned char
cp1252_title(unsigned char c)
{
    if( (c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7) )
        return (unsigned char)(c - 0x20);
    if( c == 0x9a || c == 0x9c || c == 0x9e )
        return (unsigned char)(c - 0x10);
    if( c == 0xff )
        return 0x9f;
    return c;
}

void
RS_Chat_SentenceCase(
    char const* text,
    char* out,
    size_t cap)
{
    /* 2: a sentence starts; 1: after a space or symbol; 0: after a letter. */
    int state = 2;
    size_t i = 0;

    assert(text);
    assert(out);
    assert(cap > 0);
    for( ; text[i] != '\0' && i + 1 < cap; i++ )
    {
        unsigned char c = (unsigned char)text[i];

        if( state == 0 )
            c = cp1252_lower(c);
        else if( state == 2 || cp1252_is_upper(c) )
            c = cp1252_title(c);
        if( cp1252_is_letter(c) )
            state = 0;
        else if( c == '.' || c == '?' || c == '!' )
            state = 2;
        else if( c == ' ' || c == 0xa0 )
        {
            if( state != 2 )
                state = 1;
        }
        else
            state = 1;
        out[i] = (char)c;
    }
    out[i] = '\0';
}

char const*
RS_Chat_Uncrowned(char const* name)
{
    int const count = (int)(sizeof(k_chat_crowns) / sizeof(k_chat_crowns[0]));
    char prefix[16];

    assert(name);
    for( int i = 0; i < count; i++ )
    {
        int n;

        if( k_chat_crowns[i].image < 0 )
            continue;
        n = snprintf(prefix, sizeof(prefix), "<img=%d>", k_chat_crowns[i].image);
        if( strncmp(name, prefix, (size_t)n) == 0 )
            return name + n;
    }
    return name;
}

void
RS_ServerState_EscapeTags(
    char const* text,
    char* out,
    size_t cap)
{
    size_t written = 0;

    assert(text);
    assert(out);
    assert(cap > 0);
    for( ; *text; text++ )
    {
        char const* piece = *text == '<' ? "<lt>" : *text == '>' ? "<gt>" : NULL;
        size_t const piece_len = piece ? 4 : 1;
        if( written + piece_len >= cap )
            break;
        if( piece )
            memcpy(out + written, piece, piece_len);
        else
            out[written] = *text;
        written += piece_len;
    }
    out[written] = '\0';
}
