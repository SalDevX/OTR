/* OnTheRoad — LV2 X11 UI
 *
 * Raw Xlib + cairo, because REAPER only embeds ui:X11UI.
 *
 * Dressed as a small valve head: cream tolex, dark green control panel,
 * chrome corners. Under the skin every parameter is still a typed numeric
 * field, because this is a component-level circuit editor and a slider
 * cannot express 47 nF as distinct from 47.2 nF.
 *
 * The VOICING selector recalls four baked circuits. It writes the component
 * ports rather than being a plugin parameter of its own, so the host still
 * saves and automates the actual component values, and editing any one of
 * them simply drops the display to CUSTOM.
 */

#include <lv2/core/lv2.h>
#include <lv2/ui/ui.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/urid/urid.h>

/* OTR_GUI_CORE compiles this same file WITHOUT a window system, for platforms
   where X11 does not exist. The drawing, the hit testing, the editor and the
   repaint budget are identical either way -- only who owns the window and
   where the pixels land differ. See otr_gui_core.h. */
#ifndef OTR_GUI_CORE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>
#endif
#include <sys/stat.h>
#include <sys/types.h>
#include <cairo/cairo.h>
#ifndef OTR_GUI_CORE
#include <cairo/cairo-xlib.h>
#endif

#include <ctype.h>
#include <math.h>
#include <stdio.h>

/* The cabinet model itself, so the response curve drawn in the cab room
   is computed by the same cab_mag() the DSP builds its impulse response
   from. A picture of the filter that could drift out of step with the
   filter would be worse than no picture. */
#include "cab.h"
#include "otr_standalone.h"
#include "knob.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* overridable so a profiling variant can carry its own URI and be
   loaded alongside the real plugin instead of colliding with it */
#ifndef OTR_URI
#define OTR_URI    "urn:saldev:otrwavelab_v2"
#endif
#define OTR_UI_URI OTR_URI "#gui"

/* ---- frame margin ---------------------------------------------------
 * The tolex showing around the panels. It was 42 across the top but only 26
 * down the sides and along the bottom, so the cabinet looked to be sitting
 * off-centre in its own box. One number now sets all four, taken from the
 * top, which was the one that already looked right.
 *
 * The window GROWS rather than the panels shrinking. The cab knob column
 * already ends at the old panel edge -- CBK(2) + KNOB_D was exactly 1614 --
 * so taking width out of the panels would have pushed it off. Instead every
 * panel keeps its present size, all content shifts right by CDX, and the
 * extra 2*CDX goes into the window. GP_W and CP_W are unchanged as a result.
 */
/* Cabinet geometry, taken from the reference artwork (1160x522 overall; amp
   panel 1071x131 at 44,48; cab panel 1072x226 at 43,248) and scaled by PANEL
   WIDTH: 1588 / 1071 = 1.48273. Fitting by the opening HEIGHT instead
   stretches the frame and makes the sides wider than the top and bottom,
   which is the opposite of the artwork -- that was the long way round to
   these numbers. */
#define FRM 66                  /* sides;      44 * 1.48273 = 65.2         */
#define FRY 71                  /* top/bottom; 48 * 1.48273 = 71.2         */
#define CDY (FRY - 42)          /* shift for the absolute y roots below    */
#define CDX (FRM - 26)          /* content shift; 26 was the old side margin */

#define WIN_W (1640 + 2 * CDX)  /* 0.1: preamp, volume pot, and the TS tone stage */
/* There is no longer a folded and an open state -- the component plate is
   gone and the cab room is permanent -- so there is ONE height, WIN_H_ONLY,
   defined below once CB_Y and CB_H are known. instantiate() used to create
   the window at the old folded height while win_h() reported the full one,
   which is why the UI opened with everything below y=398 cut off. */

/* The surround painted where a host container is larger than the UI. The
   pixmap behind those margins is never drawn into, and an X pixmap's
   initial contents are undefined, so without this the host shows whatever
   was in that memory and repaints it on every expose. */
#define SURROUND_R 0.106
#define SURROUND_G 0.102
#define SURROUND_B 0.094

#define BOX_H  21
#define BTN_W  15
#define BOX_W  66
#define EDIT_MAX 24

/* green control panel */
#define GP_X FRM
#define GP_Y FRY
#define GP_W (WIN_W - 2 * GP_X)
#define GP_H 194            /* +76: the toggles now have their OWN row inside
                                    the panel, below the knobs. Knobs occupy 62..148
                                    and the etched line sits at GP_Y+GP_H-14, so at the
                                    old 134 there were only 20 px between them -- the
                                    toggle row was hanging off the panel onto the badge. */
#define KNOB_Y (68 + CDY)                /* top of the knob bounding box         */
#define KNOB_D 84   /* was 52. The faceted crown and the seeded wear are
                       simply not legible below ~80 px -- at 52 the knob
                       collapsed to a dark blob and the imperfection work
                       bought nothing. Everything below the knob row moves
                       down to suit. */
/* No toggle row any more: every switch became a bat switch beside its own
   knob, two were baked on and dropped, and the two cab switches moved into
   the cab panel. The band the strip occupied is gone with it. */
#define TOG_Y_UNUSED 208         /* kept only as a marker of what was here.
                                    A knob occupies y 62..148 (KNOB_Y 68 plus
                                    KNOB_D 52 and 22 for the number under it)
                                    while the toggles used to sit at 88..109 --
                                    straight through the middle of them. The
                                    green panel is empty below 150 (the scope
                                    is at SC_Y 528, in the plate), so there is
                                    room. MET_Y is TOG_Y + 46 and follows. */

/* ---- voicing and bank switches --------------------------------------
 * One authored switch, used twice: the four voicings on the left and the
 * four preset banks on the right. Both rows sit INSIDE the amp facing, on
 * the strip between the knob readouts and the etched maker line, which is
 * where a real panel puts its small selectors.
 *
 * They used to be a row of chrome buttons and the carry strap, out on the
 * cabinet below the panel. The artwork made both redundant: the cabinet is
 * a photograph now and widgets drawn on top of it read as stickers.
 *
 * The art is 47x35 and drawn at SW_W, keeping its own aspect. Authored
 * above the size it is used at on purpose -- the macOS core build draws
 * through a Retina scale and needs the pixels to do it with.
 */
#define SW_ART_W 47.0
#define SW_ART_H 35.0
#define SW_W     27.0
#define SW_H     (SW_W * SW_ART_H / SW_ART_W)

/* One strip serves both rows. 41 up from the panel's bottom edge clears the
   etched line's rule, which sits at GP_H - 18. */
#define MODE_Y  (GP_Y + GP_H - 41)
#define NVOICE  4
/* Cells on a fixed pitch with each NAME RIGHT-ALIGNED into its cell, so the
   switches stand in a row and the names hang off them. Laying the row out
   from the names instead -- name, gap, switch, gap, name -- puts the four
   switches at four unrelated x, because the names are unequal. */
#define MODE_PITCH   111
#define MODE_X0      (127 + CDX)   /* the first SWITCH. FACTORY's name then
                                      begins under the OVERDRIVE knob. */
#define MODE_LBL_GAP 7
#define MODE_SW_X(k) (MODE_X0 + (k) * MODE_PITCH)
/* How far back of its switch a cell takes a click. The widest name,
   BLUES-DRIVE, is 70 px at sans bold 10, plus the gap; and it must stay
   under the pitch less the switch or a cell would swallow its neighbour. */
#define MODE_LBL_HIT 80

/* ---- the triode/pentode strap ---------------------------------------
 * Same artwork switch as the voicing row, in the run of facing between that
 * row and the etched maker line. It belongs on the panel because it is a
 * front-panel control on real amps -- Mesa, Marshall and Hiwatt all put one
 * there -- and because without it the only way to reach the port is the
 * host's parameter list, which is where this control went missing once
 * already. */
/* Both moved off the bottom strip into the 2x2 block by AMP, which is
   where the mockup puts them. */
#define NFB_SW_X   AG_SW3        /* the global feedback loop, in or out */
#define NFB_SW_Y   AG_SWR1
#define PWR_SW_X   AG_SW3        /* screens strapped to the plates      */
#define PWR_SW_Y   AG_SWR0
#define PWR_LBL_HIT 74
/* What the switch dials in. 7.4 dB of gain reduction at 1 kHz, which is
   blackface territory; the port itself stays continuous for anyone who wants
   to sit between. */
#define NFB_ON_VALUE 0.09f

/* ---- the bass booster's switch, stacked over the MID switch ----------
 * Centred on that switch's column. Only 44 px of panel above it, so this is
 * the artwork switch rather than a bat toggle, with the name over the top.
 * Its LED sits at MINI_Y + 9 = 124, and this clears it by 16 px. */
#define BASS_SW_X  AG_SW1
/* The two switches are one column and are centred on the knob row's axis
   (KNOB_Y .. KNOB_Y+KNOB_D, centre 139) rather than each sitting where its
   own kind usually does. BASS's label top and MID's caption baseline are
   equidistant from that axis, with 20 px between the artwork switch and the
   bat assembly below it. MID therefore hangs 18 px lower than the other bat
   switches, which is deliberate -- it is in a column, they are in a row. */
#define BASS_SW_Y  AG_SWR0
#define MID_SW_Y   (MINI_Y + 18)

/* ---- tone stack trim -------------------------------------------------
 * Port 5, which used to wear the pedal's LEVEL knob and went on working with
 * the clipper switched out because it was never a pedal control at all: it
 * is makeup for the passive FMV stack, which is always in circuit. It sits
 * OUTSIDE the pedal plate now, in the 88 px the shortened plate freed. */
#define TRIM_D     52
#define TRIM_X     (MINIX(0) + MINI_W + 32)
#define TRIM_Y     (KNOB_Y + 14)

/* ---- preset banks ---------------------------------------------------
 * Deliberately NOT the voicing row. A voicing is a CIRCUIT -- component
 * values only, and its recall is narrowed on purpose (see apply_voicing). A
 * preset is the whole amp as you left it: every input control port, switches,
 * mic position and cab included. The two want different rules, which is why
 * they are two rows and not one -- and why the banks light red where a
 * voicing lights green.
 */
/* Five as of the 2026-08-16 layout -- the mockup's bottom strip reads
   A B C D E. Widening this is all it takes: the store, its used flags and
   its per-port mask are all sized from it, and presets_load() skips slots the
   saved file does not have, so an existing four-slot file still loads. */
#define NPRESET     5
/* Banks: one click selects (recalls) the bank. A double-click arms it --
   the LED flashes orange for BANK_ARM_S -- and one more click while it
   flashes stores the CURRENT settings, confirmed by BANK_OK_S of green.
   The recall of a single click waits BANK_DBL_S, so the first half of a
   double-click never recalls the bank over the sound you mean to store.
   BANK_BLINK_S is each on and each off. */
#define BANK_DBL_S   0.35
#define BANK_ARM_S   3.0
#define BANK_OK_S    1.0
#define BANK_BLINK_S 0.25
#define PRE_PITCH   40
#define PRE_Y       MODE_Y
/* Measured off the mockup: centres 1111 to 1271, 40 apart. PRE_SLOT_X is a
   LEFT edge, and a slot is PRE_W wide. */
#define PRE_X0      (1111 - (int)SW_W / 2)
#define PRE_SLOT_X(k) (PRE_X0 + (k) * PRE_PITCH)

/* fold-out tab for the component plate */
#define TAB_X (380 + CDX)
#define TAB_Y (330 + CDY)        /* +76, follows the taller panel */
#define TAB_W 140
#define TAB_H 22
#define TAB2_X (TAB_X + TAB_W + 10)

/* component plate */
#define CP_X FRM
#define CP_Y (298 + CDY)
#define CP_W (WIN_W - 2 * CP_X)
#define CP_H 228
#define COL_X0 (44 + CDX)
#define COL_W  206
#define ROW_Y0 (404 + CDY)
#define ROW_H  27
#define LBL_W  84

/* scope */
#define SC_CTL_Y (500 + CDY)
#define SC_X FRM
#define SC_Y (604 + CDY)
#define SC_W (WIN_W - 2 * SC_X)
#define SC_H 120
#define SCOPE_N 256

/* K_TRIM is a K_KNOB at TRIM_D instead of KNOB_D -- a small pot for a
   set-and-forget gain, so it does not read as one of the playing controls. */
/* K_MINI2 is the ARTWORK switch with its caption underneath -- the same part
   BASS, TRIODE and NFB already use, and the same one the voicing and preset
   buttons are made of. The 2026-08-16 layout stands the switches in columns
   between the knob groups, where a 62 px bat assembly with IN/OUT beside it
   does not fit: the 2x2 block by TRIODE has 47 px between its two columns,
   and this part is 27. */
enum { K_NUM, K_TOGGLE, K_KNOB, K_MINI, K_TRIM, K_MINI2 };
#define MINI2_W ((int)SW_W)
#define MW(k)   ((k) == K_MINI2 ? MINI2_W : MINI_W)
#define IS_BAT(k) ((k) == K_MINI || (k) == K_MINI2)
/* miniature bat-handle toggle with an LED, as on the TSA15H front panel */
#define MINI_W 62
#define MINI_H 52
/* knobs and boxes are both numeric; only toggles are not */
#define IS_NUM(k) ((k) == K_NUM || (k) == K_KNOB || (k) == K_TRIM)
#define KDIA(k)   ((k) == K_TRIM ? TRIM_D : KNOB_D)
enum { HIT_NONE, HIT_BOX, HIT_MINUS, HIT_PLUS };
/* PANEL_PLATE is gone: the component plate was removed and its four
   speaker-load fields moved into the cab room, where the driver belongs. */
enum { PANEL_GREEN, PANEL_TOLEX, PANEL_OFF, PANEL_CAB };

/* ---- cab room -------------------------------------------------------
 * A second fold-out, mutually exclusive with the component plate: two
 * tabs, one open at a time, so the window only ever has three heights.
 *
 * The room is drawn in perspective and the microphone is dragged around
 * on the floor plane, because that is how the two controls that matter --
 * how far back and how far across the cone -- are actually related to each
 * other. Two number boxes would carry the same information and be much
 * harder to aim. Next to it is the live magnitude response of the impulse
 * response currently loaded, computed by including cab.h and calling the
 * same cab_mag() the DSP builds the IR from, so the curve on screen is not
 * an illustration of the filter, it IS the filter.
 */
#define CB_Y      (GP_Y + GP_H + 103)  /* 368 = 248 * 1.48273 */
#define CB_Y_WAS  334                  /* top of the cab panel. The voicing
                                          buttons run to 314 and their blurb
                                          sits at ~330, so 298 overlapped
                                          both by 16 px. */
#define CB_H      335             /* 226 * 1.48273 */
#define CB_H_WAS  350
#define WIN_H_CAB (CB_Y + CB_H + FRY)
/* The component plate is gone and the cab room no longer folds, so the
   window has exactly one height. */
#define WIN_H_ONLY WIN_H_CAB

/* Corner radius of the box itself -- all that was kept when the metal corner
   protectors were removed. The covering is clipped to it, and on a top-level
   window the same path is applied as an X shape mask so the corners are
   genuinely cut away rather than painted dark over the desktop.
   Because win_h() is a constant, that mask is set once and never maintained. */
#define WIN_R 14.0

/* speaker-load fields, rescued from the deleted component plate: they are
   the DRIVER, so they belong with the cabinet rather than with the pedal's
   resistors */
/* A K_NUM field is LBL_W + BTN_W + BOX_W + BTN_W plus its unit, about 210 px.
   At 200 the unit ran into the next label. Laid out along the free strip
   under the room instead, where there is room for all four. */
/* Nine fields now, not four: the speaker's four plus the five cab controls
   that have nowhere else to go. The strip is 1540 px wide and four fields at
   215 used barely half of it, so the spacing comes down and the label gutter
   with it -- 99 px held "Cone res" with 44 to spare, and 58 still holds it.
   Fields carrying a unit need 20 px more after the box than those that do
   not, so the two are stepped separately rather than on one pitch. */
#define SPK_LBL   99              /* label gutter before the spin box       */
#define SPKF_Y    (CB_Y + 308)
/* SEVEN fields, not nine. The strip looks 1540 px wide and is not: the
   REACTIVE and CABINET switches carried their legends at this height, so
   anything past x = 1290 landed on top of them and only five fields fitted.
   Lifting those two switches (see CBSW_Y) opens the full 1520 px, which is
   seven fields at the ORIGINAL 99 px label gutter -- no abbreviating. The
   two controls that still had no home became knobs instead. */
#define BSX(i)  (60 + CDX + (i) * 217)

#define ROOM_X    FRM
#define ROOM_Y    (CB_Y + 12)
#define ROOM_W    742
#define ROOM_H    282
#define ROOM_CX   (ROOM_X + ROOM_W / 2)
#define HORIZON   (ROOM_Y + 34)        /* back wall meets floor            */
#define FLOOR_BOT (ROOM_Y + ROOM_H - 8)
/* Lateral scale at the baffle is per CABINET now -- cb_ppm(). One fixed
   300 px/m drew a 2x12 210 px wide but only 104 tall (0.35 m, against a real
   0.46), so its 12-inch speakers did not fit and overlapped, and the 4x12
   stood within 10 px of the top of the room. */
#define CAB_TOP_AIR 50                 /* px of room above the cabinet      */
#define PPM_MAX   240.0                /* the camera's closest framing     */
#define BAFFLE_Y  (ROOM_Y + 168)       /* floor plane meets the cab front  */
#define DEPTH_K   0.25                 /* perspective compression constant.
                                          0.9 crushed 2.5 cm and 30 cm into
                                          33 px; 0.25 spreads the first
                                          third of a metre over 56, which is
                                          where every useful position is. */
#define MIC_DMAX  3.0                  /* metres the floor plane covers    */

#define CRV_X     (786 + CDX)
#define CRV_Y     (CB_Y + 12)
/* 498 until the reverb arrived (2026-12-03): the knob block beside it went
   from three columns at 106 to four at 96, the amp panel's own pitch (84 px
   knobs, 12 px apart), and the 76 px that took came off this graph. The
   right-hand edge of the block did not move. */
#define CRV_W     422
#define CRV_H     196
#define CRV_PTS   220              /* points across the response curve  */
#define ROOM_ENV_N 300             /* room picture: bars across its span */
#define RENV_W    150              /* room picture inset, in the curve   */
#define RENV_H    50
#define RENV_X    (CRV_X + CRV_W - 30 - RENV_W)
#define RENV_Y    (CRV_Y + 8)

/* knob block, two rows of three, to the right of the curve */
/* The right-hand column used to end flush with the cab panel's edge -- 0px
   clear. The reference leaves 2.99% of the panel width, so pull it in. */
#define CB_RMARGIN 32
/* Four columns now: the cab's three, then the reverb's. Column 3 ends where
   column 2 used to (1318 + 2*106 + KNOB_D, less the margin), and the block
   grows to the LEFT into what the response graph gave up. */
#define CB_KP     96
#define CBK(i)    (1318 + 2 * 106 - 3 * CB_KP - CB_RMARGIN + CDX + (i) * CB_KP)
#define CBR0      (CB_Y + 18)
#define CBR1      (CB_Y + 148)
/* REACTIVE and CABINET belong with the cabinet, not on the amp panel.
   They sit under the mic knobs, where the panel was empty. */
/* In the GAPS between knob columns 0|1 and 2|3, not under a column: each
   switch's lamp sits at the height of the readouts above it, 14 px right of
   the group's centre (which is 30 px in from CBSW, measured off a render),
   and centred under a column at the 96 px pitch it landed on "0.15" and
   "70 Hz". In the gaps the lamps clear even "500 Hz" and "18000 Hz", and the
   pair sits symmetric about the block. */
#define CBSW(i)   (CBK(2 * (i)) + KNOB_D / 2 + CB_KP / 2 - 30)
/* Lifted 18 px. These two carry their legends BELOW the bat, at about
   CB_Y + 300, which is the same height as the field strip -- so at 256 they
   ate the right-hand third of it and the strip could only hold five fields.
   At 238 the legend clears, the strip runs the full width of the panel, and
   the knob row above still ends 6 px clear at CB_Y + 232. */
#define CBSW_Y    (CB_Y + 238)

/* 1 re-enables the oscilloscope panel and its repaint-on-frame. */
#define SCOPE_PANEL_ON 0

typedef struct {
    int         port;           /* <0 selects ui->uivals[-port-1] */
    int         lx, x, y;
    int         kind, panel;
    const char* label;
    const char* unit;
    const char* on_s;
    const char* off_s;
    float       def, lo, hi, step;
} Ctl;

#define GX(i) (60 + (i) * 110)

/* --- Tube Screamer group, arranged like the TSA15H front panel --------
 * OVERDRIVE / TONE / LEVEL sit together on their own sub-panel with the
 * script under them, then the two bat switches, then the amp's own
 * controls. That is the order on the real head, and it also happens to
 * separate the pedal from the amp, which is what the signal path does. */
#define TSP_X   (GP_X + 14)
#define TSP_Y   (GP_Y + 8)
/* Hugs its contents: BOOST's box ends at MINIX(1) + MINI_W = 502, and the
   left margin is TSX(0) - TSP_X = 20, so the right edge matches it at 522.
   Was 544 wide, which left 82 px of dead green inside the panel after the
   toggles -- a hole in a box rather than space between groups. What is left
   over now reads as the gap between the pedal and the amp, which is what it
   actually is: the amp's own controls start at AG_BASS = 612. */
/* Ends just past the CLIPPER switch's bat, not past the whole assembly.
   BASS moved out on 2026-08-16 because it is not a pedal control -- the port
   behind it is the bass booster, which sits after the cabinet.

   RESIZED 2026-08-16, second pass. The amp group moved 136 px left to match
   the new layout and this plate did not follow, so its right edge sat at 494
   with the BASS knob starting at 445: the rule ran 49 px INSIDE the knob and
   the switch's OFF legend was underneath it. The mockup puts the edge at
   about 416 and the bat at 417, which is what these two now give. LEVEL ends
   at 387 and BASS starts at 445, so the whole assembly has 58 px to live in
   and the plate closes 13 px clear of the knob. */
#define TSP_W   (MINIX(0) + MINI_W - 3 - TSP_X)
#define TSP_H   141
#define TSX(i)  (60 + CDX + (i) * 102)
#define MINI_Y  (KNOB_Y + 18)
/* The bat sits at MINIX(0) + MINI_W - 18, so 373 puts it on 417 where the
   mockup draws it, with the ON/OFF legends ending at 400 to its left. */
#define MINIX(i) (373 + (i) * 68)

/* CLEAN: the clipper's clean path (port 119). Lit = the stock pedal, which
   passes the guitar at unity under the clipping; dark, the default, = the
   distortion without it -- lit means engaged, like every other switch here. It sits IN the TUBE SCREAMER rule, which breaks around it, because
   the plate has no room left for a bat switch without moving the knobs.
   Right-aligned to end 14 px before the bracket's corner. */
#define TSCL_X  ((int)(MINIX(0) + MINI_W - 18 - 8 - 14 - SW_W))
#define TSCL_RY (TSP_Y + TSP_H - 11)                 /* the rule's own y   */
#define TSCL_Y  ((int)(TSCL_RY - SW_H / 2.0))
#define TSCL_LBL "CLEAN"

/* The amp group is a MIXED row -- every switch sits beside the knob it
   belongs to, rather than in a separate strip underneath -- so the
   positions are spelled out instead of stepped on a grid. Knobs are
   KNOB_D wide, bat switches MINI_W, and the gap is 12 throughout. */
/* The whole amp row shifts left by AG_DX so the pilot lamp has somewhere to
   sit at knob height, past BALANCE. Before this, BALANCE's 84 px box ended at
   1590 against a panel edge of 1614 -- 24 px, not enough for a 26 px jewel,
   which is why the lamp had to go up into the corner instead.
   Spacing WITHIN the row is untouched; the whole block just moves. The room
   comes from the gap step 3 opened up after the Tube Screamer sub-panel,
   which still leaves 40 px between the two sections. */
/* ---- 2026-08-16 layout, measured off amp_panel_new switches_location.png
 *
 * The mockup is the panel at 0.6744 scale: its chassis spans 1071 px where
 * this one spans 1588, and MASTER and BALANCE land on 1381 and 1476 against
 * the 1380 and 1476 already here -- so the right-hand end is fixed and
 * everything else was measured against it.
 *
 * What changed: the switches that were interleaved with the knobs are pulled
 * out into columns between the knob GROUPS, which frees about 135 px, and
 * everything from BASS to AMP slides left by that. TRIM takes the gap that
 * opens before MASTER and becomes a full-size knob rather than a trim pot.
 *
 * Knob positions are LEFT edges: measured centre minus KNOB_D/2. */
#define AG_BASS   445
#define AG_MID    542
#define AG_TREB   639
#define AG_BLACK  (AG_SW1)          /* the old mid-switch slot, now a column */
#define AG_VOL    809
/* These two were the only entries in the row missing the + CDX that every
   other one carries, so they sat CDX = 16 px left of where the 96 px step
   puts them: VOLUME's 84 px box ended at 1004 and V1a's began at 1000, a
   4 px OVERLAP where every other pair in the row has a 12 px gap. */
#define AG_V1A    906
#define AG_AMP    1077
#define AG_MAST   1381
#define AG_BAL    1476

/* Switch columns. Measured centres 765 and 1034 between the knob groups, and
   a 2x2 block at 1206 and 1253 in the gap before TRIM -- those two are only
   47 apart, which is why the bat there had to lose its legends and become
   K_MINI2 at 44 px. */
#define AG_SW1    (765 - MINI2_W / 2)   /* BASS / MID        */
#define AG_SW2    (1034 - MINI2_W / 2)  /* AMP / V1a         */
#define AG_SW3    (1206 - MINI2_W / 2)  /* TRIODE / NFB      */
#define AG_SW4    (1253 - MINI2_W / 2)  /* reserved, drawn but inert */
#define AG_SWR0   107                   /* upper row; measured centre 117 */
#define AG_SWR1   151                   /* lower; measured 44 apart       */
#define AG_TRIM   1280                  /* now a full knob, not a pot */
#define CX(c) (COL_X0 + (c) * COL_W)
#define CB(c) (CX(c) + LBL_W + BTN_W)
#define CY(r) (ROW_Y0 + (r) * ROW_H)

/* The bass booster's on/off. Appended past the three readouts rather than
   slotted in beside the other switches -- see the note on P_BASS_BOOST in
   wavelab.c. Defined here rather than with the other P_*_UI below it,
   because the table underneath refers to it. */
#define P_BASS_BOOST_UI 79
#define P_AMP_TRI_UI    83   /* screens strapped to plates: 0.1's tube */
#define P_AMP_NFB_UI    84   /* global negative feedback               */

