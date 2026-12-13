/* wmove_plugin.h -- the WindowsMove plugin contract.
 *
 * This file is C, on purpose: a plugin is a DLL built by someone else, possibly
 * with another language or another compiler, and it must not have to understand
 * std::wstring, std::vector or anything else that changes shape between
 * releases. Everything here is plain data and function pointers.
 *
 * The kernel's promise is narrow and honest:
 *
 *   1. A plugin is declared by the chart (`#plugin name(version)`), and only
 *      declared plugins are loaded.
 *   2. Whatever a plugin bakes is carried into the .wmb as ordinary data --
 *      path commands and numbers -- and plays back without the plugin present.
 *   3. Nothing a plugin cannot express is guessed at or silently dropped.
 *   4. A plugin may extend the .wmb with bytes of its own (`emit_chunk`), but
 *      then it owes the reading side (`read_chunk`): a file whose chunks nobody
 *      understands is refused at load, never played with the plugin's part
 *      missing.
 *
 * The other side of that bargain: the plugin owns its own completeness. If a
 * plugin's feature is richer than the kernel's generic vocabulary, the plugin
 * has to reduce it to that vocabulary itself (bake it), and say so when it
 * cannot. `expand` is therefore mandatory for every entry; `render` is only a
 * hook for the program-mode drawing path and never a substitute for baking.
 *
 * One thing the kernel does hand over is its reading of a literal: `WmUnits` in
 * `WmRequest` converts `0.5s`, `4bt`, `120px` and `120pt` into the chart's own
 * numbers, so a plugin verb can speak the same units as the rest of the
 * language without copying `Units`, `BPM` and `CoordUnits` into itself. That is
 * a service, not a leak: the plugin still cannot see the values behind it.
 *
 * Precision is not part of the bargain. Sample spacing belongs to the kernel
 * alone (4 ms is the convention; a chart may trade smoothness for size). A
 * plugin emits geometry, text or bytes -- never samples and never a step size.
 * If a plugin hands over a curve, the kernel is what turns it into rows, so one
 * curve cannot play at two precisions depending on who produced it.
 *
 * Four things a plugin may add to the language, and how each one is delivered
 * as ordinary data:
 *
 *   - a new object   -- WM_ENTRY_STATEMENT: the plugin's statement expands into
 *                       statements the kernel already has (createShape,
 *                       createObject, animateParameter, ...), so an object the
 *                       kernel has never heard of becomes one it can draw.
 *   - a new syntax   -- the same channel. A verb nobody in the kernel knows is
 *                       looked up in the active plugins and, if found, replaced
 *                       by the text the plugin writes. The kernel never learns
 *                       the verb; it only ever sees the expansion.
 *   - a new motion   -- WM_ENTRY_TRACK: numbers written straight into one of the
 *                       kernel's motion channels (`emit_motion`): a trajectory
 *                       (`WM_MOTION_POSITION`) or a size ramp
 *                       (`WM_MOTION_SIZE`). This is for motion the kernel's own
 *                       verbs cannot spell without changing its shape -- a
 *                       Bezier through more than two points. The plugin writes
 *                       the numbers; the kernel writes the table, so units, the
 *                       reference window and transform blocks are resolved here
 *                       and not twice.
 *   - a new function -- WM_ENTRY_FUNCTION: a progress curve, `double f(u)`,
 *                       where `u` is 0..1 and the result may leave 0..1 on
 *                       purpose (back and elastic overshoot). This is how easing
 *                       reaches the language: the kernel itself knows exactly
 *                       one curve, linear, and `tangent(mod: …)` asks the active
 *                       plugins for anything else. The kernel is what turns the
 *                       curve into rows while the chart is compiled, so a .wmb
 *                       carries the samples and never the curve -- table mode
 *                       plays without the plugin, and one curve cannot play at
 *                       two precisions.
 *
 * The remaining three kinds -- style, template, render -- are still refused at
 * load rather than installed and ignored, each with its reason: this kernel
 * cannot dispatch them, so the promise would be empty.
 *
 * The playback side has its own kind, WM_ENTRY_HANDLER: the compile side turns
 * the entry's declared events into rows of the file's handler table, and the
 * handler is called when the playhead reaches them. That is the only channel where
 * a plugin still runs *after* the chart has been compiled -- everything else is
 * baked into numbers, text or bytes and plays without the plugin. Because of that,
 * a handler owes the kernel more: it declares the event numbers and verbs it
 * answers (`events`), it must be able to rebuild its state when the player seeks
 * backwards, and its failures are reported at playback (`RUN3xxx`), not at parse
 * time.
 *
 * WM_ENTRY_METHOD is the other playback-side kind, one step further out: a
 * handler answers one event at one moment, a method *is* the way an event is
 * carried out, frame by frame across its span. The kernel's own four ways stay
 * where they are; a method adds a fifth for the charts that need one, and the
 * file records which plugin owns each number.
 */

