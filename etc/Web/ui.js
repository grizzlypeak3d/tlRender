// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.
//
// The player's controls, drawn by the page over the picture: a bar at
// the top with the samples, and a panel at the bottom with the clips
// as cards, the whole timeline as a strip to scrub along, and the
// transport. They fade while the picture plays and nothing is touched.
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

var ICONS = {
    play: '<path d="M7 4.5v15a1 1 0 0 0 1.5.86l12.5-7.5a1 1 0 0 0 0-1.72L8.5 3.64A1 1 0 0 0 7 4.5z"/>',
    pause: '<rect x="5.5" y="4" width="4.5" height="16" rx="1.2"/><rect x="14" y="4" width="4.5" height="16" rx="1.2"/>',
    prevClip: '<rect x="4" y="5" width="2.6" height="14" rx="1"/><path d="M19.5 5.9v12.2a.8.8 0 0 1-1.24.67L8.9 12.67a.8.8 0 0 1 0-1.34l9.36-6.1a.8.8 0 0 1 1.24.67z"/>',
    nextClip: '<rect x="17.4" y="5" width="2.6" height="14" rx="1"/><path d="M4.5 5.9v12.2a.8.8 0 0 0 1.24.67l9.36-6.1a.8.8 0 0 0 0-1.34L5.74 5.23a.8.8 0 0 0-1.24.67z"/>',
    prevFrame: '<rect x="15.6" y="6" width="2.4" height="12" rx="1"/><path d="M13 7v10a.7.7 0 0 1-1.1.58l-7.2-5a.7.7 0 0 1 0-1.16l7.2-5A.7.7 0 0 1 13 7z"/>',
    nextFrame: '<rect x="6" y="6" width="2.4" height="12" rx="1"/><path d="M11 7v10a.7.7 0 0 0 1.1.58l7.2-5a.7.7 0 0 0 0-1.16l-7.2-5A.7.7 0 0 0 11 7z"/>',
    volume: '<path d="M4 9.5v5a1 1 0 0 0 1 1h3l4.3 3.6a.8.8 0 0 0 1.3-.6v-13a.8.8 0 0 0-1.3-.6L8 8.5H5a1 1 0 0 0-1 1z"/><path d="M16.2 8.3a1 1 0 0 1 1.4.1 5.6 5.6 0 0 1 0 7.2 1 1 0 1 1-1.5-1.3 3.6 3.6 0 0 0 0-4.6 1 1 0 0 1 .1-1.4z"/>',
    mute: '<path d="M4 9.5v5a1 1 0 0 0 1 1h3l4.3 3.6a.8.8 0 0 0 1.3-.6v-13a.8.8 0 0 0-1.3-.6L8 8.5H5a1 1 0 0 0-1 1z"/><path d="M16.3 9.3a1 1 0 0 1 1.4 0l1.3 1.3 1.3-1.3a1 1 0 1 1 1.4 1.4L20.4 12l1.3 1.3a1 1 0 0 1-1.4 1.4L19 13.4l-1.3 1.3a1 1 0 0 1-1.4-1.4l1.3-1.3-1.3-1.3a1 1 0 0 1 0-1.4z"/>',
    loop: '<path d="M7 7h9.6l-1.3-1.3a1 1 0 1 1 1.4-1.4l3 3a1 1 0 0 1 0 1.4l-3 3a1 1 0 0 1-1.4-1.4L16.6 9H7a2 2 0 0 0-2 2v1a1 1 0 1 1-2 0v-1a4 4 0 0 1 4-4zm10 10H7.4l1.3 1.3a1 1 0 1 1-1.4 1.4l-3-3a1 1 0 0 1 0-1.4l3-3a1 1 0 0 1 1.4 1.4L7.4 15H17a2 2 0 0 0 2-2v-1a1 1 0 1 1 2 0v1a4 4 0 0 1-4 4z"/>',
    clips: '<rect x="3" y="6" width="5" height="12" rx="1.3"/><rect x="9.5" y="6" width="5" height="12" rx="1.3"/><rect x="16" y="6" width="5" height="12" rx="1.3"/>',
    fit: '<path d="M4 9V6a2 2 0 0 1 2-2h3a1 1 0 1 1 0 2H6v3a1 1 0 1 1-2 0zm11-5h3a2 2 0 0 1 2 2v3a1 1 0 1 1-2 0V6h-3a1 1 0 1 1 0-2zM5 14a1 1 0 0 1 1 1v3h3a1 1 0 1 1 0 2H6a2 2 0 0 1-2-2v-3a1 1 0 0 1 1-1zm14 0a1 1 0 0 1 1 1v3a2 2 0 0 1-2 2h-3a1 1 0 1 1 0-2h3v-3a1 1 0 0 1 1-1z"/><rect x="8.5" y="9" width="7" height="6" rx="1"/>',
    full: '<path d="M4 9V6a2 2 0 0 1 2-2h3a1 1 0 1 1 0 2H6v3a1 1 0 1 1-2 0zm11-5h3a2 2 0 0 1 2 2v3a1 1 0 1 1-2 0V6h-3a1 1 0 1 1 0-2zM5 14a1 1 0 0 1 1 1v3h3a1 1 0 1 1 0 2H6a2 2 0 0 1-2-2v-3a1 1 0 0 1 1-1zm14 0a1 1 0 0 1 1 1v3a2 2 0 0 1-2 2h-3a1 1 0 1 1 0-2h3v-3a1 1 0 0 1 1-1z"/>',
    info: '<path d="M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18zm0 2a7 7 0 1 1 0 14 7 7 0 0 1 0-14zm0 2.6a1.2 1.2 0 1 0 0 2.4 1.2 1.2 0 0 0 0-2.4zM11 11.5a1 1 0 0 1 2 0V16a1 1 0 1 1-2 0z"/>',
    chevron: '<path d="M6.3 9.3a1 1 0 0 1 1.4 0l4.3 4.3 4.3-4.3a1 1 0 1 1 1.4 1.4l-5 5a1 1 0 0 1-1.4 0l-5-5a1 1 0 0 1 0-1.4z"/>'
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
    '<div class="tl-chrome tl-top">' +
        '<div class="tl-bar">' +
            '<button type="button" class="tl-btn tl-title" id="tl-title" aria-haspopup="true" aria-expanded="false" title="Samples">' +
                '<span id="tl-name">tlRender</span>' + icon('chevron') + '</button>' +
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
        '<div class="tl-panel">' +
            '<div class="tl-cards" id="tl-cards" hidden></div>' +
            '<div class="tl-strip" id="tl-strip"><canvas></canvas><div class="tl-tip" id="tl-tip" hidden></div></div>' +
            '<div class="tl-row">' +
                button('tl-prev-clip', 'prevClip', 'Previous clip (Up)') +
                button('tl-prev-frame', 'prevFrame', 'Previous frame (Left)', 'tl-narrow-hide') +
                button('tl-play', 'play', 'Play (Space)', 'tl-play') +
                button('tl-next-frame', 'nextFrame', 'Next frame (Right)', 'tl-narrow-hide') +
                button('tl-next-clip', 'nextClip', 'Next clip (Down)') +
                '<div class="tl-time"><b id="tl-time">00:00:00:00</b><span id="tl-duration"></span></div>' +
                '<div class="tl-spacer"></div>' +
                button('tl-clips', 'clips', 'Clips (C)') +
                button('tl-loop', 'loop', 'Loop (L)') +
                '<div class="tl-volume">' +
                    button('tl-mute', 'volume', 'Mute (M)') +
                    '<input type="range" id="tl-volume" min="0" max="100" value="100" aria-label="Volume">' +
                '</div>' +
            '</div>' +
        '</div>' +
    '</div>';
document.body.appendChild(root);

function $(id) { return document.getElementById(id); }
var el = {
    status: $('tl-status'), big: $('tl-big'), title: $('tl-title'),
    name: $('tl-name'), clip: $('tl-clip'), infoBtn: $('tl-info-btn'),
    fit: $('tl-fit'), full: $('tl-full'), menu: $('tl-menu'),
    info: $('tl-info'), cards: $('tl-cards'), strip: $('tl-strip'),
    tip: $('tl-tip'), prevClip: $('tl-prev-clip'),
    prevFrame: $('tl-prev-frame'), play: $('tl-play'),
    nextFrame: $('tl-next-frame'), nextClip: $('tl-next-clip'),
    time: $('tl-time'), duration: $('tl-duration'), clips: $('tl-clips'),
    loop: $('tl-loop'), mute: $('tl-mute'), volume: $('tl-volume')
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
    loop: 0,
    cache: [],
    current: -1,
    speed: 0,
    dropped: 0,
    cardsShown: true,
    hover: null,
    scrubbing: false
};
// The cards are shown unless they were put away, or the window is too
// short for them and the picture both, a phone on its side.
state.cardsShown = window.innerHeight >= 460;
try {
    var stored = localStorage.getItem('tlClips');
    if (null !== stored)
    {
        state.cardsShown = '0' !== stored;
    }
} catch (e) {}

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
    drawStrip();
}

