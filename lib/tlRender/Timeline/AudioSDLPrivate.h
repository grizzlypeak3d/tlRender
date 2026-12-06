// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Core/Audio.h>

#if defined(FTK_SDL2)
#include <SDL2/SDL.h>
#endif // FTK_SDL2
#if defined(FTK_SDL3)
#include <SDL3/SDL.h>
#endif // FTK_SDL3

namespace tl
{
#if defined(FTK_SDL2) || defined(FTK_SDL3)
    //! The SDL audio format for an audio type, or none for a type SDL has
    //! no format for.
    inline SDL_AudioFormat toSDL(AudioType value)
    {
#if defined(FTK_SDL2)
        SDL_AudioFormat out = 0;
        switch (value)
        {
        case AudioType::S8: out = AUDIO_S8; break;
        case AudioType::S16: out = AUDIO_S16; break;
        case AudioType::S32: out = AUDIO_S32; break;
        case AudioType::F32: out = AUDIO_F32; break;
        default: break;
        }
#elif defined(FTK_SDL3)
        SDL_AudioFormat out = SDL_AUDIO_UNKNOWN;
        switch (value)
        {
        case AudioType::S8: out = SDL_AUDIO_S8; break;
        case AudioType::S16: out = SDL_AUDIO_S16; break;
        case AudioType::S32: out = SDL_AUDIO_S32; break;
        case AudioType::F32: out = SDL_AUDIO_F32; break;
        default: break;
        }
#endif // FTK_SDL2
        return out;
    }

    //! The audio type for an SDL audio format, F32 for one it does not
    //! have.
    inline AudioType fromSDL(SDL_AudioFormat value)
    {
        AudioType out = AudioType::F32;
        if (SDL_AUDIO_BITSIZE(value) == 8 &&
            SDL_AUDIO_ISSIGNED(value) &&
            !SDL_AUDIO_ISFLOAT(value))
        {
            out = AudioType::S8;
        }
        else if (SDL_AUDIO_BITSIZE(value) == 16 &&
            SDL_AUDIO_ISSIGNED(value) &&
            !SDL_AUDIO_ISFLOAT(value))
        {
            out = AudioType::S16;
        }
        else if (SDL_AUDIO_BITSIZE(value) == 32 &&
            SDL_AUDIO_ISSIGNED(value) &&
            !SDL_AUDIO_ISFLOAT(value))
        {
            out = AudioType::S32;
        }
        return out;
    }
#endif // FTK_SDL2 || FTK_SDL3
}
