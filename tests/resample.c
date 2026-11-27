// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/resample.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

// One second after settling; nonzero phase also exercises tones that alias to DC.
static double tone_db(int rate, int up, int down, double hz)
{
    rs_state r;
    assert(rs_init(&r, up, down) == 0);
    double energy = 0;
    int count = 0;
    for (int base = 0; base < 2 * rate; base += 137) {
        float in[137], out[137 * RS_MAX_UP];
        int n = 2 * rate - base;
        if (n > 137)
            n = 137;
        for (int i = 0; i < n; i++)
            in[i] = (float)sin(2 * M_PI * hz * (base + i) / rate + 0.37);
        int got = rs_process(&r, in, n, out, 137 * RS_MAX_UP);
        assert(got > 0);
        if (base < rate)
            continue;
        for (int i = 0; i < got; i++) {
            energy += (double)out[i] * out[i];
            count++;
        }
    }
    assert(count > 0);
    return 10 * log10(2 * energy / count + 1e-30);
}

int main(void)
{
    const double hz[] = {1000, 6000, 7000, 9000, 12000, 20000};
    for (int down = 3; down <= 6; down += 3) {
        for (int i = 0; i < 6; i++) {
            double f = hz[i] * 3 / down;
            double db = tone_db(48000, 1, down, f);
            printf("48 kHz / %d: %5.0f Hz %7.2f dB\n", down, f, db);
            if (i == 0)
                assert(fabs(db) <= 0.5);
            else if (i == 1)
                assert(db >= -1);
            else if (i == 2)
                assert(db >= -3);
            else
                assert(db <= -60);
        }
    }
    const int routes[][3] = {{16000, 3, 1}, {8000, 6, 1}, {64000, 3, 4}};
    for (int i = 0; i < 3; i++) {
        double db = tone_db(routes[i][0], routes[i][1], routes[i][2], 1000);
        printf("%d Hz * %d / %d: 1000 Hz %7.2f dB\n", routes[i][0], routes[i][1], routes[i][2], db);
        assert(fabs(db) <= 0.5);
    }
    rs_state r;
    assert(rs_init(&r, 0, 1) == -1);
    assert(rs_init(&r, RS_MAX_UP + 1, 1) == -1);
    assert(rs_init(&r, 1, 0) == -1);
    assert(rs_init(&r, 1, RS_MAX_DOWN + 1) == -1);
    puts("resample: ok");
    return 0;
}
