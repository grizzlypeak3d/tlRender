/* SPDX-License-Identifier: BSD-3-Clause */
/* Copyright Contributors to the tlRender project. */

/* The C interface (tlC), from C: what Swift sees, and what DJV Studio for
 * the iPad is built on. Written in C, so the header is checked as C as
 * well as what it does. Everything but the views, which need a window and
 * the GPU renderer: the engine still opens and reads files without them,
 * so this runs on a machine with neither. */

#include <tlRender/C/Engine.h>

#include <SDL3/SDL_timer.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(x) check((x), #x, __FILE__, __LINE__)
#define CHECK_NEAR(a, b, e) checkNear((a), (b), (e), #a, __FILE__, __LINE__)

/* The samples' clips are movies, which need FFmpeg; a minimal build has
   none, and opens them with no picture or sound. What is read from those
   is checked only with it. */
#if defined(TL_C_TEST_MOVIES)
#define CHECK_MOVIE(x) CHECK(x)
#else
#define CHECK_MOVIE(x) ((void)(x))
#endif

static void check(int value, const char* text, const char* file, int line)
{
    if (!value)
    {
        printf("FAILED: %s (%s:%d)\n", text, file, line);
        ++failures;
    }
}

static void checkNear(double a, double b, double e, const char* text, const char* file, int line)
{
    if (fabs(a - b) > e)
    {
        printf("FAILED: %s is %f, not %f (%s:%d)\n", text, a, b, file, line);
        ++failures;
    }
}

static void path(char* out, size_t size, const char* dir, const char* name)
{
    snprintf(out, size, "%s/%s", dir, name);
}

/* Poll the engine until a request is done: the work is in the background,
 * and some of it is collected as the engine ticks. */
#define WAIT(engine, done) \
    for (int ms = 0; !(done) && ms < 20000; ms += 10) \
    { \
        tl_engine_tick(engine); \
        SDL_Delay(10); \
    }