static const Ctl CTLS[] = {
/* --- green panel: what you play with -------------------------------
 *
 * Every switch now sits beside the control it acts on: the pedal's three
 * live on its own sub-panel, and the amp's are interleaved with the knobs
 * they belong to. Nothing is left in a separate strip.
 *
 * BRIGHT and TS TONE are gone from the panel and baked on -- both already
 * defaulted to 1.0 in the TTL, so nothing about the sound changed and the
 * ports stay automatable. Neither is written by any voicing. */

/* the pedal */
{ 7,TSX(0),TSX(0),KNOB_Y,K_KNOB, PANEL_GREEN,"OVERDRIVE","",NULL,NULL, 0.675f,0.f,1.f,0.01f},
{59,TSX(1),TSX(1),KNOB_Y,K_KNOB, PANEL_GREEN,"TONE",  "",  NULL,NULL, 0.95f,0.f,1.f,0.01f},
/* The pedal's own LEVEL pot (86), not the stack makeup that used to sit
   here. Port 5 is still the makeup and is still automatable; it lost this
   knob because a control inside the TUBE SCREAMER bracket has to be a
   control of the pedal, and that one went on working with the clipper
   switched out. */
{86,TSX(2),TSX(2),KNOB_Y,K_KNOB, PANEL_GREEN,"LEVEL", "",  NULL,NULL, 0.895f,0.f,1.f,0.01f},
/* The stack makeup, off the pedal plate at last. Small on purpose. */
/* TRIM is a full knob now and stands in the gap the switch columns opened
   before MASTER. It was a small pot squeezed beside the pedal. */
{ 5,AG_TRIM, AG_TRIM, KNOB_Y, K_KNOB, PANEL_GREEN,"TRIM", "dB",NULL,NULL,-6.f,-24.f,24.f,0.5f},
/* No legend: the TUBE SCREAMER rule brackets this switch, which says what it
   belongs to more clearly than the word CLIPPER did. Same as BOOST below. */
{ 8,MINIX(0),MINIX(0),MINI_Y,K_MINI,PANEL_GREEN,"",       "","ON","OFF",   0.f,0.f,1.f,1.f},
/* No caption under it -- its legend is drawn inline on the rule, to the left
   (ts_subpanel). The caption slot would fall off the plate. */
{119,TSCL_X,TSCL_X,TSCL_Y,K_MINI2,PANEL_GREEN,"",        "",NULL,NULL,     0.f,0.f,1.f,1.f},
/* BASS lives above the MID switch now and is drawn with the artwork rather
   than as a bat toggle -- there are only 44 px between the panel top and the
   switch row, and a bat assembly is 52. See BASS_SW_X. */

/* the amp, each switch beside its knob */
{ 3,AG_BASS, AG_BASS, KNOB_Y,K_KNOB, PANEL_GREEN,"BASS",  "", NULL,NULL, 0.605f,0.f,1.f,0.01f},
{ 4,AG_MID,  AG_MID,  KNOB_Y,K_KNOB, PANEL_GREEN,"MID",   "", NULL,NULL, 0.71f,0.f,1.f,0.01f},
{ 2,AG_TREB, AG_TREB, KNOB_Y,K_KNOB, PANEL_GREEN,"TREBLE","", NULL,NULL, 0.805f,0.f,1.f,0.01f},
/* Both positions are blackface -- the switch only decides whether the mid
   leg is a pot or a fixed resistor, i.e. Super/Twin against Deluxe. An
   earlier legend of "TWEED" here was simply wrong. */
/* Column 1, under BASS: the tone-stack switch. It lost its DELUXE/SUPER
   legends with the bat -- the caption says MID and the artwork says which
   way it is thrown, which is what the mockup draws. */
{51,AG_SW1,AG_SW1,AG_SWR1,K_MINI2, PANEL_GREEN,"MID","",NULL,NULL, 0.f,0.f,1.f,1.f},
{53,AG_VOL,  AG_VOL,  KNOB_Y,K_KNOB, PANEL_GREEN,"VOLUME","", NULL,NULL, 0.705f,0.f,1.f,0.01f},
{44,AG_V1A,  AG_V1A,  KNOB_Y,K_KNOB, PANEL_GREEN,"V1a",  "dB",NULL,NULL, 9.f,-20.f,30.f,0.5f},
{43,AG_SW2,AG_SW2,AG_SWR1,K_MINI2, PANEL_GREEN,"V1a","",NULL,NULL, 1.f,0.f,1.f,1.f},
{33,AG_AMP,  AG_AMP,  KNOB_Y,K_KNOB, PANEL_GREEN,"AMP",  "dB",NULL,NULL,20.4f,-20.f,40.f,0.5f},
{32,AG_SW2,AG_SW2,AG_SWR0,K_MINI2, PANEL_GREEN,"AMP","",NULL,NULL, 1.f,0.f,1.f,1.f},
{34,AG_MAST, AG_MAST, KNOB_Y,K_KNOB, PANEL_GREEN,"MASTER","dB",NULL,NULL,-33.28f,-60.f,12.f,0.5f},
{35,AG_BAL,  AG_BAL,  KNOB_Y,K_KNOB, PANEL_GREEN,"BALANCE","",NULL,NULL, 1.966f,0.2f,3.f,0.01f},

/* --- cab room: mic and room, dragged in the panel below ------------- */
{61,CBSW(0),CBSW(0),CBSW_Y,K_MINI,PANEL_CAB,"REACTIVE","","ON","OFF", 1.f,0.f,1.f,1.f},
{66,CBSW(1),CBSW(1),CBSW_Y,K_MINI,PANEL_CAB,"CABINET", "","ON","OFF", 1.f,0.f,1.f,1.f},
/* DISTANCE and OFFSET used to be knobs here. They are gone, and their
   ports are unchanged and still automatable -- both are set by dragging the
   microphone on the floor plane, which is the argument this panel already
   makes about them ("two number boxes would carry the same information and
   be much harder to aim"), and the readout under the room prints the exact
   centimetres. That freed the only two slots BLEND and WIDTH could have. */
{99,CBK(0),CBK(0),CBR0,K_KNOB,PANEL_CAB,"BLEND",   "", NULL,NULL, 0.905f,0.f,1.f,0.01f},
{104,CBK(1),CBK(1),CBR0,K_KNOB,PANEL_CAB,"WIDTH",  "", NULL,NULL, 0.75f,0.f,1.f,0.01f},
{71,CBK(2),CBK(2),CBR0,K_KNOB,PANEL_CAB,"ANGLE",  "deg",NULL,NULL, 63.9f,0.f,90.f,1.f},
{72,CBK(0),CBK(0),CBR1,K_KNOB,PANEL_CAB,"ROOM",     "", NULL,NULL, 0.775f,0.f,1.f,0.01f},
{73,CBK(1),CBK(1),CBR1,K_KNOB,PANEL_CAB,"LOW CUT", "Hz",NULL,NULL, 252.8f,20.f,500.f,5.f},
{74,CBK(2),CBK(2),CBR1,K_KNOB,PANEL_CAB,"HIGH CUT","Hz",NULL,NULL,12210.f,1000.f,20000.f,250.f},
/* The spring tank, from OnTheRoad.4: one knob, as the amp it came off has.
   Decay, damping and dispersion stay host parameters, for voicing rather
   than playing. Its own column at the end of the cab block. */
{115,CBK(3),CBK(3),CBR0,K_KNOB,PANEL_CAB,"REVERB",  "", NULL,NULL, 0.08f,0.f,1.f,0.01f},
/* How big the cab's room is: ROOM is how much of it, this is what kind. */
{120,CBK(3),CBK(3),CBR1,K_KNOB,PANEL_CAB,"SIZE",    "x", NULL,NULL, 2.5f,0.4f,2.5f,0.05f},

/* --- component plate ------------------------------------------------ */





/* 0.1 column: the 12AX7 stage and the volume network */

/* the driver as an electrical load: these change how the amp BEHAVES, so
   they sit with the components rather than in the cab room, which is only
   about what reaches the microphone */
{62,BSX(0),BSX(0)+SPK_LBL,SPKF_Y,K_NUM,PANEL_CAB,"Cab Z",   "ohm",NULL,NULL, 8.f,2.f,32.f,0.5f},
{63,BSX(1),BSX(1)+SPK_LBL,SPKF_Y,K_NUM,PANEL_CAB,"Cone res","Hz", NULL,NULL,75.f,30.f,200.f,1.f},
{64,BSX(2),BSX(2)+SPK_LBL,SPKF_Y,K_NUM,PANEL_CAB,"Coil Re", "ohm",NULL,NULL,6.9f,2.f,20.f,0.1f},
{65,BSX(3),BSX(3)+SPK_LBL,SPKF_Y,K_NUM,PANEL_CAB,"Coil Le", "mH", NULL,NULL,0.68f,0.05f,5.f,0.01f},
/* Mic B's POSITION is deliberately absent: it is dragged in the room like
   mic A's, which is the whole reason the room view exists. */
{100,BSX(4),BSX(4)+SPK_LBL,SPKF_Y,K_NUM,PANEL_CAB,"Pre-dly","ms",NULL,NULL, 0.f,0.f,50.f,0.5f},
{101,BSX(5),BSX(5)+SPK_LBL,SPKF_Y,K_NUM,PANEL_CAB,"Makeup", "dB",NULL,NULL, 0.f,-24.f,24.f,0.5f},
{102,BSX(6),BSX(6)+SPK_LBL,SPKF_Y,K_NUM,PANEL_CAB,"Wood",   "",  NULL,NULL, 0.35f,0.f,1.f,0.01f},

/* --- scope: plumbing intact, panel disengaged (PANEL_OFF is neither
       drawn nor hit-tested, and the plugin's notify port is simply left
       unread) ------------------------------------------------------------ */
{30, 40,100,SC_CTL_Y,K_TOGGLE,PANEL_OFF,"SOURCE","",    "IN","OUT", 0.f,0.f,1.f,1.f},
{29,190,250,SC_CTL_Y,K_NUM,   PANEL_OFF,"TIME","s/pt",  NULL,NULL,  4.f,1.f,64.f,1.f},
{-1,360,430,SC_CTL_Y,K_NUM,   PANEL_OFF,"V-ZOOM","x",   NULL,NULL,  1.f,0.1f,64.f,0.5f},
{-2,545,600,SC_CTL_Y,K_TOGGLE,PANEL_OFF,"TRACE","",   "HELD","RUN", 0.f,0.f,1.f,1.f},
};
#define NCTLS   ((int)(sizeof CTLS / sizeof CTLS[0]))
/* the tone-stack switch: it decides whether MID is connected at all, so
   several places have to react to it, not just its own box. It used to take
   BOOST with it, back when that switch was the mid pot. */
#define P_STACK_TYPE_UI 51
#define P_SOLVER_NC_UI  76      /* output: solver non-convergences per second */
#define P_IN_PEAK_UI    77      /* output: input level, linear peak           */
#define P_OUT_PEAK_UI   78      /* output: output level, linear peak          */
#define P_TBL_MISS_UI   85      /* output: clipper table misses per second    */
/* 0..104. This MUST track the TTL: vals[] is indexed by port number and
   port_event() drops anything at or past it, so a stale value here does not
   fail loudly -- the new controls simply read uninitialised memory and the
   host's values never arrive. That is exactly what happened when the cab
   gained ports 96..104: the panel drew "-nan" and "1.6e-28" for Wood and
   Width, which looked like a rendering bug and was a buffer overrun. */
#define N_PORTS 121  /* 0..120: ..., the F-2B studio preamp, the reverb tank, the clipper's clean path, room size */
#define N_UIV   2

#define NCOLS 7
static const char* COL_TITLE[NCOLS] = {
    "TS-808 CLIPPER", "DIODES / IC1", "TONE STACK R", "TONE STACK C",
    "POWER AMP / OT", "V1a PREAMP / VOLUME", "SPEAKER LOAD"
};

/* ---- baked voicings ------------------------------------------------
 * VINTAGE is the circuit as first built, before the post-clipper roll-off
 * existed: C4 at 0.1 pF and R8 at 1 ohm put both corners near 3 MHz, which
 * is the same as their not being there. Measured flat to 8 kHz, matching
 * the original. */
#define NPCOMP 19
static const int PSYM[NPCOMP] = {
    10,11,12,13,14,15,16, 17,18, 19,20,21, 22,23,24,25, 26,27,28
};
typedef struct {
    const char* name;
    const char* blurb;
    float comp[NPCOMP];
    float play[8];       /* treble bass mid level widemid drive clip realIC.
                            Never applied -- apply_voicing writes comp only,
                            deliberately. widemid is doubly dead: that port
                            was retired with the bass booster. */
} Voicing;
static const Voicing VOICINGS[NVOICE] = {
 /* The state a fresh instance loads in, i.e. every component at its TTL
    default. It needs a button because the other four cannot reach it: they
    were written before c5 was corrected to its factory 0.22uF and before
    the rail was starved to 0.5 V, so each of them silently reverted both --
    clicking any voicing reinstated two bugs that had already been fixed.

    STOCK 808 used to be a separate entry. Once its c5 and rail were
    corrected it became bit-identical to this one, which is the honest
    outcome: the shipped default IS the correct stock pedal. Two identical
    entries would also have left one button that could never light, since
    active_voicing() returns the first match. So they are one button. */
 { "FACTORY", "as it loads \xe2\x80\x94 the corrected TS-808: C105 0.22uF, 723 Hz, 0.5 V rail",
   { 51,500,4.7f,47, 51,1,220, 2.52f,1.752f, 3,1,0.5f, 250,250,10,100, 250,100,47 },
   { 0.5f,0.5f,0.5f, 12.0f, 0, 0.50f, 1, 0 } },
 { "VINTAGE", "as first built \xe2\x80\x94 no post roll-off, flat to 16 kHz",
   { 51,500,4.7f,47, 0.1f,0.001f,47, 2.52f,1.752f, 3,1,3.5f, 250,250,10,100, 250,100,47 },
   { 0.5f,0.5f,0.5f, 12.0f, 0, 0.50f, 1, 1 } },
 { "BLUES DRIVE", "fatter 808 \xe2\x80\x94 329 Hz corner, +48 dB, softer knee",
   { 51, 500, 2.2f, 220, 68, 1, 220, 2.52f, 2.0f, 3, 1, 0.5f, 250, 250, 10, 100, 250, 100, 47 },
   { 0.62f,0.45f,0.55f, 6.5f, 0, 0.55f, 1, 1 } },
 { "OPEN DRIVE", "full range \xe2\x80\x94 156 Hz corner, +63 dB, OPA2134 for the 4558",
   { 150, 800, 0.68f, 1500, 33, 0.68f, 220, 2.52f, 2.4f, 8, 1, 0.5f, 250, 250, 10, 100, 250, 100, 47 },
   { 0.58f,0.35f,0.62f, -0.5f, 1, 0.70f, 1, 1 } },
};
/* Retained: the playing controls a full recall would write, kept for the
   moment voicings should set them again. */
__attribute__((unused))
static const int PLAY_PORT[8] = { 2, 3, 4, 5, 6, 7, 8, 9 };

/* ---- photographic skin assets ---------------------------------------
 * Procedural cairo tops out at a clean vector look; the parts that have to
 * read as real materials are loaded from PNG instead. They ship inside the
 * bundle under skin/ and are decoded ONCE at instantiate into image
 * surfaces held on the UI.
 *
 * Every asset is optional and independently so. A missing or unreadable
 * file leaves its slot NULL and the procedural draw underneath stands in,
 * so a bundle with no skin/ directory renders exactly as it did before this
 * existed. That is the whole point of the fallback: the skin degrades one
 * element at a time rather than failing to a blank panel.
 *
 * Nothing here touches the per-frame path. The surfaces are composited into
 * the cached background, which is built once per window height.
 */
typedef enum {
    /* Three coverings, any of which may be missing. These are WALLPAPERS,
       not tiles: each is generated at the full window size from a small
       photographed swatch, with the swatch's own lighting divided out and the
       grain re-stamped at jittered, randomly reflected positions. So there is
       no tile pitch on screen for the eye to lock onto, and nothing repeats
       inside the window at all. See doc/tolex.md. */
    SKIN_TOLEX_0 = 0, /* cream basketweave  */
    SKIN_TOLEX_1,     /* white crackle      */
    SKIN_TOLEX_2,     /* purple-blue        */
    SKIN_GRILLE,      /* seamless tile, repeated inside the baffle         */
    /* The whole cabinet -- covering, wrapped corners, and the shading around
       both openings -- as authored, one image per finish. */
    SKIN_CABINET,     /* cream   */
    SKIN_CABINET_1,   /* black   */
    SKIN_CABINET_2,   /* cobalt  */
    /* The amp section's metal facing, authored at exactly GP_W x GP_H so it
       lands 1:1 with no resampling. Cycled like the covering is. */
    SKIN_PANEL_0,     /* green, the TS-808 finish */
    SKIN_PANEL_1,     /* red        */
    SKIN_PANEL_2,     /* blue cobalt*/
    SKIN_PANEL_3,     /* deep purple*/
    /* The selector switch, one image per state. Same body for both rows;
       only the lens differs, and the bank's red is authored rather than a
       tint of the green so the lit glass keeps its own highlights. */
    SKIN_SW_OFF,
    SKIN_SW_ON,       /* green -- the voicing in circuit */
    SKIN_SW_BANK,     /* red   -- the bank recalled      */
    SKIN_N
} SkinId;
#define SKIN_NTOLEX 3   /* SKIN_TOLEX_0 .. SKIN_TOLEX_0 + this - 1 */

/* SKIN_CAP and its corner.png went with the corner protectors on
   2026-08-11. */
static const char* const SKIN_FILE[SKIN_N] = {
    "skin/tolex_cream.png",
    "skin/tolex_white.png",
    "skin/tolex_blue.png",
    "skin/grille.png",
    "skin/cabinet.png",
    "skin/cabinet_black.png",
    "skin/cabinet_blue.png",
    "skin/panel_green.png",
    "skin/panel_red.png",
    "skin/panel_blue.png",
    "skin/panel_purple.png",
    "skin/voicing-and-banks_switch-OFF_47x35.png",
    "skin/voicing-and-banks_switch-ON_47x35.png",
    "skin/voicing-and-banks_switch-BANK_ON(red)_47x35.png",
};
#define SKIN_NPANEL 4   /* SKIN_PANEL_0 .. SKIN_PANEL_0 + this - 1 */

/* A finish is a CABINET AND A FACING together -- the black cabinet goes with
   the red panel, and picking them separately would only offer combinations
   nobody drew. One index chooses both. */
#define OTR_NTHEME 3

/* Text drawn ON THE CABINET, as opposed to on a panel. The cream cabinet
   wants dark ink; on the black and cobalt ones the same grey is all but
   invisible, which is what VOICING, PRESETS and the hint lines became the
   moment the dark finishes arrived. */
static void cab_ink(cairo_t* cr, int th, double a)
{
    if (th == 0) cairo_set_source_rgba(cr, 0.30, 0.29, 0.25, a);
    else         cairo_set_source_rgba(cr, 0.84, 0.85, 0.82, a);
}

/* THEME_ACCENT, the per-finish fill for a selected button, went with the
   chrome voicing buttons on 2026-08-15. The switch that replaced them is
   artwork with its own lit lens, and tinting a photographed green lamp to
   the finish would only make it look like a badly printed one. The segments
   in the cab room, which are still drawn, keep their own table below. */

/* The cab plate, tinted toward the finish. Kept close to neutral on purpose:
   it carries the room view, the response curve and nine controls, and a plate
   as saturated as the amp facing would fight all of them. */
static const double THEME_CAB_GROUND[OTR_NTHEME][6] = {
    { 0.118, 0.152, 0.138,   0.072, 0.100, 0.090 },  /* green  */
    { 0.162, 0.128, 0.126,   0.104, 0.080, 0.079 },  /* red    */
    { 0.120, 0.142, 0.168,   0.074, 0.090, 0.110 },  /* cobalt */
};

/* The response trace. A LIT version of the accent -- it has to sit on the dark
   plate and stay readable at one pixel wide, which the button fill would not. */
/* A selected CAB/MIC segment. The last drawn selection left in the UI, and
   bright because it sits on the dark cab plate. */
static const double THEME_SEG[OTR_NTHEME][3] = {
    { 0.240, 0.400, 0.280 },   /* green  */
    { 0.460, 0.170, 0.150 },   /* red    */
    { 0.190, 0.320, 0.450 },   /* cobalt */
};

static const double THEME_TRACE[OTR_NTHEME][3] = {
    { 0.45, 0.85, 0.55 },   /* green  */
    { 0.95, 0.48, 0.42 },   /* red    */
    { 0.45, 0.74, 0.96 },   /* cobalt */
};

/* Takes the index, not the UI, because these tables are defined well before
   the struct is. */
static int theme_of(int t) { return (t >= 0 && t < OTR_NTHEME) ? t : 0; }
static const int THEME_CAB[OTR_NTHEME]   = { SKIN_CABINET, SKIN_CABINET_1, SKIN_CABINET_2 };
static const int THEME_FACE[OTR_NTHEME]  = { 0 /*green*/,  1 /*red*/,      2 /*cobalt*/ };

/* One slot past the files: SKIN_SW_ARM, the bank switch with its LED turned
   orange, made from the red one at load time rather than shipped. */
#define SKIN_SW_ARM SKIN_N
typedef struct { cairo_surface_t* s[SKIN_N + 1]; } Skin;

/* Red lens -> orange: raise green toward red on the pixels where red
   dominates, leave the black body and its highlights alone. */
static cairo_surface_t* skin_orange(cairo_surface_t* red)
{
    if (!red) return NULL;
    const int w = cairo_image_surface_get_width(red);
    const int h = cairo_image_surface_get_height(red);
    cairo_surface_t* o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t* cr = cairo_create(o);
    cairo_set_source_surface(cr, red, 0, 0);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(o);
    unsigned char* d = cairo_image_surface_get_data(o);
    const int st = cairo_image_surface_get_stride(o);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t* px = (uint32_t*)(d + y * st) + x;
            const uint32_t a = *px >> 24, r = (*px >> 16) & 255,
                           g = (*px >> 8) & 255, b = *px & 255;
            if (r > g + 30 && r > b + 30) {
                const uint32_t g2 = g + (r - g) * 11 / 20;
                *px = (a << 24) | (r << 16) | (g2 << 8) | b;
            }
        }
    cairo_surface_mark_dirty(o);
    return o;
}

/* `bundle` is the directory LV2 hands instantiate(); it may or may not
   carry a trailing slash, and the spec does not promise either way. */
static void skin_load(Skin* sk, const char* bundle)
{
    for (int i = 0; i <= SKIN_N; i++) sk->s[i] = NULL;
    if (!bundle || !*bundle) return;

    const size_t bl = strlen(bundle);
    const char* sep = (bundle[bl - 1] == '/') ? "" : "/";
    for (int i = 0; i < SKIN_N; i++) {
        char path[1024];
        const int n = snprintf(path, sizeof path, "%s%s%s", bundle, sep, SKIN_FILE[i]);
        if (n < 0 || (size_t)n >= sizeof path) continue;
        /* create_from_png ALWAYS returns a surface -- on failure it is a
           valid pointer in an error state, which must still be destroyed. */
        cairo_surface_t* s = cairo_image_surface_create_from_png(path);
        if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) sk->s[i] = s;
        else                                                 cairo_surface_destroy(s);
    }
    sk->s[SKIN_SW_ARM] = skin_orange(sk->s[SKIN_SW_BANK]);
}

static void skin_free(Skin* sk)
{
    for (int i = 0; i <= SKIN_N; i++) {
        if (sk->s[i]) { cairo_surface_destroy(sk->s[i]); sk->s[i] = NULL; }
    }
}

typedef struct {
    LV2UI_Write_Function write;
    LV2UI_Controller     controller;
    LV2_URID_Map*        map;
    /* Only the standalone app passes this (otr_standalone.h). NULL in every
       DAW, and then the gear is neither drawn nor clickable. */
    const OtrStandaloneSettings* settings;
    struct { LV2_URID frame, data, peak, rms, fs, dec, Float, Int, Vector,
                      Object, eventTransfer; } uris;

#ifndef OTR_GUI_CORE
    Display*         dpy;
    Window           win;
    Pixmap           pix;
    Visual*          vis;
#endif
    /* Both are plain cairo surfaces in either mode. Only their CREATION is
       platform specific: an X11 pixmap and window here, two image surfaces
       under OTR_GUI_CORE. Not one drawing call had to change for that. */
    cairo_surface_t* surf;      /* what the shell presents */
    cairo_surface_t* pixs;      /* backbuffer everything is drawn into */
    int              bw, bh, depth;

    /* DEVICE PIXELS PER LOGICAL UNIT. 1.0 everywhere except the macOS core
       build, where it carries both the user's zoom and the Retina backing
       factor as a single number -- they are the same quantity and keeping
       them apart only invites them to disagree.
       Every surface is allocated at this resolution and every context drawn
       through gets a matching cairo_scale, so all 762 drawing calls below
       continue to work in logical units and none of them had to change.
       The X11 shell pins this at 1.0, which keeps that panel byte-identical. */
    double           scale;

    float vals[N_PORTS];
    float uivals[N_UIV];

    int  hover, hover_part, mode_hover, tab_hover;
    int  pwr_hover, nfb_hover, bass_hover;
    int  mic_drag;                  /* 0 none, 1 = mic A, 2 = mic B        */
    int  rep_i, rep_dir, rep_shift; /* spin button held, rep_i -1 for none */
    double rep_t0, rep_last, rep_frac;
    int  hover_mx, hover_my;        /* pointer, for the cab-room selectors */
    int  sel_hover;                 /* which cab/mic segment, -1 for none  */
    /* The response curve costs ~240 cab_mag evaluations, each about 25
       transcendentals, so recomputing it on every repaint put ~6000 pow/
       log/exp/Bessel calls in the way of every mouse move. Cached against
       the parameters that produced it. */
    double crv[CRV_PTS + 1];
    double crvA[CRV_PTS + 1], crvB[CRV_PTS + 1];   /* faint pair: L and R
                                       with Width up, else each mic alone   */
    int    crv_mode;                /* 0 none, 1 A/B, 2 L/R                 */
    /* Each mic's own curve, kept apart from the blend: Width and Blend only
       re-mix these, so dragging them costs a few multiplies a point. */
    double crv_ma[CRV_PTS + 1], crv_mb[CRV_PTS + 1], crv_ref;
    float  crv_msig[12];
    int    crv_mvalid;
    double crv_nref[CRV_PTS + 1 + 32];   /* other speakers, fit position    */
    int    crv_ncab;                     /* which cab that is for, -1 none  */
    float  renv_sig[5];
    double renv_ms;                 /* the picture's time span              */
    int    renv_valid;
    float  crv_sig[17];
    /* The room picture: the DSP's own room code run on a click, in a Cab
       of the GUI's own that never processes audio. */
    Cab*   rcab;
    float* rir;
    float  renv[ROOM_ENV_N];        /* peak dB per millisecond              */
    int    renv_on;
    int    crv_valid;
    cairo_surface_t* room_bg;   /* static room, keyed on cab type */
    /* Each microphone setup (mic, mount, stand, cable) cached as its own
       transparent layer, keyed on everything that draws it: dragging one
       mic re-renders that one and only blits the other. */
    cairo_surface_t* mic_layer[2];
    double           mic_key[2][8];
    int              room_cab;
    cairo_surface_t* crv_bg;    /* curve panel, keyed on crv_sig  */
    cairo_surface_t* crv_grid;  /* its grid, labels and title     */
    double cone_x, cone_y;          /* cone the mic is aimed at, cached by
                                       draw_cabroom for the sight line     */
    LV2UI_Resize* resize;
    char*            bundle;
    /* One body per instance -- it carries that knob's own wear, so it
       cannot be shared. One environment for all of them -- the room is the
       same room. Both are built on first use and only rebuilt if the size
       changes; the seeded imperfection generation is the expensive part and
       must never run per repaint. */
    cairo_surface_t* kbody[64];
    /* The light layer depends only on the angle, never on the seed, so one
       set of buckets serves every knob. Built lazily -- a panel shows maybe
       twenty distinct angles, not ninety-six. */
    cairo_surface_t* klight[KN_BUCKETS];
    int              kcache_d;
    int  ww, wh;                    /* the CONTAINER's size, which the host
                                       may make larger or smaller than the
                                       UI's own fixed WIN_W x win_h()      */
    int  drag; float drag_v0; int drag_y, drag_moved;
    /* Milliseconds, for double-click detection. Was X11's Time, which does
       not exist off X11 and was never more than an unsigned long. */
    unsigned long last_click_t; int last_click_i;
    int  sel, edit, fresh;
    char buf[EDIT_MAX + 1];
    int  len;

    float trace[SCOPE_N];
    float peak, rms, fs;
    int   dec, have_trace;

    int dirty;
    int meter_dirty;            /* flux moved; only the bar needs repainting */
    /* dirty  = the window needs the finished frame put back on screen (cheap
                blit from the pixmap, ~0.2 ms)
       redraw = the CONTENT changed and must be re-rendered first (4-32 ms:
                ~41 fields of text, the plate, the badge, several font-face
                selections that can reach fontconfig)
       Expose, focus and visibility changes only ever need the first. Before
       this split they all re-rendered, which is why rare window events landed
       32 ms repaints in the middle of audio. */
    int redraw;
    /* A hover or value change touches at most a couple of controls, but it
       used to force a full re-render of everything -- measured in the host at
       up to 27.7 ms against a 5.33 ms audio deadline. draw_partial repaints
       just those rectangles, rebuilding each control's ground from u->bg and
       the panels. It used to restore the previous frame instead, which is
       what made drag values pile up on top of each other. */
    int    hover_from, hover_to, hover_dirty;
    int    part_id, part_dirty;
    /* Meter repaints are capped independently so a fast-calling host cannot
       turn a 66 px bar into a CPU load. The host decides how often ui_idle()
       is called and nothing in the spec pins it down.
       The in-situ instrumentation that used to live here -- idle/draw rates,
       slowest-repaint high-water marks, the per-source repaint counters and
       the clipboard-served diagnostic line -- was removed on 2026-08-11 once
       the CPU hunt closed. It had answered its question (the spikes were
       REAPER, not this UI) and it was costing four clock_gettime calls per
       idle plus a 15 px monospace line across the panel. */
    double idle_last_meter;
    cairo_surface_t* bg;        /* cached tolex background */
    int bg_h;
    int bg_tolex;               /* which covering u->bg was built from */
    int tolex_i;                /* selected FINISH (cabinet + facing),
                                   cycled by the jewel                    */
    float slot[NPRESET][N_PORTS];  /* user presets: the whole amp, per slot */
    int   slot_used[NPRESET];
    unsigned char slot_has[NPRESET][N_PORTS]; /* which ports the slot holds */
    int   slot_active;          /* last stored or recalled, -1 for none    */
    int   slot_hover;
    int   arm_slot;             /* bank flashing for a confirming click, or -1 */
    double arm_t0;              /* when it started, otr_now_s()            */
    int   arm_phase;            /* blink half-period last drawn            */
    int   pend_slot;            /* single click waiting to become a recall */
    double pend_t0;
    int   ok_slot;              /* bank flashing green: just stored        */
    double ok_t0;
    int   ok_phase;
    Skin skin;                  /* photographic parts; any slot may be NULL */
} UI;

/* X errors must never be fatal: this runs inside the host's process and the
   default handler calls exit(). */
