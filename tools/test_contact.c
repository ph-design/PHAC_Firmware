// From the repository root:
// cc -std=c11 -O2 tools/test_contact.c modules/encoder/contact.c -o test_contact
// ./test_contact build/scope/uniform-174517.csv build/scope/validation-Y.csv
#include "../modules/encoder/contact.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const ContactParams preset[2] = {{5000,25,25000}, {18000,25,25000}};
static const uint8_t cycle[] = {0,2,3,1};
static ContactCal cal;
static ContactCal edge_only;

static void test_clean(void)
{
    const unsigned rates[] = {300,625,1250,2500,5000,12500,20000};
    ContactParams p = {25000,25,35000};
    for (unsigned k = 0; k < sizeof(rates)/sizeof(*rates); ++k) {
        for (int start = 0; start < 4; ++start) {
            for (int sign = -1; sign <= 1; sign += 2) {
                Contact s;
                uint32_t t = UINT32_MAX - 40000;
                contact_init(&s, p, cycle[start], t);
                int net = 0;
                for (int i = 1; i <= 400; ++i) {
                    t += rates[k];
                    net += contact_feed(&s, cycle[(start + sign*i + 400) % 4], t);
                }
                net += contact_feed(&s, cycle[start], t + 100000);
                assert(!s.input.overflow && !s.input.invalid);
                assert(net == 400 * sign);
                assert(s.motion.positive + s.motion.negative == 400);
            }
        }
    }
}

// A valid two-phase path must survive an uneven duty cycle even when
// multiple steps fit inside the configured open-contact gap.
static void test_variable_phase(void)
{
    const unsigned times[][4] = {
        {28000,8504,8504,8504}, {25512,8504,8504,8504},
        {4000,1250,1250,1250}, {320,960,6400,1800}, {240,820,1480,2200}
    };
    for (unsigned k = 0; k < sizeof(times)/sizeof(*times); ++k) {
        for (unsigned phase = 0; phase < 4; ++phase) {
            for (int start = 0; start < 4; ++start) {
                for (int sign = -1; sign <= 1; sign += 2) {
                    Contact s;
                    ContactParams p = {18000,25,0};
                    uint32_t t = 0, flush = 127;
                    uint8_t ba = cycle[start];
                    contact_init(&s,p,ba,t);
                    for (int i = 0; i < 240; ++i) {
                        unsigned interval = times[k][(i + phase) % 4];
                        // The last waveform accelerates and slows down.
                        if (k == 4) interval *= (unsigned)(1 + abs(120 - i)/15);
                        t += interval;
                        while (flush < t) {
                            contact_feed(&s,ba,flush);
                            flush += 128;
                        }
                        ba = cycle[(start + sign*(i+1) + 240) % 4];
                        contact_feed(&s,ba,t);
                    }
                    contact_feed(&s,ba,t+100000);
                    assert(!s.input.overflow && !s.input.invalid);
                    assert(s.motion.positive == (sign > 0 ? 240u : 0u));
                    assert(s.motion.negative == (sign < 0 ? 240u : 0u));
                }
            }
        }
    }
}

// Every edge briefly returns to its previous state. Include short pulses
// rejected by the 25 us threshold and bounce that passes that threshold.
static void test_fast_chatter(void)
{
    const unsigned rates[] = {12500,5000,2500,1250};
    const ContactParams filters[] = {{1000,25,0}, {5000,25,25000}, {18000,25,25000}};
    const unsigned bounce[][2] = {{16,32}, {80,200}, {120,300}};
    for (unsigned k = 0; k < 4; ++k)
    for (unsigned p = 0; p < 3; ++p)
    for (unsigned b = 0; b < 3; ++b)
    for (int start = 0; start < 4; ++start)
    for (int sign = -1; sign <= 1; sign += 2) {
        Contact s;
        uint8_t ba = cycle[start];
        uint32_t t = 0, flush = 127;
        contact_init(&s, filters[p], ba, t);
        for (int i = 1; i <= 240; ++i) {
            // Last waveform: A and B open for 25% and 50% of each cycle.
            unsigned dt = rates[k];
            t += b == 2 ? (ba & 1 ? dt/2 : 3*dt/2) : dt;
            uint8_t next = cycle[(start + sign*i + 240) % 4];
            for (unsigned j = 0; j < 3; ++j) {
                uint32_t edge = t + (j ? bounce[b][j-1] : 0);
                while (flush < edge) {
                    contact_feed(&s, s.input.raw, flush);
                    flush += 128;
                }
                contact_feed(&s, j == 1 ? ba : next, edge);
            }
            ba = next;
        }
        contact_feed(&s, ba, t + 100000);
        assert(!s.input.invalid && !s.input.overflow);
        assert(s.motion.positive == (sign > 0 ? 240u : 0u));
        assert(s.motion.negative == (sign < 0 ? 240u : 0u));
    }
}