static void players(tl_engine* engine)
{
    char file[1024];

    /* Three movies one after another, with their audio. */
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "MultipleClips.otio");
    tl_player* player = tl_player_create(engine, file);
    CHECK(player != NULL);
    if (!player)
        return;
    const double rate = tl_player_get_rate(player);
    const double frame = rate > 0.0 ? 1.0 / rate : 0.0;
    CHECK(rate > 23.0 && rate < 31.0);
    CHECK_NEAR(tl_player_get_duration(player), 9.0, 0.1);
    CHECK_MOVIE(tl_player_get_video_width(player) > 0);
    CHECK_MOVIE(tl_player_get_video_height(player) > 0);
    CHECK_NEAR(tl_player_get_speed(player), rate, 0.001);

    CHECK(tl_player_get_video_track_count(player) == 1);
    CHECK(tl_player_get_clip_count(player) == 3);
    tl_clip clip;
    CHECK(tl_player_get_clip(player, 1, &clip) == 1);
    CHECK(clip.track == 0);
    CHECK_NEAR(clip.start, 3.0, 0.1);
    CHECK_NEAR(clip.duration, 3.0, 0.1);
    CHECK(strcmp(clip.name, "Dinky_2015-06-11") == 0);
    CHECK(!clip.hasColor);
    CHECK(!clip.continued);
    CHECK(tl_player_get_clip(player, 2, &clip) == 1);
    CHECK_NEAR(clip.start, 6.0, 0.1);
    CHECK(strcmp(clip.name, "BART_2021-02-07") == 0);
    CHECK(tl_player_get_clip(player, 3, &clip) == 0);
    CHECK(tl_player_get_clip(player, -1, &clip) == 0);

    /* Moving about. */
    tl_player_seek(player, 4.0);
    CHECK_NEAR(tl_player_get_time(player), 4.0, frame);
    tl_player_time_action(player, TL_TIME_START);
    CHECK_NEAR(tl_player_get_time(player), 0.0, 0.0001);
    tl_player_time_action(player, TL_TIME_FRAME_NEXT);
    CHECK_NEAR(tl_player_get_time(player), frame, 0.0001);
    tl_player_time_action(player, TL_TIME_END);
    CHECK_NEAR(tl_player_get_time(player), tl_player_get_duration(player) - frame, 0.0001);
    tl_player_time_action(player, TL_TIME_JUMP_BACK_1S);
    CHECK_NEAR(tl_player_get_time(player), tl_player_get_duration(player) - frame - 1.0, frame);

    /* The in/out range, which Loop Clip sets to a clip. */
    double start = -1.0;
    double end = -1.0;
    tl_player_set_in_out(player, 3.0, 6.0);
    tl_player_get_in_out(player, &start, &end);
    CHECK_NEAR(start, 3.0, frame);
    CHECK_NEAR(end, 6.0, frame);
    tl_player_reset_in_point(player);
    tl_player_reset_out_point(player);
    tl_player_get_in_out(player, &start, &end);
    CHECK_NEAR(start, 0.0, 0.0001);
    CHECK_NEAR(end, tl_player_get_duration(player), frame);
    tl_player_set_loop(player, TL_LOOP_ONCE);
    CHECK(tl_player_get_loop(player) == TL_LOOP_ONCE);
    tl_player_set_loop(player, TL_LOOP_LOOP);
    CHECK(tl_player_get_loop(player) == TL_LOOP_LOOP);
    CHECK(tl_player_get_playback(player) == TL_PLAYBACK_STOP);

    /* A thumbnail, as the wall's cards ask for them. */
    unsigned long long id = tl_player_request_thumbnail(player, 1.0, 64);
    CHECK(id != 0);
    tl_image image;
    memset(&image, 0, sizeof(image));
    int ready = 0;
    WAIT(engine, (ready = tl_player_get_thumbnail(player, id, &image)) != 0);
    CHECK_MOVIE(ready == 1);
    if (1 == ready)
    {
        CHECK(image.height == 64);
        CHECK(image.width > 0);
        CHECK(image.data != NULL);
        tl_image_free(&image);
    }

    /* The waveform under the cards, of the sound it has. */
    CHECK_MOVIE(tl_player_has_audio(player));
    CHECK(!tl_player_has_audio(NULL));
    float columns[2 * 100];
    id = tl_player_request_waveform(player, 0.0, 9.0, 100);
    CHECK_MOVIE(id != 0);
    ready = 0;
    WAIT(engine, (ready = tl_player_get_waveform(player, id, columns, 100)) != 0);
    CHECK_MOVIE(ready == 1);
    if (1 == ready)
    {
        int sound = 0;
        for (int i = 0; i < 2 * 100; ++i)
        {
            sound |= columns[i] != 0.F;
        }
        CHECK(sound);
    }
    tl_player_destroy(player);

    /* The tracks, each with its clips as they are on it. */
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "MultipleClips.otio");
    player = tl_player_create(engine, file);
    CHECK(player != NULL);
    if (player)
    {
        tl_track track;
        CHECK(tl_player_get_track_count(player) == 2);
        CHECK(tl_player_get_track(player, 0, &track) == 1);
        CHECK(track.kind == TL_TRACK_VIDEO);
        CHECK(track.index == 0);
        CHECK(track.enabled);
        CHECK(strcmp(track.name, "Video") == 0);
        CHECK(tl_player_get_track(player, 1, &track) == 1);
        CHECK(track.kind == TL_TRACK_AUDIO);
        CHECK(track.index == 0);
        CHECK(strcmp(track.name, "Audio") == 0);
        CHECK(tl_player_get_track(player, 2, &track) == 0);
        CHECK(tl_player_get_track_clip_count(player, 1) == 3);
        CHECK(tl_player_get_track_clip(player, 1, 2, &clip) == 1);
        CHECK(clip.track == 0);
        CHECK_NEAR(clip.start, 6.0, 0.1);
        CHECK(strcmp(clip.name, "BART_2021-02-07") == 0);
        CHECK(tl_player_get_track_clip(player, 1, 3, &clip) == 0);
        CHECK(tl_player_get_track_clip_count(player, 2) == 0);
        tl_player_destroy(player);
    }

    /* Two audio tracks, a tone on each at its own time, and each
       track's waveform with only its own tone. */
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "AudioTracks.otio");
    player = tl_player_create(engine, file);
    CHECK(player != NULL);
    if (player)
    {
        tl_track track;
        CHECK(tl_player_get_track_count(player) == 2);
        CHECK(tl_player_get_track(player, 1, &track) == 1);
        CHECK(track.kind == TL_TRACK_AUDIO);
        CHECK(track.index == 1);
        CHECK(strcmp(track.name, "Right") == 0);
        CHECK(tl_player_get_track_clip_count(player, 1) == 1);
        CHECK(tl_player_get_track_clip(player, 1, 0, &clip) == 1);
        CHECK(clip.track == 1);
        CHECK_NEAR(clip.start, 2.0, 0.01);
        CHECK(tl_player_request_track_waveform(player, -1, 0.0, 3.0, 30) == 0);
        for (int t = 0; t < 2; ++t)
        {
            id = tl_player_request_track_waveform(player, t, 0.0, 3.0, 30);
            CHECK_MOVIE(id != 0);
            float trackColumns[2 * 30];
            ready = 0;
            WAIT(engine, (ready = tl_player_get_waveform(player, id, trackColumns, 30)) != 0);
            CHECK_MOVIE(ready == 1);
            if (1 == ready)
            {
                /* The left tone is the first second, the right the
                   last; a column clear of each edge is checked. */
                int early = 0;
                int late = 0;
                for (int i = 0; i < 30; ++i)
                {
                    const int sound = trackColumns[i * 2] != 0.F || trackColumns[i * 2 + 1] != 0.F;
                    if (i < 9)
                        early |= sound;
                    else if (i > 20)
                        late |= sound;
                }
                CHECK(early == (0 == t));
                CHECK(late == (1 == t));
            }
        }
        tl_player_destroy(player);
    }

    /* A clip that a higher track's clip cuts into: seen before and
       after it, the second time continued. */
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "ClipCutIn.otio");
    player = tl_player_create(engine, file);
    CHECK(player != NULL);
    if (player)
    {
        CHECK(tl_player_get_video_track_count(player) == 2);
        CHECK(tl_player_get_clip_count(player) == 3);

        /* A track's clip's picture, from its own media: the lower
           track's too, where the higher one covers it. Not a track or a
           clip that is not there, nor an audio track's. */
        CHECK(tl_player_request_track_thumbnail(NULL, 0, 0, 0.0, 32) == 0);
        CHECK(tl_player_request_track_thumbnail(player, -1, 0, 0.0, 32) == 0);
        CHECK(tl_player_request_track_thumbnail(player, 0, 1, 0.0, 32) == 0);
        CHECK(tl_player_request_track_thumbnail(player, 0, 0, 0.0, 0) == 0);
        CHECK(tl_player_request_track_thumbnail(player, 99, 0, 0.0, 32) == 0);
        /* The clip's first frame, a frame along it, and a time past its
           end, which is its last frame. */
        const double times[] = { 0.0, 3.0, 100.0 };
        for (int t = 0; t < 6; ++t)
        {
            unsigned long long id = tl_player_request_track_thumbnail(
                player, t % 2, 0, times[t / 2], 32);
            CHECK(id != 0);
            tl_image image;
            memset(&image, 0, sizeof(image));
            int ready = 0;
            WAIT(engine, (ready = tl_player_get_thumbnail(player, id, &image)) != 0);
            CHECK_MOVIE(ready == 1);
            if (1 == ready)
            {
                CHECK(image.height == 32);
                CHECK(image.width > 0);
                tl_image_free(&image);
            }
            /* Done with: asked for again it is not there. */
            CHECK(tl_player_get_thumbnail(player, id, &image) == -1);
        }
        {
            unsigned long long id = tl_player_request_track_thumbnail(player, 1, 0, 2.5, 32);
            CHECK(id != 0);
            tl_image image;
            tl_player_cancel_thumbnail(player, id);
            CHECK(tl_player_get_thumbnail(player, id, &image) == -1);
        }
        CHECK(tl_player_get_clip(player, 0, &clip) == 1);
        CHECK(strcmp(clip.name, "Dinky_2015-06-11") == 0);
        CHECK(clip.track == 0);
        CHECK_NEAR(clip.start, 0.0, 0.01);
        CHECK_NEAR(clip.duration, 2.0, 0.01);
        CHECK(!clip.continued);
        CHECK(tl_player_get_clip(player, 1, &clip) == 1);
        CHECK(strcmp(clip.name, "PSR63_2012-06-02") == 0);
        CHECK(clip.track == 1);
        CHECK_NEAR(clip.start, 2.0, 0.01);
        CHECK(!clip.continued);
        CHECK(tl_player_get_clip(player, 2, &clip) == 1);
        CHECK(strcmp(clip.name, "Dinky_2015-06-11") == 0);
        CHECK_NEAR(clip.start, 4.0, 0.01);
        CHECK_NEAR(clip.duration, 2.0, 0.01);
        CHECK(clip.continued);
        tl_player_destroy(player);
    }

    /* A clip the editor colored, and one left alone. */
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "ClipColors.otio");
    player = tl_player_create(engine, file);
    CHECK(player != NULL);
    if (player)
    {
        CHECK(tl_player_get_clip(player, 0, &clip) == 1);
        CHECK(clip.hasColor);
        CHECK_NEAR(clip.color[0], 0.75, 0.001);
        CHECK_NEAR(clip.color[1], 0.25, 0.001);
        CHECK_NEAR(clip.color[2], 0.125, 0.001);
        CHECK(tl_player_get_clip(player, 1, &clip) == 1);
        CHECK(!clip.hasColor);

        /* Compared with another file, with one that is not there, and
           with nothing. */
        path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "MultipleClips.otio");
        CHECK(tl_player_set_compare(player, file) == 1);
        path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "NotThere.otio");
        CHECK(tl_player_set_compare(player, file) == 0);
        CHECK(strlen(tl_engine_get_error(engine)) > 0);
        CHECK(tl_player_set_compare(player, NULL) == 1);
        CHECK(tl_player_set_compare(player, "") == 1);
        tl_player_destroy(player);
    }

    /* Markers on the timeline, its tracks and its clips, in time order. */
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "Markers.otio");
    player = tl_player_create(engine, file);
    CHECK(player != NULL);
    if (player)
    {
        const int count = tl_player_get_marker_count(player);
        printf("Markers: %d\n", count);
        CHECK(count >= 4);
        /* A clip's markers are in its media's time, so one before the
         * part of the media the clip uses is before the clip. */
        int red = 0;
        double previous = -1.0e9;
        for (int i = 0; i < count; ++i)
        {
            tl_marker marker;
            CHECK(tl_player_get_marker(player, i, &marker) == 1);
            CHECK(marker.start >= previous);
            previous = marker.start;
            if (strcmp(marker.name, "Marker 0") == 0)
            {
                red = marker.color[0] > .5F && marker.color[1] < .5F && marker.color[2] < .5F;
            }
        }
        CHECK(red);
        tl_player_destroy(player);
    }

    /* What cannot be opened says why. */
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "NotThere.otio");
    CHECK(tl_player_create(engine, file) == NULL);
    CHECK(strlen(tl_engine_get_error(engine)) > 0);
}

