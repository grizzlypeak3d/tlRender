# Python

The Python bindings are one wheel per platform for CPython 3.12 and later,
built on the [feather-tk](https://pypi.org/project/feather-tk/) wheel, which
pip installs with them, and
[OpenTimelineIO](https://pypi.org/project/opentimelineio/). Python 3.12 or
3.13 is the easy choice for now: OpenTimelineIO has no prebuilt wheels yet
for Python 3.14, or for Intel macOS, and there pip builds it from source,
which needs a C++ compiler and the Python development files.

```python
import opentimelineio as otio
import feather_tk as ftk
import tlrender as tl
```

The wheel has only the FFmpeg codecs that need no patent license: AV1, APV,
VP8 and VP9, MPEG-2 and MPEG-4, MJPEG, FFV1, CineForm, UT Video, HuffYUV,
MagicYUV, Dirac, PNG, v210, and the FLAC, Opus, Vorbis, ALAC, MP3 and PCM
audio codecs. **H.264, HEVC, ProRes, DNxHD, DV and AAC are not in it**, so a
camera movie or anything else carrying them does not open with the wheel
alone. Two ways to play them: install FFmpeg yourself, and tlRender reads
them with the `ffmpeg` and `ffprobe` commands on `PATH`; or build from
source, where the codecs are compiled in.

OpenTimelineIO does not publish wheels for every platform tlRender does, so
on some pip builds it from source, which needs a C++ compiler.

## Without a display

A script with no window asks the timeline for frames. `Timeline.getVideo()`
returns once the frame is decoded, with no player, clock or audio device.
One frame of a sequence opens that frame alone; `ftk.expandSeq` finds the
rest of the sequence beside it on disk:

```python
import numpy as np
import feather_tk as ftk
import tlrender as tl

context = ftk.Context()
tl.init(context)
path = ftk.expandSeq(ftk.Path("render.0001.exr"), ftk.PathOptions())
timeline = tl.Timeline(context, path)

frame = timeline.getVideo(timeline.timeRange.start_time)
image = frame.layers[0].image
pixels = np.asarray(image)       # (height, width, channels), the right way up
print(pixels.dtype, pixels.shape, pixels.max())
```

A time with no clip gives a frame with no layers, and a frame that cannot be
read a layer whose image is `None`.

A `Timeline` also takes an `opentimelineio.schema.Timeline` object, so a
timeline built or edited in Python plays without being written to a file
first.
`Timeline.otioTimeline` hands it back as one, in the format of the latest
OpenTimelineIO release, which every opentimelineio package reads.

`OffscreenRender` draws frames the way a viewport does, a compare included,
to an image you can write or read. A compare is a frame from each timeline,
the second at the time `getCompareTime()` gives, counted from its own start
as a `Player` compares them:

```python
v002 = tl.Timeline(context,
    ftk.expandSeq(ftk.Path("v002/render.0001.exr"), ftk.PathOptions()))
options = tl.CompareOptions()
options.compare = tl.Compare.Tile
t = timeline.timeRange.start_time
frames = [timeline.getVideo(t),
          v002.getVideo(tl.getCompareTime(t, timeline.timeRange, v002.timeRange))]
image = tl.OffscreenRender(context).render(frames, options)

info = tl.IOInfo()
info.video = [image.info]
writer = tl.WriteSystem(context).write(ftk.Path("compare.png"), info)
writer.writeVideo(t, image)
writer.finish()
```

Keep one `OffscreenRender` and render the same frames again with other
options -- a wipe position, a size, a look -- and the frames are kept on the
GPU rather than copied in each time. They are told apart by the image, so
after changing an image's pixels in place call `clearCache()`.
[compare.py](https://github.com/grizzlypeak3d/tlRender/tree/main/examples/python/compare.py)
renders a tile and then sweeps a wipe this way.

Its OpenGL context is a hidden window's. On Linux with no display at all --
a container, a render farm node, continuous integration -- set
`SDL_VIDEO_DRIVER=offscreen` in the environment, and it is an EGL context
with no window system. That needs Mesa's EGL and DRI drivers (on Debian and
Ubuntu, `libegl1 libgl1-mesa-dri libgbm1`), and uses the GPU where there is
one and Mesa's software renderer where there is not. Where there is no sound
card either, set `SDL_AUDIO_DRIVER=dummy`: audio then goes nowhere, and the
audio libraries are not asked for devices, which is what prints their errors
in a container.

For playback, a `Player` decodes ahead of its current time on threads of its
own, and what it has decoded reaches `currentVideo` only in `Context.tick()`.
A tick does not wait for anything, so a script playing without an
application's event loop sleeps a few milliseconds between ticks. After a
seek `currentVideo` holds the previous frame until the new one is decoded;
check each frame's time.

The [Python examples](https://github.com/grizzlypeak3d/tlRender/tree/main/examples/python)
show the API in use. The wheel also carries the C++ libraries, headers, and
CMake package, so a project with its own bindings can build against the same
installation:

```sh
cmake -DtlRender_DIR="$(python -c "import tlrender; print(tlrender.get_cmake_dir())")" ...
```

tlRender's package finds feather-tk's in the `feather_tk` package beside it.
