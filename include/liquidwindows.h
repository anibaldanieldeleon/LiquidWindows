/* LiquidWindows for any Windows app: live glass behind a window you own, or behind parts of it.
 *
 *     int glass = lw_attach(hwnd, NULL);   // the whole window, default look
 *     if (!glass) puts(lw_error());
 *
 * The glass then follows the window by itself: moves, resizes, minimize, display scale and close.
 * Your window has to be see-through where the glass should show. README.md has the setting for each UI kit.
 *
 * Call it from any thread of your app. The window's own thread needs a running message loop, and it does the
 * work: a call from another thread waits for it. MIT license. */
#ifndef LIQUIDWINDOWS_H
#define LIQUIDWINDOWS_H

#include <stdint.h>

#ifdef LW_BUILD
#define LW_API __declspec(dllexport)
#else
#define LW_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Lengths are device-independent pixels (96 per inch). Fill this with lw_defaults, then change what you need. */
typedef struct lw_options {
    uint32_t size;              /* sizeof(lw_options); lw_defaults sets it */
    float x, y, width, height;  /* the glass, from the client area's top left; width or height 0 = to its edge */
    float corner_radius;        /* 8. Whole-window glass goes square while maximized or full screen */
    float blur;                 /* 1.7 */
    float bend;                 /* 1 = Apple's clear glass as measured on macOS 26; 0 = flat; at most 4 */
    float saturation;           /* 1.08 */
    int32_t hide_from_capture;  /* 1 = screenshots and screen sharing skip the window. Read by lw_attach only */
    int32_t inside;             /* 1 = the glass sits in the window, under its child windows. Only for apps whose
                                   whole UI is a child window (WebView2, CEF). Read by lw_attach only */
} lw_options;

/* 1 when the graphics card can draw the glass. */
LW_API int32_t lw_supported(void);
LW_API void lw_defaults(lw_options* options);

/* Puts glass behind `window` (an HWND of this process). Returns its id, or 0: lw_error says why.
 * Call it again with other x, y, width, height for more pieces. NULL options = the defaults. */
LW_API int32_t lw_attach(void* window, const lw_options* options);

/* Moves, resizes or restyles one piece. Returns 0 when it is gone. */
LW_API int32_t lw_update(int32_t glass, const lw_options* options);

/* A card on your page that is a lens of its own, such as a text box or a chat bubble. Lengths as in lw_options,
 * counted from the glass's top left. The lens is cut to the clip rectangle, as a scrolled list cuts its rows. */
typedef struct lw_box {
    float x, y, width, height, corner_radius;
    float clip_x, clip_y, clip_width, clip_height;
    float dim_bright;           /* 0 to 1: how much a bright backdrop is pulled down, so white text on the card stays
                                   readable over a white window. Dark backdrops look the same either way */
} lw_box;

/* Replaces every box in one piece of glass; at most 64, and count 0 removes them. Cheap enough for every frame.
 * Returns 0 when the glass is gone or a number is unusable. */
LW_API int32_t lw_boxes(int32_t glass, const lw_box* boxes, int32_t count);

/* What a piece shows right now. LW_PLAIN: Windows gives no picture of the screen (the desktop is locked, or some
 * remote sessions), so the glass is a plain tint until it does again. */
enum { LW_GONE = 0, LW_LIVE = 1, LW_PLAIN = 2 };
LW_API int32_t lw_state(int32_t glass);

/* Removes one piece. Closing the window removes all of them. */
LW_API void lw_detach(int32_t glass);

/* Why the last call on this thread failed. */
LW_API const char* lw_error(void);

#ifdef __cplusplus
}
#endif

#endif