static void timelines(tl_engine* engine)
{
    char file[1024];
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "MultipleClips.otio");
    tl_timeline* timeline = tl_timeline_open(engine, file);
    CHECK(timeline != NULL);
    if (!timeline)
        return;
    CHECK_NEAR(tl_timeline_get_duration(timeline), 9.0, 0.1);
    CHECK(tl_timeline_get_rate(timeline) > 0.0);
    CHECK_MOVIE(tl_timeline_get_video_width(timeline) > 0);
    CHECK(tl_timeline_get_clip_count(timeline) == 3);
    tl_clip clip;
    CHECK(tl_timeline_get_clip(timeline, 0, &clip) == 1);
    CHECK(strcmp(clip.name, "PSR63_2012-06-02") == 0);

    /* The library card's poster, which outlives the timeline. */
    const unsigned long long id = tl_timeline_request_poster(timeline, 0.0, 48);
    tl_timeline_close(timeline);
    CHECK(id != 0);
    tl_image image;
    memset(&image, 0, sizeof(image));
    int ready = 0;
    WAIT(engine, (ready = tl_engine_get_poster(engine, id, &image)) != 0);
    CHECK_MOVIE(ready == 1);
    if (1 == ready)
    {
        CHECK(image.height == 48);
        tl_image_free(&image);
    }
}