/* Portable key codes. The X11 loop maps KeySyms onto these and the Cocoa view
   maps NSEvent keyCodes onto the same set, so the editor logic below never
   sees a platform type. Added when the panel had to run on macOS too. */
enum { OTRK_NONE = 0, OTRK_UP, OTRK_DOWN, OTRK_RETURN, OTRK_ESCAPE,
       OTRK_TAB, OTRK_BACKTAB, OTRK_BACKSPACE };

#ifndef OTR_GUI_CORE
static int x_error(Display* d, XErrorEvent* e) { (void)d; (void)e; return 0; }
#endif

/* ------------------------------------------------------------------ */

/* Is this control actually on screen right now? The two fold-out panels
   share the window with the compact layout, so a PANEL_CAB field sits at a
   y that is INSIDE the compact window when the cab room is closed. Partial
   redraws must not touch those, or a cab knob gets painted over the main
   panel. */
static int ctl_visible(const UI* u, int i)
{
    (void)u;                             /* nothing folds away any more */
    if (i < 0 || i >= NCTLS) return 0;
    return CTLS[i].panel != PANEL_OFF;
}

static float getv(const UI* u, const Ctl* c)
{ return c->port >= 0 ? u->vals[c->port] : u->uivals[-c->port - 1]; }

static void setv(UI* u, const Ctl* c, float v)
{
    if (v < c->lo) v = c->lo;
    if (v > c->hi) v = c->hi;
    if (c->port >= 0) {
        u->vals[c->port] = v;
        u->write(u->controller, (uint32_t)c->port, sizeof(float), 0, &v);
    } else u->uivals[-c->port - 1] = v;

    /* Repaint that control, not the window.
     *
     * port_event() has done this since the host-driven case was measured at
     * "a full 14-27 ms re-render", but the USER-driven case still asked for
     * a full redraw -- so dragging any knob repainted everything, every
     * motion event. With a fold-out panel open that is several milliseconds
     * against a 5.33 ms audio deadline, which is why touching Treble and
     * Bass spiked the CPU even though the tone stack refactor behind them is
     * about a microsecond. */
    const int i = (int)(c - CTLS);
    /* The tone-stack switch changes whether MID is connected, so
       it has to repaint more than itself. */
    if (c->port == P_STACK_TYPE_UI) { u->redraw = 1; return; }
    /* AMP also lights the pilot lamp, which is not inside its box. */
    if (c->port == 32) { u->redraw = 1; return; }
    if (c >= CTLS && i < NCTLS && ctl_visible(u, i)) {
        u->part_id = i; u->part_dirty = 1;
    } else {
        u->redraw = 1;
    }
}

static void write_port(UI* u, int port, float v)
{
    u->vals[port] = v;
    u->write(u->controller, (uint32_t)port, sizeof(float), 0, &v);
}

/* ---- user presets ---------------------------------------------------
 * A slot is the whole amp: every INPUT control port, so switches, mic
 * position, cabinet and playing controls all come back, not just the pedal
 * components a voicing recalls.
 *
 * Which ports may a slot touch? Everything except the three that are not
 * ours to write:
 *   0, 1  audio in/out
 *   31    notify, an atom port
 *   76    solver_nc, an OUTPUT -- writing it would fight the DSP
 * Deriving the rule rather than listing 74 indices means a port added to the
 * TTL is included automatically, which is the failure mode the voicing table
 * has already been bitten by twice. */
static int port_storable(int p)
{
    return p >= 2 && p != 31 && p < N_PORTS &&
           p != P_SOLVER_NC_UI && p != P_IN_PEAK_UI && p != P_OUT_PEAK_UI &&
           p != P_TBL_MISS_UI;
}

/* Where the slots live. Presets belong to the USER, not to a project and not
   to the bundle (which is read-only on a normal install), so they go in the
   XDG config directory and are shared by every instance and every host. */
static void preset_path(char* out, size_t n)
{
    const char* xdg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    if (xdg && *xdg) snprintf(out, n, "%s/wavelab", xdg);
    else if (home && *home) snprintf(out, n, "%s/.config/wavelab", home);
    else { snprintf(out, n, "."); return; }
    /* Every component, not just the last: a single mkdir fails when the
       parent is missing, and then fopen fails and presets_save returns
       without a word. ~/.config does not exist on a stock Mac, so banks
       never saved there at all. EEXIST is fine at every level. */
    for (char* q = out + 1; *q; q++)
        if (*q == '/') { *q = 0; mkdir(out, 0755); *q = '/'; }
    mkdir(out, 0755);
    const size_t l = strlen(out);
    snprintf(out + l, n - l, "/presets-v1.txt");
}

/* Text, one slot per line: "<slot> <port>:<value> ...". Text rather than a
   struct dump so a stale file from a build with a different port count is
   readable rather than poison -- unknown ports are skipped on load. */
static void presets_save(UI* u)
{
    char path[1024]; preset_path(path, sizeof path);
    FILE* f = fopen(path, "w");
    if (!f) return;
    for (int k = 0; k < NPRESET; k++) {
        if (!u->slot_used[k]) continue;
        fprintf(f, "%d", k);
        for (int p = 0; p < N_PORTS; p++)
            if (u->slot_has[k][p]) fprintf(f, " %d:%.9g", p, (double)u->slot[k][p]);
        fputc('\n', f);
    }
    fclose(f);
}

static void presets_load(UI* u)
{
    char path[1024]; preset_path(path, sizeof path);
    FILE* f = fopen(path, "r");
    if (!f) return;
    /* The file is the truth: a bank cleared by another instance (or by
       hand) must not survive in this one's memory and be written back. */
    memset(u->slot_used, 0, sizeof u->slot_used);
    char line[1 << 15];
    while (fgets(line, sizeof line, f)) {
        char* s = line;
        int k = (int)strtol(s, &s, 10);
        if (k < 0 || k >= NPRESET) continue;
        memset(u->slot_has[k], 0, sizeof u->slot_has[k]);
        while (*s) {
            while (*s == ' ') s++;
            if (!*s || *s == '\n') break;
            char* e;
            const int p = (int)strtol(s, &e, 10);
            if (e == s || *e != ':') break;
            const double v = strtod(e + 1, &e);
            if (port_storable(p)) { u->slot[k][p] = (float)v; u->slot_has[k][p] = 1; }
            s = e;
        }
        u->slot_used[k] = 1;
    }
    fclose(f);
}

static void preset_store(UI* u, int k)
{
    /* Re-read first. Every open window holds the banks in memory and
       presets_save writes ALL of them, so without this a store in one
       instance put back whatever another had cleared or replaced. */
    presets_load(u);
    for (int p = 0; p < N_PORTS; p++) {
        u->slot[k][p] = u->vals[p];
        u->slot_has[k][p] = (unsigned char)port_storable(p);
    }
    u->slot_used[k] = 1;
    u->slot_active = k;
    presets_save(u);
    u->redraw = 1;
}

static void preset_recall(UI* u, int k)
{
    if (!u->slot_used[k]) return;
    /* Only ports this slot actually HAS. A file written by an older build
       knows nothing about a port added since, and defaulting those to zero
       would write 0 into things like op_gbw_mhz whose valid range does not
       include it. Ports the slot never saw are simply left alone -- this
       project has already had a port list fall behind once. */
    for (int p = 0; p < N_PORTS; p++)
        if (u->slot_has[k][p] && u->vals[p] != u->slot[k][p])
            write_port(u, p, u->slot[k][p]);
    u->slot_active = k;
    u->edit = -1;
    u->redraw = 1;
}

static void preset_clear(UI* u, int k)
{
    presets_load(u);                    /* see preset_store */
    u->slot_used[k] = 0;
    if (u->slot_active == k) u->slot_active = -1;
    presets_save(u);
    u->redraw = 1;
}

/* Recall changes the circuit and nothing else. The knobs are how the amp is
   being played, not part of its wiring, so they survive a voicing change --
   losing a setting you had just dialled in is worse than any convenience a
   full recall would buy. */
static void apply_voicing(UI* u, int k)
{
    const Voicing* v = &VOICINGS[k];
    for (int i = 0; i < NPCOMP; i++) write_port(u, PSYM[i], v->comp[i]);
    u->edit = -1;
    u->redraw = 1;
}

/* Which voicing the components currently are, or -1 for CUSTOM. Only the
   components count: moving Level or Drive is playing the amp, not rewiring
   it, and should not read as a different circuit. */
static int active_voicing(const UI* u)
{
    for (int k = 0; k < NVOICE; k++) {
        int ok = 1;
        for (int i = 0; i < NPCOMP && ok; i++) {
            const float a = u->vals[PSYM[i]], b = VOICINGS[k].comp[i];
            const float tol = 1e-4f * (fabsf(b) > 1.0f ? fabsf(b) : 1.0f);
            if (fabsf(a - b) > tol) ok = 0;
        }
        if (ok) return k;
    }
    return -1;
}

/* The name is part of the button, not a caption beside it -- a 27x20 switch
   on its own is a small thing to aim at. */
static int mode_hit(int mx, int my)
{
    if (my < MODE_Y - 4 || my >= MODE_Y + SW_H + 4) return -1;
    for (int k = 0; k < NVOICE; k++) {
        const double x = MODE_SW_X(k);
        if (mx >= x - MODE_LBL_HIT && mx < x + SW_W) return k;
    }
    return -1;
}

/* The triode strap. Its own hit test rather than a CTLS entry, kept that way
   because it carries a label to one side. Its caption is UNDER it now, in the
   2x2 block, so the box is the switch itself plus room for that caption. */
static int pwr_hit(int mx, int my)
{
    return mx >= PWR_SW_X - 4 && mx < PWR_SW_X + SW_W + 4 &&
           my >= PWR_SW_Y - 4 && my < PWR_SW_Y + (int)SW_H + 16;
}

static int bass_hit(int mx, int my)
{
    return mx >= BASS_SW_X - 4 && mx < BASS_SW_X + SW_W + 4 &&
           my >= BASS_SW_Y - 4 && my < BASS_SW_Y + (int)SW_H + 16;
}

static int nfb_hit(int mx, int my)
{
    return mx >= NFB_SW_X - 4 && mx < NFB_SW_X + SW_W + 4 &&
           my >= NFB_SW_Y - 4 && my < NFB_SW_Y + (int)SW_H + 16;
}

/* 0 = neither, 1 = the component plate, 2 = the cab room. They are
   mutually exclusive so the window only ever has three heights. */
static int tab_hit(int mx, int my) { (void)mx; (void)my; return 0; }

static int win_h(const UI* u) { (void)u; return WIN_H_ONLY; }

static int hit(const UI* u, int mx, int my, int* part)
{
    *part = HIT_NONE;
    for (int i = 0; i < NCTLS; i++) {
        const Ctl* c = &CTLS[i];
        if (c->panel == PANEL_OFF) continue;

        if (c->kind == K_KNOB || c->kind == K_TRIM) {
            const double kd = KDIA(c->kind);
            /* the knob and the number under it are one target */
            if (mx >= c->x && mx < c->x + kd &&
                my >= c->y && my < c->y + kd + 22) { *part = HIT_BOX; return i; }
            continue;
        }
        if (IS_BAT(c->kind)) {
            if (mx >= c->x && mx < c->x + MW(c->kind) &&
                my >= c->y && my < c->y + (c->kind == K_MINI2 ? (int)SW_H + 16
                                                              : MINI_H)) {
                *part = HIT_BOX; return i; }
            continue;
        }
        if (my < c->y || my >= c->y + BOX_H) continue;
        if (mx >= c->x && mx < c->x + BOX_W) { *part = HIT_BOX; return i; }
        if (c->kind != K_NUM) continue;      /* only boxes have +/- buttons */
        if (mx >= c->x - BTN_W && mx < c->x) { *part = HIT_MINUS; return i; }
        if (mx >= c->x + BOX_W && mx < c->x + BOX_W + BTN_W) { *part = HIT_PLUS; return i; }
    }
    return -1;
}

/* How many decimals a control DESERVES, from its own step. A blanket rule
   cannot work here: a 0.01-step blend needs two to move at all, a 0.5 dB
   master needs one, and a 250 Hz high cut needs none. This is what stops the
   panel printing 0.4237 after a drag without also freezing the fine ones. */
static int dec_for(const Ctl* c)
{
    const float st = c->step > 0.0f ? c->step : 0.01f;
    if (st >= 1.0f)  return 0;
    if (st >= 0.1f)  return 1;
    return 2;
}

/* Display form: short, and never scientific. edit_start deliberately does NOT
   use this -- opening the editor has to show the value you actually have, or
   committing without retyping would silently round it. */
static void fmt_disp(char* out, size_t n, float v, const Ctl* c)
{
    snprintf(out, n, "%.*f", dec_for(c), (double)v);
    /* Trailing zeros go, so a knob sitting on a round number reads "0.5" and
       not "0.50" -- the point of this is short, not padded. */
    if (strchr(out, '.')) {
        char* p = out + strlen(out) - 1;
        while (p > out && *p == '0') *p-- = '\0';
        if (p > out && *p == '.') *p = '\0';
    }
    if (!strcmp(out, "-0")) snprintf(out, n, "0");
}

static void fmt(char* out, size_t n, float v)
{
    if (v != 0.0f && (fabsf(v) < 1e-3f || fabsf(v) >= 1e6f)) {
        snprintf(out, n, "%g", (double)v); return;
    }
    snprintf(out, n, "%.6f", (double)v);
    char* p = out + strlen(out) - 1;
    while (p > out && *p == '0') *p-- = '\0';
    if (p > out && *p == '.') *p = '\0';
}

static void edit_start(UI* u, int i)
{
    if (!IS_NUM(CTLS[i].kind)) return;
    u->edit = i; u->sel = i; u->fresh = 1;
    fmt(u->buf, sizeof u->buf, getv(u, &CTLS[i]));
    u->len = (int)strlen(u->buf); u->redraw = 1;
}

static void edit_commit(UI* u)
{
    if (u->edit < 0) return;
    char* end = NULL;
    const double d = strtod(u->buf, &end);
    /* Unparseable text leaves the value alone; strtod would return zero and
       silently blank a component. */
    if (end != u->buf && isfinite(d)) setv(u, &CTLS[u->edit], (float)d);
    u->edit = -1; u->redraw = 1;
}

/* `mult` is how many steps at once. Auto-repeat needs it: at the top of the
   ramp it owes 60-odd steps per idle call, and looping step_by that many
   times would send the host 60 port writes for one visual change. */
static void step_by_n(UI* u, int i, int dir, int coarse, int mult)
{
    const Ctl* c = &CTLS[i];
    if (!IS_NUM(c->kind)) return;
    float base = getv(u, c);
    if (u->edit == i) {
        char* e = NULL; const double d = strtod(u->buf, &e);
        if (e != u->buf && isfinite(d)) base = (float)d;
    }
    setv(u, c, base + dir * c->step * (coarse ? 10.0f : 1.0f) * (float)mult);
    if (u->edit == i) {
        fmt(u->buf, sizeof u->buf, getv(u, c));
        u->len = (int)strlen(u->buf); u->fresh = 0;
    }
}

static void step_by(UI* u, int i, int dir, int coarse)
{ step_by_n(u, i, dir, coarse, 1); }

/* ---- auto-repeat on the spin buttons --------------------------------
 *
 * Holding + or - should run, not click once. Driven from ui_idle(), whose
 * rate the HOST picks, so how far it steps is worked out from elapsed TIME
 * rather than from how often we happen to be called -- otherwise the same
 * hold would travel a different distance in two hosts. */
static double otr_now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void repeat_start(UI* u, int i, int dir, int shift)
{
    u->rep_i = i; u->rep_dir = dir; u->rep_shift = shift;
    u->rep_t0 = u->rep_last = otr_now_s();
    u->rep_frac = 0.0;
}

/* Drives the bank's flashing LED. Called from repeat_tick, so it runs
   wherever the spin buttons' timer does: the X11 idle and the core tick. */
static void preset_recall(UI* u, int k);
static void arm_tick(UI* u)
{
    if (u->pend_slot < 0 && u->arm_slot < 0 && u->ok_slot < 0) return;
    const double now = otr_now_s();
    if (u->pend_slot >= 0 && now - u->pend_t0 >= BANK_DBL_S) {
        const int k = u->pend_slot;     /* no second click came: a select */
        u->pend_slot = -1;
        preset_recall(u, k);
        u->slot_active = k;
        u->redraw = 1;
    }
    if (u->arm_slot >= 0) {
        const double el = now - u->arm_t0;
        if (el >= BANK_ARM_S) { u->arm_slot = -1; u->redraw = 1; }
        else {
            const int ph = (int)(el / BANK_BLINK_S);
            if (ph != u->arm_phase) { u->arm_phase = ph; u->redraw = 1; }
        }
    }
    if (u->ok_slot >= 0) {
        const double el = now - u->ok_t0;
        if (el >= BANK_OK_S) { u->ok_slot = -1; u->redraw = 1; }
        else {
            const int ph = (int)(el / BANK_BLINK_S);
            if (ph != u->ok_phase) { u->ok_phase = ph; u->redraw = 1; }
        }
    }
}

static void repeat_tick(UI* u)
{
    arm_tick(u);
    if (u->rep_i < 0) return;
    const double t = otr_now_s();
    const double held = t - u->rep_t0;
    /* the same pause a keyboard gives you, so one click is still one step and
       does not run away under a slow finger */
    if (held < 0.35) { u->rep_last = t; return; }
    double dt = t - u->rep_last;
    u->rep_last = t;
    if (dt <= 0.0) return;
    if (dt > 0.25) dt = 0.25;      /* a stalled host must not fire a burst */
    const double ramp = (held - 0.35) / 1.2;
    const double rate = 10.0 + 70.0 * (ramp > 1.0 ? 1.0 : ramp);
    u->rep_frac += dt * rate;
    int nstep = (int)u->rep_frac;
    if (nstep <= 0) return;
    u->rep_frac -= nstep;
    if (nstep > 128) nstep = 128;
    step_by_n(u, u->rep_i, u->rep_dir, u->rep_shift, nstep);
    u->redraw = 1;
}

static void edit_key(UI* u, const char* b, int n, int key, int coarse)
{
    if (key == OTRK_UP || key == OTRK_DOWN) {
        const int t = u->edit >= 0 ? u->edit : u->sel;
        if (t >= 0) step_by(u, t, key == OTRK_UP ? 1 : -1, coarse);
        return;
    }
    if (u->edit < 0) return;
    if (key == OTRK_RETURN) { edit_commit(u); return; }
    if (key == OTRK_ESCAPE) { u->edit = -1; u->redraw = 1; return; }
    if (key == OTRK_TAB || key == OTRK_BACKTAB) {
        const int from = u->edit, dir = (key == OTRK_BACKTAB) ? -1 : 1;
        edit_commit(u);
        for (int k = 1; k <= NCTLS; k++) {
            const int j = ((from + dir * k) % NCTLS + NCTLS) % NCTLS;
            if (IS_NUM(CTLS[j].kind)) { edit_start(u, j); break; }
        }
        return;
    }
    if (key == OTRK_BACKSPACE) {
        if (u->fresh) { u->len = 0; u->buf[0] = '\0'; u->fresh = 0; }
        else if (u->len > 0) u->buf[--u->len] = '\0';
        u->redraw = 1; return;
    }
    for (int i = 0; i < n; i++) {
        const char ch = b[i];
        if (!(isdigit((unsigned char)ch) || ch=='.' || ch=='-' || ch=='+'
              || ch=='e' || ch=='E')) continue;
        if (u->fresh) { u->len = 0; u->buf[0] = '\0'; u->fresh = 0; }
        if (u->len < EDIT_MAX) u->buf[u->len++] = ch;
    }
    u->buf[u->len] = '\0'; u->redraw = 1;
}

/* ---------------- skin helpers ------------------------------------- */

static void rrect(cairo_t* cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r,     y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r,     y + r,     r, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
}

static void chrome(cairo_t* cr, double x, double y, double w, double h, double r)
{
    cairo_pattern_t* g = cairo_pattern_create_linear(x, y, x, y + h);
    cairo_pattern_add_color_stop_rgb(g, 0.00, 0.96, 0.96, 0.95);
    cairo_pattern_add_color_stop_rgb(g, 0.35, 0.72, 0.73, 0.74);
    cairo_pattern_add_color_stop_rgb(g, 0.52, 0.42, 0.44, 0.46);
    cairo_pattern_add_color_stop_rgb(g, 0.70, 0.80, 0.81, 0.82);
    cairo_pattern_add_color_stop_rgb(g, 1.00, 0.55, 0.56, 0.57);
    rrect(cr, x, y, w, h, r);
    cairo_set_source(cr, g); cairo_fill(cr);
    cairo_pattern_destroy(g);
}

/* ---- enclosure ------------------------------------------------------
 * The skin was a flat field of tolex with four plates on it. A cabinet is
 * a BOX, and two cues sell that: the covering darkens where it turns the
 * edge, and a thin highlight sits just inboard of the fold where the light
 * catches the radius. Both are static -- they depend on nothing but the
 * window size -- so they render once into the cached background surface
 * with the rest of the skin and cost nothing per frame. Nothing added here
 * may go in the per-frame path; the weave already taught us that lesson at
 * 4.14 ms a repaint.
 */
/* WIN_W is a #define, so it cannot be a parameter name -- only the height
   varies (the cab panel folds away), which is why tolex_paint takes just it. */
static void enclosure_frame(cairo_t* cr, int WIN_H)
{
    const double d = 20.0;                 /* how far the wrap shading reaches */
    const double W = WIN_W, H = WIN_H;
    /* x0,y0 -> x1,y1 is the gradient axis; x,y,w,h the band it fills */
    const double e[4][8] = {
        { 0, 0,     0, d,      0,     0,     W, d },   /* top    */
        { 0, H,     0, H - d,  0,     H - d, W, d },   /* bottom */
        { 0, 0,     d, 0,      0,     0,     d, H },   /* left   */
        { W, 0,     W - d, 0,  W - d, 0,     d, H },   /* right  */
    };
    for (int i = 0; i < 4; i++) {
        /* the underside of a cabinet sits in its own shadow, so bottom is darker */
        const double a = (i == 1) ? 0.42 : 0.30;
        cairo_pattern_t* g = cairo_pattern_create_linear(e[i][0], e[i][1],
                                                         e[i][2], e[i][3]);
        cairo_pattern_add_color_stop_rgba(g, 0.0, 0.10, 0.08, 0.05, a);
        cairo_pattern_add_color_stop_rgba(g, 1.0, 0.10, 0.08, 0.05, 0.0);
        cairo_rectangle(cr, e[i][4], e[i][5], e[i][6], e[i][7]);
        cairo_set_source(cr, g); cairo_fill(cr);
        cairo_pattern_destroy(g);
    }
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.11);
    rrect(cr, 9.5, 9.5, W - 19, H - 19, 6);
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, 0.08, 0.06, 0.04, 0.55);
    rrect(cr, 0.5, 0.5, W - 1, H - 1, WIN_R - 0.5);
    cairo_stroke(cr);
}

/* cream vinyl with a faint regular grain, which is what tolex actually is */
/* Cached background.
   tolex() paints a gradient, ~350 full-width strokes for the weave, and four
   chrome corners. Measured at 4.14 ms for the weave alone on this machine --
   at a 60 Hz idle rate that is 24.9% of a core spent redrawing a picture that
   never changes. It depends on nothing but the window height, so render it
   once per height and blit it thereafter. */
static void tolex_paint(cairo_t* cr, int WIN_H, int tolex, const Skin* sk);

/* ---- rendering at a scale -------------------------------------------
 *
 * Two rules, applied everywhere, and between them the whole panel scales
 * without a single drawing call changing:
 *
 *   ui_ctx()  a context that will be given LOGICAL coordinates. It gets
 *             cairo_scale(S), so the code below keeps saying 1672 and 726.
 *   ui_src()  a source surface that is already at DEVICE resolution, painted
 *             onto such a context. The pattern matrix has to undo the CTM or
 *             the cached bitmap lands S times too large.
 *
 * The pair is what makes the caches work: pixs, surf, the tolex covering, the
 * room and the curve are all allocated at S and blitted through ui_src, so
 * they cancel exactly and stay pixel-for-pixel aligned with the vector work
 * drawn on top of them. Getting only one of the two right is the failure mode
 * to watch for -- it does not crash, it quietly draws at the wrong size.
 *
 * Knobs need neither: knob.h already caches its bodies at KN_SS (2x) the
 * logical diameter and kn_draw() rescales to whatever it is asked for, so
 * they stay sharp on their own for any S up to 2.
 */
static double ui_scale(const UI* u) { return (u && u->scale > 0.0) ? u->scale : 1.0; }

/* Logical extent -> allocated pixels. Rounded up, never down: a surface one
   pixel short of what is drawn into it clips the last row, and at fractional
   S that is the difference between a clean edge and a dark seam. */
static int ui_px(double S, int logical)
{
    const int n = (int)ceil((double)logical * S - 1e-6);
    return n > 0 ? n : 1;
}

static cairo_t* ui_ctx(double S, cairo_surface_t* s)
{
    cairo_t* c = cairo_create(s);
    if (S != 1.0) cairo_scale(c, S, S);
    return c;
}

static void ui_src(double S, cairo_t* cr, cairo_surface_t* s, double x, double y)
{
    cairo_set_source_surface(cr, s, x, y);
    if (S != 1.0) {
        /* pattern coords = S * (user - origin): scale first, then the offset
           cairo_set_source_surface just baked in. */
        cairo_matrix_t m;
        cairo_matrix_init_scale(&m, S, S);
        cairo_matrix_translate(&m, -x, -y);
        cairo_pattern_set_matrix(cairo_get_source(cr), &m);
        /* These blits are 1:1 in device pixels whenever the source was
           allocated at the same S, so the filter never actually resamples --
           but GOOD rather than the default keeps it honest at the half-pixel
           offsets fractional S produces. */
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    }
}

/* Per-instance, not file-scope: REAPER can open several of these at once and
   a shared surface would be freed under a live instance. */
static void tolex_cached(cairo_surface_t** bg, int* bgh, int* bgt, cairo_t* cr,
                         int WIN_H, int tolex, const Skin* sk, double S)
{
    /* Keyed on the covering as well as the height: switching tolex has to
       rebuild the cached background or the change would never appear. */
    if (!*bg || *bgh != WIN_H || *bgt != tolex) {
        if (*bg) cairo_surface_destroy(*bg);
        *bg = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                         ui_px(S, WIN_W), ui_px(S, WIN_H));
        cairo_t* bc = ui_ctx(S, *bg);
        tolex_paint(bc, WIN_H, tolex, sk);
        cairo_destroy(bc);
        *bgh = WIN_H; *bgt = tolex;
    }
    cairo_save(cr);
    ui_src(S, cr, *bg, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
}

/* Which covering is loaded and usable, starting from the one asked for and
   falling forward. Any slot may be NULL -- the skin degrades per file -- so
   the caller must never assume its choice exists. -1 means none of them do
   and the painted fallback below stands in. */
static int tolex_pick(const Skin* sk, int want)
{
    if (!sk) return -1;
    for (int k = 0; k < SKIN_NTOLEX; k++) {
        const int i = SKIN_TOLEX_0 + ((want + k) % SKIN_NTOLEX);
        if (sk->s[i]) return i;
    }
    return -1;
}