// The strip's blocks do not change while the timeline and the size
// stay the same, so they are drawn once in each of their colors, and
// a frame only copies the parts it wants: all of the plain ones, the
// lighter ones where frames have been read ahead, and the accented
// ones up to the playhead.
var stripLayers = null;

function stripLayer(w, h, dpr, style)
{
    var canvas = document.createElement('canvas');
    canvas.width = w;
    canvas.height = h;
    var c = canvas.getContext('2d');
    var duration = state.info.duration;
    var blockH = Math.round(10 * dpr);
    var y = Math.round((h - blockH) / 2);
    var gap = state.clips.length > 1 ? Math.max(1, Math.round(dpr)) : 0;
    var radius = Math.min(3 * dpr, blockH / 2);
    c.fillStyle = style;
    c.beginPath();
    for (var i = 0; i < state.clips.length; ++i)
    {
        var clip = state.clips[i];
        var x0 = Math.round(clip.start / duration * w);
        var x1 = Math.round((clip.start + clip.duration) / duration * w) - gap;
        if (x1 - x0 < 1)
        {
            x1 = x0 + 1;
        }
        if (c.roundRect)
        {
            c.roundRect(x0, y, x1 - x0, blockH, Math.min(radius, (x1 - x0) / 2));
        }
        else
        {
            c.rect(x0, y, x1 - x0, blockH);
        }
    }
    c.fill();
    return canvas;
}