#ifndef WMOVE_PLUGIN_H
#define WMOVE_PLUGIN_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped whenever the structs below change shape. A plugin built against a
 * different number is refused at load time rather than called into.
 *
 * 6 -- `WmRequest::units`, `WmError::code` (and, on the playback side, the
 *      handler table described in docs/WMB-EVENTS.md).
 * 7 -- `WmSink::emit_move` becomes `WmSink::emit_motion`: one entry writes
 *      several kinds of motion, and the channel says which.
 * 8 -- `WM_ENTRY_HANDLER` exists, so `WmEntry` grows `handler` / `verbs` /
 *      `verbCount`, and the playback-side structs (`WmEvent`, `WmClock`,
 *      `WmOut`) appear. A plugin built for 7 still has the same layout up to
 *      `curve`, but the entry table itself is read by index, so the number moves
 *      anyway.
 * 9 -- `verbs` becomes `events` / `eventCount` of `WmEventDecl`, so a handler can
 *      state how each event behaves on a seek as well as its verb. (Same day:
 *      the number briefly lived in the declaration and was taken back -- see 10.)
 * 10 -- `WmEventDecl` loses `opcode`. Numbers are the compiler's to hand out
 *      while it preprocesses a chart, and the file's to remember; a plugin that
 *      picked its own numbers was a dead end (two plugins could pick one number,
 *      and installing a plugin changed what an unrelated one could claim).
 * 11 -- `WmEvent` splits the old `opcode` in two: `action` (which of this
 *      plugin's verbs reached it) and `opcode` (how the event is carried out --
 *      once, tween, sample, eval). The kernel already keeps them apart in the
 *      file; a handler now sees the same two facts instead of one number that
 *      meant the first and was named after the second.
 * 12 -- `WmEventDecl` grows `params` / `paramCount`, the argument signature. A
 *      handler verb is the one thing in the language no other layer can finish
 *      on the plugin's behalf: there is no expansion to reduce it to, so the
 *      plugin has to own how the chart spells it and what its arguments mean.
 *      A declaration that leaves either empty is refused while the plugin
 *      registers, not discovered on the night it runs.
 * 13 -- `WmEventDecl` loses `opcodes`. It had asked the plugin which of `once` /
 *      `tween` / `sample` / `eval` it implements, and then never let the answer
 *      decide anything on its own: the compiler picked from the intersection
 *      with the player's own mask. So the field was a question about the file
 *      asked of the wrong side -- same mistake as the number in 9, and answered
 *      the same way. What the plugin owns is the verb and its arguments; how the
 *      event is carried out is the compiler's column to fill, and a plugin built
 *      for 12 must lose the field and be rebuilt.
 * 14 -- `WM_ENTRY_METHOD` exists, so `WmEntry` grows `drive`, and `WmEvent` grows
 *      `endMs`. A method is how an event is carried out, when the kernel's four
 *      ways are not enough: the player calls `drive` once per frame for as long as
 *      the playhead is inside the event's span, so a plugin can animate instead of
 *      answering one question at one moment. The span had to reach the event
 *      first: until 14 a row carried only its start, and a per-frame method with
 *      no end would never know when to stop. `.wmb` v18 carries it. */
#define WMOVE_PLUGIN_ABI 14

/* What an entry extends. Names are scoped by kind, so `shape.star` and
 * `statement.star` never collide. */
