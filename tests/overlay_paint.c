// SPDX-License-Identifier: AGPL-3.0-or-later
// The overlay's art in a theme's colours. Every twin, painted in the default theme, must look
// like the piece shipped for it: that holds the art, the inks' order and the roles together.
//   overlay-paint-test                 the check
//   overlay-paint-test <theme> <dir>   a theme's art, for overlay/tools/preview.py
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/overlay_paint.h"
#include "../src/png_circle.h"
#include "../src/themes.h"

#define ART "app/assets/overlay/"
static unsigned char file[4 << 20];

static size_t load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    const size_t n = fread(file, 1, sizeof file, f);
    fclose(f);
    assert(n < sizeof file);
    return n;
}

static void paint_to(const char *name, int theme, const char *path)
{
    char from[300];
    snprintf(from, sizeof from, ART "ink/%s", name);
    const size_t n = load(from);
    assert(n && n < 256 * 1024); // src/overlay.c's buffer
    FILE *out = fopen(path, "wb");
    assert(out && overlay_paint(file, n, theme, out) == 0 && fclose(out) == 0);
}

int main(int argc, char **argv)
{
    char path[600];
    int twins = 0;
    DIR *dir = opendir(ART "ink");
    assert(dir);
    for (struct dirent *e; (e = readdir(dir));) {
        if (e->d_name[0] == '.') continue;
        twins++;
        if (argc > 2) {
            snprintf(path, sizeof path, "%s/%s", argv[2], e->d_name);
            paint_to(e->d_name, atoi(argv[1]), path);
            continue;
        }
        snprintf(path, sizeof path, "%s.painted.png", argv[0]);
        paint_to(e->d_name, 0, path);
        unsigned char *got, *want;
        int w, h, w2, h2;
        assert(png_decode(file, load(path), &got, &w, &h) == 0);
        remove(path);
        snprintf(path, sizeof path, ART "%s", e->d_name);
        assert(png_decode(file, load(path), &want, &w2, &h2) == 0 && w == w2 && h == h2);
        double off = 0;
        // The pad's marks get a disc in the twins, the outlined chips (L1, OPTIONS) take the label
        // colour and the empty face the disc's: the default look has shades of its own there.
        const int differs = !strncmp(e->d_name, "glyph_", 6) || !strncmp(e->d_name, "chip_l1", 7) ||
                            !strncmp(e->d_name, "chip_r1", 7) || !strncmp(e->d_name, "chip_options", 12) || !strncmp(e->d_name, "avatar_none", 11);
        for (int i = 0; i < w * h; i++) {
            for (int c = 0; c < 3; c++)
                off += differs ? 0 : abs(got[i * 4 + c] - want[i * 4 + c]) * want[i * 4 + 3] / 255.0;
            assert(!strncmp(e->d_name, "glyph_", 6) || got[i * 4 + 3] == want[i * 4 + 3]);
        }
        off /= w * h * 3;
        if (off > 1.5) fprintf(stderr, "%s is off by %.2f\n", e->d_name, off);
        assert(off <= 1.5);
        free(got);
        free(want);
    }
    closedir(dir);
    assert(twins == 63); // a piece added or lost: draw the art again and count
    // Art from another build is refused, not painted wrong.
    unsigned char px[4] = {OVERLAY_INKS, 0, 0, 255};
    FILE *f = tmpfile(), *out = tmpfile();
    assert(f && out && png_write(px, 1, 1, f) == 0);
    rewind(f);
    const size_t n = fread(file, 1, sizeof file, f);
    assert(overlay_paint(file, n, 0, out) != 0 && overlay_paint(file, n / 2, 0, out) != 0);
    fclose(f);
    fclose(out);
    printf("overlay paint: %d pieces ok\n", twins);
    return 0;
}
