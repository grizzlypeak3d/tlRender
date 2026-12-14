# Building

tlRender is built with CMake. A super build script for each platform
builds the dependencies and then tlRender.

## Dependencies

A CMake super build script is provided to build all of the dependencies from
source. When a dependency's version changes, `etc/SuperBuild/clean.py` takes it
out of the build, with what is built on it and the files it installed, so the
next super build builds them again:

```
python3 tlRender/etc/SuperBuild/clean.py FFmpeg
```

Build options go in `etc/Config/local.cmake`, which is not tracked. For
example, to enable USD (building USD also requires Python 3):

```cmake
set(TLRENDER_USD ON CACHE BOOL "")
```

Required dependencies:
* [feather-tk](https://github.com/grizzlypeak3d/feather-tk)
* [Imath](https://github.com/AcademySoftwareFoundation/Imath)
* [minizip-ng](https://github.com/zlib-ng/minizip-ng)
* [OpenTimelineIO](https://github.com/PixarAnimationStudios/OpenTimelineIO)

Optional dependencies:
* [OpenSSL](https://www.openssl.org)
* [libssh2](https://libssh2.org)
* [curl](https://curl.se/libcurl)
* [OpenColorIO](https://github.com/AcademySoftwareFoundation/OpenColorIO)
* [SDL2](https://www.libsdl.org)
* [JPEG](https://libjpeg-turbo.org)
* [TIFF](http://www.libtiff.org)
* [PNG](https://libpng.sourceforge.io/index.html)
* [OpenEXR](https://www.openexr.com/)
* [FFmpeg](https://ffmpeg.org)
* [OpenUSD](https://github.com/PixarAnimationStudios/OpenUSD)


## Linux

Requirements:
* Git
* CMake 3.31
* pkg-config, which FFmpeg finds its AV1 and H.264 codec libraries with, and SDL Wayland and the audio servers

### Debian

Install system packages:
```
sudo apt-get install build-essential git cmake pkg-config xorg-dev libglu1-mesa-dev mesa-common-dev mesa-utils libasound2-dev libpulse-dev libpipewire-0.3-dev libva-dev libdrm-dev libwayland-dev wayland-protocols libxkbcommon-dev libegl1-mesa-dev libdecor-0-dev
```
The Wayland packages are optional; without them SDL is built with X11 only and runs through XWayland on a Wayland desktop.

### Rocky 9

Install system packages:
```
sudo dnf install git pkgconf-pkg-config libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel mesa-libGL-devel pipewire-devel libva-devel libdrm-devel wayland-devel wayland-protocols-devel libxkbcommon-devel mesa-libEGL-devel libdecor-devel
```

### Rocky 8

Install system packages:
```
sudo dnf install git pkgconf-pkg-config libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel mesa-libGL-devel pipewire-devel libva-devel libdrm-devel wayland-devel wayland-protocols-devel libxkbcommon-devel mesa-libEGL-devel
```
Install newer compiler:
```
sudo dnf install gcc-toolset-13
```
Enable newer compiler:
```
scl enable gcc-toolset-13 bash
```

NVIDIA hardware decoding loads the driver's CUDA library at run time. On
RHEL family systems that is a separate package:
```
sudo dnf install nvidia-driver-cuda-libs
```

### Build

Clone the repository:
```
git clone https://github.com/grizzlypeak3d/tlRender.git
```

Run the super build script:
```
sh tlRender/sbuild-linux.sh
```

Try running the example player:
```
./build-Release/examples/player/player -url tlRender/etc/SampleData/MultipleClips.otio
```

Example running gcovr for code coverage:
```
gcovr -r ../../../../lib --html --object-directory lib --html-details --output gcov.html lib/tlCore lib/tlIO lib/tlTimeline
```


## macOS

Requirements:
* Git
* Xcode
* CMake 3.31
* pkg-config (`brew install pkgconf`), which FFmpeg finds its AV1 and H.264 codec libraries with

Clone the repository:
```
git clone https://github.com/grizzlypeak3d/tlRender.git
```

Run the super build script:
```
sh tlRender/sbuild-macos.sh
```

Try running the example player:
```
./build-Release/examples/player/player -url tlRender/etc/SampleData/MultipleClips.otio
```

These aliases are convenient for switching between architectures:
```
alias arm="env /usr/bin/arch -arm64 /bin/zsh --login"
alias intel="env /usr/bin/arch -x86_64 /bin/zsh --login"
```


## Windows

Requirements:
* Git (https://git-scm.com)
* Visual Studio 2022
* CMake 3.31
* NASM (https://www.nasm.us) for compiling FFmpeg and libjpeg-turbo.
* MSYS2 (https://www.msys2.org) for compiling FFmpeg.
* Strawberry Perl (https://strawberryperl.com/) for compiling AOM and network support.
* Python 3.11 for compiling USD.

Open the Visual Studio command console "x64 Native Tools Command Prompt for VS 2022".
This can be found in the Start menu, in the "Visual Studio 2022" folder.

Clone the repository:
```
git clone https://github.com/grizzlypeak3d/tlRender.git
```

Run the super build script:
```
tlRender\sbuild-win.bat
```

Try running the example player:
```
set PATH=%CD%\install-Release\bin;%PATH%
```
```
.\build-Release\examples\player\Release\player -url tlRender\etc\SampleData\MultipleClips.otio
```