static int progressCalls = 0;

static int progress(double fraction, void* user)
{
    (void)fraction;
    (void)user;
    ++progressCalls;
    return 1;
}

static int stop(double fraction, void* user)
{
    (void)fraction;
    (void)user;
    return 0;
}

/* A timeline with a clip whose file is nowhere, and one found under the media
 * folder by its name. */
static const char* missingOTIO =
    "{\"OTIO_SCHEMA\": \"Timeline.1\", \"name\": \"Missing\", \"tracks\": {"
    "\"OTIO_SCHEMA\": \"Stack.1\", \"name\": \"tracks\", \"children\": [{"
    "\"OTIO_SCHEMA\": \"Track.1\", \"name\": \"Video\", \"kind\": \"Video\", \"children\": ["
    "{\"OTIO_SCHEMA\": \"Clip.1\", \"name\": \"NotThere\", \"source_range\": {"
    "\"OTIO_SCHEMA\": \"TimeRange.1\","
    "\"start_time\": {\"OTIO_SCHEMA\": \"RationalTime.1\", \"value\": 0, \"rate\": 24},"
    "\"duration\": {\"OTIO_SCHEMA\": \"RationalTime.1\", \"value\": 24, \"rate\": 24}},"
    "\"media_reference\": {\"OTIO_SCHEMA\": \"ExternalReference.1\", \"target_url\": \"NotThere.mov\"}},"
    "{\"OTIO_SCHEMA\": \"Clip.1\", \"name\": \"ColorPattern\", \"source_range\": {"
    "\"OTIO_SCHEMA\": \"TimeRange.1\","
    "\"start_time\": {\"OTIO_SCHEMA\": \"RationalTime.1\", \"value\": 0, \"rate\": 24},"
    "\"duration\": {\"OTIO_SCHEMA\": \"RationalTime.1\", \"value\": 24, \"rate\": 24}},"
    "\"media_reference\": {\"OTIO_SCHEMA\": \"ExternalReference.1\", \"target_url\": \"ColorPattern.png\"}}"
    "]}]}}";

