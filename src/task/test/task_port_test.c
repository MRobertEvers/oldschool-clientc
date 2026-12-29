/* First in, first out, at any mix of puts and takes. */
#include "task/task_port.h"

#include "task/test/task_test.h"

int
main(void)
{
    struct TaskPort port = { 0 };
    struct TaskMsg msg;
    int put = 0;
    int taken = 0;
    int wrong = 0;

    CHECK(!TaskPort_Take(&port, &msg), "empty");
    /* It never empties while it moves 100,000 through. */
    for( int i = 0; i < 100000; i++ )
    {
        TaskPort_Put(&port, (struct TaskMsg){ .type = TASK_MSG_FORGET, .arg = put++ });
        if( i % 1000 < 950 )
            wrong += !TaskPort_Take(&port, &msg) || msg.arg != taken++;
    }
    CHECK(port.capacity < 20000, "it moves down rather than growing for ever");
    while( TaskPort_Take(&port, &msg) )
        wrong += msg.arg != taken++;
    CHECK(wrong == 0 && taken == put, "in order, none lost");
    TaskPort_Put(&port, (struct TaskMsg){ .type = TASK_MSG_PART, .parcel = number(1) });
    TaskPort_Clear(&port);
    CHECK(!TaskPort_Take(&port, &msg), "cleared, parcels too");
    return test_end("task_port");
}
