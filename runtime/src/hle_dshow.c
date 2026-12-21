/* DirectShow (quartz) for the game's WMV movies: a filter graph backed by movie.c (FFmpeg).
 *
 * Why: the game plays its movies (movie\...\*.wmv, with the language's .wma soundtrack) through CLSID_FilterGraph:
 * RenderFile for each file, Run, then it polls GetState / GetCurrentPosition against GetDuration and calls Stop at
 * the end or on a skip. The picture is shown by the presenter (vk_core.c) over the back buffer while the movie runs;
 * the filter the game adds itself (AddFilter) is not used.
 * What it does not do: pause, seeking. A file FFmpeg cannot open ends at once (EC_COMPLETE), as before.
 * Methods not listed answer S_OK and pop what their call site pushed.
 */
#include <stdlib.h>
#include <string.h>

#include "hle.h"
#include "movie.h"

#define NSLOTS 48
static uint32_t graph, control, event, seeking, audio, other;
static int completes, have_movie;

static uint32_t ok(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
#define MLOG(...) do { if (getenv("USF_MOVIELOG")) fprintf(stderr, "dshow: " __VA_ARGS__); } while (0)
static uint32_t addref(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

static int guid_is(uint32_t g, uint32_t d1) { return R32(g) == d1; }

static uint32_t qi(CPU *c, uint32_t a) {
    (void)c;
    uint32_t iid = ARG(1), out = ARG(2), r;
    if (guid_is(iid, 0x56a868b1u)) r = control;                              /* IMediaControl */
    else if (guid_is(iid, 0x56a868b6u) || guid_is(iid, 0x56a868c0u)) r = event;   /* IMediaEvent(Ex) */
    else if (guid_is(iid, 0x36b73880u)) r = seeking;                          /* IMediaSeeking */
    else if (guid_is(iid, 0x56a868b3u)) r = audio;                            /* IBasicAudio */
    else if (guid_is(iid, 0x56a868a9u) || guid_is(iid, 0x56a8689fu) || guid_is(iid, 0x00000000u)) r = graph;
    else r = other;                                                           /* IBasicAudio, IVideoWindow... */
    W32(out, r);
    return 0;
}

static uint32_t render_file(CPU *c, uint32_t a) {
    (void)c;
    char name[512] = "", host[1024];
    if (ARG(1)) w2utf8(ARG(1), name, sizeof name);
    if (!movie_active() && name[0]) {                                         /* files of the next movie */
        host_path(name, host, sizeof host);
        if (movie_add(host) == 0) { have_movie = 1; return 0; }
    }
    if (!have_movie) { fprintf(stderr, "usf: movie %s: not played\n", name); completes = 1; }
    return 0;                                     /* a missing soundtrack: the movie plays with the sound of its .wmv */
}
static uint32_t run(CPU *c, uint32_t a) { (void)c; (void)a; MLOG("Run\n"); movie_run(); return 0; }
static uint32_t stop(CPU *c, uint32_t a) { (void)c; (void)a; MLOG("Stop at %lld\n", (long long)movie_position()); movie_stop(); return 0; }
static uint32_t get_state(CPU *c, uint32_t a) {                                /* State_Running while it plays */
    (void)c;
    if (ARG(2)) W32(ARG(2), movie_active() && !movie_finished() ? 2 : 0);
    MLOG("GetState -> %d\n", movie_active() && !movie_finished() ? 2 : 0);
    return 0;
}
static uint32_t get_event(CPU *c, uint32_t a) {
    (void)c;
    if (movie_finished()) completes = 1;
    if (!completes) return 0x80004004u;                                        /* E_ABORT: no event */
    completes = 0;
    W32(ARG(1), 1); W32(ARG(2), 0); W32(ARG(3), 0);                            /* EC_COMPLETE */
    return 0;
}
static uint32_t wait_completion(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(2)) W32(ARG(2), movie_active() && !movie_finished() ? 0 : 1);
    return movie_active() && !movie_finished() ? 0x80040209u : 0;            /* VFW_E_TIMEOUT while playing */
}
static uint32_t set_volume(CPU *c, uint32_t a) { (void)c; movie_set_volume((int32_t)ARG(1)); return 0; }
static uint32_t get_handle(CPU *c, uint32_t a) {
    (void)c;
    extern uint32_t k32_CreateEventA(CPU *, uint32_t);
    uint32_t args = gmalloc(16);
    W32(args, 0); W32(args + 4, 1); W32(args + 8, 1); W32(args + 12, 0);     /* manual reset, signaled */
    W32(ARG(1), k32_CreateEventA(c, args));
    gfree(args);
    return 0;
}
/* times in 100 ns units; with no movie, a finished one (1) */
static int64_t dur(void) { return movie_loaded() ? movie_duration() : 1; }
static int64_t pos(void) { return movie_loaded() ? movie_position() : 1; }
static uint32_t get_duration(CPU *c, uint32_t a) { (void)c; if (ARG(1)) W64(ARG(1), (uint64_t)dur()); MLOG("GetDuration -> %lld\n", (long long)dur()); return 0; }
static uint32_t get_position(CPU *c, uint32_t a) { (void)c; if (ARG(1)) W64(ARG(1), (uint64_t)pos()); MLOG("GetCurrentPosition -> %lld\n", (long long)pos()); return 0; }
static uint32_t get_positions(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(1)) W64(ARG(1), (uint64_t)pos());
    if (ARG(2)) W64(ARG(2), (uint64_t)dur());
    return 0;
}

static HleFn t_graph[NSLOTS] = {[0] = qi, [1] = addref, [2] = addref, [13] = render_file};   /* IGraphBuilder::RenderFile */
static HleFn t_control[NSLOTS] = {[0] = qi, [1] = addref, [2] = addref, [7] = run, [9] = stop, [10] = get_state,
                                  [11] = render_file};
static HleFn t_event[NSLOTS] = {[0] = qi, [1] = addref, [2] = addref, [7] = get_handle, [8] = get_event,
                                [9] = wait_completion};
static HleFn t_seeking[NSLOTS] = {[0] = qi, [1] = addref, [2] = addref, [10] = get_duration, [11] = get_duration,
                                  [12] = get_position, [15] = get_positions};
static HleFn t_audio[NSLOTS] = {[0] = qi, [1] = addref, [2] = addref, [7] = set_volume};      /* IBasicAudio::put_Volume */
static HleFn t_other[NSLOTS] = {[0] = qi, [1] = addref, [2] = addref};

static void fill(HleFn *t) { for (int i = 0; i < NSLOTS; i++) if (!t[i]) t[i] = ok; }

uint32_t dshow_create(uint32_t clsid, uint32_t out);
uint32_t dshow_create(uint32_t clsid, uint32_t out) {
    if (R32(clsid) != 0xe436ebb3u) return 0x80040154u;                        /* only CLSID_FilterGraph */
    if (!graph) {
        fill(t_graph); fill(t_control); fill(t_event); fill(t_seeking); fill(t_audio); fill(t_other);
        graph = obj_new("IGraphBuilder", NSLOTS, t_graph, 16);
        control = obj_new("IMediaControl", NSLOTS, t_control, 16);
        event = obj_new("IMediaEventEx", NSLOTS, t_event, 16);
        seeking = obj_new("IMediaSeeking", NSLOTS, t_seeking, 16);
        audio = obj_new("IBasicAudio", NSLOTS, t_audio, 16);
        other = obj_new("IDirectShowOther", NSLOTS, t_other, 16);
    }
    if (movie_loaded()) movie_stop();                                         /* a new movie */
    completes = 0; have_movie = 0;
    W32(out, graph);
    return 0;
}
