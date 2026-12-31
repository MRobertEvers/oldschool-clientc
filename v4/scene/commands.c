#include "scene/commands.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

static void*
new_buffer(
    size_t bytes,
    int command_bytes)
{
    struct CommandBuffer* const b = ToriMem_Calloc(ToriMem_Process(), 1, bytes);

    assert(b);
    b->command_bytes = command_bytes;
    return b;
}

static void
free_buffer(struct CommandBuffer* b)
{
    ToriMem_Free(ToriMem_Process(), b->commands);
    ToriMem_Free(ToriMem_Process(), b);
}

static void const*
take_next_command(struct CommandBuffer* b)
{
    if( b->read_count == b->count )
        return NULL;
    return (char const*)b->commands + (size_t)b->read_count++ * (size_t)b->command_bytes;
}

_Static_assert(
    offsetof(
        struct SceneCommands,
        buffer) == 0 &&
        offsetof(
            struct MixerCommands,
            buffer) == 0,
    "new_buffer and free_buffer take either");

struct SceneCommands*
SceneCommands_New(void)
{
    return new_buffer(sizeof(struct SceneCommands), (int)sizeof(struct SceneCommand));
}

void
SceneCommands_Free(struct SceneCommands* c)
{
    if( c )
        free_buffer(&c->buffer);
}

struct SceneCommand const*
SceneCommands_TakeNext(struct SceneCommands* c)
{
    assert(c);
    return take_next_command(&c->buffer);
}

struct MixerCommands*
MixerCommands_New(void)
{
    return new_buffer(sizeof(struct MixerCommands), (int)sizeof(struct MixerCommand));
}

void
MixerCommands_Free(struct MixerCommands* c)
{
    if( c )
        free_buffer(&c->buffer);
}

/* The next command for the mixer. NULL: all are read. */
struct MixerCommand const*
MixerCommands_TakeNext(struct MixerCommands* c)
{
    assert(c);
    return take_next_command(&c->buffer);
}

uint64_t
CommandBuffer_WriteCommand(
    struct CommandBuffer* b,
    void const* command)
{
    assert(b);
    assert(command);
    if( b->read_count == b->count )
        CommandBuffer_DiscardAll(b);
    if( b->count == b->capacity )
    {
        b->capacity = b->capacity ? b->capacity * 2 : 256;
        b->commands = ToriMem_Realloc(
            ToriMem_Process(), b->commands, (size_t)b->capacity * (size_t)b->command_bytes);
        assert(b->commands);
    }
    memcpy(
        (char*)b->commands + (size_t)b->count * (size_t)b->command_bytes,
        command,
        (size_t)b->command_bytes);
    b->count++;
    return b->discarded_count + (uint64_t)b->count;
}

uint64_t
CommandBuffer_GetLastRead(struct CommandBuffer const* b)
{
    assert(b);
    return b->discarded_count + (uint64_t)b->read_count;
}

int
CommandBuffer_CountUnread(struct CommandBuffer const* b)
{
    assert(b);
    return b->count - b->read_count;
}

void
CommandBuffer_DiscardAll(struct CommandBuffer* b)
{
    assert(b);
    b->discarded_count += (uint64_t)b->count;
    b->count = 0;
    b->read_count = 0;
}