function stripSize()
{
    var dpr = Math.min(3, window.devicePixelRatio || 1);
    return {
        dpr: dpr,
        w: Math.max(1, Math.round(el.strip.clientWidth * dpr)),
        h: Math.max(1, Math.round(el.strip.clientHeight * dpr))
    };
}

function drawStrip()
{
    var duration = state.info.duration;
    if (!(duration > 0))
    {
        return;
    }
    var size = stripLayers ? stripLayers.size : stripSize();
    var w = size.w;
    var h = size.h;
    var dpr = size.dpr;
    if (!stripLayers)
    {
        stripCanvas.width = w;
        stripCanvas.height = h;
        var accent = getComputedStyle(root).getPropertyValue('--tl-accent') || '#f2a549';
        stripLayers = {
            size: size,
            plain: stripLayer(w, h, dpr, 'rgba(255, 255, 255, 0.2)'),
            read: stripLayer(w, h, dpr, 'rgba(255, 255, 255, 0.34)'),
            played: stripLayer(w, h, dpr, accent)
        };
    }
    var c = stripCanvas.getContext('2d');
    c.clearRect(0, 0, w, h);
    c.drawImage(stripLayers.plain, 0, 0);
    for (var i = 0; i + 1 < state.cache.length; i += 2)
    {
        var x0 = Math.floor(state.cache[i] / duration * w);
        var x1 = Math.ceil(state.cache[i + 1] / duration * w);
        if (x1 > x0)
        {
            c.clearRect(x0, 0, x1 - x0, h);
            c.drawImage(stripLayers.read, x0, 0, x1 - x0, h, x0, 0, x1 - x0, h);
        }
    }
    var headX = Math.max(0, Math.min(w, state.time / duration * w));
    var playedW = Math.round(headX);
    if (playedW > 0)
    {
        c.clearRect(0, 0, playedW, h);
        c.drawImage(stripLayers.played, 0, 0, playedW, h, 0, 0, playedW, h);
    }

    if (state.hover && state.hover.clip >= 0 && !state.scrubbing)
    {
        var clip = state.clips[state.hover.clip];
        var blockH = Math.round(10 * dpr);
        c.fillStyle = 'rgba(255, 255, 255, 0.22)';
        c.fillRect(
            Math.round(clip.start / duration * w),
            Math.round((h - blockH) / 2),
            Math.max(1, Math.round(clip.duration / duration * w) - 1),
            blockH);
    }

    // The playhead.
    var headW = Math.max(2, Math.round(2 * dpr));
    c.fillStyle = '#fff';
    c.fillRect(Math.round(headX - headW / 2), Math.round(2 * dpr), headW, h - Math.round(4 * dpr));
    c.beginPath();
    c.arc(headX, h / 2, 5 * dpr, 0, Math.PI * 2);
    c.fill();
}

//
// The clips.
//

var cards = [];
var observer = null;
var lastCardsTouch = -1e9;