typedef enum WmEntryKind {
    WM_ENTRY_SHAPE = 1,     /* a parametric outline, baked to path commands */
    WM_ENTRY_STYLE = 2,     /* an effect layer (shadow, glow, ...) -- refused */
    WM_ENTRY_TEMPLATE = 3,  /* a prefilled object template -- refused: templates
                             * belong to the compile layer and the kernel owns
                             * them, because a template is a copy made at compile
                             * time, not a reference resolved at playback */
    WM_ENTRY_STATEMENT = 4, /* a statement of its own, expanded to chart text */
    WM_ENTRY_RENDER = 5,    /* drawing only; must also provide `expand` -- refused */
    WM_ENTRY_FUNCTION = 6,  /* a progress curve of the plugin's own: `tangent(mod:
                             * name)` resolves through the active plugins, and
                             * the kernel samples the curve while compiling */
    /* A trajectory of its own, written straight into the compiled move track:
     * the plugin emits numbers (times and control points), the kernel resolves
     * units, reference windows and transform blocks exactly as it does for a
     * hand-written `movePosition`, and the result is rows in the .wmb. This is
     * the channel for motion the kernel's own verbs cannot spell -- a Bezier
     * that passes through more than two points, for instance -- and it exists
     * because reducing such motion to the straight from/to of `animateParameter`
     * would change the shape of the path, not just its spelling. */
    WM_ENTRY_TRACK = 7,
    /* Playback-side code. The entry's declared events become rows of the file's
     * handler table at compile time; when the playhead reaches one, the kernel
     * calls `handler`. This is the only extension point that still runs after the
     * chart has been compiled, which is exactly why it is the last one to arrive:
     * it is not a way to make the .wmb smaller, it is a way to say "this moment
     * does something only code can do" -- talk to another window, read the
     * machine, decide while playing. Everything a handler does must therefore be
     * reproducible from (event, clock): the player may seek into the middle of a
     * chart and replay the events before that point to rebuild state, and it
     * will skip the ones flagged external. A handler that cannot survive being
     * called twice, or in a different order, is a broken handler.
     *
     * A handler entry does not bake: `expand` must be NULL, because the
     * arguments are already in the source and the compiler writes them into the
     * payload as they are. It must declare its events (`events`, `eventCount`):
     * each one's verb is what the chart writes, each one's number is what the
     * file remembers. */
    WM_ENTRY_HANDLER = 8,
    /* Playback-side code that runs for a while instead of once. A method is the
     * answer to "how is this event carried out" when the kernel's four ways
     * (`once` / `tween` / `sample` / `eval`) are not the way the author means: a
     * chart writes `<compile=shake>` and the compiler records, in the file's
     * method table, that this event's number belongs to this plugin's `shake`.
     *
     * The kernel keeps four numbers (1..4) and hands out the rest -- 0x10 upward
     * -- while compiling, so the plugin never picks one and installing plugins in
     * a different order cannot change what an old file means. `drive` is called
     * once per frame while the playhead is inside the event's span `[timeMs,
     * endMs)`; whatever it writes through `WmOut` lands on the target the way a
     * handler's write does. A method that cannot survive being called at an
     * arbitrary frame rate must round its own output instead of counting frames.
     *
     * The four kernel names are reserved: a plugin registering `once`, `tween`,
     * `sample` or `eval` is refused, because the chart would then mean two
     * different things depending on whether that plugin happened to be installed. */
    WM_ENTRY_METHOD = 9
} WmEntryKind;

/* One named argument exactly as the chart wrote it, trimmed but not parsed.
 * The plugin decides what "5", "38%" or "thin" mean; the kernel does not. */
typedef struct WmParam {
    const wchar_t* key;
    const wchar_t* value;
} WmParam;

/* The kernel's reading of one literal, offered back to a plugin.
 *
 * A plugin that writes a verb taking the chart's numbers (`movePosition(0, 4s,
 * 120px, 40px, ...)`) has to know what a suffix means, and that answer depends on
 * facts the plugin does not have and should not have: `Units`, `BPM`, and
 * `CoordUnits`. Copying those rules into a plugin would let one verb drift from
 * the rest of the language, so the kernel hands over the *conversion* instead of
 * the facts: `time` turns a time literal into the chart's own time unit, `coord`
 * turns a coordinate literal into the chart's own coordinate unit, and both are
 * the very code the kernel's parser uses for a hand-written statement. A
 * failure writes a ready-to-show reason through `why` (do not free it).
 *
 * Owned by the kernel and valid only during `expand`. A plugin must not keep the
 * pointer, and must treat `units == NULL` as "no unit service in this step" and
 * fall back to bare numbers (`5`, `-120.5`). */