static void feed_rebound(Contact *s, ContactParams params, int sign,
                         uint32_t start, unsigned interval,
                         unsigned bounce_a, unsigned bounce_b)
{
    uint8_t ba = cycle[0];
    uint32_t t = start;
    contact_init(s, params, ba, t);
    for (unsigned i = 1; i <= 240; ++i) {
        t += interval;
        uint8_t next = cycle[(sign * (int)i + 240) % 4];
        contact_feed(s, next, t);
        contact_feed(s, ba, t + bounce_a);
        contact_feed(s, next, t + bounce_b);
        ba = next;
    }
    contact_feed(s, ba, t + 100000u);
}

static void test_burst_boundary(void)
{
    for (unsigned p = 0; p < 2; ++p)
    for (int sign = -1; sign <= 1; sign += 2) {
        Contact s;
        feed_rebound(&s, preset[p], sign, 0, 1250, 120, 600);
        assert(!s.input.invalid && !s.input.overflow);
        assert(s.motion.positive == (sign > 0 ? 240u : 0u));
        assert(s.motion.negative == (sign < 0 ? 240u : 0u));

        feed_rebound(&s, preset[p], sign, 0, 1250, 120, 601);
        assert(s.motion.positive < 240 && s.motion.negative < 240);
    }
}

static void test_fast_wrap(void)
{
    for (unsigned p = 0; p < 2; ++p)
    for (int sign = -1; sign <= 1; sign += 2) {
        Contact s;
        feed_rebound(&s, preset[p], sign, UINT32_MAX - 50000u,
                     1250, 120, 300);
        assert(!s.input.invalid && !s.input.overflow);
        assert(s.motion.positive == (sign > 0 ? 240u : 0u));
        assert(s.motion.negative == (sign < 0 ? 240u : 0u));
    }
}

static void test_chatter(void)
{
    Contact s;
    contact_init(&s, preset[0], 3, 0);
    assert(!contact_feed(&s, 2, 50));
    assert(!contact_feed(&s, 3, 70)); // low for only 20 us
    assert(!contact_feed(&s, 2, 2000));
    assert(!contact_feed(&s, 3, 3000));
    assert(!contact_feed(&s, 2, 6000)); // bridge a 3 ms high interval
    assert(!contact_feed(&s, 2, 7024));
    assert(contact_feed(&s, 2, 7025) == -1);
    assert(!contact_feed(&s, 3, 8000));
    assert(!contact_feed(&s, 3, 38024));
    assert(contact_feed(&s, 3, 38025) == 1);
    assert(!contact_feed(&s, 3, 100000));
    contact_init(&s, preset[1], 3, 0);
    contact_feed(&s, 1, 1000);
    contact_feed(&s, 3, 17000);
    contact_feed(&s, 1, 32000);
    contact_feed(&s, 1, 130000);
    assert(s.motion.positive == 1 && !s.motion.negative);
    contact_init(&s, preset[1], 3, 0);
    contact_feed(&s, 0, 300);
    assert(!contact_feed(&s, 0, 100000));
    assert(s.input.invalid == 1);
    // Chatter on A alone cannot establish motion.
    contact_init(&s, preset[1], 0, 0);
    for (unsigned i = 1; i <= 80; ++i) {
        uint32_t t = i * 1250;
        uint8_t a = i & 1;
        contact_feed(&s, a, t);
        contact_feed(&s, a ^ 1, t + 80);
        contact_feed(&s, a, t + 200);
    }
    contact_feed(&s, 0, 200000);
    assert(!s.motion.positive && !s.motion.negative);
}

