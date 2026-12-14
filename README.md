[![License](https://img.shields.io/badge/License-BSD%203--Clause-blue.svg)](https://opensource.org/licenses/BSD-3-Clause)
[![Build Status](https://github.com/grizzlypeak3d/tlRender/actions/workflows/ci-workflow.yml/badge.svg)](https://github.com/grizzlypeak3d/tlRender/actions/workflows/ci-workflow.yml)
[![PyPI](https://img.shields.io/pypi/v/tlrender.svg)](https://pypi.org/project/tlrender/)

# ![tlRender Icon](https://raw.githubusercontent.com/grizzlypeak3d/tlRender/main/etc/Icons/tlRender_32.png)&nbsp;tlRender

tlRender is an open source library for building playback and review
applications for visual effects, film, and animation.

It plays timelines of movies, image sequences, and audio, with
OpenTimelineIO and OpenColorIO. The library is written in C++, with Python
bindings.

An example application built with tlRender, comparing two images:

![player 1](https://raw.githubusercontent.com/grizzlypeak3d/tlRender/main/etc/Images/player_1.png)
![player 2](https://raw.githubusercontent.com/grizzlypeak3d/tlRender/main/etc/Images/player_2.png)

Features:
* Support for timelines, image sequences, movies, and audio files
* A/B comparison with wipe, overlay, and difference modes
* Color management with OpenColorIO
* Multi-track audio with variable speed and reverse playback
* Experimental support for USD files
* Available for Linux, macOS, and Windows


## Web player

An experimental build of the example player runs in the browser. Each
of these opens in a player of its own:

| | |
| --- | --- |
| [![ASC StEM2](https://raw.githubusercontent.com/grizzlypeak3d/tlRender/main/etc/Images/web_stem2.jpg)](https://grizzlypeak3d.github.io/tlRender/player/) | [![AWS Picchu Edit](https://raw.githubusercontent.com/grizzlypeak3d/tlRender/main/etc/Images/web_picchu.jpg)](https://grizzlypeak3d.github.io/tlRender/player/?url=https://aswf-dpel-assets.s3.amazonaws.com/picchu/aws-picchu-edit-4096x2048.otioz) |
| [ASC StEM2](https://grizzlypeak3d.github.io/tlRender/player/): a timeline of 197 clips, 2K H.264, 17 minutes | [AWS Picchu Edit](https://grizzlypeak3d.github.io/tlRender/player/?url=https://aswf-dpel-assets.s3.amazonaws.com/picchu/aws-picchu-edit-4096x2048.otioz): a bundle, 18 clips of 4K H.264 and 21 audio tracks |
| [![Netflix Animation Studios ALab](https://raw.githubusercontent.com/grizzlypeak3d/tlRender/main/etc/Images/web_alab.jpg)](https://grizzlypeak3d.github.io/tlRender/player/?url=https://aswf-dpel-assets.s3.amazonaws.com/alab-trailer/alab_mk020_final_edit.h264.otioz) | [![Test pattern](https://raw.githubusercontent.com/grizzlypeak3d/tlRender/main/etc/Images/web_test.jpg)](https://grizzlypeak3d.github.io/tlRender/player/?url=test.otio) |
| [Netflix Animation Studios ALab](https://grizzlypeak3d.github.io/tlRender/player/?url=https://aswf-dpel-assets.s3.amazonaws.com/alab-trailer/alab_mk020_final_edit.h264.otioz): a bundle, 31 clips of HD H.264 | [Test pattern](https://grizzlypeak3d.github.io/tlRender/player/?url=test.otio): two clips of a test movie |

The first three are from the
[ASWF Digital Production Example Library](https://dpel.aswf.io), under
the [ASWF Digital Assets License][assets-license]:

* StEM2 -- Copyright 2022 -- American Society of Cinematographers --
  All rights reserved.
* AWS Picchu Edit Copyright 2023 Amazon Web Services. All rights
  reserved.
* Netflix Animation Studios ALab Copyright 2025 Netflix, Inc. All
  rights reserved.

More about the [web player][web].


## Quick start

A window that plays a timeline, movie, or image sequence given on the
command line, in Python:

```sh
pip install tlRender
```

```python
import feather_tk as ftk
import tlrender as tl
import sys

# Create the context and application.
context = ftk.Context()
tl.ui.init(context)
input = ftk.CmdLineArgString("input", "A timeline, movie, or image sequence.")
app = ftk.App(context, sys.argv, "simple", "Simple player example.", [input])
if app.hasCmdLineHelp:
    sys.exit(0)

# Create a timeline and a player for it.
timeline = tl.Timeline(context, ftk.Path(input.value))
player = tl.Player(context, timeline)

# Show the player in a window.
window = ftk.MainWindow(context, app)
viewport = tl.ui.Viewport(context)
viewport.player = player
window.widget = viewport

# Start playback and run the application.
player.playback = tl.Playback.Forward
app.run()
```

<details>
<summary>The same player in C++</summary>

```cpp
#include <tlRender/UI/Init.h>
#include <tlRender/UI/Viewport.h>
#include <tlRender/Timeline/Player.h>

#include <ftk/UI/App.h>
#include <ftk/UI/MainWindow.h>

#include <iostream>

using namespace ftk;

int main(int argc, char** argv)
{
    try
    {
        // Create the context and application.
        auto context = Context::create();
        tl::ui::init(context);
        auto input = CmdLineArg<std::string>::create(
            "input", "A timeline, movie, or image sequence.");
        auto app = App::create(
            context, argc, argv, "simple", "Simple player example.", { input });
        if (app->hasCmdLineHelp())
            return 0;

        // Create a timeline and a player for it.
        auto timeline = tl::Timeline::create(context, Path(input->getValue()));
        auto player = tl::Player::create(context, timeline);

        // Show the player in a window.
        auto window = MainWindow::create(context, app);
        auto viewport = tl::ui::Viewport::create(context);
        viewport->setPlayer(player);
        window->setWidget(viewport);

        // Start playback and run the application.
        player->setPlayback(tl::Playback::Forward);
        app->run();
    }
    catch (const std::exception& e)
    {
        std::cout << "ERROR: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
```

</details>

The wheel's FFmpeg has no H.264, HEVC, ProRes or AAC; install FFmpeg, or
build from source, to play those. See [Python][python].


## Building

Clone the repository and run the super build script for the platform,
which builds the dependencies and then tlRender:

```sh
git clone https://github.com/grizzlypeak3d/tlRender.git
sh tlRender/sbuild-linux.sh    # or sbuild-macos.sh, or sbuild-win.bat
```

[Building][building] has the requirements for each platform.


## Documentation

* [Python][python]: the wheel and its codecs, rendering without a
  display, playback from a script
* [Building][building]: dependencies, Linux, macOS, and Windows
* [Web player][web]: the page's queries and the web build
* [Examples][examples]: players in C++ and Python, with playback
  controls and a timeline
* [Contributing][contributing]

[python]: https://github.com/grizzlypeak3d/tlRender/blob/main/docs/Python.md
[building]: https://github.com/grizzlypeak3d/tlRender/blob/main/docs/Building.md
[web]: https://github.com/grizzlypeak3d/tlRender/blob/main/docs/WebPlayer.md
[examples]: https://github.com/grizzlypeak3d/tlRender/tree/main/examples
[contributing]: https://github.com/grizzlypeak3d/tlRender/blob/main/CONTRIBUTING.md
[assets-license]: https://github.com/grizzlypeak3d/tlRender/blob/main/etc/Web/LICENSE_ASWF_Digital_Assets.txt
