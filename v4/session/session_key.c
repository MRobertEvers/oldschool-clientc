#include "session/session_key.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

void
SessionKey_WriteText(
    struct SessionKey const* key,
    char text[SESSION_KEY_TEXT_SIZE])
{
    int length;

    assert(key);
    assert(text);
    length = snprintf(
        text,
        SESSION_KEY_TEXT_SIZE,
        "%d,%d,%d,%d,%d,%d,%d",
        (int)key->seed[0],
        (int)key->seed[1],
        (int)key->seed[2],
        (int)key->seed[3],
        key->player.slot,
        key->player.staff_mod_level,
        key->player.member ? 1 : 0);
    for( int i = 0; i < 4 && key->has_older_seed; i++ )
        length += snprintf(
            text + length,
            (size_t)(SESSION_KEY_TEXT_SIZE - length),
            ",%d",
            (int)key->older_seed[i]);
    assert(length < SESSION_KEY_TEXT_SIZE);
}

/* Numbers with a comma between them, and nothing else. How many; -1: that is not all it is, or it
 * has more than `most`. */
static int
read_numbers(
    char const* text,
    int* numbers,
    int most)
{
    for( int count = 0; count < most; count++ )
    {
        int used = 0;

        if( sscanf(text, "%d%n", &numbers[count], &used) != 1 )
            return -1;
        text += used;
        if( *text == '\0' )
            return count + 1;
        if( *text++ != ',' )
            return -1;
    }
    return -1;
}

bool
SessionKey_ReadText(
    char const* text,
    struct SessionKey* key)
{
    enum
    {
        WITHOUT_OLDER = 7,
        WITH_OLDER = 11
    };
    int number[WITH_OLDER];
    int count;

    assert(text);
    assert(key);
    count = read_numbers(text, number, WITH_OLDER);
    if( (count != WITHOUT_OLDER && count != WITH_OLDER) || number[4] < 0 || number[5] < 0 ||
        number[6] < 0 || number[6] > 1 )
        return false;
    *key = (struct SessionKey){
        .has_older_seed = count == WITH_OLDER,
        .player = { .slot = number[4], .staff_mod_level = number[5], .member = number[6] == 1 },
    };
    for( int i = 0; i < 4; i++ )
    {
        key->seed[i] = number[i];
        if( key->has_older_seed )
            key->older_seed[i] = number[WITHOUT_OLDER + i];
    }
    return true;
}
