#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Half-open native sensor pixel rectangle. No rotation, scaling, or millimeters
 * are implied. Consumers validate it against the frame's actual dimensions. */
typedef struct { unsigned x, y, width, height; } monitor_panel_rect_t;

/* Native pixel centers, with four consecutive perimeter corners in either
 * winding. Segment order is a,b,c,d,e,f,g: top, upper right, lower right,
 * bottom, lower left, upper left, middle, as seen on the actual panel.
 * A clear bit means unknown geometry, never an observed unlit segment. */
typedef struct { uint16_t x, y; } monitor_panel_point_t;
typedef struct { monitor_panel_point_t corner[4]; } monitor_panel_quad_t;
typedef struct {
    uint8_t present;
    monitor_panel_quad_t segment[7];
} monitor_panel_segments_t;

/* Pure geometry checks. All arithmetic is bounded by the native image size.
 * Strict convexity rejects repeated/collinear corners and self-intersections. */
static inline bool monitor_panel_quad_fits(const monitor_panel_quad_t *quad,
                                          const monitor_panel_rect_t *box)
{
    int sign = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const monitor_panel_point_t a = quad->corner[i];
        if (a.x < box->x || a.y < box->y || a.x >= box->x + box->width ||
            a.y >= box->y + box->height) return false;
    }
    for (unsigned i = 0; i < 4; ++i) {
        const monitor_panel_point_t a = quad->corner[i], b = quad->corner[(i + 1) % 4],
                                    c = quad->corner[(i + 2) % 4];
        const int cross = ((int)b.x - a.x) * ((int)c.y - b.y) -
                          ((int)b.y - a.y) * ((int)c.x - b.x);
        if (cross == 0 || (sign != 0 && (cross > 0) != (sign > 0))) return false;
        sign = cross;
    }
    return true;
}

/* Separating-axis test for already validated convex quads. Shared edges are
 * allowed; overlapping interiors would assign the same pixels to two bars. */
static inline bool monitor_panel_quads_overlap(const monitor_panel_quad_t *a,
                                               const monitor_panel_quad_t *b)
{
    const monitor_panel_quad_t *shapes[] = {a, b};
    for (unsigned shape = 0; shape < 2; ++shape) for (unsigned edge = 0; edge < 4; ++edge) {
        const monitor_panel_point_t p = shapes[shape]->corner[edge], q = shapes[shape]->corner[(edge + 1) % 4];
        const int nx = (int)p.y - q.y, ny = (int)q.x - p.x;
        int low[2], high[2];
        for (unsigned s = 0; s < 2; ++s) {
            low[s] = high[s] = nx * shapes[s]->corner[0].x + ny * shapes[s]->corner[0].y;
            for (unsigned v = 1; v < 4; ++v) {
                const int value = nx * shapes[s]->corner[v].x + ny * shapes[s]->corner[v].y;
                if (value < low[s]) low[s] = value;
                if (value > high[s]) high[s] = value;
            }
        }
        if (high[0] <= low[1] || high[1] <= low[0]) return false;
    }
    return true;
}
