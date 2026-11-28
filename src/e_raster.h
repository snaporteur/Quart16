/*
 * e_raster.h - band rasterizer: flat triangles, textured triangles and
 * horizontal-plane spans (task T5).
 *
 * The rasterizer draws into one horizontal band of the screen at a time
 * (colour + depth) and clips everything to the band's rows and to
 * [0, E_SCREEN_W). It never sees a full framebuffer, keeps no state between
 * calls and does no division per pixel.
 *
 * ---------------------------------------------------------------------------
 * Conventions (the contract with the pipeline, T7)
 * ---------------------------------------------------------------------------
 * Screen space: continuous coordinates, x to the right, y down. Pixel (i, j)
 *   covers [i, i+1) x [j, j+1) and its centre is (i + 0.5, j + 0.5). Vertex
 *   positions are 28.4 fixed point (1/16 px), so the centre of pixel (i, j) is
 *   (16*i + 8, 16*j + 8). An optical axis through the middle of the screen is
 *   cx = E_SCREEN_W / 2, cy = E_SCREEN_H / 2 in these coordinates.
 *
 * Fill rule: top-left. A pixel is drawn when its centre is inside the
 *   triangle, or exactly on a left edge or a horizontal top edge. Two
 *   triangles sharing an edge (the same two vertex positions, in any order or
 *   winding) never both draw a pixel of it and leave no gap. Both windings are
 *   drawn: backface culling is the caller's job. Zero-area triangles draw
 *   nothing.
 *
 * Bands: every per-row value depends only on the triangle and the absolute
 *   screen row, so a triangle drawn band by band is pixel-identical to the
 *   same triangle drawn into one full-height band.
 *
 * Depth: 16-bit, proportional to 1/z, bigger = closer, 0 = infinitely far
 *   (the clear value). A pixel is written when its interpolated invz is
 *   strictly greater than the stored one. 1/z is linear in screen space, so it
 *   is interpolated linearly. The pipeline computes invz = K / z with one
 *   constant K for the frame, chosen so the near plane maps to at most 65535
 *   and the far plane to a value well above 0 (>= 16): with E_NEAR = 0.25 m,
 *   K = 16383 gives 65532 at the near plane and 511 at 32 m.
 *
 * Range: vertex x and y must be within +-2^27 (28.4 units, +-8M px); saturate
 *   there. Triangles that reach beyond the guard band (E_RASTER_GUARD px from
 *   the screen origin) are clipped in 2D here (a rare, slower path), so the
 *   pipeline only has to clip against the near plane. invz must be >= 1 (0 is
 *   read as 1).
 *
 * Textures: e_texture (e_assets.h), 8-bit indices, power-of-two sizes,
 *   wrapped with masks in both directions. A texel index goes through a
 *   256-entry colour row `lut` that already includes the light and the fog of
 *   the face: lut = e_palette_row(palette, fog, light). With E_TEX_TRANSPARENT
 *   in the texture flags, index 0 is not drawn (and does not write depth).
 */
#ifndef E_RASTER_H
#define E_RASTER_H

#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"

/* Vertices farther than this many pixels from the screen origin (in x or y)
 * make the triangle go through the 2D guard-band clipper. */
#define E_RASTER_GUARD 1000

/*
 * The target: one horizontal band of the screen, E_SCREEN_W pixels wide.
 * Row r of the band (0 <= r < h) is screen row y0 + r; it starts at
 * color[r * E_SCREEN_W] and depth[r * E_SCREEN_W]. 0 < h <= E_SCREEN_H.
 */
typedef struct e_band {
    e_color *color;
    uint16_t *depth;
    int y0, h;
} e_band;

/*
 * A screen-space vertex, as the pipeline produces it after projection.
 * u and v are plain texel coordinates (NOT divided by z): e_raster_tri_tex
 * does the perspective correction from invz. From an e_uv (12.4), use
 * u = (int32_t)uv.u << (16 - E_UV_SHIFT). They may have any value (the
 * texture wraps), but within one triangle |u1 - u0| < 32768 texels.
 * e_raster_tri_flat and e_raster_tri_floor only read x, y (and invz for flat).
 */
typedef struct e_rvert {
    int32_t x, y;   /* position, 28.4 */
    int32_t u, v;   /* texel coordinates, 16.16 */
    uint16_t invz;  /* depth, 1..65535, proportional to 1/z */
} e_rvert;

/*
 * One span of a textured horizontal plane: the texel coordinates at the
 * centre of its first pixel, a constant step per pixel and a constant depth.
 * u and v are unsigned 16.16 so that they wrap freely.
 */
typedef struct e_span {
    uint32_t u, v;
    int32_t du, dv;
    uint16_t invz;
} e_span;