static void bundles(tl_engine* engine)
{
    char otio[1024];
    char out[1024];
    tl_bundle_result result;

    /* A .otio and its media as an .otiod, which opens by its folder. */
    path(otio, sizeof(otio), TLRENDER_SAMPLE_DATA, "MultipleClips.otio");
    path(out, sizeof(out), TL_C_TEST_OUT, "MultipleClips.otiod");
    memset(&result, 0, sizeof(result));
    CHECK(tl_bundle_write_otiod(otio, TLRENDER_SAMPLE_DATA, out, progress, NULL, &result) == 1);
    CHECK(result.media == 3);
    CHECK(result.missing == 0);
    CHECK(strlen(result.error) == 0);
    CHECK(progressCalls > 0);
    tl_timeline* timeline = tl_timeline_open(engine, out);
    CHECK(timeline != NULL);
    if (timeline)
    {
        CHECK_NEAR(tl_timeline_get_duration(timeline), 9.0, 0.1);
        CHECK(tl_timeline_get_clip_count(timeline) == 3);
        tl_timeline_close(timeline);
    }
    tl_player* player = tl_player_create(engine, out);
    CHECK(player != NULL);
    if (player)
    {
        CHECK_MOVIE(tl_player_get_video_width(player) > 0);
        tl_player_destroy(player);
    }

    /* Written once: the output must not be there already. */
    memset(&result, 0, sizeof(result));
    CHECK(tl_bundle_write_otiod(otio, TLRENDER_SAMPLE_DATA, out, NULL, NULL, &result) == 0);
    CHECK(strlen(result.error) > 0);

    /* Relinked rather than copied. */
    path(out, sizeof(out), TL_C_TEST_OUT, "MultipleClips.otio");
    memset(&result, 0, sizeof(result));
    CHECK(tl_bundle_relink_otio(otio, TLRENDER_SAMPLE_DATA, out, NULL, NULL, &result) == 1);
    CHECK(result.media == 3);
    CHECK(result.missing == 0);

    /* Missing media is said, and the bundle is still written. */
    path(otio, sizeof(otio), TL_C_TEST_OUT, "Missing.otio");
    FILE* f = fopen(otio, "w");
    CHECK(f != NULL);
    if (f)
    {
        fputs(missingOTIO, f);
        fclose(f);
    }
    path(out, sizeof(out), TL_C_TEST_OUT, "Missing.otiod");
    memset(&result, 0, sizeof(result));
    CHECK(tl_bundle_write_otiod(otio, TLRENDER_SAMPLE_DATA, out, NULL, NULL, &result) == 1);
    CHECK(result.media == 2);
    CHECK(result.missing == 1);
    CHECK(strstr(result.missingNames, "NotThere.mov") != NULL);

    /* Stopped part way, and nothing left behind. */
    path(otio, sizeof(otio), TLRENDER_SAMPLE_DATA, "MultipleClips.otio");
    path(out, sizeof(out), TL_C_TEST_OUT, "Stopped.otiod");
    memset(&result, 0, sizeof(result));
    CHECK(tl_bundle_write_otiod(otio, TLRENDER_SAMPLE_DATA, out, stop, NULL, &result) == 0);
    CHECK(tl_timeline_open(engine, out) == NULL);
}