typedef struct WmUnits {
    void* user;
    /* Returns 1 on success; 0 with `*why` set when the text is not a time, or is
     * a time in a unit the chart cannot use. */
    int (*time)(void* user, const wchar_t* text, double* out, const wchar_t** why);
    /* `xAxis` picks which span a percent means. Returns 1 on success. */
    int (*coord)(void* user, const wchar_t* text, int xAxis, double* out,
                 const wchar_t** why);
} WmUnits;

typedef struct WmRequest {
    const wchar_t*   name;       /* entry name without the kind prefix */
    int              kind;       /* WmEntryKind */
    const WmParam*   params;     /* may be NULL when paramCount is 0 */
    int              paramCount;
    /* How finely the kernel will sample the compiled table for this chart, in
     * milliseconds (4.0 is the convention: 250 rows per second).
     *
     * A plugin that writes a table itself, or that emits one row per step, has
     * to ask here rather than pick a number: the value belongs to the kernel.
     * Reading it is expected; there is no field to write it back, deliberately,
     * because a curve sampled at one plugin's precision and another plugin's
     * would put two different smoothness levels into one timeline. A plugin that
     * emits continuous geometry (control points, times) does not have to care --
     * the kernel samples it. */
    double           stepMs;
    /* The kernel's literal reader (see WmUnits above), or NULL when this step
     * has none. Read-only, valid for the duration of the call. */
    const WmUnits*   units;
} WmRequest;

/* The tracks a WM_ENTRY_TRACK entry may write into. The kernel owns both,
 * samples both and files both; the plugin only says which one it means and
 * hands over the numbers. A channel is a row of the compiled timeline, never a
 * piece of syntax: the kernel's own numeric verbs (`movePosition`,
 * `controlSize`) are what the numbers eventually become.
 *
 * Every channel is addressed to the windows the statement is scoped to. */
typedef enum WmMotionChannel {
    /* `t1, t2, x0, y0, x1, y1, ...` -- a trajectory, at least two points. Two
     * points is a straight line; more is the kernel's own longer form. */
    WM_MOTION_POSITION = 1,
    /* `t1, t2, w0, h0, w1, h1` -- one window size ramp, exactly six numbers:
     * a size is a from/to pair, not a path. */
    WM_MOTION_SIZE = 2
} WmMotionChannel;

/* Where a plugin writes its result. Coordinates are the chart's 0..1 box space
 * with (0,0) at the top-left corner, the same space `path:` and `points:` use.
 *
 * The kernel collects whatever is emitted and treats it as the truth: it will
 * not re-derive, smooth or otherwise "fix" a plugin's geometry. */