// A DMA block ending at 1535 us knows nothing about the sample at 1536.
// Flushing its previous level at 1536 would preempt the cancelling edge.
static uint32_t first_heartbeat(uint32_t start, unsigned period)
{
    return start + (period - 1u) - start % period;
}

static void test_deadline(void)
{
    const ContactParams p = {0,0,1024};
    const uint32_t times[] = {128,512,1536};
    const uint8_t pins[] = {1,3,1};
    for (unsigned period = 128; period <= 512; period *= 4) {
        Contact s;
        contact_init(&s, p, 3, 0);
        uint8_t prev = 3;
        uint32_t next = first_heartbeat(0, period);
        unsigned i = 0;
        for (uint32_t end = period; end <= 4096; end += period) {
            while (i < 3 && times[i] < end) {
                assert(contact_feed(&s, pins[i], times[i]) == (i == 0));
                prev = pins[i++];
            }
            assert(!contact_feed(&s, prev, next));
            next += period;
        }
        assert(s.motion.positive == 1 && !s.motion.negative);
    }
}

// Each simulated release can bounce, with a known total number of steps.
static void spin(uint32_t *t, int dir, int steps, bool chatter)
{
    uint8_t old = 0;
    for (int i = 1; i <= steps; ++i) {
        uint8_t ba = cycle[(4 + dir*(i % 4)) % 4];
        *t += 12500;
        contact_cal_feed(&cal, ba, *t);
        if (chatter && (ba & ~old)) {
            contact_cal_feed(&cal, old, *t + 2800);
            contact_cal_feed(&cal, ba, *t + 3400);
        }
        old = ba;
    }
    *t += 100000;
}

static bool calibrate(int sign, int cw, int ccw, bool chatter, ContactResult *r)
{
    uint32_t t = UINT32_MAX - 70000;
    contact_cal_start(&cal, 0, t, sign, 3);
    spin(&t, sign, cw, chatter);
    contact_cal_next(&cal, 0, t);
    spin(&t, -sign, ccw, chatter);
    return contact_cal_finish(&cal, t, r);
}

static void test_search(void)
{
    ContactResult r;
    for (int sign = -1; sign <= 1; sign += 2) {
        assert(calibrate(sign, 240, 240, false, &r));
        assert(r.cw == 240 && r.ccw == -240 && r.quality == 100);
        assert(!r.params.close_us && !r.params.reverse_us);
        assert(calibrate(sign, 240, 240, true, &r));
        assert(r.cw == 240 && r.ccw == -240 && !r.wrong);
        assert(r.params.close_us >= 2800 || r.params.reverse_us >= 2800);
        assert(!calibrate(sign, 0, 0, false, &r));
        assert(!calibrate(sign, 240, 80, false, &r));
        assert(!r.quality);
        uint32_t t = 0;
        contact_cal_start(&cal, 0, t, sign, 3);
        spin(&t, sign, 240, false);
        contact_cal_next(&cal, 0, t);
        spin(&t, sign, 240, false);
        assert(!contact_cal_finish(&cal, t, &r));
    }
}

typedef struct {
    unsigned axis, start, stop;
    int expected;
    unsigned opposite;
} Window;

// One identical input trace drives all 33 calibration candidates. Check their
// internal positive/negative counts separately so cancelling errors cannot hide.
static void compare_candidates(void)
{
    for (unsigned i = 0; i < CONTACT_GAPS; ++i) {
        assert(!cal.input[i].overflow && !edge_only.input[i].overflow);
        assert(cal.input[i].invalid == edge_only.input[i].invalid);
        for (unsigned k = 0; k < CONTACT_WAITS; ++k) {
            assert(cal.motion[i][k].positive == edge_only.motion[i][k].positive);
            assert(cal.motion[i][k].negative == edge_only.motion[i][k].negative);
        }
    }
}