static void tolex_paint(cairo_t* cr, int WIN_H, int tolex, const Skin* sk)
{
    /* Outside the corner radius you are looking PAST the box, so it must not
       read as more covering. This is the same near-black the corner
       protectors used to paint into their own formed radius, kept when they
       went. On a top-level window the shape mask cuts these pixels away
       entirely; embedded in a host they stay dark, which is correct there. */
    /* The cabinet is authored artwork: the covering, the wrapped corners and
       the shading around both openings, all in one image. It replaces the
       procedural covering AND enclosure_frame() -- drawing either on top of it
       only fights gradients that are already there. Falls through to the old
       painted covering if the asset is missing, so a bundle without it still
       renders. */
    const int themed = (tolex >= 0 && tolex < OTR_NTHEME) ? THEME_CAB[tolex]
                                                          : SKIN_CABINET;
    if (sk && sk->s[themed]) {
        const double fw = cairo_image_surface_get_width(sk->s[themed]);
        const double fh = cairo_image_surface_get_height(sk->s[themed]);
        if (fw > 1 && fh > 1) {
            cairo_save(cr);
            cairo_scale(cr, WIN_W / fw, WIN_H / fh);
            cairo_set_source_surface(cr, sk->s[themed], 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
            cairo_paint(cr);
            cairo_restore(cr);
            return;
        }
    }
    cairo_set_source_rgb(cr, 0.035, 0.035, 0.040);
    cairo_paint(cr);

    cairo_save(cr);
    rrect(cr, 0, 0, WIN_W, WIN_H, WIN_R);
    cairo_clip(cr);

    const int ti = tolex_pick(sk, tolex);
    if (ti >= 0) {
        /* Photographic covering, authored at exactly this window size, so at
           the shipping height it lands 1:1 and no repetition happens at all.
           EXTEND_REPEAT is kept only as the honest fallback if the window is
           ever taller than the wallpaper. */
        cairo_pattern_t* t = cairo_pattern_create_for_surface(sk->s[ti]);
        cairo_pattern_set_extend(t, CAIRO_EXTEND_REPEAT);
        cairo_set_source(cr, t); cairo_paint(cr); cairo_pattern_destroy(t);
        /* Flat covering reads as wallpaper -- a real cabinet face falls off
           top to bottom, so put the lighting back over the texture. */
        cairo_pattern_t* v = cairo_pattern_create_linear(0, 0, 0, WIN_H);
        cairo_pattern_add_color_stop_rgba(v, 0.00, 1, 1, 1, 0.07);
        cairo_pattern_add_color_stop_rgba(v, 0.45, 0, 0, 0, 0.00);
        cairo_pattern_add_color_stop_rgba(v, 1.00, 0, 0, 0, 0.11);
        cairo_set_source(cr, v); cairo_paint(cr); cairo_pattern_destroy(v);
    } else {
        cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 0, WIN_H);
        cairo_pattern_add_color_stop_rgb(g, 0.0, 0.925, 0.906, 0.855);
        cairo_pattern_add_color_stop_rgb(g, 0.5, 0.894, 0.871, 0.812);
        cairo_pattern_add_color_stop_rgb(g, 1.0, 0.845, 0.820, 0.760);
        cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);

        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 0.55, 0.52, 0.46, 0.10);
        for (int y = 3; y < WIN_H; y += 5) {
            cairo_move_to(cr, 0, y + 0.5); cairo_line_to(cr, WIN_W, y + 0.5);
        }
        for (int x = 3; x < WIN_W; x += 5) {
            cairo_move_to(cr, x + 0.5, 0); cairo_line_to(cr, x + 0.5, WIN_H);
        }
        cairo_stroke(cr);
    }

    enclosure_frame(cr, WIN_H);

    /* The carry handle used to sit here, centred on the top edge. It moved
       beside the VOICING row on 2026-08-11 to become the preset strap, and it
       had to leave this function with it: the strap now carries STATE (which
       slots are filled, which was last recalled) and the background is cached
       per window height, so anything drawn here can never change. */

    cairo_restore(cr);              /* drop the rounded clip */
}

static void green_panel(cairo_t* cr, double x, double y, double w, double h,
                        const Skin* sk, int pi)
{
    /* No drop shadow. The cabinet artwork carries the shading around each
       opening, so a second one drawn here landed on top of it as a hard 2px/3px
       line down the right edge and along the bottom -- the plate read as pasted
       on rather than seated in. */

    /* A photographed metal facing if the skin has one, otherwise the painted
       gradient that shipped before -- so a bundle without the assets still
       renders, exactly as with the covering. The image is authored at
       GP_W x GP_H, so it is drawn 1:1 and never resampled at 100% zoom. */
    cairo_surface_t* face = (sk && pi >= 0) ? sk->s[SKIN_PANEL_0 + pi] : NULL;
    if (face) {
        const double fw = cairo_image_surface_get_width(face);
        const double fh = cairo_image_surface_get_height(face);
        cairo_save(cr);
        rrect(cr, x, y, w, h, 6); cairo_clip(cr);
        cairo_translate(cr, x, y);
        if (fw > 1 && fh > 1) cairo_scale(cr, w / fw, h / fh);
        cairo_set_source_surface(cr, face, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_restore(cr);
    } else {
        cairo_pattern_t* g = cairo_pattern_create_linear(x, y, x, y + h);
        cairo_pattern_add_color_stop_rgb(g, 0.0, 0.075, 0.255, 0.185);
        cairo_pattern_add_color_stop_rgb(g, 0.5, 0.043, 0.180, 0.130);
        cairo_pattern_add_color_stop_rgb(g, 1.0, 0.028, 0.130, 0.096);
        rrect(cr, x, y, w, h, 6);
        cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
    }

    cairo_set_source_rgba(cr, 0.85, 0.90, 0.86, 0.18);
    cairo_set_line_width(cr, 1.0);
    rrect(cr, x + 0.5, y + 0.5, w - 1, h - 1, 6); cairo_stroke(cr);
}

/* The pedal's own patch of panel, a shade deeper than the amp's, with the
   script under it. Purely cosmetic, but it is what makes the three TS
   controls read as one unit rather than as the first three of eleven. */
/* The AVERAGE colour of the amp facing under a rectangle of it, the rectangle
 * given in panel-local coordinates. This is how the pedal takes its colour
 * from the finish: read it off the artwork rather than keep a fourth table in
 * step by hand, so a facing drawn tomorrow works with no code change.
 *
 * The mean, not a sample: the facing is photographed metal, and one pixel of
 * it could be a highlight or a scratch.
 *
 * Every 8th pixel each way is ~1000 samples off the 482x141 region, about 3us,
 * which is nothing against the two full-window artwork blits in the same
 * frame. Not worth a cache and the invalidation that comes with one.
 */
static void facing_mean(const Skin* sk, int pi, double px, double py,
                        double pw, double ph, double* out)
{
    /* What the painted fallback facing averages to, for a bundle with no
       skin: its three stops, weighted. Times the caller's 0.85/0.58 this
       lands close to the greens that shipped before any artwork existed. */
    out[0] = 0.049; out[1] = 0.188; out[2] = 0.137;

    cairo_surface_t* f = (sk && pi >= 0) ? sk->s[SKIN_PANEL_0 + pi] : NULL;
    if (!f) return;
    const cairo_format_t fmt = cairo_image_surface_get_format(f);
    if (fmt != CAIRO_FORMAT_ARGB32 && fmt != CAIRO_FORMAT_RGB24) return;
    cairo_surface_flush(f);
    const unsigned char* d = cairo_image_surface_get_data(f);
    if (!d) return;

    const int fw = cairo_image_surface_get_width(f);
    const int fh = cairo_image_surface_get_height(f);
    const int st = cairo_image_surface_get_stride(f);
    if (fw < 8 || fh < 8) return;

    /* The facing is authored at GP_W x GP_H, but may be a 2x export. */
    const double sx = fw / (double)GP_W, sy = fh / (double)GP_H;
    int x0 = (int)(px * sx), x1 = (int)((px + pw) * sx);
    int y0 = (int)(py * sy), y1 = (int)((py + ph) * sy);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > fw) x1 = fw;
    if (y1 > fh) y1 = fh;
    if (x1 - x0 < 8 || y1 - y0 < 8) return;

    double r = 0, g = 0, b = 0;
    long n = 0;
    for (int yy = y0; yy < y1; yy += 8) {
        const unsigned char* row = d + (size_t)yy * (size_t)st;
        for (int xx = x0; xx < x1; xx += 8) {
            /* 0xAARRGGBB in a native 32-bit word, so B G R A in memory on
               a little-endian machine, and ARGB32 is PREMULTIPLIED. */
            const unsigned char* p = row + 4 * (size_t)xx;
            const double a = (fmt == CAIRO_FORMAT_ARGB32) ? p[3] / 255.0 : 1.0;
            if (a <= 0.0) continue;
            b += p[0] / 255.0 / a;
            g += p[1] / 255.0 / a;
            r += p[2] / 255.0 / a;
            n++;
        }
    }
    if (n < 1) return;
    out[0] = r / n; out[1] = g / n; out[2] = b / n;
}

static void ts_subpanel(cairo_t* cr, double x, double y, double w, double h,
                        const Skin* sk, int pi)
{
    /* The pedal's plate INHERITS THE FINISH. It was two hard-coded dark
       greens before, which stayed green on the red and cobalt cabinets while
       everything around them changed.
       It is the mean of the facing THE PLATE COVERS, darkened -- 0.85 of it
       at the top, 0.58 at the bottom, which is the ratio the old pair of
       greens held. Green is left within a few steps of 255 of what it was.

       Two things that look equally reasonable and are not:

       - Referencing the facing's MID-PANEL colour, where the amp's knobs sit.
         The finishes do not share a luminance profile: the red artwork is
         dark under the pedal and very bright in the middle, so the plate came
         out no darker than its own surroundings and vanished.
       - A black overlay -- what "inherit it" first suggests. It carries the
         facing's own shading INTO the plate, and the facing has a heavy
         shadow down its left edge, so OVERDRIVE ended up sitting in a corner
         two thirds as bright as LEVEL. The plate has to stay FLAT: being flat
         while the facing around it falls off is most of what makes it read as
         recessed, with the two bevel strokes below doing the rest. */
    double m[3];
    facing_mean(sk, pi, x - GP_X, y - GP_Y, w, h, m);

    cairo_pattern_t* g = cairo_pattern_create_linear(x, y, x, y + h);
    cairo_pattern_add_color_stop_rgb(g, 0.0, m[0] * 0.85, m[1] * 0.85,
                                             m[2] * 0.85);
    cairo_pattern_add_color_stop_rgb(g, 1.0, m[0] * 0.58, m[1] * 0.58,
                                             m[2] * 0.58);
    rrect(cr, x, y, w, h, 5);
    cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);

    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
    rrect(cr, x + 0.5, y + 0.5, w - 1, h - 1, 5); cairo_stroke(cr);
    cairo_set_source_rgba(cr, 0.85, 0.90, 0.86, 0.13);
    rrect(cr, x + 1.5, y + 1.5, w - 3, h - 3, 4); cairo_stroke(cr);

    /* "TUBE SCREAMER", set the way it is silk-screened on the head: small,
       letter-spaced, with a rule either side. */
    const char* s = "TUBE SCREAMER";
    cairo_select_font_face(cr, "serif", CAIRO_FONT_SLANT_ITALIC, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12);
    double adv = 0;
    for (const char* p = s; *p; p++) {
        char ch[2] = { *p, 0 };
        cairo_text_extents_t te; cairo_text_extents(cr, ch, &te);
        adv += te.x_advance + 1.6;
    }
    const double sy = y + h - 7;
    double sx = x + 26;
    cairo_set_source_rgba(cr, 0.90, 0.93, 0.88, 0.92);
    for (const char* p = s; *p; p++) {
        char ch[2] = { *p, 0 };
        cairo_move_to(cr, sx, sy); cairo_show_text(cr, ch);
        cairo_text_extents_t te; cairo_text_extents(cr, ch, &te);
        sx += te.x_advance + 1.6;
    }
    /* The right-hand rule used to run flat to the far edge of the sub-panel,
       which enclosed BOOST along with the pedal. BOOST is not a pedal control
       -- the port behind it is mid_pot, and it widens the amp's MID range.
       So the rule now turns up and closes around the clipper instead: the
       three knobs and the clipper sit inside the bracket, BOOST sits outside
       it. Being inside the bracket is what identifies the switch, which is
       why its CLIPPER legend is gone -- the rule says it.

       Drawn from the clipper's own geometry rather than fractions of w, so
       the bracket tracks the switch if the row is ever re-spaced. */
    const double ry   = sy - 4;                        /* the horizontal run */
    /* Line up on the BAT SWITCH itself, not the right edge of its hit box.
       mini_toggle puts the bat at x + MINI_W - 18, the legends to its left,
       so the box edge is 18 px past the thing being pointed at. */
    const double bx   = MINIX(0) + MINI_W - 18;
    /* Stop just under the switch so the line POINTS at it. Running past it
       to the top of the box made a divider, which is a different statement. */
    const double btop = MINI_Y + MINI_H + 6;
    const double rad  = 8.0;

    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.90, 0.93, 0.88, 0.35);
    cairo_move_to(cr, x + 12, ry); cairo_line_to(cr, x + 22, ry);
    cairo_stroke(cr);

    /* The run breaks for CLEAN: legend, then its switch, then on to the
       bracket. */
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 10);
    cairo_text_extents_t cte; cairo_text_extents(cr, TSCL_LBL, &cte);
    const double clx = TSCL_X - 7 - cte.x_advance;
    cairo_set_source_rgba(cr, 0.87, 0.89, 0.84, 0.95);
    cairo_move_to(cr, clx, ry + cte.height / 2.0);
    cairo_show_text(cr, TSCL_LBL);
    cairo_set_source_rgba(cr, 0.90, 0.93, 0.88, 0.35);

    cairo_move_to(cr, x + 30 + adv, ry);
    cairo_line_to(cr, clx - 7, ry);
    cairo_stroke(cr);
    cairo_move_to(cr, TSCL_X + SW_W + 5, ry);
    cairo_line_to(cr, bx - rad, ry);
    /* right-then-up: centre is inset up-left of the corner, so the arc runs
       backwards from pi/2 to 0 */
    cairo_arc_negative(cr, bx - rad, ry - rad, rad, M_PI / 2, 0);
    cairo_line_to(cr, bx, btop);
    cairo_stroke(cr);
}

/* The pilot lamp's position, defined once. It used to be computed inline at
   the one place that drew it; it is now also a hit target, and two copies of
   this arithmetic would drift the moment AG_DX or the panel width moved. */
#define LAMP_X (AG_BAL + KNOB_D + (GP_X + GP_W - (AG_BAL + KNOB_D)) / 2.0)
#define LAMP_Y (KNOB_Y + KNOB_D / 2.0)
#define LAMP_R 13.0             /* the chrome bezel, which is the whole target */

static void jewel(cairo_t* cr, double cx, double cy, int lit)
{
    chrome(cr, cx - 13, cy - 13, 26, 26, 13);
    cairo_pattern_t* g = cairo_pattern_create_radial(cx - 3, cy - 4, 1, cx, cy, 10);
    if (lit) {
        cairo_pattern_add_color_stop_rgb(g, 0.0, 1.00, 0.80, 0.72);
        cairo_pattern_add_color_stop_rgb(g, 0.4, 0.90, 0.16, 0.12);
        cairo_pattern_add_color_stop_rgb(g, 1.0, 0.42, 0.03, 0.03);
    } else {
        cairo_pattern_add_color_stop_rgb(g, 0.0, 0.45, 0.20, 0.20);
        cairo_pattern_add_color_stop_rgb(g, 1.0, 0.18, 0.05, 0.05);
    }
    cairo_arc(cr, cx, cy, 9.5, 0, 2 * M_PI);
    cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
}

/* One switch, from the artwork, at SW_W x SW_H. `id` picks the state.
   Falls back to a plain body and lens if that file did not load, which is
   the same bargain every other skin part makes: the panel still works with
   an empty skin/ directory, it is just not photographed. */
static void art_switch(cairo_t* cr, const Skin* sk, int id, double x, double y,
                       int hov)
{
    if (sk->s[id]) {
        cairo_save(cr);
        cairo_translate(cr, x, y);
        cairo_scale(cr, SW_W / SW_ART_W, SW_H / SW_ART_H);
        cairo_set_source_surface(cr, sk->s[id], 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
        cairo_restore(cr);
    } else {
        cairo_set_source_rgba(cr, 0.055, 0.055, 0.055, 0.94);
        rrect(cr, x, y, SW_W, SW_H, 3.5); cairo_fill(cr);
        if (id != SKIN_SW_OFF) {
            if (id == SKIN_SW_BANK)     cairo_set_source_rgb(cr, 0.93, 0.16, 0.12);
            else if (id == SKIN_SW_ARM) cairo_set_source_rgb(cr, 0.98, 0.55, 0.10);
            else                        cairo_set_source_rgb(cr, 0.36, 0.95, 0.32);
            rrect(cr, x + SW_W * 0.52, y + SW_H * 0.20, SW_W * 0.30,
                  SW_H * 0.60, 2); cairo_fill(cr);
        }
    }
    /* The artwork has no hover state of its own, and a switch you cannot
       see the pointer on reads as a picture. */
    if (hov) {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.13);
        rrect(cr, x, y, SW_W, SW_H, 3.5); cairo_fill(cr);
    }
}

/* The four user banks. The letter sits ABOVE its switch here rather than
   inside a slot, because the switch is the whole control now.
   Three states, two images: an EMPTY bank is the dark switch under a dimmed
   letter, a stored one the same switch under a lit letter, and the one you
   recalled is the only switch showing red. */
static void preset_strap(cairo_t* cr, UI* u)
{
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 10);

    for (int k = 0; k < NPRESET; k++) {
        const double sx = PRE_SLOT_X(k);
        const int used = u->slot_used[k];
        /* Green blinking: just stored. Orange blinking: armed, waiting for
           the confirming click. Otherwise red marks the bank last selected
           or stored. Blinks are BANK_BLINK_S on, BANK_BLINK_S off. */
        int id;
        if (u->ok_slot == k)       id = (u->ok_phase & 1)  ? SKIN_SW_OFF : SKIN_SW_ON;
        else if (u->arm_slot == k) id = (u->arm_phase & 1) ? SKIN_SW_OFF : SKIN_SW_ARM;
        else                       id = (u->slot_active == k) ? SKIN_SW_BANK : SKIN_SW_OFF;

        art_switch(cr, &u->skin, id,
                   sx, PRE_Y, u->slot_hover == k);

        char nm[2] = { (char)('A' + k), 0 };
        cairo_text_extents_t te; cairo_text_extents(cr, nm, &te);
        if (used) cairo_set_source_rgb(cr, 0.87, 0.89, 0.84);
        else      cairo_set_source_rgba(cr, 0.87, 0.89, 0.84, 0.40);
        cairo_move_to(cr, sx + (SW_W - te.width) / 2 - te.x_bearing, PRE_Y - 6);
        cairo_show_text(cr, nm);
    }

    /* Storing is the one thing about this row you cannot discover by trying
       it -- a plain click recalls, and nothing on the panel says a modifier
       exists. It appears on hover, in the run of panel between the last bank
       and the IN meter, and it is printed rather than drawn as a tooltip:
       same weight, size and ink as the DELUXE/SUPER legends beside the bat
       switches, so it reads as part of the facing.
       Set at the legends' own 8.5 first, which was legible in a render and
       needed a magnifier on the panel: it is transient text you read once,
       not a legend beside a switch you already know. Size 11 -- the etched
       maker line's -- with the ink carried up to match. Room is 143 px and
       the line is 105 at this size, so it still clears the IN meter by 26. */
    if (u->slot_hover >= 0) {
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL,
                               CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11);
        cairo_set_source_rgba(cr, 0.80, 0.83, 0.78, 0.52);
        cairo_move_to(cr, PRE_SLOT_X(NPRESET - 1) + SW_W + 12,
                      PRE_Y + SW_H / 2 + 3);
        /* Shift and the LEFT button: see on_press. Right-click clears. An
           empty bank stores on a plain click, so say that instead. */
        cairo_show_text(cr, u->ok_slot  == u->slot_hover ? "Stored"
                          : u->arm_slot == u->slot_hover ? "Click to confirm store"
                                                         : "Double-click to store");
    }
}

static int preset_hit(int mx, int my)
{
    /* Up to the letter, which is part of the button as the voicing names are */
    if (my < PRE_Y - 16 || my >= PRE_Y + SW_H + 4) return -1;
    for (int k = 0; k < NPRESET; k++) {
        const double sx = PRE_SLOT_X(k);
        if (mx >= sx - 5 && mx < sx + SW_W + 5) return k;
    }
    return -1;
}

/* The chrome name plate. Not drawn any more -- the cabinet artwork carries
   the name -- but kept: it is the only chrome-bezel-with-inset-panel in the
   file and is the obvious starting point if a badge returns elsewhere. */
__attribute__((unused))
static void badge(cairo_t* cr, double x, double y, double w, double h)
{
    chrome(cr, x, y, w, h, 5);
    cairo_set_source_rgb(cr, 0.055, 0.200, 0.145);
    rrect(cr, x + 7, y + 7, w - 14, h - 14, 3); cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.85, 0.90, 0.86, 0.30);
    cairo_set_line_width(cr, 1.0);
    rrect(cr, x + 7.5, y + 7.5, w - 15, h - 15, 3); cairo_stroke(cr);

    cairo_select_font_face(cr, "serif", CAIRO_FONT_SLANT_ITALIC, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 26);
    cairo_text_extents_t te; cairo_text_extents(cr, "OnTheRoad", &te);
    cairo_set_source_rgb(cr, 0.93, 0.93, 0.90);
    cairo_move_to(cr, x + (w - te.width) / 2 - te.x_bearing, y + h / 2 + 4);
    cairo_show_text(cr, "OnTheRoad");

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 9);
    cairo_text_extents(cr, "V0.0", &te);
    cairo_set_source_rgba(cr, 0.80, 0.86, 0.82, 0.75);
    cairo_move_to(cr, x + (w - te.width) / 2 - te.x_bearing, y + h - 13);
    cairo_show_text(cr, "V0.0");
}

/* ---- knob ------------------------------------------------------------
 *
 * The widget itself lives in knob.h; this is the panel's binding to it.
 *
 * Per repaint the only work is one rotated blit of the cached body plus the
 * crown's live lighting. The two cached layers are built on first use and
 * rebuilt only if KNOB_D changes -- the seeded imperfections are the
 * expensive part and must not run per frame.
 *
 * Nothing here is on a timer. draw_field is reached only from the existing
 * redraw paths (value change, hover, configure), so an untouched knob costs
 * nothing at all.
 */

/* Controls that want a detented feel instead of continuous travel, by port.
   The widget supports it per instance; nothing asks for it yet, and this
   table is where it goes when something does. */
static const struct { int port, detents; } KN_DETENT[] = { { -1, 0 } };

static int kn_detents_for(int i)
{
    const int port = CTLS[i].port;
    for (unsigned k = 0; k < sizeof KN_DETENT / sizeof KN_DETENT[0]; k++)
        if (KN_DETENT[k].port == port) return KN_DETENT[k].detents;
    return 0;
}

static void knob(cairo_t* cr, UI* u, int i, double x, double y, double d,
                 double t)
{
    const int px = (int)d;

    if (u->kcache_d != px) {              /* size changed: drop the lot */
        for (unsigned k = 0; k < sizeof u->kbody / sizeof u->kbody[0]; k++)
            if (u->kbody[k]) { cairo_surface_destroy(u->kbody[k]); u->kbody[k] = NULL; }
        for (unsigned k = 0; k < KN_BUCKETS; k++)
            if (u->klight[k]) { cairo_surface_destroy(u->klight[k]); u->klight[k] = NULL; }
        u->kcache_d = px;
    }
    const int nb = (int)(sizeof u->kbody / sizeof u->kbody[0]);
    if (i >= 0 && i < nb && !u->kbody[i])
        u->kbody[i] = kn_body_surface(px, kn_seed_for(i));
    const int bkt = kn_bucket(t, kn_detents_for(i));
    if (!u->klight[bkt]) u->klight[bkt] = kn_light_surface(px, bkt);

    const double cx = x + d / 2, cy = y + d / 2, r = d / 2 - 3;

    cairo_set_source_rgba(cr, 0, 0, 0, 0.38);
    cairo_arc(cr, cx + 1, cy + 3, r + 1, 0, 2 * M_PI); cairo_fill(cr);

    /* skirt ticks belong to the PANEL, not the knob -- they must not turn */
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.86, 0.89, 0.84, 0.30);
    for (int k = 0; k <= 10; k++) {
        const double a = (-KN_SWEEP_DEG / 2.0 + k * KN_SWEEP_DEG / 10.0) * M_PI / 180.0;
        const double s0 = r + 4, s1 = r + (k % 5 == 0 ? 9 : 6);
        cairo_move_to(cr, cx + sin(a) * s0, cy - cos(a) * s0);
        cairo_line_to(cr, cx + sin(a) * s1, cy - cos(a) * s1);
    }
    cairo_stroke(cr);

    cairo_surface_t* body = (i >= 0 && i < nb) ? u->kbody[i] : NULL;
    if (body)
        kn_draw(cr, body, u->klight[bkt], px * KN_SS, x, y, d, t,
                kn_detents_for(i));
}

/* ---- miniature bat-handle toggle, as on the TSA15H front panel -------
 * Two legends stacked over an LED and a chrome bat switch. `up` picks which
 * legend is lit and which way the bat leans. Bounding box is `w` x MINI_H
 * from (x,y); hit testing uses the same box. With no legends the bat centres
 * in that box instead of hugging its right edge. */
static void mini_toggle_w(cairo_t* cr, double x, double y, double w,
                          const char* up_s, const char* dn_s, int up)
{
    /* The switch sits to the RIGHT of its two legends, as on the real panel.
       Stacking the legends above and below put the bat handle straight
       through the lower one. */
    const int bare = (!up_s && !dn_s);
    const double cx = bare ? x + w / 2 : x + w - 18;
    const double rx = x + w - 30;

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 8);
    for (int k = 0; k < 2; k++) {
        const char* s = k ? dn_s : up_s;
        if (!s) continue;
        cairo_text_extents_t te; cairo_text_extents(cr, s, &te);
        if ((k == 0) == (up != 0)) cairo_set_source_rgb(cr, 0.96, 0.95, 0.90);
        else                       cairo_set_source_rgba(cr, 0.80, 0.83, 0.78, 0.40);
        cairo_move_to(cr, rx - te.width - te.x_bearing, y + (k ? 44 : 30));
        cairo_show_text(cr, s);
    }

    /* the LED above the switch, lit in the up position */
    const double ly = y + 9;
    cairo_set_source_rgba(cr, 0, 0, 0, 0.5);
    cairo_arc(cr, cx, ly, 4.2, 0, 2 * M_PI); cairo_fill(cr);
    if (up) {
        cairo_set_source_rgb(cr, 0.98, 0.86, 0.20);
        cairo_arc(cr, cx, ly, 3.2, 0, 2 * M_PI); cairo_fill(cr);
        cairo_set_source_rgba(cr, 1, 1, 0.7, 0.30);
        cairo_arc(cr, cx, ly, 6.5, 0, 2 * M_PI); cairo_fill(cr);
    } else {
        cairo_set_source_rgb(cr, 0.28, 0.26, 0.10);
        cairo_arc(cr, cx, ly, 3.2, 0, 2 * M_PI); cairo_fill(cr);
    }

    /* bezel and bat */
    const double by = y + 35;
    cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
    cairo_arc(cr, cx, by + 1, 8.5, 0, 2 * M_PI); cairo_fill(cr);
    cairo_pattern_t* g = cairo_pattern_create_linear(cx - 8, by - 8, cx + 6, by + 8);
    cairo_pattern_add_color_stop_rgb(g, 0.0, 0.82, 0.83, 0.85);
    cairo_pattern_add_color_stop_rgb(g, 0.5, 0.50, 0.51, 0.54);
    cairo_pattern_add_color_stop_rgb(g, 1.0, 0.25, 0.26, 0.28);
    cairo_arc(cr, cx, by, 7.5, 0, 2 * M_PI);
    cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);

    const double tipy = up ? by - 13 : by + 11;
    g = cairo_pattern_create_linear(cx - 4, by, cx + 4, by);
    cairo_pattern_add_color_stop_rgb(g, 0.0, 0.92, 0.93, 0.95);
    cairo_pattern_add_color_stop_rgb(g, 0.55, 0.62, 0.63, 0.66);
    cairo_pattern_add_color_stop_rgb(g, 1.0, 0.34, 0.35, 0.37);
    cairo_set_source(cr, g);
    cairo_set_line_width(cr, up ? 4.6 : 4.2);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, cx, by); cairo_line_to(cr, cx, tipy);
    cairo_stroke(cr); cairo_pattern_destroy(g);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);

}

static void mini_toggle(cairo_t* cr, double x, double y,
                        const char* up_s, const char* dn_s, int up)
{ mini_toggle_w(cr, x, y, MINI_W, up_s, dn_s, up); }

/* ---------------- widgets ------------------------------------------ */

/* Rectangle a control occupies, padded for its label and +/- buttons. */
static void field_box(int i, int* x, int* y, int* w, int* h)
{
    const Ctl* c = &CTLS[i];
    if (c->kind == K_KNOB || c->kind == K_TRIM) {
                             *x = c->x - 6;  *y = c->y - 6;
                             *w = (int)KDIA(c->kind) + 12;
                             *h = (int)KDIA(c->kind) + 34; }
    else if (c->kind == K_MINI2) {
                             /* The artwork switch is SW_H tall with its
                                caption baseline 12 under it. It used to take
                                the bat switch's 78 px, and that box reached
                                down into the voicing row: a click on CLEAN
                                laid bare panel over BLUES DRIVE. */
                             *x = c->x - 6;  *y = c->y - 6;
                             *w = MINI2_W + 12;
                             *h = (int)SW_H + (c->label[0] ? 18 : 0) + 12; }
    else if (IS_BAT(c->kind)) { *x = c->x - 6;  *y = c->y - 6;
                             *w = MW(CTLS[i].kind) + 12; *h = MINI_H + 26; }
    else                   { *x = c->lx - 6; *y = c->y - 16;
                             *w = (c->x - c->lx) + BOX_W + 2 * BTN_W + 16;
                             *h = BOX_H + 26; }
}

/* Does this control render differently when the pointer is over it? The
   knob does not -- it was the one control whose hover wash added nothing
   that its own travel does not already show. */
static int hover_shows(int i)
{
    if (i < 0 || i >= NCTLS) return 0;
    return CTLS[i].kind != K_KNOB && !IS_BAT(CTLS[i].kind) &&
           CTLS[i].kind != K_TRIM;
}