function thumbnailHeight()
{
    var h = parseFloat(getComputedStyle(root).getPropertyValue('--tl-card-h')) || 64;
    return Math.round(h * Math.min(2, window.devicePixelRatio || 1));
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
    el.cards.hidden = !many || !state.cardsShown;
    el.clips.hidden = !many;
    el.prevClip.hidden = !many;
    el.nextClip.hidden = !many;
    el.clips.setAttribute('aria-pressed', state.cardsShown ? 'true' : 'false');
    if (!many)
    {
        return;
    }
    var cardH = parseFloat(getComputedStyle(root).getPropertyValue('--tl-card-h')) || 64;
    var aspect = state.info.aspect > 0 ? state.info.aspect : 16 / 9;
    el.cards.style.setProperty(
        '--tl-card-w', Math.round(Math.max(72, Math.min(190, cardH * aspect))) + 'px');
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
                if (entry.isIntersecting && !card.asked)
                {
                    card.asked = true;
                    call('tlThumbnail', card.index, thumbnailHeight());
                }
                else if (!entry.isIntersecting && card.asked)
                {
                    card.asked = false;
                    call('tlThumbnailCancel', card.index);
                }
            });
        }, { root: el.cards, rootMargin: '0px 240px' });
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
            call('tlSeek', clip.start);
            b.blur();
        });
        fragment.appendChild(b);
        cards.push({
            index: i,
            el: b,
            canvas: b.querySelector('canvas'),
            asked: false,
            has: false
        });
        if (observer)
        {
            observer.observe(b);
        }
    });
    el.cards.appendChild(fragment);
}

function centerCard(index, smooth)
{
    if (index >= 0 && cards[index] && !el.cards.hidden)
    {
        var card = cards[index].el;
        el.cards.scrollTo({
            left: card.offsetLeft - (el.cards.clientWidth - card.offsetWidth) / 2,
            behavior: smooth ? 'smooth' : 'auto'
        });
    }
}

// Bring the current card into view, and leave the cards alone when it
// already is: while playing they turn like a page, the current card
// first, and otherwise it is put in the middle.
function followCard(index, playing)
{
    if (index < 0 || !cards[index] || el.cards.hidden)
    {
        return;
    }
    var card = cards[index].el;
    // Where the card is along the row, from the first card.
    var left = card.offsetLeft - cards[0].el.offsetLeft;
    var view = el.cards.scrollLeft;
    if (left >= view - 1 &&
        left + card.offsetWidth <= view + el.cards.clientWidth + 1)
    {
        return;
    }
    if (playing)
    {
        // Turned when it is the next page; anywhere further -- the
        // controls were away for a while -- is gone to at once.
        var near = Math.abs(left - view) <= el.cards.clientWidth * 1.5;
        el.cards.scrollTo({ left: left, behavior: near ? 'smooth' : 'auto' });
    }
    else
    {
        centerCard(index, false);
    }
}

function setCurrent(index)
{
    if (state.current >= 0 && cards[state.current])
    {
        cards[state.current].el.removeAttribute('aria-current');
    }
    state.current = index;
    var many = state.clips.length > 1;
    if (index >= 0 && many)
    {
        var clip = state.clips[index];
        el.clip.innerHTML = '<b>' + escapeHtml(clip.name) + '</b> &nbsp;' +
            (index + 1) + ' of ' + state.clips.length;
    }
    else
    {
        el.clip.textContent = '';
    }
    if (index >= 0 && cards[index])
    {
        cards[index].el.setAttribute('aria-current', 'true');
        // The cards follow the playhead, unless they were just moved
        // by hand.
        if (performance.now() - lastCardsTouch > 4000)
        {
            followCard(index, state.playback);
        }
    }
}

['pointerdown', 'wheel', 'touchstart'].forEach(function(type) {
    el.cards.addEventListener(type, function() {
        lastCardsTouch = performance.now();
    }, { passive: true });
});
// A wheel that only goes up and down still moves along the cards.
el.cards.addEventListener('wheel', function(event) {
    if (Math.abs(event.deltaY) > Math.abs(event.deltaX))
    {
        el.cards.scrollLeft += event.deltaY;
        event.preventDefault();
    }
}, { passive: false });

//
// The strip.
//

function stripTime(event)
{
    var rect = el.strip.getBoundingClientRect();
    var x = Math.max(0, Math.min(rect.width, event.clientX - rect.left));
    return {
        x: x,
        seconds: rect.width > 0 ? x / rect.width * state.info.duration : 0
    };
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
            call('tlSeek', value);
        });
    }
    seekPending = seconds;
}