typedef struct WmSink {
    void* user;
    void (*move_to)(void* user, double x, double y);
    void (*line_to)(void* user, double x, double y);
    void (*quad_to)(void* user, double cx, double cy, double x, double y);
    void (*cubic_to)(void* user, double c1x, double c1y, double c2x, double c2y,
                     double x, double y);
    void (*close_path)(void* user);
    /* A scalar the kernel should keep under `name` (a style width, a template
     * default). Ignored by kinds that only produce geometry. */
    void (*emit_number)(void* user, const wchar_t* name, double value);
    /* A blob of the plugin's own bytes for the compiled file. The kernel does
     * not interpret it: it stores it under the plugin's name and hands it back
     * through `read_chunk` at load time. This is how a plugin may extend the
     * .wmb format -- and taking this offer is what obliges it to also ship a
     * reader, because a file carrying bytes nobody can read is refused, not
     * played half-way. `data` is copied; the plugin keeps ownership of it. */
    void (*emit_chunk)(void* user, const wchar_t* name, const void* data, size_t size);
    /* WM_ENTRY_STATEMENT only: the statements this entry stands for, as chart
     * text -- one statement per line, using only verbs the kernel already has.
     * The kernel parses what is written here in place of the original statement
     * and never sees the plugin's verb again, so everything downstream (errors,
     * animation, the compiler) keeps working unchanged. Write nothing and the
     * statement is an error, not a silent no-op. NULL for other kinds. */
    void (*emit_text)(void* user, const wchar_t* statements);
    /* WM_ENTRY_TRACK only: one motion for the windows this statement is scoped
     * to, in the chart's own numbers. `channel` says which track the numbers
     * belong to (see WmMotionChannel); the layout of the array depends on it.
     *
     * Because the numbers are chart numbers, the kernel applies the same
     * treatment it gives a hand-written statement: CoordUnits and the clock's
     * time base for `WM_MOTION_POSITION`, `<reference=N>` and `<transform:(A,B)>`
     * as well. The statement's own scope comes along for free: a track verb may
     * sit inside a `}~>{` pair or carry the mark, and neither the plugin nor
     * this call hears about it -- the numbers stay numbers.
     *
     * Call it once per track; the times must not overlap other tracks of the
     * same channel and window. NULL for other kinds. */
    void (*emit_motion)(void* user, int channel, const double* numbers, int count);
} WmSink;

/* A buffer the plugin may write one line of Chinese into. Writing is optional;
 * returning 0 without a message means "failed, no detail", which the kernel
 * reports as a plugin bug. Never keep the pointer. */
typedef struct WmError {
    wchar_t* text;
    int      capacity;
    /* Optional: a code from the kernel's own table -- "WM3002" for "not a number
     * or wrong unit", say -- used in place of the generic "a plugin's statement
     * failed to expand". The kernel checks the code against its table and ignores
     * one it does not know, so quoting a code is always safe and never invents a
     * new layer. Leave NULL when the fault is the plugin's own business. */
    const wchar_t* code;
} WmError;

/* Returns 1 on success, 0 on failure (fill `error` if you can). Never throws
 * across the boundary; a plugin that throws through this pointer is broken. */
typedef int (*WmExpandFn)(void* user, const WmRequest* request, const WmSink* sink,
                          WmError* error);

/* WM_ENTRY_FUNCTION only: the curve itself. `u` is the group's progress, always
 * 0..1 as written; the result is the progress the members are looked up at, and
 * it may leave 0..1 on purpose -- `back` dips below zero, `elastic` overshoots
 * one, and the kernel does not clamp the answer because that is the point of
 * those curves. No clock, no window, no units: a curve is a pure function of
 * progress, which is why it never has to reach the .wmb. */
typedef double (*WmCurveFn)(void* user, double u);

/* ---- the playback side --------------------------------------------------- */

/* One row of the file's event table, as read back for a handler. Everything here
 * is the file's own statement of what happens and when; a handler reads it and
 * acts, it does not rewrite it.
 *
 * `id` is stable for the life of the chart -- it is also the salt mixed into
 * every random draw (`R(seed, id, n)`), so two events of the same kind at the
 * same moment still roll different numbers.
 *
 * `action` is the number the file's handler table bound to this plugin, i.e.
 * which of the verbs you declared reached you. The compiler handed it out while
 * preprocessing the chart, so it is stable for the life of that file and means
 * nothing outside it -- the same verb in another chart may carry a different
 * number. It is how the kernel picked this handler, nothing more.
 *
 * `opcode` is a different question and deliberately a separate field: how the
 * event is carried out. 1 = once (land at this moment), 2 = tween (interpolate
 * from what the payload says now to what it says next), 3 = sample (the rows are
 * baked; read them), 4 = eval (recompute at every t). The chart chooses this with
 * <compile=...>, and the choice can differ between two events of the same verb.
 *
 * `targetKind` / `targetIndex` say what the event is addressed to (a window, an
 * object, a shape, a stage, a clock...); `targetIndex` is a row in that table,
 * or another event's `id` when the target is an event. Kind 0 means the event
 * is addressed to nothing in particular -- a handler that needs a target should
 * refuse it rather than guess.
 *
 * `payload` is the arguments as the compiler wrote them, a run of TLV records:
 * a one-byte tag, one reserved byte, a little-endian u16 length, then the
 * payload -- f64, i32, an index, a string from the file's string pool, a point
 * (two f64) or a raw byte block. It is read-only and valid only for the duration
 * of the call. A handler that cannot parse its own payload fails the event; the
 * kernel does not pre-parse it. */