/* ---- controls the current mode has disconnected ----------------------
 *
 * The tone-stack switch does exactly one thing: it replaces the mid leg of
 * the FMV network with a fixed resistor. Its own comment in wavelab.c says
 * the treble/bass/slope/cap values are the blackface ones in BOTH positions,
 * so the mid leg is the entire difference -- a Deluxe Reverb (no mid
 * control) against a Super/Twin (mid pot).
 *
 * That is faithful. What was not acceptable is that MID and BOOST went on
 * looking live while being genuinely unstamped, so turning them did nothing
 * and the panel gave no clue why. They are now drawn dim in that mode.
 * They stay clickable and automatable -- you may well want to set them
 * before switching back. */
static int ctl_active(const UI* u, int i)
{
    const int port = CTLS[i].port;
    /* Only MID now. BOOST used to be dimmed alongside it because both hung
       off the mid leg the stack switch replaces; it is the bass booster's
       switch since 2026-08-15 and has nothing to do with the tone stack. */
    if (port == 4)
        return !(u->vals[P_STACK_TYPE_UI] > 0.5f);
    return 1;
}

static void draw_field_inner(cairo_t* cr, UI* u, int i);

static void draw_field(cairo_t* cr, UI* u, int i)
{
    if (ctl_active(u, i)) { draw_field_inner(cr, u, i); return; }
    cairo_push_group(cr);
    draw_field_inner(cr, u, i);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, 0.28);
}

static void draw_field_inner(cairo_t* cr, UI* u, int i)
{
    const Ctl* c = &CTLS[i];
    const int green = (c->panel == PANEL_GREEN);
    const int on = getv(u, c) > 0.5f;
    const int editing = (u->edit == i);
    const int hov = (u->hover == i);

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL,
                           green ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, green ? 10 : 11);
    if (green) cairo_set_source_rgb(cr, 0.87, 0.89, 0.84);
    else cairo_set_source_rgb(cr, 0.30, 0.29, 0.25);

    if (IS_BAT(c->kind)) {
        /* the two legends ARE the label on a bat switch, so the caption sits
           under the whole assembly rather than over it -- and is skipped
           entirely when the legends already name the control. K_MINI2 has no
           legends at all, so its caption is the only thing naming it, and it
           sits just under the artwork rather than under a 52 px bat. */
        if (c->label[0]) {
            cairo_text_extents_t te; cairo_text_extents(cr, c->label, &te);
            cairo_set_source_rgb(cr, 0.87, 0.89, 0.84);
            cairo_move_to(cr, c->x + (MW(c->kind) - te.width) / 2 - te.x_bearing,
                          c->y + (c->kind == K_MINI2 ? (int)SW_H + 12
                                                     : MINI_H + 13));
            cairo_show_text(cr, c->label);
        }
        if (c->kind == K_MINI2)
            art_switch(cr, &u->skin, on ? SKIN_SW_ON : SKIN_SW_OFF,
                       c->x, c->y, hov);
        else
            mini_toggle_w(cr, c->x, c->y, MW(c->kind), c->on_s, c->off_s, on);
        return;
    }

    /* A KNOB is labelled above it, on any panel. The cab panel used to take
       the else branch below, which puts the label at (lx, y + 15) -- correct
       for a number field, where lx is the gutter to the left of the box, and
       wrong for a knob, where lx IS x. The label was therefore painted
       underneath the knob face and only the odd letter poked out past the
       rim. Harmless while those knobs were DISTANCE and OFFSET and nobody
       needed to read them; not harmless once two of them were renamed. */
    if (green || c->kind == K_KNOB || c->kind == K_TRIM) {
        const double w = (c->kind == K_KNOB || c->kind == K_TRIM)
                       ? KDIA(c->kind) : BOX_W;
        cairo_text_extents_t te; cairo_text_extents(cr, c->label, &te);
        if (!green) cairo_set_source_rgb(cr, 0.72, 0.78, 0.72);
        cairo_move_to(cr, c->x + (w - te.width) / 2 - te.x_bearing, c->y - 6);
    } else cairo_move_to(cr, c->lx, c->y + 15);
    cairo_show_text(cr, c->label);

    if (c->kind == K_KNOB || c->kind == K_TRIM) {
        const float v = getv(u, c);
        const double kd = KDIA(c->kind);
        knob(cr, u, i, c->x, c->y, kd, (v - c->lo) / (c->hi - c->lo));
        char txt[EDIT_MAX + 8];
        if (editing) snprintf(txt, sizeof txt, "%s", u->buf);
        else {
            char nb[EDIT_MAX + 1]; fmt_disp(nb, sizeof nb, v, c);
            snprintf(txt, sizeof txt, "%s%s%s", nb, c->unit[0] ? " " : "", c->unit);
        }
        cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL,
                               CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 11);
        cairo_text_extents_t ve; cairo_text_extents(cr, txt, &ve);
        const double vx = c->x + (kd - ve.width) / 2 - ve.x_bearing;
        const double vy = c->y + kd + 16;
        if (editing) {
            cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
            rrect(cr, vx - 6, vy - 12, ve.width + 12, 16, 3); cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.98, 0.82, 0.36);
        } else cairo_set_source_rgb(cr, 0.88, 0.91, 0.86);
        cairo_move_to(cr, vx, vy);
        cairo_show_text(cr, txt);
        return;
    }

    if (c->kind == K_TOGGLE) {
        chrome(cr, c->x, c->y, BOX_W, BOX_H, 4);
        cairo_set_source_rgba(cr, on ? 0.85 : 0.10, on ? 0.42 : 0.10,
                              on ? 0.10 : 0.10, on ? 0.85 : 0.55);
        rrect(cr, c->x + 2, c->y + 2, BOX_W - 4, BOX_H - 4, 3); cairo_fill(cr);
        const char* cap = on ? (c->on_s ? c->on_s : "ON") : (c->off_s ? c->off_s : "OFF");
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10);
        cairo_text_extents_t ce; cairo_text_extents(cr, cap, &ce);
        cairo_set_source_rgb(cr, 0.95, 0.94, 0.90);
        cairo_move_to(cr, c->x + (BOX_W - ce.width) / 2 - ce.x_bearing, c->y + 15);
        cairo_show_text(cr, cap);
        if (hov) {
            cairo_set_source_rgba(cr, 1, 1, 1, 0.30);
            cairo_set_line_width(cr, 1.4);
            rrect(cr, c->x + 0.5, c->y + 0.5, BOX_W - 1, BOX_H - 1, 4); cairo_stroke(cr);
        }
        return;
    }

    for (int k = 0; k < 2; k++) {
        const int bx = k ? c->x + BOX_W : c->x - BTN_W;
        const int act = hov && u->hover_part == (k ? HIT_PLUS : HIT_MINUS);
        chrome(cr, bx, c->y, BTN_W, BOX_H, 3);
        if (act) { cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
                   rrect(cr, bx, c->y, BTN_W, BOX_H, 3); cairo_fill(cr); }
        cairo_set_source_rgb(cr, 0.13, 0.13, 0.14);
        cairo_set_line_width(cr, 1.6);
        const double mx = bx + BTN_W / 2.0, my = c->y + BOX_H / 2.0;
        cairo_move_to(cr, mx - 3.5, my); cairo_line_to(cr, mx + 3.5, my);
        if (k) { cairo_move_to(cr, mx, my - 3.5); cairo_line_to(cr, mx, my + 3.5); }
        cairo_stroke(cr);
    }

    cairo_set_source_rgb(cr, editing ? 0.10 : 0.075, editing ? 0.11 : 0.085, 0.09);
    rrect(cr, c->x, c->y, BOX_W, BOX_H, 3); cairo_fill(cr);
    if (editing)                              cairo_set_source_rgb(cr, 0.98, 0.78, 0.30);
    else if (u->sel == i)                     cairo_set_source_rgba(cr, 0.55, 0.80, 0.62, 0.9);
    else if (hov && u->hover_part == HIT_BOX) cairo_set_source_rgba(cr, 1, 1, 1, 0.45);
    else                                      cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
    cairo_set_line_width(cr, editing ? 1.6 : 1.0);
    rrect(cr, c->x + 0.5, c->y + 0.5, BOX_W - 1, BOX_H - 1, 3); cairo_stroke(cr);

    char txt[EDIT_MAX + 1];
    if (editing) snprintf(txt, sizeof txt, "%s", u->buf);
    else         fmt_disp(txt, sizeof txt, getv(u, c), c);
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11.5);
    cairo_text_extents_t te; cairo_text_extents(cr, txt, &te);
    cairo_set_source_rgb(cr, editing ? 1.0 : 0.86, editing ? 0.92 : 0.90, 0.72);
    cairo_move_to(cr, c->x + BOX_W - 6 - te.width - te.x_bearing, c->y + 15);
    cairo_show_text(cr, txt);
    if (editing) {
        cairo_set_source_rgb(cr, 0.98, 0.78, 0.30);
        cairo_rectangle(cr, c->x + BOX_W - 4, c->y + 4, 1.4, BOX_H - 8); cairo_fill(cr);
    }

    if (c->unit[0]) {
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 9.5);
        if (green) cairo_set_source_rgba(cr, 0.85, 0.88, 0.84, 0.7);
        else cairo_set_source_rgba(cr, 0.30, 0.29, 0.25, 0.8);
        cairo_move_to(cr, c->x + BOX_W + BTN_W + 4, c->y + 15);
        cairo_show_text(cr, c->unit);
    }
}

/* Retained, unwired: the scope panel is disengaged but its drawing and
   its atom plumbing are kept so it can be switched back on. */
__attribute__((unused))
static void draw_scope(cairo_t* cr, UI* u)
{
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    rrect(cr, SC_X + 2, SC_Y + 3, SC_W, SC_H, 5); cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.035, 0.055, 0.045);
    rrect(cr, SC_X, SC_Y, SC_W, SC_H, 5); cairo_fill(cr);

    cairo_save(cr);
    rrect(cr, SC_X, SC_Y, SC_W, SC_H, 5); cairo_clip(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgb(cr, 0.10, 0.16, 0.13);
    for (int i = 1; i < 10; i++) {
        const double x = SC_X + SC_W * i / 10.0;
        cairo_move_to(cr, x, SC_Y); cairo_line_to(cr, x, SC_Y + SC_H);
    }
    for (int i = 1; i < 6; i++) {
        const double y = SC_Y + SC_H * i / 6.0;
        cairo_move_to(cr, SC_X, y); cairo_line_to(cr, SC_X + SC_W, y);
    }
    cairo_stroke(cr);

    const double mid = SC_Y + SC_H / 2.0;
    cairo_set_source_rgb(cr, 0.18, 0.30, 0.24);
    cairo_move_to(cr, SC_X, mid); cairo_line_to(cr, SC_X + SC_W, mid); cairo_stroke(cr);

    const double zoom = u->uivals[0] > 0.01f ? u->uivals[0] : 1.0f;
    const double fsy = (SC_H / 2.0) * zoom;
    if (fsy <= SC_H / 2.0) {
        cairo_set_source_rgb(cr, 0.34, 0.16, 0.14);
        cairo_move_to(cr, SC_X, mid - fsy); cairo_line_to(cr, SC_X + SC_W, mid - fsy);
        cairo_move_to(cr, SC_X, mid + fsy); cairo_line_to(cr, SC_X + SC_W, mid + fsy);
        cairo_stroke(cr);
    }

    if (u->have_trace) {
        cairo_set_line_width(cr, 1.4);
        cairo_set_source_rgb(cr, 0.42, 0.96, 0.55);
        for (int i = 0; i < SCOPE_N; i++) {
            const double x = SC_X + (double)i * SC_W / (SCOPE_N - 1);
            const double y = mid - u->trace[i] * zoom * (SC_H / 2.0);
            if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
        }
        cairo_stroke(cr);
    } else {
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 12);
        cairo_set_source_rgb(cr, 0.28, 0.38, 0.32);
        cairo_move_to(cr, SC_X + 16, mid);
        cairo_show_text(cr, "no signal yet \xe2\x80\x94 play something");
    }
    cairo_restore(cr);

    char t[160];
    if (u->fs > 1.0f)
        snprintf(t, sizeof t, "peak %6.1f dB   rms %6.1f dB   window %.1f ms",
                 20.0 * log10((double)u->peak + 1e-9),
                 20.0 * log10((double)u->rms + 1e-9),
                 1000.0 * SCOPE_N * (u->dec > 0 ? u->dec : 1) / u->fs);
    else snprintf(t, sizeof t, "waiting for the plugin");
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11);
    cairo_set_source_rgb(cr, u->peak >= 1.0f ? 0.98 : 0.46,
                             u->peak >= 1.0f ? 0.32 : 0.62, 0.42);
    cairo_text_extents_t te; cairo_text_extents(cr, t, &te);
    const double tx = SC_X + SC_W - 12 - te.width - te.x_bearing;
    /* the trace runs the full width, so the readout needs its own ground */
    cairo_save(cr);
    cairo_set_source_rgba(cr, 0.02, 0.04, 0.03, 0.78);
    rrect(cr, tx - 8, SC_Y + 4, te.width + 18, 20, 4);
    cairo_fill(cr);
    cairo_restore(cr);
    cairo_move_to(cr, tx, SC_Y + 18);
    cairo_show_text(cr, t);
}


/* Rides with the amp row, or it drifts out from under the knobs it belongs to. */
#define MET_X 1388   /* measured: the meters do not move */
/* the strip between the knob values and the etched maker line */
#define MET_Y (200 + CDY)
#define MET_W 66
#define MET_H 9
#define MET_GAP 14
#define MET2_X (MET_X + MET_W + MET_GAP)   /* the OUT meter, alongside IN */
/* The label sits above the bar and the readout beside it, so the dirty rect
   starts higher and now has to span BOTH meters -- draw_meter clips to this,
   and a rect that covered only the first would leave the second stale. */
#define MET_RX (MET_X - 2)
#define MET_RY (MET_Y - 14)
#define MET_RW (MET2_X + MET_W + 2 - MET_RX)
#define MET_RH (MET_H + 18)

/* Level meters, in dBFS.
 *
 * -48 .. +6 across the bar, which puts 0 dBFS at 89% of the width and leaves
 * somewhere for an overshoot to actually show. Green below -12, amber up to
 * 0, red at and above it -- the plugin does not clip internally, so red here
 * means a real overshoot on its way to the host rather than something already
 * lost.
 *
 * These replaced the CORE flux meter, which showed how far into saturation
 * the output transformer was running. That was a genuinely useful thing to
 * see and it is now gone from the panel; amp_flux (port 41) still carries it
 * for any host that wants to graph it. */
#define MET_DB_LO (-48.0)
#define MET_DB_HI (  6.0)

static void level_meter(cairo_t* cr, int x, int y, int w, int h,
                        const char* name, float lin)
{
    cairo_save(cr);
    cairo_set_source_rgb(cr, 0.06, 0.07, 0.06);
    rrect(cr, x, y, w, h, 3); cairo_fill(cr);

    /* Silence has no logarithm. Anything at or below the floor reads as an
       empty bar rather than as minus infinity smeared across it. */
    const double db = 20.0 * log10((double)(lin > 1e-9f ? lin : 1e-9f));
    double f = (db - MET_DB_LO) / (MET_DB_HI - MET_DB_LO);
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    const int fw = (int)(w * f);
    if (fw > 1) {
        if (db < -12.0)     cairo_set_source_rgb(cr, 0.25, 0.75, 0.30);
        else if (db < 0.0)  cairo_set_source_rgb(cr, 0.90, 0.70, 0.15);
        else                cairo_set_source_rgb(cr, 0.85, 0.25, 0.20);
        rrect(cr, x + 1, y + 1, fw - 1, h - 2, 2); cairo_fill(cr);
    }
    /* full scale */
    cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
    const int mx = x + (int)(w * (0.0 - MET_DB_LO) / (MET_DB_HI - MET_DB_LO));
    cairo_rectangle(cr, mx, y, 1, h); cairo_fill(cr);

    cairo_set_source_rgb(cr, 0.72, 0.76, 0.72);
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 9);
    char t[32];
    if (db <= MET_DB_LO) snprintf(t, sizeof t, "%s  --", name);
    else                 snprintf(t, sizeof t, "%s %+5.1f", name, db);
    cairo_move_to(cr, x, y - 3); cairo_show_text(cr, t);
    cairo_restore(cr);
}

/* The meter is an output port: it moves whenever there is signal, and with the
   clipper on that is constantly. Repainting the whole 1180x556 window for a
   66 px bar is what was still stealing CPU after the background cache -- and
   only with the clipper engaged, because that is when the flux actually swings.
   Repaint just the bar's rectangle and blit only that. */
/* The COPY button and the X CLIPBOARD selection it owned served only the
   diagnostic line, and went with it on 2026-08-11. */

/* Redraw only the controls whose highlight changed, over a restored copy of
   the last finished frame. */
/* ---- cab room -------------------------------------------------------
 *
 * The room is a perspective projection onto the floor plane. Depth is
 * compressed by d/(d+K) so the near metre gets most of the panel and the
 * far end still fits, which matches both how a room looks and where the
 * useful mic positions are -- everything interesting happens in the first
 * 30 cm, and 3 m is there for the one time somebody wants it.
 */

/* normalised depth, 0 at the baffle and 1 at the front of the room */
static double cb_tn(double d)
{
    const double q  = d / (d + DEPTH_K);
    const double qm = MIC_DMAX / (MIC_DMAX + DEPTH_K);
    return q / qm;
}
static double cb_sc(double d) { return 1.0 + 1.6 * cb_tn(d); }

/* Cabinet box and the driver being miked.
 *
 * Only ONE driver is modelled -- cab_directivity has a single piston radius
 * -- so the extra cones on a 2x12 or a 4x12 are there because the cabinet
 * has them, not because the DSP sums them. The mic is therefore placed
 * against one designated driver, which is also what anybody actually does
 * with a 4x12: you mic one speaker, not the cabinet. */
/* The cabinets as built, for the PICTURE: outside dimensions of the real
   boxes and 12-inch drivers on 36 cm centres. cab_geom's baffle_w is the
   DSP's acoustic width and is not this -- drawn at 0.70 / 0.75 m the 2x12
   and 4x12 had their frame running over the outer speakers. At these sizes
   every speaker has about 2 cm of cloth between it and the frame. */
#define CAB_FEET 4.0
static double cab_h_m(int cab) { return cab == 2 ? 0.80 : (cab == 1 ? 0.48 : 0.44); }
static double cab_w_m(int cab) { return cab == 2 ? 0.80 : (cab == 1 ? 0.78 : 0.50); }
#define SPK_DX_M 0.18                  /* speaker centre from the middle    */
/* The cabinet stands out on the floor, not against the wall: its feet are
   this far below the line where the back wall meets the floor. The 4x12
   stands further forward, which is what lets it be drawn big and still
   keep some room above it. */
static double cab_drop(int cab) { return cab == 2 ? 32.0 : 14.0; }
#define SPK_R_M  0.150                 /* a 12-inch frame, radius            */

/* Pixels per metre at the baffle: as close as PPM_MAX, but never so close
   that the cabinet loses its CAB_TOP_AIR. Mic offsets use the same scale,
   so the picture and the parameters stay in step for every cabinet. */
static double cb_ppm(int cab)
{
    /* The 4x12 by the fit below came out 114 px tall, smaller on screen
       than the 2x12: it is drawn big instead, 164 px, standing forward. */
    if (cab == 2) return 205.0;
    const double fit = (BAFFLE_Y - ROOM_Y - CAB_TOP_AIR - CAB_FEET) / cab_h_m(cab);
    return fit < PPM_MAX ? fit : PPM_MAX;
}

static void cb_cabbox(int cab, double* cw, double* ch, double* x0, double* y0)
{
    const double ppm = cb_ppm(cab);
    *cw = cab_w_m(cab) * ppm;
    *ch = cab_h_m(cab) * ppm + CAB_FEET;       /* the body, on its feet */
    *x0 = ROOM_CX - *cw / 2.0;
    *y0 = BAFFLE_Y + cab_drop(cab) - *ch;
}

/* Speaker i's centre on screen; n through the return value. */
static int cb_spk(int cab, int i, double* sx, double* sy)
{
    double cw, ch, x0, y0;
    cb_cabbox(cab, &cw, &ch, &x0, &y0);
    const double ppm = cb_ppm(cab);
    const double mx = ROOM_CX, my = y0 + (ch - CAB_FEET) / 2;
    if (cab == 0) { *sx = mx; *sy = my; return 1; }
    if (cab == 1) { *sx = mx + (i ? SPK_DX_M : -SPK_DX_M) * ppm; *sy = my; return 2; }
    *sx = mx + ((i & 1) ? SPK_DX_M : -SPK_DX_M) * ppm;
    *sy = my + ((i < 2) ? -SPK_DX_M : SPK_DX_M) * ppm;
    return 4;
}

/* The driver the microphone is placed against: the only one, the left one,
   the top left one. */
static void cb_cone(int cab, double* cx, double* cy) { cb_spk(cab, 0, cx, cy); }

/* The microphone lives at CONE height, not on the floor.
 *
 * Projecting it onto the floor plane put a 2.5 cm position underneath the
 * cabinet, half behind its own shadow, which is both unreadable and wrong:
 * a close mic on a boom sits in front of the dust cap, level with it. So
 * depth 0 puts the capsule on the cone, and pulling back walks it down
 * toward the floor and scales it up, which is what a receding object does. */
static double cb_my(int cab, double d)
{
    double cx, cy; cb_cone(cab, &cx, &cy);
    return cy + (FLOOR_BOT - cy) * cb_tn(d) * 0.80;
}
static double cb_mx(int cab, double a, double d)
{
    double cx, cy; cb_cone(cab, &cx, &cy);
    return cx + a * cb_ppm(cab) * cb_sc(d);
}

/* the inverse, for dragging: screen point back to (offset, distance) */
static void cb_unproject(int cab, int mx, int my, double* a, double* d)
{
    double cx, cy; cb_cone(cab, &cx, &cy);
    const double span = (FLOOR_BOT - cy) * 0.80;
    double t = (span > 1.0) ? ((double)my - cy) / span : 0.0;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    const double qm = MIC_DMAX / (MIC_DMAX + DEPTH_K);
    const double q  = t * qm;
    *d = (q >= 0.999) ? MIC_DMAX : q * DEPTH_K / (1.0 - q);
    *a = ((double)mx - cx) / (cb_ppm(cab) * cb_sc(*d));
}

/* Build the parameter set the DSP is currently running, so the curve and
   the room are drawn from the same numbers the audio thread is using. */
static void cb_parts(const UI* u, CabParts* q)
{
    cab_defaults(q);
    q->cab     = (int)(u->vals[67] + 0.5f);
    q->mic     = (int)(u->vals[68] + 0.5f);
    q->dist    = u->vals[69] * 0.01;
    q->axis    = u->vals[70] * 0.01;
    q->angle   = u->vals[71];
    q->room    = u->vals[72];
    q->lowcut  = u->vals[73];
    q->highcut = u->vals[74];
    q->fs_drv  = u->vals[63];
    q->bdist   = u->vals[96] * 0.01;
    q->baxis   = u->vals[97] * 0.01;
    q->bmic    = (int)(u->vals[98] + 0.5f);
    q->bblend  = u->vals[99];
    q->predelay= u->vals[100] * 1e-3;
    q->makeup  = powf(10.0f, u->vals[101] / 20.0f);
    q->wood    = u->vals[102];
    q->width   = u->vals[104];
    q->size    = u->vals[120];
    cab_clamp_parts(q);
}

static const char* CAB_NAMES[3] = { "1x12 OPEN", "2x12 OPEN", "4x12 CLOSED" };
static const char* MIC_NAMES[3] = { "DYNAMIC", "RIBBON", "CONDENSER" };

/* Three rows now -- the second microphone needs its capsule chosen too --
   so the row pitch comes in from 38 to 24 and the segments lose 4 px of
   height. The strip has to finish clear of the field row at CB_Y + 308:
   the last row now ends at CB_Y + 290, which leaves 18. */
#define SEL_W 110   /* 118 until CRV_W lost 76 px; three of these must fit under it */
#define SEL_H 20
#define SEL_CY (CRV_Y + CRV_H + 14)
#define SEL_MY (CRV_Y + CRV_H + 38)
#define SEL_BY (CRV_Y + CRV_H + 62)

/* which selector, if any, is under the pointer: 0..2 cab, 10..12 mic */
static int cb_sel_hit(int mx, int my)
{
    for (int i = 0; i < 3; i++) {
        const int x = CRV_X + 74 + i * (SEL_W + 8);
        if (mx >= x && mx < x + SEL_W) {
            if (my >= SEL_CY && my < SEL_CY + SEL_H) return i;
            if (my >= SEL_MY && my < SEL_MY + SEL_H) return 10 + i;
            if (my >= SEL_BY && my < SEL_BY + SEL_H) return 20 + i;
        }
    }
    return -1;
}

/* 1 = mic A, 2 = mic B, 0 = neither. A is tested first so that when the two
   are stacked -- which they are until one is moved -- the one you grab is the
   one drawn on top. */
static int cb_mic_hit(const UI* u, int mx, int my)
{
    const int cab = (int)(u->vals[67] + 0.5f);
    for (int m = 0; m < 2; m++) {
        const double d = u->vals[m ? 96 : 69] * 0.01;
        const double a = u->vals[m ? 97 : 70] * 0.01;
        const double mxp = cb_mx(cab, a, d), myp = cb_my(cab, d);
        const double dx = mx - mxp, dy = my - myp;
        if (dx * dx + dy * dy < 26.0 * 26.0) return m + 1;
    }
    return 0;
}

static void cb_seg(cairo_t* cr, double x, double y, const char* s,
                   int on, int hov, int th)
{
    chrome(cr, x, y, SEL_W, SEL_H, 4);
    if (on) {
        const double* sg = THEME_SEG[theme_of(th)];
        cairo_set_source_rgb(cr, sg[0], sg[1], sg[2]);
    }
    else    cairo_set_source_rgba(cr, 0.10, 0.10, 0.10, hov ? 0.34 : 0.56);
    rrect(cr, x + 2, y + 2, SEL_W - 4, SEL_H - 4, 3);
    cairo_fill(cr);
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 9.0);
    cairo_text_extents_t te; cairo_text_extents(cr, s, &te);
    cairo_set_source_rgb(cr, on ? 0.93 : 0.66, on ? 0.95 : 0.66, on ? 0.90 : 0.63);
    cairo_move_to(cr, x + (SEL_W - te.width) / 2 - te.x_bearing, y + 16);
    cairo_show_text(cr, s);
}

#include "room_art.h"

/* The static half of the room: everything that depends only on which
 * cabinet is fitted. Rendered once into an offscreen surface and blitted
 * thereafter.
 *
 * This is 3 ms of the 4.6 ms the panel used to take, and it was being
 * redrawn for every mouse-motion event -- including while dragging TREBLE
 * on the main panel, which cannot change a single pixel of it. Dragging any
 * knob with this tab open therefore cost several milliseconds of CPU per
 * motion event against a 5.33 ms audio deadline.
 */
static void cb_room_static(cairo_t* cr, int cab, const Skin* sk, int theme)
{
    CabGeom g; cab_geom(cab, &g);
    cairo_save(cr);
    rrect(cr, ROOM_X, ROOM_Y, ROOM_W, ROOM_H, 5);
    cairo_clip(cr);

    /* back wall */
    cairo_pattern_t* pw = cairo_pattern_create_linear(0, ROOM_Y, 0, BAFFLE_Y);
    cairo_pattern_add_color_stop_rgb(pw, 0.0, 0.085, 0.082, 0.078);
    cairo_pattern_add_color_stop_rgb(pw, 1.0, 0.145, 0.138, 0.126);
    cairo_rectangle(cr, ROOM_X, ROOM_Y, ROOM_W, BAFFLE_Y - ROOM_Y);
    cairo_set_source(cr, pw); cairo_fill(cr); cairo_pattern_destroy(pw);

    /* floor, warm and darkening toward the back */
    cairo_pattern_t* pf = cairo_pattern_create_linear(0, BAFFLE_Y, 0, FLOOR_BOT);
    cairo_pattern_add_color_stop_rgb(pf, 0.0, 0.150, 0.112, 0.072);
    cairo_pattern_add_color_stop_rgb(pf, 1.0, 0.262, 0.190, 0.116);
    cairo_rectangle(cr, ROOM_X, BAFFLE_Y, ROOM_W, FLOOR_BOT - BAFFLE_Y);
    cairo_set_source(cr, pf); cairo_fill(cr); cairo_pattern_destroy(pf);

    /* floorboards: lines converging on the vanishing point, so the plane
       reads as a plane and the mic's depth is legible at a glance */
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.30);
    for (int i = -9; i <= 9; i++) {
        const double xb = ROOM_CX + i * 0.10 * cb_ppm(cab);
        cairo_move_to(cr, xb, BAFFLE_Y);
        cairo_line_to(cr, ROOM_CX + i * 0.10 * cb_ppm(cab) * 2.6, FLOOR_BOT);
    }
    cairo_stroke(cr);
    /* depth rules at 10, 30, 60 cm and 1, 2 m */
    const double rung[5] = { 0.10, 0.30, 0.60, 1.0, 2.0 };
    for (int i = 0; i < 5; i++) {
        const double y = cb_my(cab, rung[i]);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.055);
        cairo_move_to(cr, ROOM_X, y); cairo_line_to(cr, ROOM_X + ROOM_W, y);
        cairo_stroke(cr);
    }

    /* ---- the cabinet: room_art.h ---------------------------------- */
    {
        double cw, ch, x0, y0;
        cb_cabbox(cab, &cw, &ch, &x0, &y0);
        rm_cabinet(cr, cab, x0, y0, cw, ch, SPK_R_M * cb_ppm(cab), sk, theme);
    }

}