static void replay(const char *path, Window w, unsigned flush_us)
{
    FILE *fp = fopen(path, "r");
    if (!fp) {
        perror(path);
        exit(1);
    }
    char line[128];
    Contact s;
    uint8_t prev = 0;
    uint32_t last = 0, next = 0, evaluated = 0;
    bool started = false, have_baseline = false;
    int net = 0;
    while (fgets(line, sizeof(line), fp)) {
        unsigned t,x,y,seg;
        if (sscanf(line, "%u,%u,%u,%u", &t, &x, &y, &seg) != 4) continue;
        assert(seg == 0);
        if (t >= w.stop * 1000000u) break;
        if (have_baseline && t >= w.start * 1000000u) {
            if (!started) {
                started = true;
                last = w.start * 1000000u;
                contact_init(&s, preset[w.axis], prev, last);
                contact_cal_start(&cal, prev, last, w.axis ? -1 : 1, 3);
                evaluated = last;
                if (flush_us) next = first_heartbeat(last, flush_us);
            }
            // End each DMA block on its last actual sample, after any edge.
            while (flush_us && next < t) {
                net += contact_feed(&s, prev, next);
                // knobs_sample evaluates calibration every edge or after at
                // least 500 us on the 128 us grid. Also test fixed 512 us.
                if (flush_us != 128 || next - evaluated >= 500) {
                    contact_cal_feed(&cal, prev, next);
                    evaluated = next;
                }
                next += flush_us;
            }
            uint8_t ba = (uint8_t)(w.axis ? y : x);
            net += contact_feed(&s, ba, t);
            if (ba != prev) {
                contact_cal_feed(&cal, ba, t);
                evaluated = t;
            }
        }
        last = t;
        prev = (uint8_t)(w.axis ? y : x);
        have_baseline = true;
    }
    fclose(fp);
    assert(started);
    while (flush_us && next <= last + 100000u) {
        net += contact_feed(&s, prev, next);
        if (flush_us != 128 || next - evaluated >= 500) {
            contact_cal_feed(&cal, prev, next);
            evaluated = next;
        }
        next += flush_us;
    }
    net += contact_feed(&s, prev, last + 100000u);
    contact_cal_feed(&cal, prev, last + 100000u);
    if (flush_us) compare_candidates();
    else edge_only = cal;
    unsigned opposite = w.expected > 0 ? s.motion.negative : s.motion.positive;
    if (!flush_us || net != w.expected || opposite != w.opposite)
        printf("%c %u-%us net %+d opposite %u diagonal %u\n",
               "XY"[w.axis], w.start, w.stop, net, opposite, (unsigned)s.input.invalid);
    assert(!s.input.overflow && !s.input.invalid && net == w.expected && opposite == w.opposite);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("Contact %zu bytes, ContactCal %zu bytes\n", sizeof(Contact), sizeof(ContactCal));
    test_clean();
    test_variable_phase();
    test_fast_chatter();
    test_burst_boundary();
    test_fast_wrap();
    test_chatter();
    test_deadline();
    test_search();
    // Counts from tools/encoder_sim.js, sim.uniform. These fixtures check
    // filter parity, not the physical turn count of a hand-operated knob.
    const Window captures[] = {
        {1,230,277,-2630,3}, {0,281,295,692,0}, {0,297,310,-819,0},
        {1,231,239,-376,0}, {1,241,260,-1326,0}, {1,266,275,-503,0},
        {0,283,294,612,0}, {0,298,308,-675,0},
        {1,810,816,235,0}, {1,817,830,-274,0}
    };
    for (unsigned i = 0; i < sizeof(captures)/sizeof(*captures); ++i) {
        int arg = i < 8 ? 1 : 2;
        if (arg >= argc) continue;
        replay(argv[arg], captures[i], 0);
        replay(argv[arg], captures[i], 100);
        replay(argv[arg], captures[i], 128);
        replay(argv[arg], captures[i], 512);
    }
    puts("contact tests passed");
    return 0;
}
