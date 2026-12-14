# Web Player

An experimental build of the example player runs in the browser,
playing movies, timelines and bundles with the WebCodecs API. The
[README](../README.md#web-player) has a player for each of the sample
files.

The page draws the controls over the picture, where they fade while it
plays: the timeline as a strip to scrub along, a block a clip with its
picture in it and the sound under it, the transport, and the clips as a
grid to pick from. A drag across the picture steps through the frames.
The "classic" query shows the example's own controls, with the timeline
widget.

The "url" query plays a movie, a timeline (.otio) or a bundle (.otioz)
from any host that allows cross-origin range reads. A bundle is read
where it is: its timeline and the ranges of it that hold the media being
played, which can be MP4 or QuickTime movies the browser decodes, WAV
audio and JPEG stills. The page asks the browser for as much memory
as it will give, from 2GB down; a "mem" query names the maximum in
megabytes for a browser that refuses even the smallest, or for trying
one. Decoded frames stay on the GPU: the browser imports each one into a
WebGL texture and the viewport draws it there, with no copy through
memory. The "copy" query takes the older path, which copies every frame
into memory, for comparison, and a "frames" query sets how many frames
are kept ahead and behind as textures.

The web build is `etc/Web/build.sh`, which builds the dependencies and
the player with Emscripten; it needs `emcc` on the path. The Web
workflow runs it on every push to main and publishes the result to the
page above.