/* Grid, labels and the trace. Split out so it can render either onto the
   panel or into the cached surface, which is the same code either way. */
/* The curve panel's fixed part: ground, grid, scale labels and title.
   Rendered once (per scale) and kept -- it is most of the text, and text is
   the slow part, so a drag only redraws the lines over it. */
static void cb_render_grid(cairo_t* cr, double lo, double hi)
{
        cairo_save(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
        rrect(cr, CRV_X, CRV_Y, CRV_W, CRV_H, 5); cairo_fill(cr);
        cairo_restore(cr);
        /* grid */
        cairo_set_line_width(cr, 1.0);
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 8.0);
        const double gf[7] = { 50, 100, 250, 500, 1000, 4000, 10000 };
        const char*  gl[7] = { "50", "100", "250", "500", "1k", "4k", "10k" };
        for (int i = 0; i < 7; i++) {
            const double x = CRV_X + CRV_W * (log(gf[i]) - lo) / (hi - lo);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.07);
            cairo_move_to(cr, x, CRV_Y + 2); cairo_line_to(cr, x, CRV_Y + CRV_H - 12);
            cairo_stroke(cr);
            cairo_set_source_rgba(cr, 0.55, 0.55, 0.52, 0.55);
            cairo_move_to(cr, x + 2, CRV_Y + CRV_H - 3); cairo_show_text(cr, gl[i]);
        }
        for (int db = -20; db <= 20; db += 10) {   /* -30 collides with "10k" */
            const double y = CRV_Y + CRV_H / 2.0 - db * (CRV_H - 20) / 60.0;
            cairo_set_source_rgba(cr, 1, 1, 1, db ? 0.06 : 0.14);
            cairo_move_to(cr, CRV_X + 2, y); cairo_line_to(cr, CRV_X + CRV_W - 26, y);
            cairo_stroke(cr);
            char db_s[8]; snprintf(db_s, sizeof db_s, "%+d", db);
            cairo_set_source_rgba(cr, 0.55, 0.55, 0.52, db ? 0.45 : 0.70);
            cairo_move_to(cr, CRV_X + CRV_W - 22, y + 3);
            cairo_show_text(cr, db_s);
        }
        cairo_set_source_rgba(cr, 0.55, 0.55, 0.52, 0.60);
        cairo_set_font_size(cr, 9.0);
        cairo_move_to(cr, CRV_X + 6, CRV_Y + 13);
        cairo_show_text(cr, "CABINET + MIC RESPONSE");
}

static void cb_render_curve(cairo_t* cr, UI* u, double lo, double hi)
{
        (void)lo; (void)hi;
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        /* the faint pair: with Width up, the left and right channels (each
           its own blend, pulled toward mic A and mic B); with Width at 0
           and mic B in the blend, each mic alone */
        const double* tr = THEME_TRACE[theme_of(u ? u->tolex_i : 0)];
        if (u->crv_mode) {
            for (int k = 0; k < 2; k++) {
                const double* c = k ? u->crvB : u->crvA;
                cairo_set_line_width(cr, 1.0);
                cairo_set_source_rgba(cr, tr[0], tr[1], tr[2], 0.38);
                if (k) { const double dsh[] = { 3.0, 2.5 }; cairo_set_dash(cr, dsh, 2, 0); }
                for (int i = 0; i <= CRV_PTS; i++) {
                    const double x = CRV_X + CRV_W * i / (double)CRV_PTS;
                    const double y = CRV_Y + CRV_H / 2.0 - c[i] * (CRV_H - 20) / 60.0;
                    if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
                }
                cairo_stroke(cr);
                cairo_set_dash(cr, NULL, 0, 0);
            }
            cairo_set_font_size(cr, 9.0);
            cairo_set_source_rgba(cr, 0.55, 0.55, 0.52, 0.60);
            cairo_move_to(cr, CRV_X + 6, CRV_Y + 25);
            cairo_show_text(cr, u->crv_mode == 2
                ? "bold mono   thin L   dashed R"
                : "bold A+B   thin A   dashed B");
        }

        /* The room, over time: what Room (and Pre-dly) add behind the
           direct sound. Not an EQ -- echo spread over time -- so it gets a
           picture of its own: the direct hit at 0, the three reflections,
           the tail dying away. */
        if (u->renv_on) {
            cairo_save(cr);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
            rrect(cr, RENV_X, RENV_Y, RENV_W, RENV_H, 3); cairo_fill(cr);
            const double px0 = RENV_X + 4, pw = RENV_W - 8;
            const double py0 = RENV_Y + RENV_H - 4, ph = RENV_H - 16;
            /* -60 dB at the floor, 0 dB at the top */
            cairo_set_line_width(cr, 1.0);
            cairo_set_source_rgba(cr, tr[0], tr[1], tr[2], 0.95);
            cairo_move_to(cr, px0 + 0.5, py0); cairo_line_to(cr, px0 + 0.5, py0 - ph);
            cairo_stroke(cr);
            cairo_set_source_rgba(cr, tr[0], tr[1], tr[2], 0.55);
            for (int k = 1; k < ROOM_ENV_N; k++) {
                double h = (u->renv[k] + 60.0) / 60.0;
                if (h <= 0.0) continue;
                if (h > 1.0) h = 1.0;
                const double x = px0 + pw * k / (double)ROOM_ENV_N;
                cairo_rectangle(cr, x, py0 - ph * h, pw / ROOM_ENV_N + 0.15, ph * h);
            }
            cairo_fill(cr);
            cairo_set_font_size(cr, 8.0);
            cairo_set_source_rgba(cr, 0.55, 0.55, 0.52, 0.70);
            /* The span on the right is the picture's time axis (300 ms,
               more for a big room so its tail fits) -- not the room. The
               room's own length is its decay time, which SIZE sets: 0.45 s
               at 1x, measured at 1 kHz (cab_tail_setup). */
            {
                char t[32];
                const double sz = u->vals[120] < CAB_SIZE_MIN ? CAB_SIZE_MIN
                                : (u->vals[120] > CAB_SIZE_MAX ? CAB_SIZE_MAX : u->vals[120]);
                snprintf(t, sizeof t, "ROOM  decay %.2f s", 0.45 * sz);
                cairo_move_to(cr, RENV_X + 5, RENV_Y + 10);
                cairo_show_text(cr, t);
            }
            char ms[16]; snprintf(ms, sizeof ms, "%.0f ms", u->renv_ms);
            cairo_text_extents_t te; cairo_text_extents(cr, ms, &te);
            cairo_move_to(cr, RENV_X + RENV_W - 5 - te.x_advance, RENV_Y + 10);
            cairo_show_text(cr, ms);
            cairo_restore(cr);
        }

        /* the curve */
        cairo_set_line_width(cr, 1.8);
        cairo_set_source_rgb(cr, tr[0], tr[1], tr[2]);
        for (int i = 0; i <= CRV_PTS; i++) {
            const double x = CRV_X + CRV_W * i / (double)CRV_PTS;
            const double y = CRV_Y + CRV_H / 2.0 - u->crv[i] * (CRV_H - 20) / 60.0;
            if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
        }
        cairo_stroke(cr);
}

/* The cab panel's own ground, factored out so draw_partial can lay it back
   down under a control it is repainting. Fixed coordinates and a fixed
   source, so painting it again under a clip reproduces the full render
   exactly rather than approximating it. */
static void cab_panel_ground(cairo_t* cr, const UI* u)
{
    /* Same as green_panel(): the artwork owns the shading now. */
    const double* cg = THEME_CAB_GROUND[theme_of(u ? u->tolex_i : 0)];
    cairo_pattern_t* pg = cairo_pattern_create_linear(0, CB_Y, 0, CB_Y + CB_H);
    cairo_pattern_add_color_stop_rgb(pg, 0.0, cg[0], cg[1], cg[2]);
    cairo_pattern_add_color_stop_rgb(pg, 1.0, cg[3], cg[4], cg[5]);
    rrect(cr, CP_X, CB_Y, CP_W, CB_H, 6);
    cairo_set_source(cr, pg); cairo_fill(cr); cairo_pattern_destroy(pg);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.08);
    cairo_set_line_width(cr, 1.0);
    rrect(cr, CP_X + 0.5, CB_Y + 0.5, CP_W - 1, CB_H - 1, 6); cairo_stroke(cr);
}

/* The room picture's data: the DSP's room run on a click, peak level per
   millisecond in dB against the direct sound. */
static void cb_room_env(UI* u, const CabParts* q)
{
    u->renv_on = q->room > 1e-3;
    if (!u->renv_on) return;
    const double fs = 48000.0;
    /* 300 ms for the reference room and smaller, longer for a bigger one,
       so the tail fits whatever the size */
    u->renv_ms = 300.0 * (q->size > 1.0 ? q->size : 1.0);
    const int n = (int)(u->renv_ms * 1e-3 * fs) / ROOM_ENV_N * ROOM_ENV_N;
    const int nmax = (int)(300.0 * CAB_SIZE_MAX * 1e-3 * fs);
    if (!u->rcab) u->rcab = (Cab*)calloc(1, sizeof(Cab));
    if (!u->rir)  u->rir  = (float*)malloc(sizeof(float) * (size_t)nmax);
    if (!u->rcab || !u->rir) { u->renv_on = 0; return; }
    u->rcab->fs = fs;
    u->rcab->p = *q;
    cab_tail_setup(u->rcab);
    /* The tail decays into denormals, which cost 8x here (3.4 ms against
       0.4). run() flushes them for the DSP; do the same around this one
       call and put the thread's mode back. */
#if defined(__SSE2__) || defined(__x86_64__)
    const unsigned csr = __builtin_ia32_stmxcsr();
    __builtin_ia32_ldmxcsr(csr | 0x8040u);
#endif
    cab_room_ir(u->rcab, u->rir, n);
#if defined(__SSE2__) || defined(__x86_64__)
    __builtin_ia32_ldmxcsr(csr);
#endif
    const int per = n / ROOM_ENV_N;
    for (int k = 0; k < ROOM_ENV_N; k++) {
        float m = 0.0f;
        for (int i = k * per; i < (k + 1) * per; i++)
            if (fabsf(u->rir[i]) > m) m = fabsf(u->rir[i]);
        u->renv[k] = m > 1e-6f ? (float)(20.0 * log10(m)) : -120.0f;
    }
}

/* The response curve and its panel, at its fixed place. Its own function
   so draw_partial can repaint it with the knob being dragged, not only on
   release. */
static void cb_curve_panel(cairo_t* cr, UI* u)
{
    CabParts q; cb_parts(u, &q);
    CabGeom g; cab_geom(q.cab, &g);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
    rrect(cr, CRV_X, CRV_Y, CRV_W, CRV_H, 5); cairo_fill(cr);

    const double f0 = 40.0, f1 = 16000.0;
    const double lo = log(f0), hi = log(f1);

    /* Recompute only when the cabinet parameters have actually moved.
       Everything else -- hover, a knob elsewhere on the panel, the host
       asking for an expose -- reuses the cached curve. */
    /* Mic B, the blend and Wood were missing from this, so moving mic
       B (or Wood) changed the sound and left the curve where it was. */
    const float sig[17] = { u->vals[67], u->vals[68], u->vals[69],
                            u->vals[70], u->vals[71], u->vals[72],
                            u->vals[73], u->vals[74], u->vals[63],
                            u->vals[96], u->vals[97], u->vals[98],
                            u->vals[99], u->vals[102], u->vals[104],
                            u->vals[100], u->vals[120] };
    const int crv_stale = (!u->crv_valid || !u->crv_bg ||
                           memcmp(sig, u->crv_sig, sizeof sig) != 0);
    if (crv_stale) {
        memcpy(u->crv_sig, sig, sizeof sig);
        /* the other speakers' factor at the fit position: per cab only */
        const int multi = (q.cab == 1 || q.cab == 2);
        if (multi && u->crv_ncab != q.cab + 1) {
            int k = 0;
            for (double f = 150.0; f <= 2000.0; f *= 1.15)
                u->crv_nref[CRV_PTS + 1 + k++] = cab_neigh_ref(q.cab, &g, f);
            for (int i = 0; i <= CRV_PTS; i++)
                u->crv_nref[i] = cab_neigh_ref(q.cab, &g,
                                   exp(lo + (hi - lo) * i / (double)CRV_PTS));
            u->crv_ncab = q.cab + 1;
        }
        /* each mic's curve: only when something but Blend, Width, Room or
           Pre-dly moved */
        const float msig[12] = { u->vals[67], u->vals[68], u->vals[69],
                                 u->vals[70], u->vals[71], u->vals[73],
                                 u->vals[74], u->vals[63], u->vals[96],
                                 u->vals[97], u->vals[98], u->vals[102] };
        CabParts qb = q;
        qb.dist = q.bdist; qb.axis = q.baxis; qb.mic = q.bmic;
        if (!u->crv_mvalid || memcmp(msig, u->crv_msig, sizeof msig) != 0) {
            memcpy(u->crv_msig, msig, sizeof msig);
            /* Levelled the way the DSP levels its IR: by mic A's midband. */
            double lref = 0.0; int nref = 0;
            for (double f = 150.0; f <= 2000.0; f *= 1.15, nref++)
                lref += log(cab_mag_r(&q, &g, f,
                                      multi ? u->crv_nref[CRV_PTS + 1 + nref] : -1.0));
            u->crv_ref = exp(lref / nref);
            for (int i = 0; i <= CRV_PTS; i++) {
                const double f = exp(lo + (hi - lo) * i / (double)CRV_PTS);
                const double rf = multi ? u->crv_nref[i] : -1.0;
                u->crv_ma[i] = cab_mag_r(&q, &g, f, rf);
                u->crv_mb[i] = cab_mag_r(&qb, &g, f, rf);
            }
            u->crv_mvalid = 1;
        }
        /* The bold curve is the two mics blended as they reach a mono mix
           (Mic Width 0) -- the comb mic B puts in is the point of it. */
        const double ref = u->crv_ref;
        /* the DSP's per-channel blends (cab_rebuild) */
        const double bl = q.bblend, w = q.width;
        const double blL = bl * (1.0 - w), blR = bl + w * (1.0 - bl);
        u->crv_mode = w > 1e-3 ? 2 : (bl > 1e-3 ? 1 : 0);
        for (int i = 0; i <= CRV_PTS; i++) {
            const double f = exp(lo + (hi - lo) * i / (double)CRV_PTS);
            const double ma = u->crv_ma[i], mb = u->crv_mb[i];
            double v[3] = { cab_mix2(&q, &g, f, ma, mb, bl), ma, mb };
            if (u->crv_mode == 2) {
                v[1] = cab_mix2(&q, &g, f, ma, mb, blL);
                v[2] = cab_mix2(&q, &g, f, ma, mb, blR);
            }
            for (int k = 0; k < 3; k++) {
                double db = 20.0 * log10(v[k] / ref);
                if (db >  22.0) db =  22.0;
                if (db < -34.0) db = -34.0;
                v[k] = db;
            }
            u->crv[i] = v[0]; u->crvA[i] = v[1]; u->crvB[i] = v[2];
        }
        /* the room picture: only Room, Pre-dly and mic A's position */
        const float rsig[5] = { u->vals[72], u->vals[100], u->vals[69], u->vals[70],
                                u->vals[120] };
        if (!u->renv_valid || memcmp(rsig, u->renv_sig, sizeof rsig) != 0) {
            memcpy(u->renv_sig, rsig, sizeof rsig);
            cb_room_env(u, &q);
            u->renv_valid = 1;
        }
        u->crv_valid = 1;
    }

    /* The grid, its labels and the curve are all functions of the same
       signature, so they are rendered together into one surface and
       blitted. Text is the expensive part -- a dozen cairo_show_text
       calls -- and none of it changes when a knob elsewhere on the
       panel moves. */
    if (crv_stale) {
        if (u->crv_bg) cairo_surface_destroy(u->crv_bg);
        u->crv_bg = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                               ui_px(ui_scale(u), CRV_W),
                                               ui_px(ui_scale(u), CRV_H));
        if (!u->crv_grid) {
            u->crv_grid = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                     ui_px(ui_scale(u), CRV_W),
                                                     ui_px(ui_scale(u), CRV_H));
            cairo_t* gc = ui_ctx(ui_scale(u), u->crv_grid);
            cairo_translate(gc, -(double)CRV_X, -(double)CRV_Y);
            cb_render_grid(gc, lo, hi);
            cairo_destroy(gc);
        }
        cairo_t* cc = ui_ctx(ui_scale(u), u->crv_bg);
        ui_src(ui_scale(u), cc, u->crv_grid, 0, 0);
        cairo_set_operator(cc, CAIRO_OPERATOR_SOURCE);
        cairo_paint(cc);
        cairo_set_operator(cc, CAIRO_OPERATOR_OVER);
        cairo_translate(cc, -(double)CRV_X, -(double)CRV_Y);
        cb_render_curve(cc, u, lo, hi);
        cairo_destroy(cc);
    }
    ui_src(ui_scale(u), cr, u->crv_bg, CRV_X, CRV_Y);
    cairo_rectangle(cr, CRV_X, CRV_Y, CRV_W, CRV_H);
    cairo_fill(cr);
}

/* The CAB / MIC / MIC B selectors. Its own function so draw_partial can
   lay them back down: the ROOM and BLEND knobs' boxes take in their
   right-hand edge, and a knob repaint used to erase a 2 px strip of it. */
static void cb_selectors(cairo_t* cr, UI* u)
{
    const int hov = u->sel_hover;
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 9.0);
    cairo_set_source_rgba(cr, 0.50, 0.58, 0.52, 0.9);
    cairo_move_to(cr, CRV_X + 2, SEL_CY + 14); cairo_show_text(cr, "CAB");
    cairo_move_to(cr, CRV_X + 2, SEL_MY + 14); cairo_show_text(cr, "MIC");
    cairo_move_to(cr, CRV_X + 2, SEL_BY + 14); cairo_show_text(cr, "MIC B");
    const int cabi = (int)(u->vals[67] + 0.5f), mici = (int)(u->vals[68] + 0.5f);
    const int mbi  = (int)(u->vals[98] + 0.5f);
    for (int i = 0; i < 3; i++) {
        const double x = CRV_X + 74 + i * (SEL_W + 8);
        cb_seg(cr, x, SEL_CY, CAB_NAMES[i], i == cabi, hov == i, u->tolex_i);
        cb_seg(cr, x, SEL_MY, MIC_NAMES[i], i == mici, hov == 10 + i, u->tolex_i);
        cb_seg(cr, x, SEL_BY, MIC_NAMES[i], i == mbi,  hov == 20 + i, u->tolex_i);
    }
}

static void draw_cabroom(cairo_t* cr, UI* u)
{
    CabParts q; cb_parts(u, &q);
    CabGeom  g; cab_geom(q.cab, &g);

    /* ---- panel ---------------------------------------------------- */
    cab_panel_ground(cr, u);

    /* ---- the room ------------------------------------------------- */
    /* keyed on the finish too: the cabinet wears the amp's covering */
    const int room_key = q.cab + 16 * theme_of(u->tolex_i);
    if (!u->room_bg || u->room_cab != room_key) {
        if (u->room_bg) cairo_surface_destroy(u->room_bg);
        u->room_bg = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                ui_px(ui_scale(u), ROOM_W),
                                                ui_px(ui_scale(u), ROOM_H));
        cairo_t* rc = ui_ctx(ui_scale(u), u->room_bg);
        cairo_translate(rc, -(double)ROOM_X, -(double)ROOM_Y);
        cb_room_static(rc, q.cab, &u->skin, theme_of(u->tolex_i));
        cairo_destroy(rc);
        u->room_cab = room_key;
    }
    /* fill the rectangle, do NOT cairo_paint. paint() composites across the
       whole current clip -- the entire 1640x640 window -- for a source that
       only covers 742x282, so it was doing a megapixel of alpha blending to
       deliver a fifth of that. */
    ui_src(ui_scale(u), cr, u->room_bg, ROOM_X, ROOM_Y);
    cairo_rectangle(cr, ROOM_X, ROOM_Y, ROOM_W, ROOM_H);
    cairo_fill(cr);

    cairo_save(cr);
    rrect(cr, ROOM_X, ROOM_Y, ROOM_W, ROOM_H, 5);
    cairo_clip(cr);
    cb_cone(q.cab, &u->cone_x, &u->cone_y);

    /* ---- the microphones -------------------------------------------
     * Two of them now. B is drawn first so A ends up on top, which matches
     * cb_mic_hit testing A first: the one you see is the one you grab. B is
     * painted through a group at reduced alpha so it reads as the second
     * mic without needing a different shape -- it IS the same kind of
     * object, just the one you are not holding. */
    /* Each mic on its own boom stand with its own cable (room_art.h). The
       farther one is drawn first so the nearer one stands in front of it;
       on a tie A goes on top, matching cb_mic_hit testing A first. A's
       stand is to the right and B's to the left, so the two never share a
       pole even when the mics are stacked. Only A has an angle control. */
    {
        const int a_first = q.dist > q.bdist;     /* A farther: draw it first */
        for (int k = 0; k < 2; k++) {
            const int isb = a_first ? (k == 1) : (k == 0);
            const int dragging = (u->mic_drag == (isb ? 2 : 1));
            const double d = isb ? q.bdist : q.dist;
            const double a = isb ? q.baxis : q.axis;
            const double mx = cb_mx(q.cab, a, d), my = cb_my(q.cab, d);
            if (dragging) {                       /* the aim, while you move it */
                cairo_set_line_width(cr, 1.0);
                cairo_set_source_rgba(cr, 0.45, 0.78, 0.52, 0.45);
                cairo_move_to(cr, u->cone_x, u->cone_y);
                cairo_line_to(cr, mx, my);
                cairo_stroke(cr);
            }
            const int model = isb ? q.bmic : q.mic;
            const double yaw = isb ? 0.0 : q.angle * M_PI / 180.0;
            const double key[8] = { model, mx, my, d, yaw, dragging,
                                    ui_scale(u), q.cab };
            const int li = isb ? 1 : 0;
            if (!u->mic_layer[li] || memcmp(key, u->mic_key[li], sizeof key)) {
                if (!u->mic_layer[li])
                    u->mic_layer[li] = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                           ui_px(ui_scale(u), ROOM_W),
                                           ui_px(ui_scale(u), ROOM_H));
                cairo_t* lc = ui_ctx(ui_scale(u), u->mic_layer[li]);
                cairo_set_operator(lc, CAIRO_OPERATOR_CLEAR);
                cairo_paint(lc);
                cairo_set_operator(lc, CAIRO_OPERATOR_OVER);
                cairo_translate(lc, -(double)ROOM_X, -(double)ROOM_Y);
                rm_mic_setup(lc, cb_ppm(q.cab), model, mx, my, d, isb ? -1 : 1, yaw,
                             isb ? "B" : "A", dragging);
                cairo_destroy(lc);
                memcpy(u->mic_key[li], key, sizeof key);
            }
            ui_src(ui_scale(u), cr, u->mic_layer[li], ROOM_X, ROOM_Y);
            cairo_rectangle(cr, ROOM_X, ROOM_Y, ROOM_W, ROOM_H);
            cairo_fill(cr);
        }
    }
    cairo_restore(cr);   /* room clip */

    /* room border and readout */
    cairo_set_source_rgba(cr, 1, 1, 1, 0.10);
    cairo_set_line_width(cr, 1.0);
    rrect(cr, ROOM_X + 0.5, ROOM_Y + 0.5, ROOM_W - 1, ROOM_H - 1, 5);
    cairo_stroke(cr);
    {
        char s[128];
        snprintf(s, sizeof s,
                 "A  %.1f cm out  %+.1f off  %.0f\xc2\xb0      B  %.1f cm out  %+.1f off",
                 q.dist * 100.0, q.axis * 100.0, q.angle,
                 q.bdist * 100.0, q.baxis * 100.0);
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10.0);
        cairo_set_source_rgba(cr, 0.62, 0.80, 0.66, 0.85);
        cairo_move_to(cr, ROOM_X + 12, ROOM_Y + ROOM_H - 12);
        cairo_show_text(cr, s);
        cairo_set_source_rgba(cr, 0.55, 0.55, 0.52, 0.55);
        cairo_set_font_size(cr, 9.0);
        cairo_move_to(cr, ROOM_X + 12, ROOM_Y + 16);
        cairo_show_text(cr, "drag the microphone");
    }

    /* ---- response curve -------------------------------------------- */
    cb_curve_panel(cr, u);

    /* ---- selectors -------------------------------------------------- */
    cb_selectors(cr, u);

    for (int i = 0; i < NCTLS; i++)
        if (CTLS[i].panel == PANEL_CAB) draw_field(cr, u, i);
}

/* Lay back down everything that sits UNDER a control, at its true
   coordinates, so a clipped repaint reproduces the full render exactly.
   Verified: no field_box overlaps the cab room, the response curve or the
   cab/mic selectors, so the covering plus the three panels is the whole of
   what is ever beneath one. */
static void partial_ground(cairo_t* cr, UI* u)
{
    if (u->bg) {
        cairo_save(cr);
        cairo_set_source_surface(cr, u->bg, 0, 0);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_paint(cr);
        cairo_restore(cr);
    }
    green_panel(cr, GP_X, GP_Y, GP_W, GP_H, &u->skin,
                (u->tolex_i >= 0 && u->tolex_i < OTR_NTHEME)
                    ? THEME_FACE[u->tolex_i] : 0);
    ts_subpanel(cr, TSP_X, TSP_Y, TSP_W, TSP_H, &u->skin,
                THEME_FACE[theme_of(u->tolex_i)]);
    cab_panel_ground(cr, u);
}

static void draw_partial(UI* u, const int* ids, int count)
{
    if (!u->pixs || !u->bg || u->bg_h != win_h(u)) { u->redraw = 1; return; }
    int bx[5], by[5], bw[5], bh[5], n = 0;    /* + the curve panel */
    for (int k = 0; k < count && n < 4; k++)
        if (ctl_visible(u, ids[k]))
            field_box(ids[k], &bx[n], &by[n], &bw[n], &bh[n]), n++;
    if (n == 0) return;

    cairo_t* cr = ui_ctx(ui_scale(u), u->pixs);
    for (int k = 0; k < n; k++) cairo_rectangle(cr, bx[k], by[k], bw[k], bh[k]);
    cairo_clip(cr);
    /* The GROUND, not the last frame.
     *
     * This used to restore from a copy of the last fully rendered frame --
     * which still had the control on it, with its OLD value. Redrawing the
     * field over that composited new text on top of old, and since a drag
     * fires a motion event every few pixels the value below the knob piled
     * up into an unreadable smear until the button came up and forced a full
     * redraw. Hover never showed it: the two states differ only in a
     * highlight wash, and drawing identical text over itself is invisible.
     * It is the VALUE changing that made it visible. */
    partial_ground(cr, u);
    cb_selectors(cr, u);          /* under the clip: their edge is in some boxes */
    /* The ground covers EVERYTHING in the clip, including the edge of any
       neighbour the box overlaps -- the CLIPPER switch's box takes in the
       rim of the LEVEL knob beside it, and a click left a flat slice cut out
       of the knob. So redraw every other control that reaches into the clip
       (the clip keeps it to the overlap), then the ones asked for on top. */
    for (int j = 0; j < NCTLS; j++) {
        int skip = !ctl_visible(u, j);
        for (int k = 0; k < count && !skip; k++) if (ids[k] == j) skip = 1;
        if (skip) continue;
        int jx, jy, jw, jh; field_box(j, &jx, &jy, &jw, &jh);
        for (int k = 0; k < n; k++)
            if (jx < bx[k] + bw[k] && bx[k] < jx + jw &&
                jy < by[k] + bh[k] && by[k] < jy + jh) {
                draw_field(cr, u, j);
                break;
            }
    }
    for (int k = 0; k < count; k++)
        if (ctl_visible(u, ids[k]))
            draw_field(cr, u, ids[k]);
    cairo_destroy(cr);

    /* A cab-panel control moves the response curve too. Repainting only
       the control left the graph frozen until the button came up and the
       full redraw caught it. The curve panel overlaps no field_box, so it
       is its own clip: ground, then the panel, exactly as draw() lays it. */
    int curve = 0;
    for (int k = 0; k < count; k++)
        if (ids[k] >= 0 && ids[k] < NCTLS && CTLS[ids[k]].panel == PANEL_CAB
            && ctl_visible(u, ids[k])) curve = 1;
    if (curve && n < 5) {
        cairo_t* c2 = ui_ctx(ui_scale(u), u->pixs);
        cairo_rectangle(c2, CRV_X, CRV_Y, CRV_W, CRV_H);
        cairo_clip(c2);
        partial_ground(c2, u);
        cb_curve_panel(c2, u);
        /* draw() lays the cab controls over the panel afterwards, and the
           edge of one reaches into its right-hand column */
        for (int j = 0; j < NCTLS; j++) {
            if (!ctl_visible(u, j)) continue;
            int jx, jy, jw, jh; field_box(j, &jx, &jy, &jw, &jh);
            const int m = 12;                 /* ink past the box */
            if (jx - m < CRV_X + CRV_W && CRV_X < jx + jw + m &&
                jy - m < CRV_Y + CRV_H && CRV_Y < jy + jh + m)
                draw_field(c2, u, j);
        }
        cairo_destroy(c2);
        bx[n] = CRV_X; by[n] = CRV_Y; bw[n] = CRV_W; bh[n] = CRV_H; n++;
    }

    cairo_surface_flush(u->pixs);
    cairo_t* wc = ui_ctx(ui_scale(u), u->surf);
    for (int k = 0; k < n; k++) cairo_rectangle(wc, bx[k], by[k], bw[k], bh[k]);
    cairo_clip(wc);
    ui_src(ui_scale(u), wc, u->pixs, 0, 0);
    cairo_set_operator(wc, CAIRO_OPERATOR_SOURCE);
    cairo_paint(wc); cairo_destroy(wc);
    cairo_surface_flush(u->surf);
    u->hover_from = u->hover_to = -1;
}

