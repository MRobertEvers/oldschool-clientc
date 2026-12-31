#include "world/sequence_timing.h"

#include "world/world_seq_table.h"

#include <assert.h>
#include <stddef.h>

int
SequenceTiming_FindFrame(
    struct World_SeqInfo const* sequence,
    uint64_t cycles,
    bool repeats_all)
{
    int const again = repeats_all ? 0
                      : sequence->frame_step > 0 && sequence->frame_step <= sequence->frame_count
                          ? sequence->frame_count - sequence->frame_step
                          : -1; /* from where on it goes round */
    int length = 0;
    int round = 0;
    int left;
    int frame = 0;

    assert(sequence);
    if( !sequence->frame_delays )
    {
        if( cycles < (uint64_t)sequence->frame_count )
            return (int)cycles;
        if( again < 0 )
            return -1;
        return again + (int)((cycles - (uint64_t)sequence->frame_count) %
                             (uint64_t)(sequence->frame_count - again));
    }
    for( int i = 0; i < sequence->frame_count; i++ )
    {
        length += sequence->frame_delays[i];
        round += i >= again ? sequence->frame_delays[i] : 0;
    }
    /* A frame ends when more than its time is over. */
    if( cycles > (uint64_t)length )
    {
        if( again < 0 )
            return -1;
        frame = again;
        left = (int)((cycles - (uint64_t)length - 1) % (uint64_t)round) + 1;
    }
    else
        left = (int)cycles;
    for( ; left > sequence->frame_delays[frame]; frame++ )
        left -= sequence->frame_delays[frame];
    return frame;
}

/* A frame ends when more than its time is over: so the first one is a cycle longer. */
int
SequenceTiming_MeasureDuration(struct World_SeqInfo const* sequence)
{
    int cycles = 1;

    assert(sequence);
    if( !sequence->frame_delays )
        return sequence->frame_count;
    for( int i = 0; i < sequence->frame_count; i++ )
        cycles += sequence->frame_delays[i];
    return cycles;
}
