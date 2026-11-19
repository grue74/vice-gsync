# SDL vsid: garbled screen after loading a tune of the other video standard

A bug in stock VICE's SDL user interface, found while testing HardSID USB (it has
nothing to do with the SID engine), with a standalone fix for upstream:
[`sdl-vsid-video-standard.patch`](sdl-vsid-video-standard.patch).

| | |
|---|---|
| Files | `vice/src/arch/sdl/ui.c` (`sdl_vsid_draw()`) |
| Introduced | trunk r28321 (2014-08-27, "Added seperate draw buffer for the vsid ui in the sdl port", bug #453) |
| Patch base | trunk r46417 (this repository's `main`) |
| Fixed in this fork | commit `a45c7d6914` on `hardsid-usb` |
| Affects | SDL vsid (SDL2 and SDL1 builds); GTK3 vsid draws its information with GTK widgets and isn't affected |

## Symptom

SDL vsid starts with a clean screen of tune information. After a tune is loaded
(from the command line, the menu or by drag & drop) the screen turns into slanted
stripes of broken characters, and stays that way:

| Before loading (PAL) | After loading an NTSC tune |
|---|---|
| ![clean](sdl-vsid-video-standard-pal.png) | ![sheared](sdl-vsid-video-standard-ntsc-broken.png) |

It happens with any tune whose video standard differs from the one vsid started
with: e.g. `Super_Mario_Bros_2SID.sid` (NTSC, 2SID) or
`MUSICIANS/H/Hubbard_Rob/Powerplay_Hockey_USA_vs_USSR.sid` (NTSC, 1SID) on a
default (PAL) vsid. A PAL tune such as `What_Is_Love_2SID.sid` is fine. The number of
SIDs doesn't matter.

## Background: why the screen size changes

vsid is a whole emulated C64 running a small player program, so the VIC-II is
emulated too. A tune is played by an interrupt tied to the machine's video timing,
so vsid switches the machine to the tune's video standard:

| | PAL VIC-II | NTSC VIC-II |
|---|---|---|
| Lines per frame | 312 | 263 |
| CPU clock | 985,248 Hz | 1,022,727 Hz |
| Frame rate | 50 Hz | 60 Hz |

The VIC-II canvas changes with it. VICE's log shows it:

```
SDLVideo: VICII (active) 384x272 32bpp      <- vsid starts, PAL
SDLVideo: VICII (active) 384x247 32bpp      <- an NTSC tune is loaded
```

In SDL vsid the C64's picture is never shown: `video_canvas_refresh()` renders a
buffer of vsid's own text (`canvas->draw_buffer_vsid`) in place of the VIC-II draw
buffer, using the VIC-II canvas's geometry.

## Cause

That text buffer and the text placement are set up once, at startup, from the
canvas as it was then (`vsid_ui_init()` in `arch/sdl/vsidui.c`):

```c
sdl_ui_init_draw_params(sdl_active_canvas);      /* menu_draw.pitch, menu_draw.offset */
width = sdl_active_canvas->draw_buffer->draw_buffer_width;
height = sdl_active_canvas->draw_buffer->draw_buffer_height;
sdl_active_canvas->draw_buffer_vsid->draw_buffer = lib_malloc(width * height);
```

`sdl_ui_putchar()` places each character from `menu_draw.pitch` and
`menu_draw.offset`. `menu_draw.offset` is derived from the picture's position
(`geometry->gfx_position`), which differs between PAL and NTSC. Each frame,
`video_canvas_refresh()` copies the current canvas's width, height and pitch into
the vsid buffer's fields and renders it with those, but nothing recomputes the
placement or the buffer:

- the text is drawn with the placement and row length (pitch) of the startup
  canvas, and rendered with those of the new one. Rows that don't line up come out
  as the diagonal stripes in the screenshot;
- the stale contents are never cleared;
- the buffer keeps its startup size. If the new frame is larger (an NTSC start
  followed by a PAL tune, for example), more is rendered from it than was
  allocated;
- opening the menu calls `sdl_ui_init_draw_params()` again, but for the menu's own
  drawing; leaving it doesn't repair the vsid screen.

## Fix

`sdl_vsid_draw()` (`arch/sdl/ui.c`) is where every frame's vsid text is drawn. It is
shared by the SDL1 and SDL2 builds, and called from `video_canvas_refresh()` just
before the buffer is rendered. A small helper, `sdl_vsid_follow_canvas()`, now runs
first. It remembers the canvas's draw buffer pitch and height and the picture's
position. When any of them changes:

1. it frees the vsid text buffer and allocates a cleared one of the current
   canvas's size (`max(pitch, width) × height`), and updates the buffer's width,
   height and pitch;
2. it calls `sdl_ui_init_draw_params()` to work out the text placement for the new
   geometry.

The draw function repaints every line of text each frame, so a cleared buffer is
correct immediately. When nothing changes, the cost is four comparisons a frame.
The first frame always counts as a change, which replaces the startup allocation
with one of identical size: harmless.

```c
static void sdl_vsid_follow_canvas(video_canvas_t *canvas)
{
    ...
    if (db->draw_buffer_pitch == last_pitch && db->draw_buffer_height == last_height
        && (int)canvas->geometry->gfx_position.x == last_x
        && (int)canvas->geometry->gfx_position.y == last_y) {
        return;
    }
    ...
    lib_free(vsid->draw_buffer);
    vsid->draw_buffer = lib_calloc(1, (size_t)pitch * db->draw_buffer_height);
    vsid->draw_buffer_width = db->draw_buffer_width;
    vsid->draw_buffer_height = db->draw_buffer_height;
    vsid->draw_buffer_pitch = db->draw_buffer_pitch;
    sdl_ui_init_draw_params(canvas);
}

void sdl_vsid_draw(void)
{
    sdl_vsid_follow_canvas(sdl_active_canvas);
    ...
}
```

The change is confined to `ui.c`. `vsidui.c` and `video_sdl1.c`/`video_sdl2.c`
are untouched: the startup allocation stays, and so does the per-frame copy of the
geometry fields, which is then a no-op.

## Testing

On macOS (SDL2 build, sdl2-compat on SDL3): vsid started in PAL, then Super Mario
Bros (NTSC) loaded. Before the fix the screen broke as shown above; after it the
author confirmed the text stays clean.

Worth checking upstream as well: switching back and forth between PAL and NTSC tunes
(the path that previously could render past the end of the buffer), vsid started in
NTSC mode, and the SDL1 build (same code path).

## Applying the patch

The patch is against trunk r46417, with paths from the trunk root
(`vice/src/arch/sdl/ui.c`):

```sh
# SVN working copy of trunk
svn patch sdl-vsid-video-standard.patch
# or
patch -p1 < sdl-vsid-video-standard.patch

# git mirror
git am sdl-vsid-video-standard.patch       # with the message
git apply sdl-vsid-video-standard.patch    # without it
```

Checked: `git apply --check` and `patch -p1 --dry-run` both succeed on this
repository's `main` (trunk r46417).

## How it was found

1. Report: SDL vsid's screen turns to garbage when `Super_Mario_Bros_2SID.sid` is
   loaded, whether by drag & drop or from the menu.
2. The tune's header: flags `0x58`, so bits 2-3 = `10`, NTSC. VICE's log showed the
   canvas resizing from 384×272 to 384×247 at the load.
3. Isolation: a PAL 2SID tune didn't resize the canvas and stayed clean; a 1SID NTSC
   tune resized it exactly like Super Mario. So the trigger is the change of video
   standard, not the 2SID part, and not the SID engine (this fork's HardSID USB
   branch doesn't touch SDL vsid's drawing).
4. The screenshot's diagonal shearing pointed to text written with one placement
   and pitch and rendered with another. The vsid buffer's setup in `vsid_ui_init()`
   is done only once; after the fix the owner confirmed a clean screen.

The investigation and the patch were done with Claude Opus 5.5 (Anthropic) in
Claude Code, together with the author.
