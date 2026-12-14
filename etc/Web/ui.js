// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.
//
// The player's controls, drawn by the page over the picture: a bar at
// the top with the samples and the clip, and a bar at the bottom with
// the timeline as a strip, a block a clip with its picture in it, and
// the transport. The clips are also a grid over the picture. The bars
// fade while the picture plays and nothing is touched.
//
// The application tells this what it is doing through the tlUI object
// made here, and does what this asks through the functions it exports
// (see examples/player/WebUI.h). Times are seconds from the start of
// the timeline.

(function() {
'use strict';

if (new URLSearchParams(location.search).has('classic'))
{
    return;
}

// The timelines to try, from the menu. Media on another host is read
// from there, only as much as plays. The first three are from the ASWF
// Digital Production Example Library, whose license asks for the
// copyright notice wherever their pictures are shown, and for them to
// be called by these names (see LICENSE_ASWF_Digital_Assets.txt). The
// two bundles are the library's own files, read where they are.
var DPEL = 'https://aswf-dpel-assets.s3.amazonaws.com/';
var SAMPLES = [
    {
        name: 'ASC StEM2',
        url: 'StEM2_Web.otio',
        note: '197 clips, 2K H.264, 17 minutes',
        copyright: 'StEM2 \u2013 Copyright 2022 \u2013 American Society of ' +
            'Cinematographers \u2013 All rights reserved.'
    },
    {
        name: 'AWS Picchu Edit',
        url: DPEL + 'picchu/aws-picchu-edit-4096x2048.otioz',
        note: 'A bundle: 18 clips, 4K H.264, 21 audio tracks, 7 minutes',
        copyright: 'AWS Picchu Edit Copyright 2023 Amazon Web Services. ' +
            'All rights reserved.'
    },
    {
        name: 'Netflix Animation Studios ALab',
        url: DPEL + 'alab-trailer/alab_mk020_final_edit.h264.otioz',
        note: 'A bundle: 31 clips, HD H.264, 2 minutes',
        copyright: 'Netflix Animation Studios ALab Copyright 2025 Netflix, ' +
            'Inc. All rights reserved.'
    },
    {
        name: 'Test pattern',
        url: 'test.otio',
        note: 'Two clips of a test movie'
    }
];
var DEFAULT_URL = SAMPLES[0].url;
var IDLE_MS = 2600;
// The controls' color, and the playhead's.
var ACCENT = '#0a84ff';
var PLAYHEAD = '#ff5d05';

var ICONS = {
    play: '<path d="M7 4.5v15a1 1 0 0 0 1.5.86l12.5-7.5a1 1 0 0 0 0-1.72L8.5 3.64A1 1 0 0 0 7 4.5z"/>',
    pause: '<rect x="5.5" y="4" width="4.5" height="16" rx="1.2"/><rect x="14" y="4" width="4.5" height="16" rx="1.2"/>',
    start: '<rect x="4" y="5" width="2.6" height="14" rx="1"/><path d="M19.5 5.9v12.2a.8.8 0 0 1-1.24.67L8.9 12.67a.8.8 0 0 1 0-1.34l9.36-6.1a.8.8 0 0 1 1.24.67z"/>',
    end: '<rect x="17.4" y="5" width="2.6" height="14" rx="1"/><path d="M4.5 5.9v12.2a.8.8 0 0 0 1.24.67l9.36-6.1a.8.8 0 0 0 0-1.34L5.74 5.23a.8.8 0 0 0-1.24.67z"/>',
    prevFrame: '<rect x="15.6" y="6" width="2.4" height="12" rx="1"/><path d="M13 7v10a.7.7 0 0 1-1.1.58l-7.2-5a.7.7 0 0 1 0-1.16l7.2-5A.7.7 0 0 1 13 7z"/>',
    nextFrame: '<rect x="6" y="6" width="2.4" height="12" rx="1"/><path d="M11 7v10a.7.7 0 0 0 1.1.58l7.2-5a.7.7 0 0 0 0-1.16l-7.2-5A.7.7 0 0 0 11 7z"/>',
    prevClip: '<path d="M14.7 5.3a1 1 0 0 1 0 1.4L9.4 12l5.3 5.3a1 1 0 1 1-1.4 1.4l-6-6a1 1 0 0 1 0-1.4l6-6a1 1 0 0 1 1.4 0z"/>',
    nextClip: '<path d="M9.3 5.3a1 1 0 0 0 0 1.4l5.3 5.3-5.3 5.3a1 1 0 1 0 1.4 1.4l6-6a1 1 0 0 0 0-1.4l-6-6a1 1 0 0 0-1.4 0z"/>',
    volume: '<path d="M4 9.5v5a1 1 0 0 0 1 1h3l4.3 3.6a.8.8 0 0 0 1.3-.6v-13a.8.8 0 0 0-1.3-.6L8 8.5H5a1 1 0 0 0-1 1z"/><path d="M16.2 8.3a1 1 0 0 1 1.4.1 5.6 5.6 0 0 1 0 7.2 1 1 0 1 1-1.5-1.3 3.6 3.6 0 0 0 0-4.6 1 1 0 0 1 .1-1.4z"/>',
    mute: '<path d="M4 9.5v5a1 1 0 0 0 1 1h3l4.3 3.6a.8.8 0 0 0 1.3-.6v-13a.8.8 0 0 0-1.3-.6L8 8.5H5a1 1 0 0 0-1 1z"/><path d="M16.3 9.3a1 1 0 0 1 1.4 0l1.3 1.3 1.3-1.3a1 1 0 1 1 1.4 1.4L20.4 12l1.3 1.3a1 1 0 0 1-1.4 1.4L19 13.4l-1.3 1.3a1 1 0 0 1-1.4-1.4l1.3-1.3-1.3-1.3a1 1 0 0 1 0-1.4z"/>',
    loop: '<path d="M7 7h9.6l-1.3-1.3a1 1 0 1 1 1.4-1.4l3 3a1 1 0 0 1 0 1.4l-3 3a1 1 0 0 1-1.4-1.4L16.6 9H7a2 2 0 0 0-2 2v1a1 1 0 1 1-2 0v-1a4 4 0 0 1 4-4zm10 10H7.4l1.3 1.3a1 1 0 1 1-1.4 1.4l-3-3a1 1 0 0 1 0-1.4l3-3a1 1 0 0 1 1.4 1.4L7.4 15H17a2 2 0 0 0 2-2v-1a1 1 0 1 1 2 0v1a4 4 0 0 1-4 4z"/>',
    grid: '<path d="M5 3.5h4A1.5 1.5 0 0 1 10.500 5v4A1.5 1.5 0 0 1 9 10.500H5A1.5 1.5 0 0 1 3.500 9V5A1.5 1.5 0 0 1 5 3.500zm.3 1.800v3.400h3.400V5.300zM15 3.500h4A1.5 1.5 0 0 1 20.500 5v4a1.5 1.5 0 0 1-1.500 1.500h-4A1.5 1.5 0 0 1 13.500 9V5A1.5 1.5 0 0 1 15 3.500zm.3 1.800v3.400h3.400V5.300zM5 13.500h4a1.500 1.500 0 0 1 1.500 1.500v4A1.500 1.500 0 0 1 9 20.500H5A1.500 1.500 0 0 1 3.500 19v-4A1.500 1.500 0 0 1 5 13.500zm.3 1.800v3.400h3.400v-3.400zm9.700-1.800h4a1.500 1.500 0 0 1 1.500 1.500v4a1.500 1.500 0 0 1-1.500 1.500h-4a1.500 1.500 0 0 1-1.500-1.500v-4a1.500 1.500 0 0 1 1.500-1.500zm.3 1.800v3.400h3.400v-3.400z" fill-rule="evenodd"/>',
    zoomOut: '<path d="M10.500 3a7.500 7.500 0 0 1 5.900 12.100l4.300 4.200a1 1 0 0 1-1.400 1.400l-4.200-4.300A7.500 7.500 0 1 1 10.500 3zm0 2a5.500 5.500 0 1 0 0 11 5.500 5.500 0 0 0 0-11zM7.800 9.600h5.400a.9.900 0 0 1 0 1.800H7.800a.9.900 0 0 1 0-1.800z" fill-rule="evenodd"/>',
    zoomIn: '<path d="M10.500 3a7.500 7.500 0 0 1 5.900 12.100l4.300 4.200a1 1 0 0 1-1.400 1.400l-4.200-4.300A7.500 7.500 0 1 1 10.500 3zm0 2a5.500 5.500 0 1 0 0 11 5.500 5.500 0 0 0 0-11zm0 2a.9.900 0 0 1 .9.900v1.700h1.800a.9.900 0 0 1 0 1.800h-1.800v1.800a.9.900 0 0 1-1.800 0v-1.800H7.800a.9.900 0 0 1 0-1.800h1.800V7.900a.9.900 0 0 1 .9-.9z" fill-rule="evenodd"/>',
    fit: '<path d="M4 9V6a2 2 0 0 1 2-2h3a1 1 0 1 1 0 2H6v3a1 1 0 1 1-2 0zm11-5h3a2 2 0 0 1 2 2v3a1 1 0 1 1-2 0V6h-3a1 1 0 1 1 0-2zM5 14a1 1 0 0 1 1 1v3h3a1 1 0 1 1 0 2H6a2 2 0 0 1-2-2v-3a1 1 0 0 1 1-1zm14 0a1 1 0 0 1 1 1v3a2 2 0 0 1-2 2h-3a1 1 0 1 1 0-2h3v-3a1 1 0 0 1 1-1z"/><rect x="8.5" y="9" width="7" height="6" rx="1"/>',
    full: '<path d="M4 9V6a2 2 0 0 1 2-2h3a1 1 0 1 1 0 2H6v3a1 1 0 1 1-2 0zm11-5h3a2 2 0 0 1 2 2v3a1 1 0 1 1-2 0V6h-3a1 1 0 1 1 0-2zM5 14a1 1 0 0 1 1 1v3h3a1 1 0 1 1 0 2H6a2 2 0 0 1-2-2v-3a1 1 0 0 1 1-1zm14 0a1 1 0 0 1 1 1v3a2 2 0 0 1-2 2h-3a1 1 0 1 1 0-2h3v-3a1 1 0 0 1 1-1z"/>',
    info: '<path d="M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18zm0 2a7 7 0 1 1 0 14 7 7 0 0 1 0-14zm0 2.600a1.200 1.200 0 1 0 0 2.400 1.200 1.200 0 0 0 0-2.400zM11 11.500a1 1 0 0 1 2 0V16a1 1 0 1 1-2 0z"/>',
    chevron: '<path d="M6.300 9.300a1 1 0 0 1 1.400 0l4.300 4.300 4.300-4.300a1 1 0 1 1 1.400 1.400l-5 5a1 1 0 0 1-1.400 0l-5-5a1 1 0 0 1 0-1.400z"/>'
};

function icon(name)
{
    return '<svg viewBox="0 0 24 24" aria-hidden="true">' + ICONS[name] + '</svg>';
}

function button(id, iconName, label, extra)
{
    return '<button type="button" class="tl-btn ' + (extra || '') + '" id="' + id +
        '" title="' + label + '" aria-label="' + label + '">' + icon(iconName) + '</button>';
}

// A phone or a tablet lays the page out at the device's width.
var meta = document.createElement('meta');
meta.name = 'viewport';
meta.content = 'width=device-width, initial-scale=1, viewport-fit=cover';
document.head.appendChild(meta);


var root = document.createElement('div');
root.className = 'tl-ui';
root.innerHTML =
    '<div class="tl-center">' +
        '<div class="tl-status" id="tl-status"><span class="tl-dots">Loading</span></div>' +
        '<button type="button" class="tl-big" id="tl-big" aria-label="Play" hidden>' + icon('play') + '</button>' +
    '</div>' +
    '<div class="tl-wall" id="tl-wall" hidden><div class="tl-cards" id="tl-cards"></div></div>' +
    '<div class="tl-chrome tl-top">' +
        '<div class="tl-bar">' +
            '<button type="button" class="tl-btn tl-title" id="tl-title" aria-haspopup="true" aria-expanded="false" title="Samples">' +
                '<span id="tl-name">tlRender</span>' + icon('chevron') + '</button>' +
            button('tl-clips', 'grid', 'Clips (C)') +
            '<div class="tl-clip" id="tl-clip"></div>' +
            button('tl-info-btn', 'info', 'Information (I)') +
            button('tl-fit', 'fit', 'Fit the picture (Backspace)', 'tl-narrow-hide') +
            button('tl-full', 'full', 'Full screen (F)') +
        '</div>' +
        '<div class="tl-drop">' +
            '<div class="tl-menu" id="tl-menu" hidden></div>' +
            '<div class="tl-info" id="tl-info" hidden></div>' +
        '</div>' +
    '</div>' +
    '<div class="tl-chrome tl-bottom">' +
        '<div class="tl-bar tl-bar-bottom">' +
            '<div class="tl-strip" id="tl-strip"><canvas></canvas><div class="tl-tip" id="tl-tip" hidden></div></div>' +
            '<div class="tl-row">' +
                button('tl-start', 'start', 'Start (Home)') +
                button('tl-prev-frame', 'prevFrame', 'Previous frame (Left)', 'tl-narrow-hide') +
                button('tl-play', 'play', 'Play (Space)', 'tl-play') +
                button('tl-next-frame', 'nextFrame', 'Next frame (Right)', 'tl-narrow-hide') +
                button('tl-end', 'end', 'End (End)') +
                '<div class="tl-clip-step">' +
                    button('tl-prev-clip', 'prevClip', 'Previous clip (Up)') +
                    '<button type="button" class="tl-btn tl-loop" id="tl-loop" title="Loop the clip (L)" aria-pressed="false">' +
                        icon('loop') + '<span>Loop Clip</span></button>' +
                    button('tl-next-clip', 'nextClip', 'Next clip (Down)') +
                '</div>' +
                '<div class="tl-spacer"></div>' +
                '<div class="tl-volume">' +
                    button('tl-mute', 'volume', 'Mute (M)') +
                    '<input type="range" id="tl-volume" min="0" max="100" value="100" aria-label="Volume">' +
                '</div>' +
                button('tl-zoom-out', 'zoomOut', 'Zoom the timeline out', 'tl-narrow-hide') +
                button('tl-zoom-in', 'zoomIn', 'Zoom the timeline in', 'tl-narrow-hide') +
                '<div class="tl-time" id="tl-time">00:00:00:00</div>' +
            '</div>' +
        '</div>' +
    '</div>';
document.body.appendChild(root);

function $(id) { return document.getElementById(id); }
var el = {
    status: $('tl-status'), big: $('tl-big'), title: $('tl-title'),
    name: $('tl-name'), clip: $('tl-clip'), infoBtn: $('tl-info-btn'),
    fit: $('tl-fit'), full: $('tl-full'), menu: $('tl-menu'),
    info: $('tl-info'), wall: $('tl-wall'), cards: $('tl-cards'),
    strip: $('tl-strip'), tip: $('tl-tip'), clips: $('tl-clips'),
    prevClip: $('tl-prev-clip'), nextClip: $('tl-next-clip'),
    start: $('tl-start'), prevFrame: $('tl-prev-frame'), play: $('tl-play'),
    nextFrame: $('tl-next-frame'), end: $('tl-end'), loop: $('tl-loop'),
    mute: $('tl-mute'), volume: $('tl-volume'), zoomOut: $('tl-zoom-out'),
    zoomIn: $('tl-zoom-in'), time: $('tl-time')
};
var stripCanvas = el.strip.querySelector('canvas');

var state = {
    open: false,
    info: null,
    clips: [],
    time: 0,
    playback: 0,
    played: false,
    volume: 1,
    mute: false,
    cache: [],
    current: -1,
    speed: 0,
    dropped: 0,
    hover: -1,
    scrubbing: false,
    // The clip that loops, when one does.
    loopClip: false,
    // How far the strip is zoomed, a doubling a level, the time at its
    // left edge, and whether it keeps the playhead in it while playing.
    level: 0,
    viewStart: 0,
    following: true
};

function call(name)
{
    var f = globalThis.Module && Module['_' + name];
    if (f && state.open)
    {
        return f.apply(null, Array.prototype.slice.call(arguments, 1));
    }
}

function escapeHtml(text)
{
    return String(text).replace(/[&<>"']/g, function(c) {
        return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
    });
}

function pad(value) { return (value < 10 ? '0' : '') + value; }

// Timecode, counting whole frames at the nearest whole rate.
function timecode(seconds)
{
    var rate = Math.max(1, Math.round(state.info ? state.info.rate : 24));
    var frames = Math.round(seconds * (state.info ? state.info.rate : 24));
    var f = frames % rate;
    var s = Math.floor(frames / rate);
    return pad(Math.floor(s / 3600)) + ':' + pad(Math.floor(s / 60) % 60) + ':' +
        pad(s % 60) + ':' + pad(f);
}

function lengthLabel(seconds)
{
    if (seconds >= 60)
    {
        return Math.floor(seconds / 60) + ':' + pad(Math.floor(seconds % 60));
    }
    return seconds.toFixed(1) + ' s';
}

// The clip at a time: the last that starts at or before it.
function clipAt(seconds)
{
    var clips = state.clips;
    var lo = 0;
    var hi = clips.length - 1;
    var out = -1;
    while (lo <= hi)
    {
        var mid = (lo + hi) >> 1;
        if (clips[mid].start <= seconds + 1e-6)
        {
            out = mid;
            lo = mid + 1;
        }
        else
        {
            hi = mid - 1;
        }
    }
    if (out >= 0 && seconds >= clips[out].start + clips[out].duration + 1e-6)
    {
        // In a gap after it.
        return -1;
    }
    return out;
}

//
// Drawing. Everything that follows the time is drawn once a frame at
// most, however often the application tells it.
//

var dirty = false;
function invalidate()
{
    // Not while the controls are faded out: waking them draws them as
    // they are by then.
    if (!dirty && !isIdle())
    {
        dirty = true;
        requestAnimationFrame(function() {
            dirty = false;
            draw();
        });
    }
}

function draw()
{
    if (!state.open || isIdle())
    {
        return;
    }
    el.time.textContent = timecode(state.info.start + state.time);
    var current = clipAt(state.time);
    if (current !== state.current)
    {
        setCurrent(current);
    }
    followPlayhead();
    drawStrip();
}

//
// Pictures: the frame at a time, so many pixels high, asked of the
// application once and kept. A picture not arrived by the time nothing
// wants it is let go. They are asked for a few at a time, and one at a
// time while the picture plays: each is a read from the server, which
// playing wants for itself.
//

var thumbs = {};
var thumbIds = {};
var thumbQueue = [];
var thumbAsked = 0;
var thumbNextId = 1;
var thumbStamp = 0;
var THUMBS_MAX = 600;

function thumbPump()
{
    var most = state.playback ? 1 : 4;
    while (thumbAsked < most && thumbQueue.length)
    {
        var entry = thumbQueue.shift();
        entry.asked = true;
        ++thumbAsked;
        call('tlThumbnail', entry.id, entry.seconds, entry.height);
    }
}

function thumbKey(frame, height) { return frame + '@' + height; }

function thumbGet(frame, height)
{
    var key = thumbKey(frame, height);
    var entry = thumbs[key];
    if (!entry)
    {
        entry = thumbs[key] = {
            key: key, canvas: null, id: thumbNextId++, stamp: 0, asked: false,
            seconds: (frame + .1) / state.info.rate, height: height
        };
        thumbIds[entry.id] = entry;
        thumbQueue.push(entry);
        thumbPump();
    }
    entry.stamp = ++thumbStamp;
    return entry;
}

function thumbDrop(entry)
{
    if (entry && !entry.canvas && thumbs[entry.key] === entry)
    {
        if (entry.asked)
        {
            call('tlThumbnailCancel', entry.id);
            thumbAsked = Math.max(0, thumbAsked - 1);
        }
        else
        {
            thumbQueue.splice(thumbQueue.indexOf(entry), 1);
        }
        delete thumbIds[entry.id];
        delete thumbs[entry.key];
        thumbPump();
    }
}

function thumbTrim()
{
    var keys = Object.keys(thumbs);
    if (keys.length > THUMBS_MAX)
    {
        keys.sort(function(a, b) { return thumbs[a].stamp - thumbs[b].stamp; });
        for (var i = 0; i < keys.length - THUMBS_MAX; ++i)
        {
            if (thumbs[keys[i]].canvas)
            {
                delete thumbs[keys[i]];
            }
        }
    }
}

// A picture into a box, filling it: what does not fit is cut off
// either side, not squeezed.
function drawCover(c, image, x, y, w, h)
{
    var scale = Math.max(w / image.width, h / image.height);
    var sw = Math.min(image.width, w / scale);
    var sh = Math.min(image.height, h / scale);
    c.drawImage(
        image,
        (image.width - sw) / 2, (image.height - sh) / 2, sw, sh,
        x, y, w, h);
}

//
// The timeline, as a strip: a block a clip, as wide as the clip is
// long, with its picture in it when it is wide enough for one and a
// frame after another when it is wider. Zoomed, by the buttons, a
// doubling at a step, it shows part of the timeline, and turns a page
// when the playhead runs off the end of it.
//

var RAIL = 7;
// The row of sound under the blocks, and the gap above it.
var WAVE_H = 22;
var WAVE_GAP = 3;
// How many peaks a window of the sound comes as, a slice of it each.
var WAVE_SLICES = 4;
var PICTURE_MIN = 18;
var NAME_MIN = 44;
var FRAME_MAX = 16;
var strip = null;
var stripLast = null;

function stripVisible()
{
    return state.info.duration / Math.pow(2, state.level);
}

function stripMaxLevel()
{
    var most = state.info.duration * state.info.rate * FRAME_MAX /
        Math.max(1, el.strip.clientWidth);
    return most > 1 ? Math.ceil(Math.log(most) / Math.LN2) : 0;
}

function stripClamp()
{
    state.viewStart = Math.max(
        0, Math.min(state.info.duration - stripVisible(), state.viewStart));
}

function stripX(seconds)
{
    return (seconds - state.viewStart) / stripVisible() * el.strip.clientWidth;
}

function stripZoom(by)
{
    var level = Math.max(0, Math.min(stripMaxLevel(), state.level + by));
    if (level === state.level)
    {
        return;
    }
    // About the playhead, which stays where it is in the strip, or
    // comes to the middle when it is not in it.
    var at = (state.time - state.viewStart) / stripVisible();
    if (at < 0 || at > 1)
    {
        at = .5;
    }
    state.level = level;
    state.viewStart = state.time - at * stripVisible();
    state.following = true;
    stripClamp();
    strip = null;
    invalidate();
    wake();
}

function followPlayhead()
{
    if (!state.playback || state.scrubbing || 0 === state.level)
    {
        return;
    }
    var visible = stripVisible();
    var inView = state.time >= state.viewStart &&
        state.time <= state.viewStart + visible;
    if (!state.following)
    {
        // Moved away by hand: left alone until the playhead comes back.
        state.following = inView;
    }
    else if (!inView)
    {
        state.viewStart = state.time - visible * .05;
        stripClamp();
        strip = null;
    }
}

// Where the blocks and their pictures are, worked out when the
// timeline, the size or the zoom changes.
function stripLayout()
{
    var dpr = Math.min(2, window.devicePixelRatio || 1);
    var width = el.strip.clientWidth;
    var height = el.strip.clientHeight;
    var waveH = state.info.audio ? WAVE_H : 0;
    var blockH = height - RAIL - (waveH ? waveH + WAVE_GAP : 0);
    var aspect = state.info.aspect > 0 ? state.info.aspect : 16 / 9;
    var tileW = blockH * aspect;
    var thumbH = Math.max(16, Math.round(blockH * dpr));
    var out = {
        dpr: dpr, width: width, height: height, blockH: blockH, thumbH: thumbH,
        waveH: waveH, waveStep: 1, waveWindows: 1, waveFull: false, waveColumns: 0,
        blocks: [], tiles: [], base: null, baseDirty: true
    };
    waveLayout(out);
    var wanted = {};
    for (var i = 0; i < state.clips.length; ++i)
    {
        var clip = state.clips[i];
        var x0 = stripX(clip.start);
        var x1 = stripX(clip.start + clip.duration);
        if (x1 <= 0 || x0 >= width)
        {
            continue;
        }
        out.blocks.push({ index: i, x0: x0, x1: x1 });
        var w = x1 - x0;
        if (w < PICTURE_MIN)
        {
            continue;
        }
        var count = Math.max(1, Math.round(w / tileW));
        for (var k = 0; k < count; ++k)
        {
            var t0 = x0 + w * k / count;
            var t1 = x0 + w * (k + 1) / count;
            if (t1 <= 0 || t0 >= width)
            {
                continue;
            }
            // The frame the tile starts on: a clip's first, which is
            // the least to read where the clip starts on a key frame.
            var frame = Math.floor(
                (clip.start + clip.duration * k / count) * state.info.rate + 1e-6);
            var entry = thumbGet(frame, thumbH);
            wanted[entry.key] = true;
            out.tiles.push({ x0: t0, x1: t1, entry: entry });
        }
    }
    // What the last layout asked for and this one does not want.
    if (stripLast)
    {
        stripLast.tiles.forEach(function(tile) {
            if (!wanted[tile.entry.key])
            {
                thumbDrop(tile.entry);
            }
        });
    }
    stripLast = out;
    thumbTrim();
    return out;
}

//
// The sound, a row under the blocks: its shape along the timeline,
// the lowest and the highest of each column, the clip playing's in the
// controls' color. The sound is on a server, and reading all of it
// would be downloading most of the file, so zoomed out it is sampled:
// a short window every few pixels, asked of the application a second
// at a time and kept. Zoomed in far enough that there are only some
// seconds in view, those are read whole, a column a pixel.
//

// Each second's columns, as [lowest, highest] pairs, and whether they
// are all of the second or samples of it.
var wave = { seconds: {} };
// Solid, since the columns overlap.
var WAVE_COLOR = '#8b8b90';
// How many pixels a second from which the seconds are read whole.
var WAVE_FULL = 48;

// The seconds asked for are whole seconds of the timeline's clock,
// which its start need not be on: how far before the start the first
// of them begins.
function waveOffset()
{
    return Math.floor(state.info.start) - state.info.start;
}

function waveLayout(s)
{
    if (!s.waveH)
    {
        return;
    }
    var pps = s.width / stripVisible();
    s.waveFull = pps >= WAVE_FULL;
    s.waveColumns = 0;
    if (s.waveFull)
    {
        // A column a pixel of the screen, or two.
        s.waveColumns = Math.min(
            2048, Math.pow(2, Math.ceil(Math.log(pps * s.dpr) / Math.LN2)));
    }
    else if (pps >= 6)
    {
        // A window every three pixels or so: so many a second, or a
        // second in so many.
        s.waveWindows = Math.min(
            8, Math.pow(2, Math.floor(Math.log(pps / 3) / Math.LN2)));
    }
    else if (pps < 3)
    {
        s.waveStep = Math.pow(2, Math.ceil(Math.log(3 / pps) / Math.LN2));
    }
    // What was asked for at another zoom and not read yet is not
    // wanted now.
    call('tlWaveformCancel');
    var offset = waveOffset();
    var first = Math.floor((state.viewStart - offset) / s.waveStep) * s.waveStep;
    var last = Math.min(
        Math.ceil(state.info.duration - offset),
        state.viewStart + stripVisible() - offset);
    for (var second = first; second < last; second += s.waveStep)
    {
        var have = wave.seconds[second];
        if (s.waveFull)
        {
            if (!have || !have.full || have.columns < s.waveColumns)
            {
                call('tlWaveform', second, 0, s.waveColumns);
            }
        }
        else if (!have ||
            (!have.full && have.columns < s.waveWindows * WAVE_SLICES))
        {
            call('tlWaveform', second, s.waveWindows, 0);
        }
    }
}

function drawWave(c, s)
{
    var y = RAIL + s.blockH + WAVE_GAP;
    c.fillStyle = 'rgba(255, 255, 255, .08)';
    c.fillRect(0, y, s.width, s.waveH);
    var clip = state.current >= 0 && state.clips.length > 1 ?
        state.clips[state.current] : null;
    var offset = waveOffset();
    var first = Math.floor((state.viewStart - offset) / s.waveStep) * s.waveStep;
    var last = state.viewStart + stripVisible() - offset;
    // In the screen's own pixels, a column each.
    var dpr = s.dpr;
    var mid = (y + s.waveH / 2) * dpr;
    var half = (s.waveH / 2 - 1) * dpr;
    var widthPx = Math.round(s.width * dpr);
    c.save();
    c.setTransform(1, 0, 0, 1, 0, 0);
    for (var second = first; second < last; second += s.waveStep)
    {
        var have = wave.seconds[second];
        if (!have)
        {
            continue;
        }
        // Zoomed out, the first window read of a second stands for
        // the seconds to the next one read.
        var data = have.data;
        var columns = s.waveStep > 1 && !have.full ?
            Math.min(WAVE_SLICES, have.columns) : have.columns;
        var t = second + offset;
        var x0 = stripX(t) * dpr;
        var x1 = stripX(t + s.waveStep) * dpr;
        var p0 = Math.max(0, Math.floor(x0));
        var p1 = Math.min(widthPx, Math.ceil(x1));
        for (var p = p0; p < p1; ++p)
        {
            // The columns under this pixel.
            var c0 = Math.max(0, Math.min(
                columns - 1, Math.floor((p - x0) / (x1 - x0) * columns)));
            var c1 = Math.max(c0 + 1, Math.min(
                columns, Math.floor((p + 1 - x0) / (x1 - x0) * columns)));
            var low = 0;
            var high = 0;
            for (var k = c0; k < c1; ++k)
            {
                low = Math.min(low, data[k * 2]);
                high = Math.max(high, data[k * 2 + 1]);
            }
            var top = mid - Math.min(high, 1) * half;
            var bottom = mid - Math.max(low, -1) * half;
            var at = state.viewStart + p / dpr / s.width * stripVisible();
            c.fillStyle = clip && at >= clip.start &&
                at < clip.start + clip.duration ? ACCENT : WAVE_COLOR;
            c.fillRect(p, top, 1, Math.max(1, bottom - top));
        }
    }
    c.restore();
}

function drawStripBase(s)
{
    var dpr = s.dpr;
    var base = s.base;
    if (!base)
    {
        base = s.base = document.createElement('canvas');
        base.width = Math.max(1, Math.round(s.width * dpr));
        base.height = Math.max(1, Math.round(s.height * dpr));
    }
    var c = base.getContext('2d');
    c.setTransform(dpr, 0, 0, dpr, 0, 0);
    c.clearRect(0, 0, s.width, s.height);
    c.fillStyle = 'rgba(255, 255, 255, .08)';
    c.fillRect(0, 0, s.width, RAIL - 2);
    var gap = state.clips.length > 1 ? 1 : 0;
    s.blocks.forEach(function(block) {
        c.fillStyle = block.index % 2 ?
            'rgba(255, 255, 255, .15)' : 'rgba(255, 255, 255, .21)';
        c.fillRect(block.x0, RAIL, Math.max(1, block.x1 - block.x0 - gap), s.blockH);
    });
    s.tiles.forEach(function(tile) {
        if (tile.entry.canvas)
        {
            drawCover(
                c, tile.entry.canvas,
                tile.x0, RAIL, Math.max(1, tile.x1 - tile.x0), s.blockH);
        }
    });
    if (state.clips.length > 1)
    {
        // The cuts, and the names over the pictures.
        c.fillStyle = '#000';
        s.blocks.forEach(function(block) {
            c.fillRect(block.x1 - 1, RAIL, 1, s.blockH);
        });
        c.font = '600 10px system-ui, -apple-system, "Segoe UI", Roboto, sans-serif';
        c.textBaseline = 'top';
        s.blocks.forEach(function(block) {
            var w = block.x1 - block.x0;
            if (w < NAME_MIN)
            {
                return;
            }
            c.save();
            c.beginPath();
            c.rect(block.x0, RAIL, w - 3, s.blockH);
            c.clip();
            c.shadowColor = '#000';
            c.shadowBlur = 2;
            c.fillStyle = '#fff';
            var x = Math.max(block.x0, 0) + 4;
            c.fillText(state.clips[block.index].name, x, RAIL + 3);
            c.fillText(state.clips[block.index].name, x, RAIL + 3);
            c.restore();
        });
    }
    if (s.waveH)
    {
        drawWave(c, s);
    }
    s.baseDirty = false;
}

function drawStrip()
{
    if (!(state.info.duration > 0) || el.strip.clientWidth < 1)
    {
        return;
    }
    if (!strip)
    {
        strip = stripLayout();
        stripCanvas.width = Math.max(1, Math.round(strip.width * strip.dpr));
        stripCanvas.height = Math.max(1, Math.round(strip.height * strip.dpr));
        el.zoomOut.disabled = 0 === state.level;
        el.zoomIn.disabled = state.level >= stripMaxLevel();
    }
    var s = strip;
    if (s.baseDirty)
    {
        drawStripBase(s);
    }
    var c = stripCanvas.getContext('2d');
    c.setTransform(1, 0, 0, 1, 0, 0);
    c.clearRect(0, 0, stripCanvas.width, stripCanvas.height);
    c.drawImage(s.base, 0, 0);
    c.setTransform(s.dpr, 0, 0, s.dpr, 0, 0);

    var many = state.clips.length > 1;
    s.blocks.forEach(function(block) {
        var w = Math.max(1, block.x1 - block.x0 - (many ? 1 : 0));
        if (block.index === state.hover && !state.scrubbing)
        {
            c.fillStyle = 'rgba(255, 255, 255, .14)';
            c.fillRect(block.x0, RAIL, w, s.blockH);
        }
        if (block.index === state.current && many)
        {
            c.strokeStyle = ACCENT;
            c.lineWidth = 2;
            c.strokeRect(
                block.x0 + 1, RAIL + 1,
                Math.max(1, w - 2), s.blockH - 2);
        }
    });

    // The playhead: a line down the strip, with its head in the rail.
    var x = stripX(state.time);
    if (x >= -6 && x <= s.width + 6)
    {
        x = Math.max(1, Math.min(s.width - 1, x));
        c.fillStyle = 'rgba(0, 0, 0, .6)';
        c.fillRect(x - 2, RAIL, 4, s.blockH);
        c.fillStyle = PLAYHEAD;
        c.fillRect(x - 1, 0, 2, s.height);
        c.beginPath();
        c.moveTo(x - 5, 0);
        c.lineTo(x + 5, 0);
        c.lineTo(x, RAIL + 1);
        c.closePath();
        c.fill();
    }
}

//
// The clips, as a grid of cards over the picture: a press goes to the
// clip and puts the grid away.
//

var cards = [];
var observer = null;
var WALL_THUMB = 120;

function cardFrame(clip)
{
    // The clip's first frame, as in the strip.
    return Math.floor(clip.start * state.info.rate + 1e-6);
}

function cardPaint(card)
{
    var image = card.entry && card.entry.canvas;
    if (image && !card.has)
    {
        card.has = true;
        card.canvas.width = image.width;
        card.canvas.height = image.height;
        card.canvas.getContext('2d').drawImage(image, 0, 0);
        if (observer)
        {
            observer.unobserve(card.el);
        }
    }
}

function buildCards()
{
    cards = [];
    el.cards.textContent = '';
    if (observer)
    {
        observer.disconnect();
        observer = null;
    }
    var many = state.clips.length > 1;
    el.clips.hidden = !many;
    el.prevClip.hidden = !many;
    el.nextClip.hidden = !many;
    el.loop.hidden = !many;
    if (!many)
    {
        return;
    }
    var aspect = state.info.aspect > 0 ? state.info.aspect : 16 / 9;
    el.cards.style.setProperty('--tl-aspect', String(aspect));
    var height = Math.round(WALL_THUMB * Math.min(2, window.devicePixelRatio || 1));
    if (window.IntersectionObserver)
    {
        // A card's picture is asked for as it comes into view, and let
        // go if it leaves before the picture arrives.
        observer = new IntersectionObserver(function(entries) {
            entries.forEach(function(entry) {
                var card = cards[entry.target.__tlIndex];
                if (!card || card.has)
                {
                    return;
                }
                if (entry.isIntersecting)
                {
                    card.entry = thumbGet(cardFrame(state.clips[card.index]), height);
                    cardPaint(card);
                }
                else if (card.entry)
                {
                    thumbDrop(card.entry);
                    card.entry = null;
                }
            });
        }, { root: el.wall, rootMargin: '200px 0px' });
    }
    var fragment = document.createDocumentFragment();
    state.clips.forEach(function(clip, i) {
        var b = document.createElement('button');
        b.type = 'button';
        b.className = 'tl-card';
        b.__tlIndex = i;
        var name = clip.name + (clip.continued ? ' (cont.)' : '');
        b.title = name;
        b.innerHTML =
            '<canvas width="2" height="2"></canvas>' +
            '<span class="tl-card-text"><b>' + (i + 1) + '</b><span>' +
            escapeHtml(name) + '</span><i>' + lengthLabel(clip.duration) + '</i></span>';
        b.addEventListener('click', function() {
            seekTo(clip.start);
            setWall(false);
        });
        fragment.appendChild(b);
        cards.push({
            index: i,
            el: b,
            canvas: b.querySelector('canvas'),
            entry: null,
            has: false
        });
        if (observer)
        {
            observer.observe(b);
        }
    });
    el.cards.appendChild(fragment);
}

function setWall(value)
{
    value = value && state.clips.length > 1;
    if (value === !el.wall.hidden)
    {
        return;
    }
    el.wall.hidden = !value;
    el.clips.setAttribute('aria-pressed', value ? 'true' : 'false');
    if (value)
    {
        // Between the bars, with the clip that is playing in view.
        el.wall.style.paddingTop = root.querySelector('.tl-top .tl-bar').offsetHeight + 'px';
        el.wall.style.paddingBottom = root.querySelector('.tl-bar-bottom').offsetHeight + 'px';
        if (state.current >= 0 && cards[state.current])
        {
            cards[state.current].el.scrollIntoView({ block: 'center' });
        }
    }
    wake();
}

function setCurrent(index)
{
    if (state.current >= 0 && cards[state.current])
    {
        cards[state.current].el.removeAttribute('aria-current');
    }
    state.current = index;
    if (index >= 0 && state.clips.length > 1)
    {
        var clip = state.clips[index];
        el.clip.innerHTML = '<b>Clip ' + (index + 1) + '</b><span>' +
            escapeHtml(clip.name) + '</span><small>' + (index + 1) + ' of ' +
            state.clips.length + '</small>';
    }
    else
    {
        el.clip.textContent = '';
    }
    if (index >= 0 && cards[index])
    {
        cards[index].el.setAttribute('aria-current', 'true');
    }
    if (strip && strip.waveH)
    {
        // The clip playing's sound is in another color.
        strip.baseDirty = true;
    }
}

//
// Going to a time. The clip that loops, when one does, is the clip
// the time is in.
//

var loopIndex = -1;

function applyLoop(index)
{
    if (state.loopClip && state.clips.length > 1 && index >= 0)
    {
        if (index !== loopIndex)
        {
            loopIndex = index;
            var clip = state.clips[index];
            call('tlSetInOut', clip.start, clip.start + clip.duration);
        }
    }
    else if (loopIndex >= 0)
    {
        loopIndex = -1;
        call('tlSetInOut', 0, 0);
    }
}

function setLoopClip(value)
{
    state.loopClip = value;
    el.loop.setAttribute('aria-pressed', value ? 'true' : 'false');
    applyLoop(clipAt(state.time));
}

function seekTo(seconds)
{
    if (state.loopClip)
    {
        var index = clipAt(seconds);
        if (index >= 0)
        {
            applyLoop(index);
        }
    }
    call('tlSeek', seconds);
}

var seekPending = null;
function seekSoon(seconds)
{
    // One seek a frame: the pointer moves more often than that.
    if (null === seekPending)
    {
        requestAnimationFrame(function() {
            var value = seekPending;
            seekPending = null;
            seekTo(value);
        });
    }
    seekPending = seconds;
}

//
// Scrubbing along the strip.
//

function stripTime(event)
{
    var rect = el.strip.getBoundingClientRect();
    var x = Math.max(0, Math.min(rect.width, event.clientX - rect.left));
    return {
        x: x,
        seconds: rect.width > 0 ?
            state.viewStart + x / rect.width * stripVisible() : 0
    };
}

function showTip(event)
{
    if (!state.open)
    {
        return;
    }
    var at = stripTime(event);
    var clip = clipAt(at.seconds);
    state.hover = clip;
    var text = timecode(state.info.start + at.seconds);
    if (clip >= 0 && state.clips.length > 1)
    {
        text += '<span>' + escapeHtml(state.clips[clip].name) + '</span>';
    }
    el.tip.innerHTML = text;
    el.tip.hidden = false;
    var half = el.tip.offsetWidth / 2;
    var width = el.strip.clientWidth;
    el.tip.style.left = Math.max(half, Math.min(width - half, at.x)) + 'px';
    invalidate();
}

function hideTip()
{
    state.hover = -1;
    el.tip.hidden = true;
    invalidate();
}

var resumeAfterScrub = false;
el.strip.addEventListener('pointerdown', function(event) {
    if (!state.open || (event.button !== undefined && event.button > 0))
    {
        return;
    }
    el.strip.setPointerCapture(event.pointerId);
    state.scrubbing = true;
    // Playing through a drag would fight it: stopped for the drag, and
    // started again after.
    resumeAfterScrub = 1 === state.playback;
    if (resumeAfterScrub)
    {
        call('tlPlayback', 0);
    }
    seekSoon(stripTime(event).seconds);
    showTip(event);
    event.preventDefault();
});
el.strip.addEventListener('pointermove', function(event) {
    if (state.scrubbing)
    {
        seekSoon(stripTime(event).seconds);
    }
    if (state.scrubbing || 'mouse' === event.pointerType)
    {
        showTip(event);
    }
});
function endScrub()
{
    if (state.scrubbing)
    {
        state.scrubbing = false;
        if (resumeAfterScrub)
        {
            // After the last seek, which waits for the frame.
            requestAnimationFrame(function() { call('tlPlayback', 1); });
        }
        resumeAfterScrub = false;
        wake();
    }
}
el.strip.addEventListener('pointerup', function(event) {
    endScrub();
    if ('mouse' !== event.pointerType)
    {
        hideTip();
    }
});
el.strip.addEventListener('pointercancel', function() { endScrub(); hideTip(); });
el.strip.addEventListener('pointerleave', function() {
    if (!state.scrubbing)
    {
        hideTip();
    }
});
// Zoomed, a wheel or two fingers move along it, and a double press
// shows the whole of it again.
el.strip.addEventListener('wheel', function(event) {
    if (state.open && state.level > 0)
    {
        var delta = Math.abs(event.deltaX) > Math.abs(event.deltaY) ?
            event.deltaX : event.deltaY;
        state.viewStart += delta / Math.max(1, el.strip.clientWidth) * stripVisible();
        state.following = false;
        stripClamp();
        strip = null;
        invalidate();
        event.preventDefault();
    }
}, { passive: false });
el.strip.addEventListener('dblclick', function() {
    if (state.open && state.level > 0)
    {
        state.level = 0;
        state.viewStart = 0;
        state.following = true;
        strip = null;
        invalidate();
    }
});
window.addEventListener('resize', function() {
    if (state.open)
    {
        state.level = Math.min(state.level, stripMaxLevel());
        stripClamp();
    }
    strip = null;
    invalidate();
});

//
// The picture. A drag across it steps through the frames, so many
// pixels a frame, around the end and on from the start, as DJV's
// viewport does; the application has the middle button, which moves
// the picture, and the wheel, which zooms it.
//

var SHUTTLE_SCALE = .05;
var shuttle = null;

function shuttleEnd()
{
    shuttle = null;
}

document.addEventListener('pointerdown', function(event) {
    shuttle = null;
    if (state.open && event.isPrimary && 0 === event.button &&
        'CANVAS' === event.target.tagName && !root.contains(event.target))
    {
        shuttle = {
            id: event.pointerId,
            x: event.clientX,
            y: event.clientY,
            from: null
        };
    }
}, true);
document.addEventListener('pointermove', function(event) {
    if (!shuttle || event.pointerId !== shuttle.id)
    {
        return;
    }
    if ('mouse' === event.pointerType && !(event.buttons & 1))
    {
        // Let go of somewhere this did not see.
        shuttleEnd();
        return;
    }
    var dx = event.clientX - shuttle.x;
    var dy = event.clientY - shuttle.y;
    if (null === shuttle.from)
    {
        if (Math.abs(dx) < 4 && Math.abs(dy) < 4)
        {
            return;
        }
        if (Math.abs(dy) > Math.abs(dx))
        {
            // Up or down is not along the timeline.
            shuttleEnd();
            return;
        }
        // The picture is left stopped on its frame, as the desktop's
        // is.
        shuttle.from = state.time;
        if (state.playback)
        {
            call('tlPlayback', 0);
        }
    }
    var rate = state.info.rate;
    var frames = Math.round(dx * (window.devicePixelRatio || 1) * SHUTTLE_SCALE);
    var count = Math.max(1, Math.round(state.info.duration * rate));
    var frame = (Math.round(shuttle.from * rate) + frames) % count;
    if (frame < 0)
    {
        frame += count;
    }
    seekSoon(frame / rate);
}, true);
document.addEventListener('pointerup', shuttleEnd, true);
document.addEventListener('pointercancel', shuttleEnd, true);

//
// A press that began on a control ends on it. The application's window
// layer listens for every release over its canvas, which the controls
// are over, and cancels it: a slider that never sees the release goes
// on following the pointer with no button down.
//

var pressOnControls = false;
document.addEventListener('mousedown', function(event) {
    pressOnControls = root.contains(event.target);
}, true);
document.addEventListener('mouseup', function(event) {
    if (pressOnControls)
    {
        pressOnControls = false;
        event.stopPropagation();
    }
}, true);

//
// The buttons.
//

function clicked(element, callback)
{
    element.addEventListener('click', function(event) {
        callback(event);
        // A button a pointer pressed does not keep the keys.
        if (event.detail > 0)
        {
            element.blur();
        }
    });
}

// A button that acts as it is pressed and, held, again and again:
// after a pause, then at the frame rate, as the desktop's frame
// buttons do. Pressed by the keyboard, it acts once.
function repeated(element, callback)
{
    var timer = 0;
    var pressed = false;
    function release()
    {
        clearTimeout(timer);
        clearInterval(timer);
        timer = 0;
    }
    element.addEventListener('pointerdown', function(event) {
        if (event.button > 0)
        {
            return;
        }
        release();
        pressed = true;
        callback();
        timer = setTimeout(function() {
            callback();
            var rate = Math.max(1, state.info ? state.info.rate : 24);
            timer = setInterval(callback, 1000 / rate);
        }, 400);
    });
    ['pointerup', 'pointerleave', 'pointercancel'].forEach(function(type) {
        element.addEventListener(type, release);
    });
    element.addEventListener('click', function(event) {
        // The press acted already; this is for a press without one.
        if (!pressed)
        {
            callback();
        }
        pressed = false;
        if (event.detail > 0)
        {
            element.blur();
        }
    });
}

function play()
{
    call('tlPlayback', state.playback ? 0 : 1);
}

function gotoClip(step)
{
    if (!state.clips.length)
    {
        return;
    }
    var index = clipAt(state.time);
    if (index < 0)
    {
        // In a gap: the clips either side of it.
        index = 0;
        while (index < state.clips.length && state.clips[index].start < state.time)
        {
            ++index;
        }
        index = step > 0 ? index : index - 1;
    }
    else
    {
        index += step;
    }
    index = Math.max(0, Math.min(state.clips.length - 1, index));
    seekTo(state.clips[index].start);
}

// The start and the end of what plays: the clip's while it loops, the
// timeline's otherwise.
function gotoEnd(end)
{
    var first = 0;
    var last = state.info ? state.info.duration : 0;
    if (loopIndex >= 0)
    {
        first = state.clips[loopIndex].start;
        last = first + state.clips[loopIndex].duration;
    }
    var rate = state.info ? state.info.rate : 24;
    call('tlSeek', end ? Math.max(first, last - 1 / rate) : first);
}

function fullScreen()
{
    var d = document;
    var e = d.documentElement;
    if (d.fullscreenElement || d.webkitFullscreenElement)
    {
        (d.exitFullscreen || d.webkitExitFullscreen).call(d);
    }
    else
    {
        var request = e.requestFullscreen || e.webkitRequestFullscreen;
        if (request)
        {
            var result = request.call(e);
            if (result && result.catch)
            {
                result.catch(function() {});
            }
        }
    }
}
if (!(document.documentElement.requestFullscreen ||
    document.documentElement.webkitRequestFullscreen))
{
    // An iPhone has none for a page.
    el.full.hidden = true;
}

clicked(el.play, play);
clicked(el.big, function() { call('tlPlayback', 1); });
clicked(el.start, function() { gotoEnd(false); });
clicked(el.end, function() { gotoEnd(true); });
clicked(el.prevClip, function() { gotoClip(-1); });
clicked(el.nextClip, function() { gotoClip(1); });
repeated(el.prevFrame, function() { call('tlStep', -1); });
repeated(el.nextFrame, function() { call('tlStep', 1); });
clicked(el.clips, function() { setWall(el.wall.hidden); });
clicked(el.loop, function() { setLoopClip(!state.loopClip); });
clicked(el.zoomOut, function() { stripZoom(-1); });
clicked(el.zoomIn, function() { stripZoom(1); });
clicked(el.mute, function() { call('tlSetMute', state.mute ? 0 : 1); });
clicked(el.fit, function() { call('tlFrameView'); });
clicked(el.full, fullScreen);
// How much of the slider's trough is filled, which the styles draw.
function volumeFill()
{
    el.volume.style.setProperty('--tl-fill', el.volume.value + '%');
}
volumeFill();
el.volume.addEventListener('input', function() {
    volumeFill();
    call('tlSetVolume', el.volume.value / 100);
    if (state.mute)
    {
        call('tlSetMute', 0);
    }
});
// Let go of, the slider gives the keys back to the player.
el.volume.addEventListener('change', function() { el.volume.blur(); });

//
// The samples menu and the information panel.
//

function currentUrl()
{
    return new URLSearchParams(location.search).get('url') || DEFAULT_URL;
}

// The sample that is open, if it is one.
function currentSample()
{
    var url = currentUrl();
    for (var i = 0; i < SAMPLES.length; ++i)
    {
        if (SAMPLES[i].url === url)
        {
            return SAMPLES[i];
        }
    }
    return null;
}

function buildMenu()
{
    var url = currentUrl();
    var html = '';
    SAMPLES.forEach(function(sample, i) {
        html += '<button type="button" class="tl-item" data-i="' + i + '"' +
            (sample.url === url ? ' aria-current="true"' : '') + '><b>' +
            escapeHtml(sample.name) + '</b><small>' + escapeHtml(sample.note) +
            '</small>' + (sample.copyright ? '<small>' +
            escapeHtml(sample.copyright) + '</small>' : '') + '</button>';
    });
    html += '<div class="tl-note">The first three are read from the ' +
        '<a href="https://dpel.aswf.io" target="_blank" rel="noopener">ASWF Digital ' +
        'Production Example Library</a>. A &ldquo;url&rdquo; query plays a movie, a ' +
        'timeline or a bundle from any host that allows it.</div>';
    el.menu.innerHTML = html;
    Array.prototype.forEach.call(el.menu.querySelectorAll('.tl-item'), function(item) {
        item.addEventListener('click', function() {
            var sample = SAMPLES[parseInt(item.getAttribute('data-i'))];
            var next = new URL(location.href);
            // The page's own queries stay; the application's start again.
            var keep = ['mem', 'grow', 'pool', 'wait', 'reload'];
            Array.from(next.searchParams.keys()).forEach(function(key) {
                if (keep.indexOf(key) < 0)
                {
                    next.searchParams.delete(key);
                }
            });
            next.searchParams.set('url', sample.url);
            location.href = next.toString();
        });
    });
}

function setPopup(which)
{
    var menu = 'menu' === which && el.menu.hidden;
    var info = 'info' === which && el.info.hidden;
    el.menu.hidden = !menu;
    el.info.hidden = !info;
    el.title.setAttribute('aria-expanded', menu ? 'true' : 'false');
    el.infoBtn.setAttribute('aria-pressed', info ? 'true' : 'false');
    if (info)
    {
        drawInfo();
    }
    wake();
}

function drawInfo()
{
    if (el.info.hidden)
    {
        return;
    }
    var rows = [];
    function row(name, value)
    {
        rows.push('<dt>' + name + '</dt><dd>' + escapeHtml(value) + '</dd>');
    }
    if (state.open)
    {
        var info = state.info;
        row('Timeline', info.file);
        if (info.width)
        {
            row('Picture', info.width + ' × ' + info.height);
        }
        row('Rate', (Math.round(info.rate * 1000) / 1000) + ' fps');
        if (info.audio)
        {
            row('Sound', info.audio);
        }
        row('Length', timecode(info.duration));
        if (state.clips.length > 1)
        {
            row('Clips', state.clips.length);
        }
        row('Playing at', state.playback ? state.speed.toFixed(2) + ' fps' : '–');
        row('Frames dropped', state.dropped);
        if (state.backwards)
        {
            // A frame shown after a later one.
            row('Frames out of order', state.backwards);
        }
        if (state.late)
        {
            // A frame held for more than a frame and a half.
            row('Frames held long', state.late);
        }
        var cached = 0;
        for (var i = 0; i + 1 < state.cache.length; i += 2)
        {
            cached += state.cache[i + 1] - state.cache[i];
        }
        row('Read ahead', cached.toFixed(1) + ' s');
    }
    var sample = currentSample();
    var copyright = sample && sample.copyright ?
        '<p>' + escapeHtml(sample.copyright) + '</p>' : '';
    el.info.innerHTML = '<dl>' + rows.join('') + '</dl>' + copyright +
        '<p>Decoded by the browser with WebCodecs and drawn by ' +
        '<a href="https://github.com/grizzlypeak3d/tlRender" target="_blank" ' +
        'rel="noopener" style="color:inherit">tlRender</a>. Drag across the picture ' +
        'to step through the frames; the middle button moves it and the wheel ' +
        'zooms.</p>';
}

clicked(el.title, function() { setPopup('menu'); });
clicked(el.infoBtn, function() { setPopup('info'); });
document.addEventListener('pointerdown', function(event) {
    // A press anywhere else puts the menu away.
    if (!el.menu.hidden && !el.menu.contains(event.target) &&
        !el.title.contains(event.target))
    {
        setPopup(null);
    }
}, true);

//
// Fading. The bars are shown by any movement, press or key, and go
// after a few quiet seconds of playing -- not while stopped, nor while
// the pointer is on them or a menu or the clips are open.
//

var idleTimer = 0;
var overChrome = false;

function sleep()
{
    if (state.open && state.playback && !overChrome && !state.scrubbing &&
        el.menu.hidden && el.wall.hidden)
    {
        root.classList.add('tl-idle');
        document.body.classList.add('tl-hide-cursor');
        hideTip();
    }
}

function wake()
{
    if (isIdle())
    {
        root.classList.remove('tl-idle');
        invalidate();
    }
    document.body.classList.remove('tl-hide-cursor');
    clearTimeout(idleTimer);
    idleTimer = setTimeout(sleep, IDLE_MS);
}

function isIdle() { return root.classList.contains('tl-idle'); }

Array.prototype.forEach.call(
    root.querySelectorAll('.tl-bar, .tl-menu, .tl-info'),
    function(element) {
        element.addEventListener('pointerenter', function(event) {
            overChrome = 'mouse' === event.pointerType;
        });
        element.addEventListener('pointerleave', function() {
            overChrome = false;
        });
    });
document.addEventListener('pointermove', function(event) {
    // A resting touch is not movement.
    if ('mouse' === event.pointerType || 'pen' === event.pointerType)
    {
        wake();
    }
}, true);
document.addEventListener('pointerdown', function(event) {
    // A touch on the picture shows the bars, and another puts them
    // away again.
    if ('touch' === event.pointerType && !root.contains(event.target) &&
        !isIdle() && state.playback)
    {
        clearTimeout(idleTimer);
        sleep();
    }
    else
    {
        wake();
    }
}, true);
document.addEventListener('wheel', wake, { capture: true, passive: true });

//
// Keys. The picture's own (Backspace, 0, = and -) are the
// application's.
//

document.addEventListener('keydown', function(event) {
    if (event.ctrlKey || event.metaKey || event.altKey)
    {
        return;
    }
    var target = event.target;
    if (target && target.closest && target.closest('button, input, a'))
    {
        // A control that has the keys keeps them.
        if (' ' === event.key || 'Enter' === event.key ||
            'INPUT' === target.tagName)
        {
            wake();
            return;
        }
    }
    var handled = true;
    switch (event.key)
    {
    case ' ':
    case 'k':
    case 'K': play(); break;
    case 'ArrowLeft': event.shiftKey ? gotoClip(-1) : call('tlStep', -1); break;
    case 'ArrowRight': event.shiftKey ? gotoClip(1) : call('tlStep', 1); break;
    case 'ArrowUp': gotoClip(-1); break;
    case 'ArrowDown': gotoClip(1); break;
    case 'Home': gotoEnd(false); break;
    case 'End': gotoEnd(true); break;
    case 'f':
    case 'F': fullScreen(); break;
    case 'm':
    case 'M': call('tlSetMute', state.mute ? 0 : 1); break;
    case 'l':
    case 'L': setLoopClip(!state.loopClip); break;
    case 'c':
    case 'C': setWall(el.wall.hidden); break;
    case 'i':
    case 'I': setPopup('info'); break;
    case 'Escape': setPopup(null); setWall(false); break;
    default: handled = false; break;
    }
    if (handled)
    {
        event.preventDefault();
    }
    wake();
}, true);

//
// What the application tells the page.
//

globalThis.tlUI = {
    // The file to open when the page names none.
    defaultUrl: DEFAULT_URL,

    // The timeline, once it is open: what opened() was told.
    info: null,

    opened: function(info) {
        this.info = info;
        state.open = true;
        state.info = info;
        state.clips = info.clips && info.clips.length ? info.clips :
            [{ name: info.name, start: 0, duration: info.duration, continued: false }];
        state.current = -1;
        state.level = 0;
        state.viewStart = 0;
        el.status.hidden = true;
        el.big.hidden = state.played;
        // A sample goes by its name in the menu, which for the library's
        // is the name their license gives them.
        var sample = currentSample();
        el.name.textContent = sample ? sample.name : info.name;
        document.title = el.name.textContent;
        root.classList.toggle('tl-sound', !!info.audio);
        strip = null;
        buildCards();
        invalidate();
        wake();
    },

    failed: function(text) {
        el.status.hidden = false;
        el.status.className = 'tl-status tl-error';
        el.status.textContent = text;
        el.name.textContent = 'Samples';
    },

    time: function(seconds) {
        state.time = seconds;
        invalidate();
    },

    playback: function(value) {
        state.playback = value;
        if (value)
        {
            state.played = true;
            el.big.hidden = true;
            state.following = true;
        }
        thumbPump();
        el.play.innerHTML = icon(value ? 'pause' : 'play');
        var label = value ? 'Stop (Space)' : 'Play (Space)';
        el.play.title = label;
        el.play.setAttribute('aria-label', label);
        wake();
    },

    volume: function(value) {
        state.volume = value;
        el.volume.value = Math.round(value * 100);
        volumeFill();
    },

    mute: function(value) {
        state.mute = !!value;
        el.mute.innerHTML = icon(value ? 'mute' : 'volume');
        el.mute.setAttribute('aria-pressed', value ? 'true' : 'false');
    },

    // Whether the whole timeline goes around; the page has no control
    // for it.
    loop: function(value) {},

    cache: function(ranges) {
        state.cache = ranges;
    },

    stats: function(speed, dropped, backwards, late) {
        state.speed = speed;
        state.dropped = dropped;
        state.backwards = backwards || 0;
        state.late = late || 0;
        drawInfo();
    },

    // The shape of a second of the sound: the lowest and the highest
    // of each column along it, and whether they are of all of it or of
    // samples of it. All of it is kept over samples, and more columns
    // over fewer.
    waveform: function(second, data, full) {
        var have = wave.seconds[second];
        var columns = data.length / 2;
        if (!have || (full && !have.full) ||
            (full === have.full && columns >= have.columns))
        {
            wave.seconds[second] = { data: data, columns: columns, full: full };
            if (strip)
            {
                strip.baseDirty = true;
                invalidate();
            }
        }
    },

    // The picture asked for under a number, as RGBA, top down.
    thumbnail: function(id, pixels, width, height) {
        var entry = thumbIds[id];
        delete thumbIds[id];
        if (entry)
        {
            thumbAsked = Math.max(0, thumbAsked - 1);
        }
        thumbPump();
        if (!entry || width < 1 || height < 1)
        {
            return;
        }
        var canvas = document.createElement('canvas');
        canvas.width = width;
        canvas.height = height;
        canvas.getContext('2d').putImageData(
            new ImageData(pixels, width, height), 0, 0);
        entry.canvas = canvas;
        if (strip)
        {
            strip.baseDirty = true;
            invalidate();
        }
        if (!el.wall.hidden || cards.length)
        {
            cards.forEach(function(card) {
                if (card.entry === entry)
                {
                    cardPaint(card);
                }
            });
        }
    }
};

buildMenu();
wake();
})();