/*
 * The camera, as e_raster_floor_setup needs it. pos is the camera position C
 * (world units); right, up and fwd are its orthonormal basis in world space.
 * The camera must have no roll: right[1] == 0 (world y is up). A world point
 * P has camera coordinates X = (P-C).right, Y = (P-C).up, Z = (P-C).fwd and
 * the pipeline must project it as
 *     x = cx + focal * X / Z,   y = cy - focal * Y / Z,   invz = invz_k / Z
 * (pixels, the continuous coordinates above), so that the depth of a floor
 * drawn by e_raster_tri_floor matches the depth of the triangles around it.
 */
typedef struct e_floor_cam {
    e_fx pos[3];
    e_fx right[3], up[3], fwd[3];
    e_fx focal;      /* pixels, >= 64 */
    e_fx cx, cy;     /* projection centre, pixels, |cx|, |cy| <= 1024 */
    int32_t invz_k;  /* K of invz = K / Z, Z in world units */
} e_floor_cam;

/*
 * The mapping of one horizontal plane, made by e_raster_floor_setup (once per
 * frame and per plane height). The fields are fixed-point coefficients, see
 * the derivation in e_raster.c; treat them as opaque.
 */
typedef struct e_floor {
    int32_t h;             /* camera height above the plane, 16.16; 0 = none */
    int32_t d0, dd;        /* -(ray y) at row y: d0 + dd*y, 4.28 */
    int32_t su0, su1, cu;  /* u per unit of depth: su0 + su1*y + cu*x, 12.20 */
    int32_t sv0, sv1, cv;  /* the same for v */
    uint32_t ucam, vcam;   /* texel coordinates under the camera, 16.16 */
    int32_t kh;            /* invz_k / |h|, 24.8 */
} e_floor;

/* Fills the band with the sky colour and its depth with 0. */
void e_band_clear(const e_band *b, e_color sky);

/* Flat triangle with a depth test. c is the final colour (light and fog
 * already applied, e.g. from the palette LUT). */
void e_raster_tri_flat(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                       const e_rvert *v2, e_color c);

/* Textured triangle with a depth test. u/z, v/z and 1/z are interpolated
 * linearly; u and v are recovered exactly every 16 pixels (one reciprocal
 * from a LUT) and interpolated affinely in between. colour = lut[texel]. */
void e_raster_tri_tex(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                      const e_rvert *v2, const e_texture *tex, const e_color *lut);

/* Span of a horizontal plane on screen row y, pixels [x0, x1), constant
 * depth: pixel x0 + k shows texel (u + k*du, v + k*dv). Clipped to the band
 * and the screen. e_raster_floor_row computes the parameters. */
void e_raster_span_h(const e_band *b, int y, int x0, int x1, const e_span *s,
                     const e_texture *tex, const e_color *lut);

/*
 * Prepares the plane y = plane_y (world units) for camera cam. Its texture is
 * laid in world space, in 16.16 texels:
 *     u = P.x * texels_per_unit + u_off,   v = P.z * texels_per_unit + v_off.
 * texels_per_unit <= 256. A plane through the camera (h == 0) draws nothing.
 * Works for floors below the camera and for ceilings above it.
 */
void e_raster_floor_setup(e_floor *f, const e_floor_cam *cam, e_fx plane_y,
                          e_fx texels_per_unit, e_fx u_off, e_fx v_off);

/* Span parameters of the plane at the centre of pixel (x0, y): u and v there,
 * their step per pixel to the right and the depth (one reciprocal per call;
 * 64-bit multiplies, no division). Returns 0, leaving *out unspecified, when
 * row y does not see the plane (at or beyond its horizon). */
int e_raster_floor_row(const e_floor *f, int y, int x0, e_span *out);

/* Triangle of the horizontal plane f. The vertices' x and y give the
 * coverage, with the same fill rule as the other modes (so it is watertight
 * with them); their u, v and invz are ignored. Each row is one
 * e_raster_floor_row and one span: exact perspective, constant depth. */
void e_raster_tri_floor(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                        const e_rvert *v2, const e_floor *f, const e_texture *tex,
                        const e_color *lut);

/*
 * Fine profile of the band rasterizer, for device tuning (task T10). Builds
 * with E_PROFILE_RASTER defined accumulate into e_raster_profile; others never
 * touch it (zero cost). Times come from e_platform_time_us(); the caller
 * (a front-end's benchmark) reads and zeroes it. Pixel counts are the span
 * pixels visited, before the depth test.
 */
typedef struct e_raster_prof {
    uint32_t clear_us;     /* e_band_clear */
    uint32_t setup_us;     /* per triangle and band: traps, edges, planes */
    uint32_t flat_us;      /* flat fills */
    uint32_t tex_us;       /* perspective-textured fills */
    uint32_t floor_us;     /* horizontal floor fills */
    uint32_t clip_us;      /* guard-band clipping (cold path) */
    uint32_t flat_px, tex_px, floor_px;
    uint32_t tris;         /* triangle x band calls that reached setup */
    uint32_t clips;        /* guard-band clipper calls (triangle x band) */
} e_raster_prof;

extern e_raster_prof e_raster_profile;

#endif /* E_RASTER_H */
