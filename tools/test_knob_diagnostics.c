// Host fault injection. Compile with -I. and modules/encoder/{contact,knob_store,
// knob_output,knob_verify}.c. Include knobs.c here only, to access its diagnostic FIFO.
#include "modules/encoder/knobs.c"
#include <assert.h>
#include <stdio.h>

void knob_slot_read(unsigned slot, void *data, unsigned size)
{
    (void)slot;
    memset(data, 0xff, size);
}

bool knob_slot_write(unsigned slot, const void *data, unsigned size)
{
    (void)slot;
    (void)data;
    (void)size;
    assert(false);
    return false;
}

static uint8_t reply[64];
static uint32_t clock_us;

static void command(uint8_t action, unsigned flags)
{
    const uint8_t request[64] = {KNOBS_CALIBRATE, 1, 1, action, 0, 1};
    knobs_command(request, 64, reply, clock_us);
    assert(reply[2] == OK && reply[32] == 1 && reply[33] == flags);
}

int main(void)
{
    const uint8_t cycle[4] = {0,2,3,1};
    uint8_t reference[32];
    for (unsigned flags = 0; flags < 4; ++flags) {
        clock_us = 0;
        knobs_init(0, clock_us);
        command(BEGIN, 0);
        for (unsigned pass = 0; pass < 2; ++pass) {
            if (flags & (1u << pass)) {
                // Fill only the saved-parameter decoder before its first
                // release. The parallel candidate filters must remain valid.
                ContactPin *pin = &decoder[0].input.pin[1 - pass];
                pin->count = CONTACT_EDGES;
                for (unsigned i = 0; i < CONTACT_EDGES; ++i)
                    pin->edge[i] = clock_us + 12500;
            }
            for (unsigned i = 1; i <= 80; ++i) {
                unsigned ba = cycle[(pass ? 3*i : i) % 4];
                clock_us += 12500;
                knobs_sample((uint8_t)(ba << 2), clock_us, false);
            }
            unsigned seen = pass ? flags : flags & 1;
            command(QUERY, seen);
            command(pass ? FINISH : NEXT, seen);
        }
        command(QUERY, flags);
        assert(reply[4] == RESULT && reply[7] == 100);
        if (!flags) memcpy(reference, reply, sizeof(reference));
        else assert(!memcmp(reference, reply, sizeof(reference)));
        command(CANCEL, 0);
    }
    puts("PASS: individual and combined overflow flags, unchanged candidate reports");
    return 0;
}