//! Whether a space separated list has a word.
static int hasWord(const char* list, const char* word)
{
    const size_t n = strlen(word);
    for (const char* p = strstr(list, word); p; p = strstr(p + 1, word))
    {
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0))
            return 1;
    }
    return 0;
}

static void extensions(tl_engine* engine)
{
    const char* exts = tl_engine_get_image_extensions(engine);
    printf("Image extensions: %s\n", exts);
    // PNG is in every build; HEIC on Apple's, through ImageIO.
    CHECK(hasWord(exts, "png"));
    CHECK(!hasWord(exts, ".png"));
    CHECK(!hasWord(exts, "mov"));
#if defined(__APPLE__)
    CHECK(hasWord(exts, "heic"));
#endif // __APPLE__
    // The same string, asked again.
    CHECK(tl_engine_get_image_extensions(engine) == exts);
    CHECK(strcmp(tl_engine_get_image_extensions(NULL), "") == 0);
}

/* Sampling without a view: nothing, and what it found cleared. A view
 * needs a window, which the tests do not open. */
static void samples(void)
{
    tl_sample sample;
    memset(&sample, 0xff, sizeof(sample));
    unsigned char rgba[4 * 4 * 4];
    CHECK(tl_view_sample(NULL, 0.F, 0.F, 8.F, 4, rgba, &sample) == 0);
    CHECK(sample.onPicture == 0);
    CHECK(sample.x == 0 && sample.y == 0);
    CHECK(sample.color[0] == 0.F && sample.pixelSize == 0.F);
    CHECK(sample.pending == 0);
    CHECK(tl_view_sample(NULL, 0.F, 0.F, 8.F, 4, NULL, NULL) == 0);
}

