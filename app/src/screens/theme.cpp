// ps5-discord - The active theme: switching, the page's gradient, the start-up copy.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "core/save_file.hpp"
#include "screens/style.hpp"
#include "ui/components/component.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace screens::style
{

using hui::gfx::DrawList;
using hui::gfx::MeshVertex;
using hui::gfx::Rect;

namespace
{

constexpr Rect kScreen{0, 0, 1920, 1080};
int active_id = 0;
int saved_id = -1;
std::string store;

// Where a point lies along a CSS linear gradient that fills box: t = a*x + b*y + c, 0..1.
struct Axis
{
    float a, b, c;
    float at(float x, float y) const
    {
        return a * x + b * y + c;
    }
};

Axis axis_of(const theme_data &t, const Rect &box)
{
    const float angle = t.angle * 3.14159265f / 180.0f;
    const float dx = std::sin(angle), dy = -std::cos(angle);
    const float length = std::fabs(box.w * dx) + std::fabs(box.h * dy);
    return {dx / length, dy / length, 0.5f - (box.cx() * dx + box.cy() * dy) / length};
}

Color color_at(const theme_data &t, float p)
{
    if (p <= t.at[0])
        return Color::rgb(t.stop[0]);
    for (int i = 1; i < t.stops; ++i)
        if (p <= t.at[i])
            return mix(Color::rgb(t.stop[i - 1]), Color::rgb(t.stop[i]),
                       (p - t.at[i - 1]) / std::max(1e-6f, t.at[i] - t.at[i - 1]));
    return Color::rgb(t.stop[t.stops - 1]);
}

struct Point
{
    float x, y;
};

// Keeps the part of a convex shape where sign * (t - limit) >= 0.
int cut(const Point *in, int count, Point *out, const Axis &axis, float limit, float sign)
{
    int n = 0;
    for (int i = 0; i < count; ++i)
    {
        const Point p = in[i], q = in[(i + 1) % count];
        const float dp = sign * (axis.at(p.x, p.y) - limit), dq = sign * (axis.at(q.x, q.y) - limit);
        if (dp >= 0.0f)
            out[n++] = p;
        if ((dp > 0.0f && dq < 0.0f) || (dp < 0.0f && dq > 0.0f))
        {
            const float s = dp / (dp - dq);
            out[n++] = {p.x + (q.x - p.x) * s, p.y + (q.y - p.y) * s};
        }
    }
    return n;
}

// One band per pair of stops, cut out of r: colour is linear inside a band, so the
// vertices' own colours give the exact gradient at any angle.
void paint_gradient(DrawList &list, const theme_data &t, const Rect &box, const Rect &r, float top, float bottom)
{
    const Axis axis = axis_of(t, box);
    for (int band = 0; band <= t.stops; ++band)
    {
        Point a[8] = {{r.x, r.y}, {r.x + r.w, r.y}, {r.x + r.w, r.y + r.h}, {r.x, r.y + r.h}}, b[8];
        int n = 4;
        if (band > 0)
        {
            n = cut(a, n, b, axis, t.at[band - 1], 1.0f);
            std::copy(b, b + n, a);
        }
        if (band < t.stops)
        {
            n = cut(a, n, b, axis, t.at[band], -1.0f);
            std::copy(b, b + n, a);
        }
        if (n < 3)
            continue;
        MeshVertex v[8];
        for (int i = 0; i < n; ++i)
        {
            const Color c = color_at(t, axis.at(a[i].x, a[i].y));
            v[i] = {a[i].x, a[i].y, c.r, c.g, c.b, top + (bottom - top) * (a[i].y - r.y) / r.h};
        }
        list.convex(v, n);
    }
}

} // namespace

bool set_theme(int id)
{
    if (id < 0 || id >= THEME_COUNT)
        id = 0;
    if (id == active_id)
        return false;
    active_id = id;
    active_theme = theme_by_id(id);
    active_roles = roles_of(*active_theme);
    return true;
}

int theme_id()
{
    return active_id;
}

void open_theme_store(std::string path)
{
    store = std::move(path);
    std::string data;
    if (hui::save::read_file(store, &data, 16))
        set_theme(saved_id = std::atoi(data.c_str()));
}

void remember_theme(int id)
{
    if (store.empty() || id == saved_id)
        return;
    saved_id = id;
    hui::save::write_atomic(store, std::to_string(id) + "\n"); // a failure only costs the colour until the settings are read, at each start
}

void paint_page(DrawList &list, const Rect &r, float top, float bottom)
{
    if (active_theme->stops > 0)
        paint_gradient(list, *active_theme, kScreen, r, top, bottom);
    else if (top == 1.0f && bottom == 1.0f)
        list.rounded_rect(r, 0.0f, kGround);
    else
        list.gradient_rect(r, 0.0f, kGround.with_alpha(top), kGround.with_alpha(bottom));
}

void paint_swatch(DrawList &list, const theme_data &t, const Rect &r, float radius)
{
    if (t.stops == 0)
    {
        list.rounded_rect(r, radius, Color::rgb(t.role[THEME_GROUND]));
        return;
    }
    // ponytail: square corners; the caller's frame rounds them off. Clip to a rounded mask if one ever shows.
    const float in = radius * 0.3f;
    list.rounded_rect(r, radius, color_at(t, 0.5f));
    paint_gradient(list, t, r.inset(in), r.inset(in), 1.0f, 1.0f);
}

const theme_data &stock_art(float dt)
{
    static const theme_data *shown = active_theme, *wanted = active_theme;
    static float waited = 0.0f;
    static bool first = true; // at the start there is nothing to wait for
    waited = wanted == active_theme ? waited + dt : 0.0f; // each step through the list starts the wait again
    wanted = active_theme;
    if (first || waited > 0.6f)
        shown = active_theme;
    first = false;
    return *shown;
}

bool light()
{
    return active_theme->light != 0;
}

hui::ui::Theme widget_theme()
{
    hui::ui::Theme t = hui::ui::default_theme();
    if (active_id == 0) // the default keeps its frosted blue note
        return t;
    t.success = kOnline;
    t.warning = kIdle;
    t.danger = kDnd;
    t.page = kGround;
    t.surface = kRaisedHigh.with_alpha(0.94f);
    t.surface_high = kTrack;
    t.text = kText;
    t.text_muted = kDim;
    t.primary = t.accent = kAccent;
    t.on_primary = kOnAccent;
    t.outline = kStrong.with_alpha(0.16f);
    return t;
}

Color page_at(float x, float y)
{
    return active_theme->stops > 0 ? color_at(*active_theme, axis_of(*active_theme, kScreen).at(x, y)) : kGround;
}

} // namespace screens::style
