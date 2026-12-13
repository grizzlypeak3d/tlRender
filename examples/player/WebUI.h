// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/UI/Viewport.h>

#include <tlRender/Timeline/Player.h>

#include <memory>
#include <string>

//! Whether the page has controls of its own (etc/Web/ui.js).
bool hasWebUI();

//! The player's side of the page's controls. The page draws the
//! controls in HTML over the canvas, and this tells it what the player
//! is doing and does what it asks:
//!
//! * To the page, calls on its tlUI object: opened() with the timeline
//!   and its clips, failed(), time(), playback(), volume(), mute(),
//!   loop(), cache(), stats(), thumbnail() and waveform().
//! * From the page, the functions exported at the end of WebUI.cpp:
//!   tlPlayback(), tlSeek(), tlStep(), tlSetVolume(), tlSetMute(),
//!   tlSetLoop(), tlSetInOut(), tlFrameView(), tlThumbnail(),
//!   tlThumbnailCancel(), tlWaveform() and tlWaveformCancel().
//!
//! Times cross as seconds from the start of the timeline.
class WebUI : public std::enable_shared_from_this<WebUI>
{
protected:
    WebUI() = default;

public:
    ~WebUI();

    static std::shared_ptr<WebUI> create(
        const std::shared_ptr<ftk::Context>&,
        const std::shared_ptr<tl::ui::Viewport>&);

    //! The timeline is open.
    void setPlayer(const std::shared_ptr<tl::Player>&);

    //! The timeline could not be opened.
    void setError(const std::string&);

private:
    struct Private;
    std::unique_ptr<Private> _p;

    friend struct WebUIAccess;
};