typedef struct WmEvent {
    unsigned int   id;
    unsigned short action;       /* which of your verbs: the file's number for it */
    unsigned char  opcode;       /* how: 1 once / 2 tween / 3 sample / 4 eval */
    unsigned char  flags;        /* 1 = pure, 2 = stateful, 4 = external */
    unsigned char  targetKind;
    unsigned int   targetIndex;
    double         timeMs;       /* when on the master timeline, absolute */
    const void*    payload;      /* TLV records, may be NULL when payloadLen 0 */
    unsigned int   payloadLen;
    /* Where the event stops. Equal to `timeMs` for a way of being carried out
     * that happens at one moment (`once`, `sample`); later for one that runs for
     * a while (`tween`, a plugin method). It is the event's own field, not the
     * plugin's: the compiler resolved it from the scope the statement sat in, and
     * a driver that ignores it is choosing to run past its end. */
    double         endMs;
} WmEvent;

/* The clock the player is asking the question at. `nowMs` is the playhead, not
 * the event's time: an event that is late (the machine hiccuped, or a seek
 * jumped forward) sees how late it is by comparing the two, and a handler that
 * cannot make up the difference is allowed to give up.
 *
 * `deltaMs` is the step since this handler was last called in this pass -- for a
 * per-frame handler it is the frame time, for a seek rebuild it is whatever the
 * replay produced, and for a handler called at exactly one moment it is 0.
 *
 * `durationMs` is what the event asked for when it has a length (a tween), 0
 * when it does not.
 *
 * `seed` is this playback session's seed. Draw random numbers with
 * `splitmix64(seed ^ (id * 0x9E3779B97F4A7C15) ^ n)` and they will be the same
 * on every run and every machine, which is what lets a recorded chart play back
 * identically. Do not use the C library's random: it is per-process state, it
 * makes the chart depend on how many draws happened before, and a seek would
 * then change the animation. */
typedef struct WmClock {
    double         nowMs;
    double         deltaMs;
    double         durationMs;
    unsigned long long seed;
} WmClock;

/* Where a handler puts its answer.
 *
 * `emit_number` writes one scalar into the window the event is addressed to,
 * under the name the handler chooses: `out->emit_number(out->user, L"x", 320.0)`
 * places that edge, exactly as if a sample row had carried it. The names a window
 * knows are `x` / `y` / `width` / `height` (and `w` / `h`), in pixels -- centre
 * and size, the unit the table already speaks. A write lasts for the rest of the
 * playback session; the player keeps one value per (window, property) and applies
 * it every frame on top of the score. A name the window does not have is a run
 * error the moment it is written, not a value that quietly falls on the floor.
 *
 * An object cannot be addressed yet: a statement has no object scope in the
 * language, so an event never names one. When that changes, the same call will
 * reach the object, and the property names will grow to match its parameters.
 *
 * `emit_chunk` is not offered in this version: a compiled file is opened
 * read-only, so bytes produced during playback would have nowhere to go, and a
 * kernel that accepted them and dropped them would be lying. The field is kept
 * (NULL) so that adding it later does not move the struct. */
typedef struct WmOut {
    void* user;
    void (*emit_number)(void* user, const wchar_t* property, double value);
    void (*emit_chunk)(void* user, const wchar_t* name, const void* data, size_t size);
} WmOut;

/* WM_ENTRY_HANDLER only. Called by the player when the playhead reaches an event
 * bound to this entry, and called again -- in file order -- when a seek has to
 * rebuild state, with the events flagged external suppressed.
 *
 * Return 1 when the event was carried out, 0 when it was not; fill `error` with
 * a line of Chinese either way if you can, because a silent failure at playback
 * is the hardest kind to find. `user` is `WmEntry::user`. Never keep `event`,
 * `clock` or `out`: they live for the call.
 *
 * Not thread-safe by contract: all handlers of one chart are called from the
 * player thread, one at a time, in time order. */
