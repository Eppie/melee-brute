#include "lbshadow.h"

#include <sysdolphin/baselib/spline.h>

// GALE01 8000EB38, 8000EBF0 and 8000ECE4 seed each tangent component
// with control point 1, then fuse points 0, 2 and 3 in that order.
// This also determines the rotation of Kongo Jungle's Klaptrap.
static inline void msl_spline_tangent(Vec3* p, const Vec3* cp, f32 w0,
                                      f32 w1, f32 w2, f32 w3)
{
    p->x = __fmadds(cp[3].x, w3, __fmadds(cp[2].x, w2,
                        __fmadds(cp[0].x, w0, cp[1].x * w1)));
    p->y = __fmadds(cp[3].y, w3, __fmadds(cp[2].y, w2,
                        __fmadds(cp[0].y, w0, cp[1].y * w1)));
    p->z = __fmadds(cp[3].z, w3, __fmadds(cp[2].z, w2,
                        __fmadds(cp[0].z, w0, cp[1].z * w1)));
}

void lbShadow_8000E9F0(Vec3* p, HSD_Spline* spline, f32 u)
{
    Vec3* cp;
    s16 idx;
    f32 t;
    f32 orig_u;

    PAD_STACK(8);

    if (u < 0.0F || u > 1.0F) {
        return;
    }

    orig_u = u;
    u *= spline->numcv - 1;
    idx = (s16) u;
    t = u - (f32) idx;

    switch (spline->type) {
    case 0:
        if (orig_u == 1.0F) {
            idx -= 1;
        }
        cp = &spline->cv[idx];
        p->x = cp[1].x - cp[0].x;
        p->y = cp[1].y - cp[0].y;
        p->z = cp[1].z - cp[0].z;
        return;
    case 1: {
        f32 t2, u_1, bez1, bez0, bez2;
        cp = &spline->cv[idx * 3];
        t2 = 3.0F * (t * t);
        bez1 = 1.0F - (4.0F * t);
        u_1 = t - 1.0F;
        bez0 = -3.0F * u_1 * u_1;
        bez1 = 3.0F * (bez1 + t2);
        bez2 = 3.0F * ((2.0F * t) - t2);
        msl_spline_tangent(p, cp, bez0, bez1, bez2, t2);
        return;
    }
    case 2: {
        f32 b3, b2, b1, b0, half, u_1, u2;
        cp = &spline->cv[idx];
        u2 = t * t;
        u_1 = 1.0F - t;
        half = 0.5F;
        {
            f32 b0_tmp = u_1 * (-half * u_1);
            b0 = b0_tmp;
        }
        b1 = half * __fmadds(3.0F, u2, -4.0F * t);
        b2 = half * (1.0F + __fmadds(-3.0F, u2, 2.0F * t));
        b3 = half * u2;
        msl_spline_tangent(p, cp, b0, b1, b2, b3);
        return;
    }
    case 3: {
        f32 u2 = t * t;
        f32 tension = spline->tension;
        f32 car1, car0, car3, car2;
        cp = &spline->cv[idx];
        // 8000ECA8..8000ED48. Mute City uses this cardinal tangent
        // to place cars a fixed distance above the track.
        car0 = tension * (__fmadds(-3.0F, u2, 4.0F * t) - 1.0F);
        car1 = __fmadds(3.0F * (2.0F - tension), u2,
                        2.0F * (tension - 3.0F) * t);
        car2 = tension + __fmadds(3.0F * (tension - 2.0F), u2,
                                  2.0F * (3.0F - 2.0F * tension) * t);
        car3 = tension * __fmadds(3.0F, u2, -2.0F * t);
        msl_spline_tangent(p, cp, car0, car1, car2, car3);
        break;
    }
    }
}