function showTip(event)
{
    if (!state.open)
    {
        return;
    }
    var at = stripTime(event);
    var clip = clipAt(at.seconds);
    state.hover = { clip: clip };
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
    state.hover = null;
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
window.addEventListener('resize', function() {
    stripLayers = null;
    centerCard(state.current, false);
    invalidate();
});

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
    else if (step < 0 && state.time - state.clips[index].start > 1)
    {
        // Back goes to the start of this clip first, when well into it.
    }
    else
    {
        index += step;
    }
    index = Math.max(0, Math.min(state.clips.length - 1, index));
    lastCardsTouch = 0;
    call('tlSeek', state.clips[index].start);
}

function setCardsShown(value)
{
    state.cardsShown = value;
    try {
        localStorage.setItem('tlClips', value ? '1' : '0');
    } catch (e) {}
    el.cards.hidden = !value || state.clips.length < 2;
    el.clips.setAttribute('aria-pressed', value ? 'true' : 'false');
    if (value)
    {
        centerCard(state.current, false);
    }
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
clicked(el.prevClip, function() { gotoClip(-1); });
clicked(el.nextClip, function() { gotoClip(1); });
clicked(el.prevFrame, function() { call('tlStep', -1); });
clicked(el.nextFrame, function() { call('tlStep', 1); });
clicked(el.clips, function() { setCardsShown(!state.cardsShown); });
clicked(el.loop, function() { call('tlSetLoop', 0 === state.loop ? 1 : 0); });
clicked(el.mute, function() { call('tlSetMute', state.mute ? 0 : 1); });
clicked(el.fit, function() { call('tlFrameView'); });
clicked(el.full, fullScreen);
el.volume.addEventListener('input', function() {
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
        'rel="noopener" style="color:inherit">tlRender</a>. Drag the picture to ' +
        'move it and scroll to zoom.</p>';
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
// Fading. The controls are shown by any movement, press or key, and go
// after a few quiet seconds of playing -- not while stopped, nor while
// the pointer is on them or a menu is open.
//

var idleTimer = 0;
var overChrome = false;

function sleep()
{
    if (state.open && state.playback && !overChrome && !state.scrubbing &&
        el.menu.hidden)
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
    root.querySelectorAll('.tl-bar, .tl-panel, .tl-menu, .tl-info'),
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
    // A touch on the picture shows the controls, and another puts them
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
    case 'Home': call('tlSeek', 0); break;
    case 'End': call('tlSeek', state.info ? state.info.duration : 0); break;
    case 'f':
    case 'F': fullScreen(); break;
    case 'm':
    case 'M': call('tlSetMute', state.mute ? 0 : 1); break;
    case 'l':
    case 'L': call('tlSetLoop', 0 === state.loop ? 1 : 0); break;
    case 'c':
    case 'C': setCardsShown(!state.cardsShown); break;
    case 'i':
    case 'I': setPopup('info'); break;
    case 'Escape': setPopup(null); break;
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
        el.status.hidden = true;
        el.big.hidden = state.played;
        // A sample goes by its name in the menu, which for the library's
        // is the name their license gives them.
        var sample = currentSample();
        el.name.textContent = sample ? sample.name : info.name;
        document.title = el.name.textContent;
        el.duration.textContent = ' / ' + timecode(info.duration);
        stripLayers = null;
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
        }
        el.play.innerHTML = icon(value ? 'pause' : 'play');
        var label = value ? 'Stop (Space)' : 'Play (Space)';
        el.play.title = label;
        el.play.setAttribute('aria-label', label);
        wake();
    },

    volume: function(value) {
        state.volume = value;
        el.volume.value = Math.round(value * 100);
    },

    mute: function(value) {
        state.mute = !!value;
        el.mute.innerHTML = icon(value ? 'mute' : 'volume');
        el.mute.setAttribute('aria-pressed', value ? 'true' : 'false');
    },

    loop: function(value) {
        state.loop = value;
        el.loop.setAttribute('aria-pressed', 0 === value ? 'true' : 'false');
    },

    cache: function(ranges) {
        state.cache = ranges;
        invalidate();
    },

    stats: function(speed, dropped) {
        state.speed = speed;
        state.dropped = dropped;
        drawInfo();
    },

    thumbnail: function(index, pixels, width, height) {
        var card = cards[index];
        if (!card || width < 1 || height < 1)
        {
            return;
        }
        card.has = true;
        card.asked = false;
        card.canvas.width = width;
        card.canvas.height = height;
        card.canvas.getContext('2d').putImageData(
            new ImageData(pixels, width, height), 0, 0);
        if (observer)
        {
            observer.unobserve(card.el);
        }
    }
};

buildMenu();
wake();
})();