/* A scope without a view: nothing. The graticules need none: the
 * waveform's lines and labels, counted whatever room there is, and the
 * vectorscope's, which is square. */
static void scopes(void)
{
    unsigned char rgba[8 * 8 * 4];
    CHECK(tl_view_scope(NULL, TL_SCOPE_WAVEFORM, 8, 8, rgba) == 0);

    tl_scope_line lines[256];
    tl_scope_label labels[32];
    int lineCount = 256;
    int labelCount = 32;
    int square = 1;
    tl_scope_get_graticule(TL_SCOPE_WAVEFORM, lines, &lineCount, labels, &labelCount, &square);
    CHECK(lineCount > 0 && lineCount <= 256);
    CHECK(labelCount > 0 && labelCount <= 32);
    CHECK(square == 0);
    CHECK(lines[0].x0 >= 0.F && lines[0].x1 <= 1.F);
    CHECK(strlen(labels[0].text) > 0);

    int count = 0;
    tl_scope_get_graticule(TL_SCOPE_WAVEFORM, NULL, &count, NULL, NULL, NULL);
    CHECK(count == lineCount);
    count = 1;
    tl_scope_line one;
    memset(&one, 0, sizeof(one));
    tl_scope_get_graticule(TL_SCOPE_WAVEFORM, &one, &count, NULL, NULL, NULL);
    CHECK(count == lineCount);
    CHECK(one.x0 == lines[0].x0 && one.y1 == lines[0].y1);

    lineCount = 256;
    tl_scope_get_graticule(TL_SCOPE_VECTORSCOPE, lines, &lineCount, NULL, NULL, &square);
    CHECK(lineCount > 0 && lineCount <= 256);
    CHECK(square == 1);
}

/* An image sequence, with a "#" for the frame number, and one of its frames,
 * which is that one picture whatever is beside it. */
static void sequences(tl_engine* engine)
{
    /* The sample is JPEG files, which a minimal build does not read. */
    if (!hasWord(tl_engine_get_image_extensions(engine), "jpg"))
        return;

    char file[1024];
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.#.jpg");
    tl_timeline* timeline = tl_timeline_open(engine, file);
    CHECK(timeline != NULL);
    if (timeline)
    {
        CHECK_NEAR(tl_timeline_get_duration(timeline) * tl_timeline_get_rate(timeline), 90.0, 0.01);
        tl_timeline_close(timeline);
    }
    tl_player* player = tl_player_create(engine, file);
    CHECK(player != NULL);
    if (player)
    {
        CHECK_NEAR(tl_player_get_duration(player) * tl_player_get_rate(player), 90.0, 0.01);
        tl_player_destroy(player);
    }

    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0002.jpg");
    timeline = tl_timeline_open(engine, file);
    CHECK(timeline != NULL);
    if (timeline)
    {
        CHECK_NEAR(tl_timeline_get_duration(timeline) * tl_timeline_get_rate(timeline), 1.0, 0.01);
        tl_timeline_close(timeline);
    }

    /* None there. */
    path(file, sizeof(file), TLRENDER_SAMPLE_DATA, "Seq/Missing.#.jpg");
    timeline = tl_timeline_open(engine, file);
    CHECK(timeline == NULL);
    if (timeline)
        tl_timeline_close(timeline);
}

int main(void)
{
    tl_engine* engine = tl_engine_create(NULL);
    CHECK(engine != NULL);
    if (!engine)
        return 1;
    printf("GPU renderer: %s\n", tl_engine_has_gpu(engine) ? "yes" : "no");
    if (!tl_engine_has_gpu(engine))
    {
        printf("    %s\n", tl_engine_get_error(engine));
    }

    extensions(engine);
    samples();
    scopes();
    players(engine);
    timelines(engine);
    sequences(engine);
    bundles(engine);

    tl_engine_destroy(engine);
    printf("%s: %d failed\n", failures ? "FAILED" : "Passed", failures);
    return failures ? 1 : 0;
}