typedef int (*WmHandlerFn)(void* user, const WmEvent* event, const WmClock* clock,
                           WmOut* out, WmError* error);

/* WM_ENTRY_METHOD only. Same call, different clock: `clock->nowMs` advances every
 * frame and `clock->durationMs` is the span, so a driver is asked "draw this
 * moment of it" rather than "do this". Called from the first frame at or after
 * `event->timeMs` up to, but not including, `event->endMs`.
 *
 * Two consequences the plugin has to live with, both of them the price of running
 * during playback:
 *
 *   - The frame rate is the machine's, not the chart's. A driver that counts its
 *     own calls animates differently on a fast and a slow machine; one that works
 *     from `nowMs` and `durationMs` does not. This is the same reason `WmClock`
 *     hands out a seed instead of letting a plugin call `rand()`.
 *   - A seek may arrive in the middle of the span. The player does not replay the
 *     frames it skipped -- there is nothing to replay, a driver is a function of
 *     time -- so the first call after a seek has a `nowMs` that is not one frame
 *     after the previous one. Use `nowMs`, never the difference between calls.
 *
 * A driver that returns 0 stops playback with `RUN3003`, the way a handler does. */
typedef int (*WmDriveFn)(void* user, const WmEvent* event, const WmClock* clock,
                         WmOut* out, WmError* error);

/* WM_ENTRY_HANDLER only: one argument of one event verb.
 *
 * A handler verb is the only place in the language where nobody else can say what
 * an argument means, so the plugin says it here instead of parsing text at
 * playback: `type` is how the compiler reads the literal and how the payload
 * carries it, `name` is the key the chart writes or NULL for positional, and
 * `required` says whether leaving it out is an error.
 *
 * The payload is the file's ordinary TLV run (docs/WMB-EVENTS.md section 7), in
 * declaration order, one record per argument that was written: tag 1 for f64,
 * tag 2 for i32, tag 4 for a string (a pool offset in the record, four bytes).
 * That is why a handler can read its arguments with a twelve-line loop and no
 * knowledge of the chart's syntax. */
typedef enum WmParamType {
    /* A bare number, in the chart's own unit for that field: `1.5` is 1.5. */
    WM_PARAM_NUMBER = 1,
    /* An integer. `3` is 3; `3.5` is refused rather than truncated. */
    WM_PARAM_INT    = 2,
    /* A quoted string: `ping("hello")`. The payload carries a pool offset. */
    WM_PARAM_TEXT   = 3,
    /* A time literal -- `500ms`, `0.5s`, `4bt` -- converted to milliseconds with
     * the chart's own rules, so `4bt` costs the plugin nothing to understand. */
    WM_PARAM_TIME   = 4,
    /* A coordinate literal -- `120px`, `0.5pt` -- converted with the chart's
     * CoordUnits, exactly as the rest of the language reads one. */
    WM_PARAM_COORD  = 5,
    /* A bare word: `on` / `off` / `true` / `false` / `yes` / `no`, as i32 1 or 0.
     * Anything else is a chart error; the plugin never sees a string to guess at. */
    WM_PARAM_FLAG   = 6,
    /* Two numbers `x, y` written as one parenthesised pair: `(0.5, 0.5)`.
     * Carried as tag 5, two f64. */
    WM_PARAM_POINT  = 7
} WmParamType;

typedef struct WmParamDecl {
    const wchar_t*  name;      /* NULL = positional, matched in declaration order */
    unsigned char   type;      /* WmParamType */
    unsigned char   required;  /* 0 = may be left out; absent from the payload then */
} WmParamDecl;

/* WM_ENTRY_HANDLER only: one event a handler answers.
 *
 * `verb` is the spelling the chart writes (`blink`, `ping`), the whole name and
 * not a pattern. This is the only thing that has to be unique for a plugin to be
 * installed: two entries answering one verb is refused at registration (PLG3013),
 * because the compiler could not say which one a statement means.
 *
 * `flags` is how the event behaves when the player has to seek: 1 = pure (recompute
 * from arguments), 2 = stateful (replay in order), 4 = external (skip on seek).
 * The plugin states it because only the plugin knows whether its work can be done
 * twice with the same result.
 *
 * The **number** is not here on purpose. It is handed out by the compiler while it
 * preprocesses a chart -- 0x0100, 0x0101, ... in the order the events first appear
 * -- and written into that file's handler table next to the plugin and verb. So a
 * number means something only together with the file it came from: two charts may
 * give the same verb different numbers, and the player never cares, because it
 * reads the table instead of assuming. Nothing about playback depends on which
 * plugins are installed or in what order they loaded. */