/* Put the already-rendered frame back on screen. No re-rendering. */
static void blit_only(UI* u)
{
    if (!u->pixs) { u->redraw = 1; return; }
    cairo_surface_flush(u->pixs);
    /* Whole-surface copy between two identically sized DEVICE buffers, so it
       deliberately stays unscaled -- there are no logical coordinates here to
       scale, and pairing ui_ctx with ui_src would only cancel out. */
    cairo_t* wc = cairo_create(u->surf);
    cairo_set_source_surface(wc, u->pixs, 0, 0);
    cairo_set_operator(wc, CAIRO_OPERATOR_SOURCE);
    cairo_paint(wc); cairo_destroy(wc);
    cairo_surface_flush(u->surf);
}

static void draw_meter(UI* u)
{
    if (!u->pixs) { u->redraw = 1; return; }
    const int WIN_H = win_h(u);
    cairo_t* cr = ui_ctx(ui_scale(u), u->pixs);
    cairo_rectangle(cr, MET_RX, MET_RY, MET_RW, MET_RH);
    cairo_clip(cr);
    tolex_cached(&u->bg, &u->bg_h, &u->bg_tolex, cr, WIN_H, u->tolex_i, &u->skin,
                 ui_scale(u));
    green_panel(cr, GP_X, GP_Y, GP_W, GP_H, &u->skin,
                (u->tolex_i >= 0 && u->tolex_i < OTR_NTHEME)
                    ? THEME_FACE[u->tolex_i] : 0);
    ts_subpanel(cr, TSP_X, TSP_Y, TSP_W, TSP_H, &u->skin,
                THEME_FACE[theme_of(u->tolex_i)]);
    level_meter(cr, MET_X,  MET_Y, MET_W, MET_H, "IN",  u->vals[P_IN_PEAK_UI]);
    level_meter(cr, MET2_X, MET_Y, MET_W, MET_H, "OUT", u->vals[P_OUT_PEAK_UI]);
    cairo_destroy(cr);

    cairo_surface_flush(u->pixs);
    cairo_t* wc = ui_ctx(ui_scale(u), u->surf);
    cairo_rectangle(wc, MET_RX, MET_RY, MET_RW, MET_RH);
    cairo_clip(wc);
    ui_src(ui_scale(u), wc, u->pixs, 0, 0);
    cairo_set_operator(wc, CAIRO_OPERATOR_SOURCE);
    cairo_paint(wc); cairo_destroy(wc);
    cairo_surface_flush(u->surf);
}

static void draw_gear(cairo_t* cr, int hover);   /* below, with the lamp */

static void draw(UI* u)
{
    cairo_t* cr = ui_ctx(ui_scale(u), u->pixs ? u->pixs : u->surf);
    const int WIN_H = win_h(u);
    tolex_cached(&u->bg, &u->bg_h, &u->bg_tolex, cr, WIN_H, u->tolex_i, &u->skin,
                 ui_scale(u));

    green_panel(cr, GP_X, GP_Y, GP_W, GP_H, &u->skin,
                (u->tolex_i >= 0 && u->tolex_i < OTR_NTHEME)
                    ? THEME_FACE[u->tolex_i] : 0);
    ts_subpanel(cr, TSP_X, TSP_Y, TSP_W, TSP_H, &u->skin,
                THEME_FACE[theme_of(u->tolex_i)]);
    for (int i = 0; i < NCTLS; i++)
        if (CTLS[i].panel == PANEL_GREEN) draw_field(cr, u, i);
    /* Pilot lamp: past BALANCE, centred on the knob row, which is where an amp
       carries it. AG_DX buys the width; the lamp then sits centred in what is
       left between BALANCE's box and the panel edge, so it stays centred if
       AG_DX is ever retuned. Knob centre is KNOB_Y + KNOB_D/2.

       Driven by amp_on (32), NOT clip_on (8) as before -- a power lamp that
       lit with the CLIPPER was simply wired to the wrong port. */
    jewel(cr, LAMP_X, LAMP_Y, u->vals[32] > 0.5f);
    if (u->settings) draw_gear(cr, 0);
    level_meter(cr, MET_X,  MET_Y, MET_W, MET_H, "IN",  u->vals[P_IN_PEAK_UI]);
    level_meter(cr, MET2_X, MET_Y, MET_W, MET_H, "OUT", u->vals[P_OUT_PEAK_UI]);

    /* etched maker line, the way an amp panel carries its name */
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 11);
    const char* etch = "O N T H E R O A D   \xe2\x80\x94   N O D A L   D K";
    cairo_text_extents_t ee; cairo_text_extents(cr, etch, &ee);
    const double ex = GP_X + (GP_W - ee.width) / 2, ey = GP_Y + GP_H - 14;
    cairo_set_source_rgba(cr, 0.86, 0.89, 0.84, 0.80);
    cairo_move_to(cr, ex - ee.x_bearing, ey); cairo_show_text(cr, etch);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.86, 0.89, 0.84, 0.35);
    cairo_move_to(cr, GP_X + 40, ey - 4);  cairo_line_to(cr, ex - 14, ey - 4);
    cairo_move_to(cr, ex + ee.width + 14, ey - 4);
    cairo_line_to(cr, GP_X + GP_W - 40, ey - 4);
    cairo_stroke(cr);

    /* The OnTheRoad plate that used to sit here is gone -- the cabinet artwork
       carries the name on the finishes that want it. The band it stood in is
       bare covering now: the voicing row that briefly took its place has moved
       up into the facing, below. */

    /* The voicing row. Same font, size and ink as a knob's caption, because
       it is the same kind of thing: the name of a control on the facing.
       No VOICING header over it any more -- four named switches in a row on
       an amp panel do not need to be told they are a selector, and the strip
       is only as tall as the etched line leaves it. */
    const int act = active_voicing(u);
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 10);
    for (int k = 0; k < NVOICE; k++) {
        const double x = MODE_SW_X(k);
        const int sel = (act == k);

        cairo_text_extents_t te; cairo_text_extents(cr, VOICINGS[k].name, &te);
        /* Right-aligned into the cell, and centred on the switch rather than
           sitting on its bottom edge. */
        if (sel) cairo_set_source_rgb(cr, 0.87, 0.89, 0.84);
        else     cairo_set_source_rgba(cr, 0.87, 0.89, 0.84, 0.62);
        cairo_move_to(cr, x - MODE_LBL_GAP - te.width - te.x_bearing,
                      MODE_Y + SW_H / 2 + 3.5);
        cairo_show_text(cr, VOICINGS[k].name);

        art_switch(cr, &u->skin, sel ? SKIN_SW_ON : SKIN_SW_OFF,
                   x, MODE_Y, u->mode_hover == k);
    }

    /* the bass booster, stacked over the MID switch */
    {
        const int bb = u->vals[P_BASS_BOOST_UI] > 0.5f;
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10);
        cairo_text_extents_t be; cairo_text_extents(cr, "BASS", &be);
        if (bb) cairo_set_source_rgb(cr, 0.87, 0.89, 0.84);
        else    cairo_set_source_rgba(cr, 0.87, 0.89, 0.84, 0.62);
        cairo_move_to(cr, BASS_SW_X + (SW_W - be.width) / 2 - be.x_bearing,
                      BASS_SW_Y - 5);
        cairo_show_text(cr, "BASS");
        art_switch(cr, &u->skin, bb ? SKIN_SW_ON : SKIN_SW_OFF,
                   BASS_SW_X, BASS_SW_Y, u->bass_hover);
    }

    /* Feedback and the triode strap. They used to sit in the bottom strip
       with their names to the LEFT, which is why they collided the moment the
       layout stacked them into a column 27 px wide -- "TRIODE" is wider than
       the switch it names. Captions go underneath now, like every other
       switch in these columns. */
    {
        const int fb = u->vals[P_AMP_NFB_UI] > 0.001f;
        art_switch(cr, &u->skin, fb ? SKIN_SW_ON : SKIN_SW_OFF,
                   NFB_SW_X, NFB_SW_Y, u->nfb_hover);
        cairo_text_extents_t fe; cairo_text_extents(cr, "NFB", &fe);
        if (fb) cairo_set_source_rgb(cr, 0.87, 0.89, 0.84);
        else    cairo_set_source_rgba(cr, 0.87, 0.89, 0.84, 0.62);
        cairo_move_to(cr, NFB_SW_X + ((int)SW_W - fe.width) / 2 - fe.x_bearing,
                      NFB_SW_Y + (int)SW_H + 12);
        cairo_show_text(cr, "NFB");
    }
    {
        const int tri = u->vals[P_AMP_TRI_UI] > 0.5f;
        art_switch(cr, &u->skin, tri ? SKIN_SW_ON : SKIN_SW_OFF,
                   PWR_SW_X, PWR_SW_Y, u->pwr_hover);
        cairo_text_extents_t te; cairo_text_extents(cr, "TRIODE", &te);
        if (tri) cairo_set_source_rgb(cr, 0.87, 0.89, 0.84);
        else     cairo_set_source_rgba(cr, 0.87, 0.89, 0.84, 0.62);
        cairo_move_to(cr, PWR_SW_X + ((int)SW_W - te.width) / 2 - te.x_bearing,
                      PWR_SW_Y + (int)SW_H + 12);
        cairo_show_text(cr, "TRIODE");
    }

    preset_strap(cr, u);

    draw_cabroom(cr, u);

    /* The usage hint that ran along the bottom of the covering ("drag a
       knob * double-click to type a value * ...") is gone: a development
       aid, not part of the amp's face (removed 2026-12-04). */

    cairo_destroy(cr);

    /* One blit puts the finished frame up; drawing straight to the window
       shows it being assembled, which is what flickers. */
    if (u->pixs) {
        cairo_surface_flush(u->pixs);
        cairo_t* wc = ui_ctx(ui_scale(u), u->surf);

        /* The backbuffer is exactly the UI's size and never follows the
           container. When the host makes the container bigger, the region
           past WIN_W x WIN_H has nothing to blit from, so paint it rather
           than letting the undefined pixmap contents show through -- that
           is the "trash around the UI" that redrew on every expose. */
        if (u->ww > WIN_W || u->wh > WIN_H) {
            cairo_set_source_rgb(wc, SURROUND_R, SURROUND_G, SURROUND_B);
            cairo_set_operator(wc, CAIRO_OPERATOR_SOURCE);
            if (u->ww > WIN_W)
                cairo_rectangle(wc, WIN_W, 0, u->ww - WIN_W, u->wh);
            if (u->wh > WIN_H)
                cairo_rectangle(wc, 0, WIN_H, WIN_W, u->wh - WIN_H);
            cairo_fill(wc);
        }

        ui_src(ui_scale(u), wc, u->pixs, 0, 0);
        cairo_set_operator(wc, CAIRO_OPERATOR_SOURCE);
        cairo_rectangle(wc, 0, 0, WIN_W, WIN_H);
        cairo_fill(wc);
        cairo_destroy(wc);
    }
    /* The whole-frame copy that used to be kept here is gone: draw_partial
       now rebuilds a control's ground from the cached covering and the
       panels rather than restoring the previous frame, which is what fixes
       the value text piling up during a drag. One fewer full-window surface
       per instance, and one fewer full-window blit per repaint. */
    cairo_surface_flush(u->surf);
}

static void make_backbuf(UI* u, int w, int h)
{
    if (u->pixs && u->bw == w && u->bh == h) return;
    if (u->pixs) { cairo_surface_destroy(u->pixs); u->pixs = NULL; }
#ifdef OTR_GUI_CORE
    /* RGB24, matching the X11 pixmap: the panel is opaque, so there is no
       alpha to carry and no premultiplication on the way out.
       w and h stay LOGICAL -- they are what the drawing code and the early-out
       above compare against -- while the allocation is at device resolution. */
    u->pixs = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                         ui_px(ui_scale(u), w),
                                         ui_px(ui_scale(u), h));
    if (cairo_surface_status(u->pixs) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(u->pixs); u->pixs = NULL; u->redraw = 1; return;
    }
    u->bw = w; u->bh = h;
}
#else
    if (u->pix)  { XFreePixmap(u->dpy, u->pix); u->pix = 0; }
    u->pix = XCreatePixmap(u->dpy, u->win, (unsigned)w, (unsigned)h, (unsigned)u->depth);
    if (!u->pix) return;
    u->pixs = cairo_xlib_surface_create(u->dpy, u->pix, u->vis, w, h);
    if (cairo_surface_status(u->pixs) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(u->pixs); u->pixs = NULL; u->redraw = 1;
        XFreePixmap(u->dpy, u->pix); u->pix = 0; return;
    }
    u->bw = w; u->bh = h;
}
#endif  /* OTR_GUI_CORE make_backbuf / X11 make_backbuf */

/* ------------------------------------------------------------------ */

/* Folding the plate changes the window height. Ask the host to resize and
   resize our own window too: a host that ignores the request would otherwise
   leave the plate drawn outside the visible area. */
/* The component plate is gone and the cab room is permanent, so there is
   nothing left to fold. Kept as a no-op rather than unpicking every call
   site. */
static void toggle_components(UI* u, int which) { (void)u; (void)which; }

#ifndef OTR_GUI_CORE
static void take_focus(UI* u)
{
    XWindowAttributes wa;
    if (XGetWindowAttributes(u->dpy, u->win, &wa) && wa.map_state == IsViewable)
        XSetInputFocus(u->dpy, u->win, RevertToParent, CurrentTime);
}
#endif

/* Seed every value the panel can draw. Shared, because there are two entry
   points -- LV2 instantiate() and otr_core_create() -- and only the first
   ever ran this. In core mode the panel therefore drew with every control at
   zero, which made the headless render useless for judging layout: the
   defaults it showed were not the defaults the plugin ships. */
static void ui_seed_defaults(UI* u)
{
for (int i = 0; i < NCTLS; i++) {
        const Ctl* c = &CTLS[i];
        if (c->port >= 0) u->vals[c->port] = c->def;
        else              u->uivals[-c->port - 1] = c->def;
    }
    /* Ports the panel DRAWS but has no field for. The loop above seeds vals[]
       from the control table, so anything not in it starts at zero -- and mic
       B's position is set by dragging it in the room, not by a field, so it
       would sit on top of mic A until the host's first port_event arrived.
       These have to match the TTL defaults. */
    u->vals[96] = 15.0f;    /* mic B distance, cm  */
    u->vals[97] =  0.0f;    /* mic B off centre    */
    u->vals[98] =  0.0f;    /* mic B capsule       */
    u->vals[67] =  1.0f;    /* cab type: the TTL says 2x12 open */
    u->vals[68] =  2.0f;    /* mic A capsule: condenser         */
    u->vals[69] =  2.5f;    /* mic A distance, also field-less now */
    u->vals[70] =  5.0f;    /* mic A off centre                    */
    u->vals[71] =  0.0f;    /* mic angle is a knob, but keep the set together */
}

#ifndef OTR_GUI_CORE
static LV2UI_Handle instantiate(
    const LV2UI_Descriptor* d, const char* plugin_uri, const char* bundle,
    LV2UI_Write_Function wf, LV2UI_Controller ctl, LV2UI_Widget* widget,
    const LV2_Feature* const* features)
{
    (void)d; (void)plugin_uri;
    UI* u = (UI*)calloc(1, sizeof(UI));
    if (!u) return NULL;
    u->write = wf; u->controller = ctl;
    u->hover = -1; u->sel = -1; u->edit = -1; u->mode_hover = -1;
    u->drag = -1; u->last_click_i = -1; u->rep_i = -1;
    /* Decode the photographic parts once, here. Any that are absent stay
       NULL and the procedural draw covers for them. */
    skin_load(&u->skin, bundle);
    u->sel_hover = -1;   /* 0 is a valid segment, so -1 must be the "none" */
    u->slot_hover = -1; u->slot_active = -1; u->arm_slot = -1;
    u->pend_slot = -1; u->ok_slot = -1;
    /* Slots are loaded here, but NOT recalled: opening the editor must never
       move the audio. The file only tells us what is on the shelf. */
    presets_load(u);

    Window parent = 0; LV2UI_Resize* rz = NULL;
    for (int i = 0; features && features[i]; i++) {
        if (!strcmp(features[i]->URI, LV2_UI__parent))
            parent = (Window)(uintptr_t)features[i]->data;
        else if (!strcmp(features[i]->URI, LV2_URID__map))
            u->map = (LV2_URID_Map*)features[i]->data;
        else if (!strcmp(features[i]->URI, LV2_UI__resize))
            rz = (LV2UI_Resize*)features[i]->data;
        else if (!strcmp(features[i]->URI, OTR_STANDALONE_SETTINGS_URI))
            u->settings = (const OtrStandaloneSettings*)features[i]->data;
    }
    if (!u->map) { free(u); return NULL; }
    LV2_URID_Map* m = u->map;
    u->uris.frame  = m->map(m->handle, OTR_URI "#scopeFrame");
    u->uris.data   = m->map(m->handle, OTR_URI "#scopeData");
    u->uris.peak   = m->map(m->handle, OTR_URI "#scopePeak");
    u->uris.rms    = m->map(m->handle, OTR_URI "#scopeRms");
    u->uris.fs     = m->map(m->handle, OTR_URI "#scopeFs");
    u->uris.dec    = m->map(m->handle, OTR_URI "#scopeDec");
    u->uris.Float  = m->map(m->handle, LV2_ATOM__Float);
    u->uris.Int    = m->map(m->handle, LV2_ATOM__Int);
    u->uris.Vector = m->map(m->handle, LV2_ATOM__Vector);
    u->uris.Object = m->map(m->handle, LV2_ATOM__Object);
    u->uris.eventTransfer = m->map(m->handle, LV2_ATOM__eventTransfer);

    XSetErrorHandler(x_error);
    u->dpy = XOpenDisplay(NULL);
    if (!u->dpy) { free(u); return NULL; }
    const int scr = DefaultScreen(u->dpy);
    /* No parent feature means nobody is embedding us: the UI becomes a normal
       top-level application window, which is exactly how the standalone runs
       it. Only that case gets the frameless treatment and the shape mask --
       inside a host the container owns the frame and shaping a child window
       would be presumptuous. */
    const int toplevel = !parent;
    if (!parent) parent = RootWindow(u->dpy, scr);
    u->win = XCreateSimpleWindow(u->dpy, parent, 0, 0, WIN_W, WIN_H_ONLY, 0,
                                 BlackPixel(u->dpy, scr), BlackPixel(u->dpy, scr));
    XSelectInput(u->dpy, u->win,
                 ExposureMask | ButtonPressMask | ButtonReleaseMask |
                 PointerMotionMask | LeaveWindowMask | StructureNotifyMask |
                 KeyPressMask | FocusChangeMask);

    if (toplevel) {
        /* Undecorated. _MOTIF_WM_HINTS is the de-facto way to ask for this
           and every WM worth the name honours it; it MUST be set before the
           map or it is read too late. The struct is Motif's, five 32-bit
           fields, and only the decorations one is being asserted. */
        struct { unsigned long flags, functions, decorations;
                 long input_mode; unsigned long status; } mwm;
        memset(&mwm, 0, sizeof mwm);
        mwm.flags = 2;              /* MWM_HINTS_DECORATIONS */
        mwm.decorations = 0;        /* ...and there are none */
        Atom mh = XInternAtom(u->dpy, "_MOTIF_WM_HINTS", False);
        XChangeProperty(u->dpy, u->win, mh, mh, 32, PropModeReplace,
                        (unsigned char*)&mwm, 5);

        /* Cut the corners out for real. Without this the rounded covering
           would sit on a square window and the radius would read as four
           black notches against the desktop. A 1-bit pixmap painted with the
           same rrect the covering is clipped to, so the two cannot disagree. */
        Pixmap msk = XCreatePixmap(u->dpy, u->win, WIN_W, WIN_H_ONLY, 1);
        cairo_surface_t* ms = cairo_xlib_surface_create_for_bitmap(
            u->dpy, msk, ScreenOfDisplay(u->dpy, scr), WIN_W, WIN_H_ONLY);
        cairo_t* mc = cairo_create(ms);
        cairo_set_operator(mc, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(mc, 0, 0, 0, 0); cairo_paint(mc);
        cairo_set_source_rgba(mc, 1, 1, 1, 1);
        rrect(mc, 0, 0, WIN_W, WIN_H_ONLY, WIN_R);
        cairo_fill(mc);
        cairo_destroy(mc); cairo_surface_destroy(ms);
        XShapeCombineMask(u->dpy, u->win, ShapeBounding, 0, 0, msk, ShapeSet);
        XFreePixmap(u->dpy, msk);
    }

    XMapWindow(u->dpy, u->win);
    XFlush(u->dpy);
    XSetWindowBackgroundPixmap(u->dpy, u->win, None);

    /* the window inherits the parent's visual, which need not be the screen
       default -- a 32-bit ARGB host parent would mismatch on every blit */
    XWindowAttributes wa;
    if (XGetWindowAttributes(u->dpy, u->win, &wa) && wa.visual) {
        u->vis = wa.visual; u->depth = wa.depth;
    } else { u->vis = DefaultVisual(u->dpy, scr); u->depth = DefaultDepth(u->dpy, scr); }

    u->ww = WIN_W; u->wh = WIN_H_ONLY;
    u->surf = cairo_xlib_surface_create(u->dpy, u->win, u->vis, WIN_W, WIN_H_ONLY);
    make_backbuf(u, WIN_W, WIN_H_ONLY);

    ui_seed_defaults(u);
    /* kept so knob_face_get can look for knob.png beside the .so */
    if (bundle) { u->bundle = strdup(bundle); }
    u->resize = rz;
    /* Ask for the full height up front. Reporting the old folded height
       here is what made the plugin open cropped: the host sized the
       container to 398 while win_h() drew 724. */
    if (rz) rz->ui_resize(rz->handle, WIN_W, WIN_H_ONLY);
    *widget = (LV2UI_Widget)(uintptr_t)u->win;
    u->redraw = 1;
    return u;
}
#endif  /* !OTR_GUI_CORE -- instantiate is the X11 shell's own */

/* Everything that is not a window. Shared by the LV2/X11 cleanup below and by
   otr_core_destroy, so a cache freed in one is freed in the other. */
static void ui_free_common(UI* u)
{
    if (!u) return;
    if (u->bg) { cairo_surface_destroy(u->bg); u->bg = NULL; }
    skin_free(&u->skin);
    if (u->room_bg) cairo_surface_destroy(u->room_bg);
    for (int k = 0; k < 2; k++)
        if (u->mic_layer[k]) cairo_surface_destroy(u->mic_layer[k]);
    if (u->crv_bg) cairo_surface_destroy(u->crv_bg);
    if (u->crv_grid) cairo_surface_destroy(u->crv_grid);
    free(u->rcab); u->rcab = NULL;
    free(u->rir);  u->rir = NULL;
    for (unsigned k = 0; k < sizeof u->kbody / sizeof u->kbody[0]; k++)
        if (u->kbody[k]) cairo_surface_destroy(u->kbody[k]);
    for (unsigned k = 0; k < KN_BUCKETS; k++)
        if (u->klight[k]) cairo_surface_destroy(u->klight[k]);
    free(u->bundle);
    if (u->pixs) { cairo_surface_destroy(u->pixs); u->pixs = NULL; }
}

#ifndef OTR_GUI_CORE
static void cleanup(LV2UI_Handle h)
{
    UI* u = (UI*)h;
    if (!u) return;
    ui_free_common(u);
    if (u->pix)  XFreePixmap(u->dpy, u->pix);
    if (u->surf) cairo_surface_destroy(u->surf);
    if (u->dpy)  XCloseDisplay(u->dpy);
    free(u);
}
#endif

static void on_scope_frame(UI* u, const LV2_Atom_Object* o)
{
    if (u->uivals[1] > 0.5f) return;                    /* held */
    const LV2_Atom *pk=NULL,*rm=NULL,*fs=NULL,*dc=NULL,*dv=NULL;
    lv2_atom_object_get(o, u->uris.peak,&pk, u->uris.rms,&rm, u->uris.fs,&fs,
                        u->uris.dec,&dc, u->uris.data,&dv, 0);
    if (pk && pk->type == u->uris.Float) u->peak = ((const LV2_Atom_Float*)pk)->body;
    if (rm && rm->type == u->uris.Float) u->rms  = ((const LV2_Atom_Float*)rm)->body;
    if (fs && fs->type == u->uris.Float) u->fs   = ((const LV2_Atom_Float*)fs)->body;
    if (dc && dc->type == u->uris.Int)   u->dec  = ((const LV2_Atom_Int*)dc)->body;
    if (!dv || dv->type != u->uris.Vector) return;
    const LV2_Atom_Vector* v = (const LV2_Atom_Vector*)dv;
    if (v->body.child_type != u->uris.Float || v->body.child_size != sizeof(float)) return;
    if ((v->atom.size - sizeof(LV2_Atom_Vector_Body)) / sizeof(float) < SCOPE_N) return;
    memcpy(u->trace, (const float*)(v + 1), SCOPE_N * sizeof(float));
    u->have_trace = 1;
    /* The scope panel is PANEL_OFF -- not drawn, not hit-tested. Marking the
       UI for a full re-render on every incoming frame meant a 4-60 ms repaint
       25 times a second for something invisible. Measured in situ: of 2850
       full re-renders, 2866 were triggered here and only 13 by actual
       parameter changes. Store the trace (the plumbing stays intact) but do
       not repaint; if the panel is ever re-enabled, restore the redraw here. */
    if (SCOPE_PANEL_ON) { u->redraw = 1; }
}

static void port_event(LV2UI_Handle h, uint32_t port, uint32_t size,
                       uint32_t format, const void* buffer)
{
    UI* u = (UI*)h;
    if (format == u->uris.eventTransfer) {
        const LV2_Atom* a = (const LV2_Atom*)buffer;
        if (a->type == u->uris.Object) {
            const LV2_Atom_Object* o = (const LV2_Atom_Object*)a;
            if (o->body.otype == u->uris.frame) on_scope_frame(u, o);
        }
        return;
    }
    if (format != 0 || size != sizeof(float) || port >= N_PORTS) return;
    const float v = *(const float*)buffer;
    if (u->vals[port] == v) return;

    /* The core-flux meter is an OUTPUT port: the host pushes a new value every
       processing block -- 187 a second at 48k/256. Marking the UI dirty on
       each one made the window repaint continuously at the host's idle rate
       forever, where before the meter existed it repainted only when
       something was touched. A repaint is the whole 1180x556 surface: the
       tolex weave alone is ~350 full-width strokes, plus every knob, panel and
       label. That is real CPU on the UI thread for a picture nobody can see
       change.
       The meter is 66 px over a 130% range, so anything finer than ~2% moves
       no pixel. Quantise to that and repaint only when the bar would actually
       differ. */
    if (port == 41) {
        const int qn = (int)(v / 2.0f), qo = (int)(u->vals[port] / 2.0f);
        u->vals[port] = v;
        if (qn != qo) u->meter_dirty = 1;   /* NOT u->dirty: bar only */
        return;
    }

    /* Solver non-convergences per second. An OUTPUT port like the flux meter,
       so it lands here every block and must obey the same rule: store it and
       do NOT mark the window dirty. Falling through would hit the `else
       u->redraw = 1` below -- no Ctl maps to this port -- and repaint the
       whole panel once a block, which is exactly the bug the meter comment
       above describes. It is rendered on the next repaint that happens for
       some other reason, which is soon enough for a health counter. */
    if (port == (uint32_t)P_SOLVER_NC_UI) { u->vals[port] = v; return; }
    /* The level meters move constantly whenever there is signal. Repainting
       the window for them would undo the whole point of the meter_dirty
       path, so they take the same cheap route the flux meter already used. */
    if (port == (uint32_t)P_IN_PEAK_UI || port == (uint32_t)P_OUT_PEAK_UI) {
        if (u->vals[port] != v) { u->vals[port] = v; u->meter_dirty = 1; }
        return;
    }

    u->vals[port] = v;
    if (u->edit >= 0 && CTLS[u->edit].port == (int)port) return;
    /* One parameter moved: repaint that control, not the window. A knob turned
       while playing used to cost a full 14-27 ms re-render. */
    int only = -1;
    for (int k = 0; k < NCTLS; k++)
        if (CTLS[k].port == (int)port && ctl_visible(u, k)) {
            if (only >= 0) { only = -2; break; }   /* shown twice: bail out */
            only = k;
        }
    if (port == (uint32_t)P_STACK_TYPE_UI) u->redraw = 1;   /* dims MID/BOOST */
    else if (port == 32)                   u->redraw = 1;   /* + pilot lamp   */
    else if (only >= 0) { u->part_id = only; u->part_dirty = 1; }
    else                { u->redraw = 1; }
}

/* The pilot lamp is a secret button: clicking it cycles the covering.
   Deliberately unadvertised and with no hover affordance -- it is a jewel on
   an amp panel, not a control, and it reads wrong the moment it looks
   clickable. It writes no port and changes no sound. */
/* ---- the standalone's audio-settings gear ----------------------------
   In the covering above the green panel, its centre over the panel's right
   edge less its own radius, so it lines up with the chassis below it. Only
   drawn when the standalone passed OtrStandaloneSettings. */
#define GEAR_R  13.0
#define GEAR_X  (GP_X + GP_W - GEAR_R - 2.0)
#define GEAR_Y  (FRY / 2.0)

static void draw_gear(cairo_t* cr, int hover)
{
    const double cx = GEAR_X, cy = GEAR_Y;
    /* a dark disc, so it reads on every covering */
    cairo_arc(cr, cx, cy, GEAR_R, 0, 2 * M_PI);
    cairo_set_source_rgba(cr, 0.10, 0.12, 0.11, hover ? 0.95 : 0.82);
    cairo_fill(cr);
    /* eight teeth and a hub */
    const double ro = GEAR_R * 0.70, ri = GEAR_R * 0.50, rh = GEAR_R * 0.22;
    cairo_new_path(cr);
    for (int k = 0; k < 16; k++) {
        const double a0 = (k - 0.5) * M_PI / 8.0, a1 = (k + 0.5) * M_PI / 8.0;
        const double r = (k % 2) ? ri : ro;
        cairo_arc(cr, cx, cy, r, a0, a1);
    }
    cairo_close_path(cr);
    cairo_new_sub_path(cr);
    cairo_arc_negative(cr, cx, cy, rh, 2 * M_PI, 0);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_set_source_rgb(cr, 0.91, 0.89, 0.84);
    cairo_fill(cr);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
    /* its name, to the left, in the covering's own ink */
    cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 10.5);
    cairo_text_extents_t te;
    cairo_text_extents(cr, "AUDIO", &te);
    cairo_set_source_rgba(cr, 0.10, 0.12, 0.11, hover ? 0.95 : 0.70);
    cairo_move_to(cr, cx - GEAR_R - 8.0 - te.x_advance, cy + te.height / 2.0);
    cairo_show_text(cr, "AUDIO");
}