typedef struct WmEventDecl {
    unsigned char  flags;
    const wchar_t* verb;
    /* The arguments, in the order the chart should write them. The compiler reads
     * the statement against this list and writes the payload itself, so a handler
     * never parses text: what reaches it is already an f64, an i32, a string from
     * the file's pool or a point, in the type it asked for. A name that does not
     * appear, or a type that does not match, is a chart error with a line number
     * -- the plugin does not have to defend itself against `ping("a", "b")`.
     *
     * `name` is the key the chart writes (`ping("hi", times: 3)`), compared like
     * every other plugin name. NULL means positional: matched by position among
     * the unnamed arguments, in declaration order, so a verb may take `ping("hi",
     * 3)` and mean the same thing. A named parameter may be left out when
     * `required` is 0, and is then simply absent from the payload. */
    const WmParamDecl* params;
    int            paramCount;
} WmEventDecl;

typedef struct WmEntry {
    const wchar_t* name;
    int            kind;
    void*          user;    /* handed back to expand / render / curve / handler */
    WmExpandFn     expand;  /* required for every kind except FUNCTION and HANDLER */
    WmExpandFn     render;  /* WM_ENTRY_RENDER only; NULL elsewhere */
    /* WM_ENTRY_FUNCTION only; NULL for every other kind. A curve needs no
     * `expand`: the plugin has nothing to bake, because the kernel is the one
     * holding the sampling clock and the rows it writes. */
    WmCurveFn      curve;
    /* WM_ENTRY_HANDLER only; NULL elsewhere. `events` lists the events this entry
     * answers, `eventCount` of them, in any order. Each one carries its chart verb
     * and its seek behaviour; the numbers are the compiler's business. The kernel
     * refuses an entry with no events, with an empty verb, or with two events
     * sharing a verb -- within the plugin or against any other installed plugin --
     * so "verb -> handler" is a function. */
    WmHandlerFn    handler;
    const WmEventDecl* events;
    int            eventCount;
    /* WM_ENTRY_METHOD only; NULL elsewhere. `name` is the method name a chart
     * writes in `<compile=…>`, and it is the whole declaration: a method has no
     * verbs and no events of its own, because it is not a verb -- it is a way of
     * carrying out whatever verb the statement already used. That is also why a
     * method needs no `expand`: there is no text to produce, only frames to
     * drive. */
    WmDriveFn      drive;
} WmEntry;

typedef struct WmPluginInfo {
    int              abi;      /* must equal WMOVE_PLUGIN_ABI */
    const wchar_t*   name;     /* as written in `#plugin` */
    const wchar_t*   version;  /* "1.2" -- no '+', no range: this is a fact */
    const WmEntry*   entries;
    int              entryCount;
    /* Called when a compiled file is opened, once per chunk the file carries
     * for this plugin. Return 1 when the bytes are understood, 0 when they are
     * not -- the program then refuses to play rather than guess. `name` is the
     * chunk name the bake pass wrote. May be NULL only for a plugin that never
     * emits chunks. */
    int            (*read_chunk)(const wchar_t* name, const void* data, size_t size,
                                 WmError* error);
} WmPluginInfo;

/* The one symbol a plugin exports. `out` receives a pointer to a table that has
 * to stay valid for the life of the module (a static const is the usual answer).
 * Returns 1 on success. The kernel then checks abi, name and version. */
typedef int (*WmRegisterFn)(const WmPluginInfo** out);

#if defined(_WIN32)
#define WMOVE_PLUGIN_EXPORT __declspec(dllexport)
#else
#define WMOVE_PLUGIN_EXPORT
#endif

/* Export it like this:
 *
 *     WMOVE_PLUGIN_EXPORT int wmove_plugin_register(const WmPluginInfo** out);
 */

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* WMOVE_PLUGIN_H */