static int gear_hit(const UI* u, int mx, int my)
{
    if (!u->settings || !u->settings->open) return 0;
    /* the disc and its label are one target */
    return my >= GEAR_Y - GEAR_R - 2 && my <= GEAR_Y + GEAR_R + 2 &&
           mx >= GEAR_X - GEAR_R - 56 && mx <= GEAR_X + GEAR_R + 2;
}

static int lamp_hit(int mx, int my)
{
    const double dx = mx - LAMP_X, dy = my - LAMP_Y;
    return dx * dx + dy * dy <= LAMP_R * LAMP_R;
}

/* Coordinates in pixels from the top left, `button` 1/3 with 4/5 for wheel as
   X11 numbers them, `shift` already resolved, `when` a millisecond clock for
   double-click timing. No event struct, so Cocoa can call it too. */
static void on_press(UI* u, int x, int y, unsigned button, int shift,
                     unsigned long when)
{
    if (button == 1 && gear_hit(u, x, y)) {
        u->settings->open(u->settings->handle);
        return;
    }
    {   /* preset strap -- see BANK_DBL_S. Click: select (recall), after
           BANK_DBL_S. Double-click: arm, LED flashing orange. Click while
           orange: store the current settings, LED flashing green. Three
           deliberate clicks, so a stray one never overwrites a bank.
           Shift+Click stores at once; right-click clears. */
        const int ps = preset_hit(x, y);
        if (ps >= 0) {
            const double now = otr_now_s();
            if (button == 3) {
                preset_clear(u, ps);
                u->arm_slot = u->pend_slot = u->ok_slot = -1;
            } else if (button == 1) {
                if (shift || (u->arm_slot == ps && now - u->arm_t0 < BANK_ARM_S)) {
                    /* the confirming click (or Shift): store what is playing */
                    preset_store(u, ps);
                    u->arm_slot = u->pend_slot = -1;
                    u->ok_slot = ps; u->ok_t0 = now; u->ok_phase = 0;
                } else if (u->pend_slot == ps && now - u->pend_t0 < BANK_DBL_S) {
                    /* double-click: arm. The pending select is dropped, so
                       the bank was never recalled over the current sound. */
                    u->pend_slot = -1;
                    u->arm_slot = ps; u->arm_t0 = now; u->arm_phase = 0;
                    u->ok_slot = -1;
                } else {
                    /* first click: becomes a select unless a second follows */
                    u->pend_slot = ps; u->pend_t0 = now;
                    u->arm_slot = -1; u->ok_slot = -1;
                }
                u->redraw = 1;
            }
            return;
        }
    }
    if (button == 1 && lamp_hit(x, y)) {
        /* The jewel cycles the FINISH now -- cabinet and facing together.
           It used to cycle the painted covering, which the cabinet artwork
           has replaced. */
        u->tolex_i = (u->tolex_i + 1) % OTR_NTHEME;
        /* tolex_cached is keyed on the choice, so the background rebuilds
           itself on the next draw; the whole window has to repaint because
           every panel sits on top of it. */
        u->redraw = 1;
        return;
    }
    int part = HIT_NONE;
    const int i = hit(u, x, y, &part);
    /* Without this the window keeps edit state but never receives another
       keystroke once the host has taken focus away, which looks like a hang.
       A Cocoa host manages first responder itself, so there is nothing to do
       in core mode. */
#ifndef OTR_GUI_CORE
    take_focus(u);
#endif

    if (i < 0) {
        const int tb = tab_hit(x, y);
        if (button == 1 && tb) {
            edit_commit(u); toggle_components(u, tb); return;
        }
        /* cab room: the segmented cab/mic selectors, and the microphone
           itself, which is dragged rather than typed */
        if (button == 1) {
            const int s = cb_sel_hit(x, y);
            if (s >= 0) {
                edit_commit(u);
                write_port(u, s >= 20 ? 98 : s >= 10 ? 68 : 67,
                           (float)(s >= 20 ? s - 20 : s >= 10 ? s - 10 : s));
                u->redraw = 1;
                return;
            }
            {
                const int mh = cb_mic_hit(u, x, y);
                if (mh) { edit_commit(u); u->mic_drag = mh; u->redraw = 1; return; }
            }
        }
        const int mk = mode_hit(x, y);
        if (mk >= 0 && button == 1) { edit_commit(u); apply_voicing(u, mk); return; }
        if (button == 1 && bass_hit(x, y)) {
            edit_commit(u);
            const float v = u->vals[P_BASS_BOOST_UI] > 0.5f ? 0.0f : 1.0f;
            u->vals[P_BASS_BOOST_UI] = v;
            write_port(u, P_BASS_BOOST_UI, v);
            u->redraw = 1;
            return;
        }
        if (button == 1 && nfb_hit(x, y)) {
            edit_commit(u);
            const float v = u->vals[P_AMP_NFB_UI] > 0.001f ? 0.0f : NFB_ON_VALUE;
            u->vals[P_AMP_NFB_UI] = v;
            write_port(u, P_AMP_NFB_UI, v);
            u->redraw = 1;
            return;
        }
        if (button == 1 && pwr_hit(x, y)) {
            edit_commit(u);
            const float v = u->vals[P_AMP_TRI_UI] > 0.5f ? 0.0f : 1.0f;
            u->vals[P_AMP_TRI_UI] = v;
            write_port(u, P_AMP_TRI_UI, v);
            u->redraw = 1;
            return;
        }
        if (u->edit >= 0) edit_commit(u);
        return;
    }
    const Ctl* c = &CTLS[i];

    if (button == 4 || button == 5) {
        if (!IS_NUM(c->kind)) return;
        step_by(u, i, button == 4 ? 1 : -1, shift);
        u->sel = i; return;
    }
    if (button == 3) {
        if (u->edit >= 0) edit_commit(u);
        setv(u, c, c->def); u->sel = i; return;
    }
    if (button != 1) return;

    if (c->kind == K_KNOB || c->kind == K_TRIM) {
        const int dbl = (u->last_click_i == i && when > u->last_click_t &&
                         when - u->last_click_t < 400);
        u->last_click_i = i; u->last_click_t = when;
        u->sel = i;
        if (dbl) { edit_start(u, i); return; }
        if (u->edit >= 0) edit_commit(u);
        u->drag = i; u->drag_v0 = getv(u, c); u->drag_y = y;
        u->drag_moved = 0;
        u->redraw = 1;
        return;
    }

    if (c->kind == K_TOGGLE || IS_BAT(c->kind)) {
        if (u->edit >= 0) edit_commit(u);
        setv(u, c, getv(u, c) > 0.5f ? 0.0f : 1.0f); u->sel = i; return;
    }
    if (part == HIT_MINUS || part == HIT_PLUS) {
        if (u->edit >= 0 && u->edit != i) edit_commit(u);
        const int dir = (part == HIT_PLUS) ? 1 : -1;
        step_by(u, i, dir, shift);
        repeat_start(u, i, dir, shift);
        u->sel = i; return;
    }
    if (u->edit >= 0 && u->edit != i) edit_commit(u);
    edit_start(u, i);
}

/* Pointer release. Lifted out of the X11 event switch so Cocoa can call it. */
static void on_release(UI* u)
{
    u->rep_i = -1;              /* stop auto-repeat on any button release */
    if (u->mic_drag) { u->mic_drag = 0; u->redraw = 1; }
    if (u->drag >= 0) {
        /* A drag is not half of a double-click. Without this, letting go of a
           knob and grabbing it again inside the double-click window opens the
           text editor instead of dragging. */
        if (u->drag_moved) u->last_click_i = -1;
        u->drag = -1; u->redraw = 1;
    }
}

/* Pointer motion: hover, knob drags and the microphone. `shift` is the fine
   drag modifier, already resolved by the caller. */
static void on_motion(UI* u, int x, int y, int shift)
{

            /* Dragging the microphone writes two ports at once, which is
               the entire point of placing it on a floor plane rather than
               giving it two number boxes. */
            if (u->mic_drag) {
                double a, d;
                cb_unproject((int)(u->vals[67] + 0.5f),
                             x, y, &a, &d);
                if (d < 0.005) d = 0.005;
                if (d > 3.0)   d = 3.0;
                if (a < -0.20) a = -0.20;
                if (a >  0.20) a =  0.20;
                const int pd = (u->mic_drag == 2) ? 96 : 69;
                const int pa = (u->mic_drag == 2) ? 97 : 70;
                write_port(u, pd, (float)(d * 100.0));
                write_port(u, pa, (float)(a * 100.0));
                u->redraw = 1;
                return;
            }
            u->hover_mx = x; u->hover_my = y;
            {
                /* Repaint on a CHANGE of segment hover, not on every motion
                   event. Unconditional redraw here meant a full panel
                   re-render -- curve included -- for every pixel the mouse
                   moved across the plugin. */
                const int sh = cb_sel_hit(x, y);
                if (sh != u->sel_hover) { u->sel_hover = sh; u->redraw = 1; }
            }
            if (u->drag >= 0) {
                const Ctl* c = &CTLS[u->drag];
                if (abs(y - u->drag_y) > 2) u->drag_moved = 1;
                /* full travel over 200 px, finer with Shift held */
                const double span = (c->hi - c->lo)
                                  * (shift ? 0.2 : 1.0);
                setv(u, c, u->drag_v0 + (float)((u->drag_y - y) * span / 200.0));
                return;
            }
            int part = HIT_NONE;
            const int hv = hit(u, x, y, &part);
            const int mk = mode_hit(x, y);
            const int tb = tab_hit(x, y);
            const int ps = preset_hit(x, y);
            if (hv != u->hover || part != u->hover_part || mk != u->mode_hover
                || tb != u->tab_hover || ps != u->slot_hover) {
                const int pw = pwr_hit(x, y);
                const int fh = nfb_hit(x, y);
                const int bh = bass_hit(x, y);
                const int only_field = (mk == u->mode_hover &&
                                        pw == u->pwr_hover &&
                                        fh == u->nfb_hover &&
                                        bh == u->bass_hover &&
                                        tb == u->tab_hover &&
                                        ps == u->slot_hover &&
                                        part == u->hover_part);
                u->slot_hover = ps; u->pwr_hover = pw; u->nfb_hover = fh;
                u->bass_hover = bh;
                if (only_field) { u->hover_from = u->hover; u->hover_to = hv; }
                u->hover = hv; u->hover_part = part; u->mode_hover = mk;
                u->tab_hover = tb;
                if (only_field) {
                    /* Knobs no longer draw differently when hovered, so
                       dragging the pointer across a row of them would have
                       scheduled a partial repaint per knob for no visible
                       change. Only mark dirty if one of the two fields
                       actually has hover feedback. */
                    if (hover_shows(u->hover_from) || hover_shows(u->hover_to))
                        u->hover_dirty = 1;
                } else u->redraw = 1;
            }
            return;
}

#ifndef OTR_GUI_CORE
static int ui_idle(LV2UI_Handle h)
{
    UI* u = (UI*)h;
    if (!u || !u->dpy) return 0;
    /* Before the events, so a hold that spans several idle calls keeps
       stepping even when nothing else is happening. */
    repeat_tick(u);
    while (XPending(u->dpy)) {
        XEvent e; XNextEvent(u->dpy, &e);
        switch (e.type) {
        case Expose: u->dirty = 1; break;
        case ConfigureNotify:
            /* Track the container, but do NOT resize the backbuffer to it.
               The UI draws a fixed WIN_W x win_h(); a backbuffer larger than
               that has undrawn regions, and reallocating a pixmap on every
               ConfigureNotify churned one per frame through a drag-resize. */
            u->ww = e.xconfigure.width; u->wh = e.xconfigure.height;
            cairo_xlib_surface_set_size(u->surf, u->ww, u->wh);
            make_backbuf(u, WIN_W, win_h(u));
            u->redraw = 1; break;
        case ButtonPress:
            on_press(u, e.xbutton.x, e.xbutton.y, e.xbutton.button,
                     (e.xbutton.state & ShiftMask) != 0,
                     (unsigned long)e.xbutton.time);
            break;
        case ButtonRelease: on_release(u); break;
        case MotionNotify:
            on_motion(u, e.xmotion.x, e.xmotion.y,
                      (e.xmotion.state & ShiftMask) != 0);
            break;
        case LeaveNotify:
            if (u->hover != -1 || u->mode_hover != -1 || u->tab_hover
                || u->pwr_hover || u->nfb_hover || u->bass_hover) {
                u->hover = -1; u->mode_hover = -1; u->tab_hover = 0;
                u->pwr_hover = 0; u->nfb_hover = 0; u->bass_hover = 0;
                u->redraw = 1;
            }
            break;
        case FocusOut:
            /* close the editor rather than leaving a field lit that cannot
               receive the keystrokes to finish it */
            if (u->edit >= 0) { u->edit = -1; u->redraw = 1; }
            break;
        case KeyPress: {
            /* KeySyms are an X11 type, so they are translated here rather than
               inside the editor, which now speaks the portable code set. */
            char b[32]; KeySym ks = 0;
            const int n = XLookupString(&e.xkey, b, sizeof b - 1, &ks, NULL);
            int k = OTRK_NONE;
            if      (ks == XK_Up)        k = OTRK_UP;
            else if (ks == XK_Down)      k = OTRK_DOWN;
            else if (ks == XK_Return ||
                     ks == XK_KP_Enter)  k = OTRK_RETURN;
            else if (ks == XK_Escape)    k = OTRK_ESCAPE;
            else if (ks == XK_Tab)       k = OTRK_TAB;
            else if (ks == XK_ISO_Left_Tab) k = OTRK_BACKTAB;
            else if (ks == XK_BackSpace) k = OTRK_BACKSPACE;
            edit_key(u, b, n, k, (e.xkey.state & ShiftMask) != 0);
            break;
        }
        default: break;
        }
    }
    /* `now` is still needed: it is what caps the meter at 30 Hz below. */
    {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        const double now = ts.tv_sec + 1e-9 * ts.tv_nsec;

        if (u->redraw) {
            draw(u); u->redraw = 0; u->dirty = 0; u->meter_dirty = 0;
            XFlush(u->dpy);
        } else if (u->hover_dirty) {
            const int ids[2] = { u->hover_from, u->hover_to };
            draw_partial(u, ids, 2); u->hover_dirty = 0; XFlush(u->dpy);
        } else if (u->part_dirty) {
            draw_partial(u, &u->part_id, 1); u->part_dirty = 0; XFlush(u->dpy);
        } else if (u->dirty) {
            blit_only(u); u->dirty = 0; XFlush(u->dpy);
        } else if (u->meter_dirty) {
            /* hard cap at 30 Hz: above that the bar cannot be read anyway */
            if (now - u->idle_last_meter >= 1.0 / 30.0) {
                draw_meter(u); u->meter_dirty = 0;
                u->idle_last_meter = now; XFlush(u->dpy);
            }
        }
    }
    return 0;
}

static const LV2UI_Idle_Interface idle_iface = { ui_idle };
static const void* ui_extension_data(const char* uri)
{ return !strcmp(uri, LV2_UI__idleInterface) ? &idle_iface : NULL; }

static const LV2UI_Descriptor ui_descriptor = {
    OTR_UI_URI, instantiate, cleanup, port_event, ui_extension_data
};

LV2_SYMBOL_EXPORT
const LV2UI_Descriptor* lv2ui_descriptor(uint32_t index)
{ return index == 0 ? &ui_descriptor : NULL; }
#endif  /* !OTR_GUI_CORE */


/* ==== OTR_GUI_CORE ===================================================
 *
 * The same panel with no window system under it. Compiled from this very file
 * rather than a copy, so there is exactly one implementation of the drawing,
 * the hit testing, the editor and the repaint budget -- two copies would drift
 * and the platforms would slowly stop looking alike.
 *
 * The shell above owns an X11 window; here the caller owns whatever it likes
 * and receives finished pixels through otr_core_draw().
 */
#ifdef OTR_GUI_CORE

#include "otr_gui_core.h"

struct OtrCore {
    UI              u;
    OtrCoreParamFn  on_param;
    void*           userdata;
};

/* write_port() calls u->write, which is an LV2 function pointer -- a portable
   typedef, no X11 and no LV2 host anywhere near it. Rather than special-case
   every call site, the core installs this trampoline and the panel keeps
   writing ports exactly as it always has. */
static void core_write(LV2UI_Controller c, uint32_t port, uint32_t size,
                       uint32_t protocol, const void* buffer)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (!core || !core->on_param || protocol != 0 || size != sizeof(float)) return;
    core->on_param(core->userdata, port, *(const float*)buffer);
}

OtrCore* otr_core_create(const char* bundle, OtrCoreParamFn on_param,
                         void* userdata)
{
    struct OtrCore* core = (struct OtrCore*)calloc(1, sizeof *core);
    if (!core) return NULL;
    core->on_param = on_param;
    core->userdata = userdata;

    UI* u = &core->u;
    /* The same field initialisation the LV2 instantiate() does, and for the
       same reasons -- -1 is "nothing hovered/selected", not zero, because 0 is
       a valid control index. */
    u->write = core_write;
    u->controller = (LV2UI_Controller)core;
    u->hover = -1; u->sel = -1; u->edit = -1; u->mode_hover = -1;
    u->drag = -1; u->last_click_i = -1; u->rep_i = -1;
    u->sel_hover = -1; u->slot_hover = -1; u->slot_active = -1; u->arm_slot = -1;
    u->pend_slot = -1; u->ok_slot = -1;
    ui_seed_defaults(u);        /* same defaults the LV2 path seeds */
    skin_load(&u->skin, bundle ? bundle : ".");
    presets_load(u);

    /* port_event() decides "is this an atom?" with `format == uris.eventTransfer`,
       and an unmapped URID is 0 -- which is exactly the format code a CONTROL
       port uses. Under LV2 instantiate() maps the URIDs so they never collide;
       here nothing is mapped, so without this every control value would take
       the atom branch and return, and the panel would draw with every knob at
       zero. It did, until this line. There are no atoms in core mode, so a
       value nothing can ever send is the right sentinel. */
    u->uris.eventTransfer = 0xFFFFFFFFu;

    u->depth = 24;
    u->ww = WIN_W; u->wh = WIN_H_ONLY;
    u->scale = 1.0;             /* the view raises this before the first draw */
    make_backbuf(u, WIN_W, win_h(u));
    u->surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                         ui_px(ui_scale(u), WIN_W),
                                         ui_px(ui_scale(u), WIN_H_ONLY));
    if (!u->pixs || cairo_surface_status(u->surf) != CAIRO_STATUS_SUCCESS) {
        otr_core_destroy((OtrCore*)core);
        return NULL;
    }
    u->redraw = 1;
    return (OtrCore*)core;
}

void otr_core_destroy(OtrCore* c)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (!core) return;
    ui_free_common(&core->u);
    if (core->u.surf) cairo_surface_destroy(core->u.surf);
    free(core);
}

/* Choose the finish -- cabinet and facing together. Preview/testing entry
   point; in the plugin the jewel cycles it. */
void otr_core_set_theme(OtrCore* c, int t)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (!core) return;
    core->u.tolex_i = (t % OTR_NTHEME + OTR_NTHEME) % OTR_NTHEME;
    core->u.redraw = 1;
}

void otr_core_size(OtrCore* c, uint32_t* w, uint32_t* h)
{
    (void)c;
    *w = (uint32_t)WIN_W;
    *h = (uint32_t)WIN_H_ONLY;
}

void otr_core_pixel_size(OtrCore* c, uint32_t* w, uint32_t* h)
{
    struct OtrCore* core = (struct OtrCore*)c;
    const double S = core ? ui_scale(&core->u) : 1.0;
    *w = (uint32_t)ui_px(S, WIN_W);
    *h = (uint32_t)ui_px(S, WIN_H_ONLY);
}

double otr_core_scale(OtrCore* c)
{
    struct OtrCore* core = (struct OtrCore*)c;
    return core ? ui_scale(&core->u) : 1.0;
}

void otr_core_set_scale(OtrCore* c, double s)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (!core) return;
    if (!(s > 0.0) || s > 8.0) return;        /* also rejects NaN */
    UI* u = &core->u;
    if (fabs(s - ui_scale(u)) < 1e-9) return;

    u->scale = s;

    /* EVERY cached surface, because none of them is keyed on the scale and a
       survivor would be blitted at the wrong size -- silently, since ui_src
       would still line it up against the new CTM. Dropping the lot is also
       correct rather than merely safe: they are all pure functions of the
       panel state, so they simply rebuild on the next frame.
       The knob caches go through kcache_d, which keys on pixel diameter and
       would otherwise keep bodies rendered for the old one. */
    if (u->bg)      { cairo_surface_destroy(u->bg);      u->bg = NULL; }
    u->bg_h = -1; u->bg_tolex = -1;
    if (u->room_bg) { cairo_surface_destroy(u->room_bg); u->room_bg = NULL; }
    u->room_cab = -1;
    for (int k = 0; k < 2; k++)
        if (u->mic_layer[k]) { cairo_surface_destroy(u->mic_layer[k]); u->mic_layer[k] = NULL; }
    if (u->crv_bg)  { cairo_surface_destroy(u->crv_bg);  u->crv_bg = NULL; }
    if (u->crv_grid) { cairo_surface_destroy(u->crv_grid); u->crv_grid = NULL; }
    for (unsigned k = 0; k < sizeof u->kbody / sizeof u->kbody[0]; k++)
        if (u->kbody[k]) { cairo_surface_destroy(u->kbody[k]); u->kbody[k] = NULL; }
    for (unsigned k = 0; k < KN_BUCKETS; k++)
        if (u->klight[k]) { cairo_surface_destroy(u->klight[k]); u->klight[k] = NULL; }
    u->kcache_d = -1;

    /* The two output buffers are sized in device pixels, so they have to be
       reallocated outright. make_backbuf keys on the LOGICAL size, which has
       not changed, so it has to be forced. */
    if (u->pixs) { cairo_surface_destroy(u->pixs); u->pixs = NULL; }
    u->bw = u->bh = -1;
    make_backbuf(u, WIN_W, win_h(u));
    if (u->surf) cairo_surface_destroy(u->surf);
    u->surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                         ui_px(s, WIN_W),
                                         ui_px(s, WIN_H_ONLY));
    u->redraw = 1;
}

void otr_core_set_value(OtrCore* c, uint32_t port, float value)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (!core) return;
    /* Straight into the panel's own port_event, so the meter ballistics, the
       30 Hz cap and the "store but do not repaint" rules all behave exactly as
       they do under a real LV2 host. */
    port_event((LV2UI_Handle)&core->u, port, sizeof(float), 0, &value);
}

int otr_core_dirty(OtrCore* c)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (!core) return 0;
    const UI* u = &core->u;
    return u->redraw || u->dirty || u->hover_dirty || u->part_dirty
        || u->meter_dirty;
}

void otr_core_draw(OtrCore* c, cairo_t* cr)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (!core || !cr) return;
    UI* u = &core->u;

    /* The identical repaint dispatch the X11 idle loop runs, minus XFlush.
       Keeping the ladder rather than always calling draw() is the whole point:
       a full re-render on every frame is what the partial paths exist to
       avoid, and it has been mistaken for a DSP fault before. */
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const double now = ts.tv_sec + 1e-9 * ts.tv_nsec;

    if (u->redraw) {
        draw(u); u->redraw = 0; u->dirty = 0; u->meter_dirty = 0;
    } else if (u->hover_dirty) {
        const int ids[2] = { u->hover_from, u->hover_to };
        draw_partial(u, ids, 2); u->hover_dirty = 0;
    } else if (u->part_dirty) {
        draw_partial(u, &u->part_id, 1); u->part_dirty = 0;
    } else if (u->dirty) {
        blit_only(u); u->dirty = 0;
    } else if (u->meter_dirty) {
        if (now - u->idle_last_meter >= 1.0 / 30.0) {
            draw_meter(u); u->meter_dirty = 0; u->idle_last_meter = now;
        }
    }

    cairo_surface_flush(u->surf);
    cairo_save(cr);
    cairo_set_source_surface(cr, u->surf, 0, 0);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_restore(cr);
}

void otr_core_mouse_down(OtrCore* c, double x, double y, int button, int clicks,
                         int shift)
{
    struct OtrCore* core = (struct OtrCore*)c;
    (void)clicks;
    if (!core) return;
    /* Double-click detection is done inside on_press from the timestamp, the
       same way it is under X11, so the platform's own click count is ignored
       deliberately -- two mechanisms would disagree at the boundary. */
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const unsigned long ms =
        (unsigned long)(ts.tv_sec * 1000ull + ts.tv_nsec / 1000000ull);
    on_press(&core->u, (int)x, (int)y, (unsigned)button, shift != 0, ms);
}

void otr_core_mouse_up(OtrCore* c, double x, double y, int button)
{
    struct OtrCore* core = (struct OtrCore*)c;
    (void)x; (void)y; (void)button;
    if (core) on_release(&core->u);
}

void otr_core_mouse_move(OtrCore* c, double x, double y, int buttons_held,
                         int shift)
{
    struct OtrCore* core = (struct OtrCore*)c;
    (void)buttons_held;
    if (core) on_motion(&core->u, (int)x, (int)y, shift != 0);
}

void otr_core_scroll(OtrCore* c, double x, double y, double dx, double dy)
{
    struct OtrCore* core = (struct OtrCore*)c;
    (void)dx;
    if (!core || dy == 0.0) return;
    /* X11 delivers the wheel as buttons 4 and 5, and on_press already knows
       that, so the core speaks the same dialect rather than growing a second
       path through the same logic. */
    on_press(&core->u, (int)x, (int)y, dy > 0.0 ? 4u : 5u, 0, 0);
}

void otr_core_tick(OtrCore* c)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (core) repeat_tick(&core->u);
}

void otr_core_key(OtrCore* c, const char* utf8, int keycode, int shift)
{
    struct OtrCore* core = (struct OtrCore*)c;
    if (!core) return;
    edit_key(&core->u, utf8 ? utf8 : "", utf8 ? (int)strlen(utf8) : 0,
             keycode, shift);
}

#endif  /* OTR_GUI_CORE */
