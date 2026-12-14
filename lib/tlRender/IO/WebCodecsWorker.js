// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.
//
// The decode half of the WebCodecs read plugin: fetch, demux with
// mp4box.js, decode with VideoDecoder, and deliver requested frames --
// copied into the reader's image, or, when the reader asks for
// textures, handed whole to the main thread, which imports them into
// WebGL and answers for this worker. A WAV file's samples are read as
// they are stored, and a still image is decoded by the browser. The
// media can be a member of a bundle, read as a range of the bundle's
// URL. It runs in its own worker so that
// decoding does not depend on the main thread: the page can stall or
// be throttled and decoding continues. The reader's thread and this
// worker share the wasm memory: requests arrive through a small
// control block and Atomics, and the pixels go straight into the
// reader's image.
//
// The control block layout (byte offsets into the wasm heap; keep in
// step with WebCodecs.cpp):
//     0  i32  request sequence number
//     4  i32  command: 1 = request a frame, 2 = close
//     8  f64  requested time, microseconds
//    16  u32  image data pointer
//    20  u32  image data capacity
//    24  i32  response sequence number (1 is the open's response)
//    28  i32  delivered format: 0 RGBA, 1 planar 4:2:0, 2 texture,
//             -1 a texture import that failed
//    32  f64  delivered time, microseconds, or < 0
//    40  i32  video width
//    44  i32  video height
//    48  i32  frame count
//    52  i32  1 for a still image
//    56  f64  duration, microseconds
//    64  f64  frame duration, microseconds
//    72  i32  mode: for video, 1 = frames as textures; for audio,
//             1 = read only the bytes asked for (see readExact)
//    76  i32  delivered texture name
//    80  f64  start time, from the movie's timecode: in frames for
//             video, in samples for audio

importScripts('mp4box.all.min.js');

var memory = null;
var readers = {};
function buf() { return memory.buffer; }

function views(ctrl)
{
    return {
        i32: new Int32Array(buf(), ctrl, 22),
        f64: new Float64Array(buf(), ctrl, 11),
        u32: new Uint32Array(buf(), ctrl, 22)
    };
}

function respond(R, seq)
{
    var v = views(R.ctrl);
    Atomics.store(v.i32, 6, seq);
    Atomics.notify(v.i32, 6);
}

// One source per file, shared by the video, audio, and thumbnail
// sessions. A small file, or a server that ignores ranges, is a
// single download; a large file on a range-capable server is read
// through a cache of fetched blocks, so the sessions share the bytes
// and only what plays is downloaded.
var sources = {};
var PROBE = 64 * 1024;
var WHOLE_MAX = 32 * 1024 * 1024;
var BLOCK = 1024 * 1024;
// The compressed cache carries the depth that the decoded cache
// cannot afford: these are worker-side buffers the garbage collector
// can reclaim, while every decoded frame lands in the wasm heap,
// which never shrinks.
var CACHE_BLOCKS = 128;

// Safari's collector falls behind sustained allocation in a busy
// worker -- the process grows until the page is killed -- so the
// short-lived buffers are pooled per source instead of left as
// garbage. Buffers are handed out as views over power-of-two backing
// stores; only backings the pool made are ever taken back.
function poolOf(S)
{
    if (S.base)
    {
        return poolOf(S.base);
    }
    if (!S.pool)
    {
        var free = {};
        var held = 0;
        var HOLD_MAX = 48 * 1024 * 1024;
        function classOf(n)
        {
            var c = 10;
            while ((1 << c) < n && c < 30)
            {
                ++c;
            }
            return c;
        }
        function backing(n)
        {
            var c = classOf(n);
            var list = free[c];
            var ab;
            if (list && list.length)
            {
                ab = list.pop();
                held -= ab.byteLength;
            }
            else
            {
                ab = new ArrayBuffer(1 << c);
                ab.__pool = true;
            }
            return ab;
        }
        S.pool = {
            bytes: function(n)
            {
                return n > 0 ?
                    new Uint8Array(backing(n), 0, n) :
                    new Uint8Array(0);
            },
            floats: function(n)
            {
                return n > 0 ?
                    new Float32Array(backing(n * 4), 0, n) :
                    new Float32Array(0);
            },
            drop: function(view)
            {
                if (view && view.buffer && view.buffer.__pool &&
                    0 === view.byteOffset &&
                    held + view.buffer.byteLength <= HOLD_MAX)
                {
                    var c = classOf(view.buffer.byteLength);
                    (free[c] = free[c] || []).push(view.buffer);
                    held += view.buffer.byteLength;
                }
            }
        };
    }
    return S.pool;
}

function wholeSource(url)
{
    return fetch(url).then(function(r)
    {
        if (!r.ok)
        {
            throw new Error('HTTP ' + r.status);
        }
        return r.arrayBuffer();
    }).then(function(ab)
    {
        return { url: url, buffer: ab, size: ab.byteLength };
    });
}

// A member of a bundle is a window on the bundle's source: the bundle
// stores its media as it is, so the member's bytes are a range of the
// bundle's, and every member shares the bundle's cache of blocks.
function getSource(url, off, size)
{
    if (size > 0)
    {
        var key = url + '#' + off + '+' + size;
        if (!sources[key])
        {
            sources[key] = getSource(url).then(function(base)
            {
                return { url: url, base: base, off: off, size: size };
            });
        }
        return sources[key];
    }
    if (!sources[url])
    {
        // The browser HTTP cache is bypassed: the block cache is the
        // cache here, and Firefox serializes ranged requests against
        // a partial cache entry -- the end of the file took tens of
        // seconds to arrive.
        sources[url] = fetch(
            url,
            {
                headers: { 'Range': 'bytes=0-' + (PROBE - 1) },
                cache: 'no-store'
            })
        .then(function(r)
        {
            if (206 === r.status)
            {
                // The size is a nicety, not a requirement: Content-Range
                // is only readable across origins when the server
                // exposes it, and a HEAD is refused by a host whose
                // CORS allows only GET. Unknown means streaming with
                // reads past the end answered by 416.
                var m = /\/(\d+)\s*$/.exec(
                    r.headers.get('Content-Range') || '');
                var size = m ? parseInt(m[1]) : 0;
                var sizeP = size ? Promise.resolve(size) :
                    fetch(url, { method: 'HEAD' }).then(function(h)
                    {
                        return parseInt(
                            h.headers.get('Content-Length')) || 0;
                    }, function() { return 0; });
                return Promise.all([r.arrayBuffer(), sizeP])
                .then(function(a)
                {
                    if (a[1] && a[1] <= WHOLE_MAX)
                    {
                        return wholeSource(url);
                    }
                    return {
                        url: url,
                        buffer: null,
                        size: a[1] ? a[1] : Infinity,
                        head: a[0],
                        blocks: new Map()
                    };
                });
            }
            if (!r.ok)
            {
                throw new Error('HTTP ' + r.status);
            }
            // The server ignored the range; the response is the file.
            return r.arrayBuffer().then(function(ab)
            {
                return { url: url, buffer: ab, size: ab.byteLength };
            });
        }, function()
        {
            // A cross origin host can allow plain requests but reject
            // the preflight that the Range header brings on.
            return wholeSource(url);
        });
    }
    return sources[url];
}

function readBlock(S, b)
{
    var p = S.blocks.get(b);
    if (p)
    {
        // Refreshed for the eviction order.
        S.blocks.delete(b);
    }
    else
    {
        var start = b * BLOCK;
        var end = Math.min(start + BLOCK, S.size);
        p = fetch(
            S.url,
            {
                headers: { 'Range': 'bytes=' + start + '-' + (end - 1) },
                cache: 'no-store'
            })
        .then(function(r)
        {
            if (416 === r.status)
            {
                // Past the end of a file whose size is unknown.
                return new ArrayBuffer(0);
            }
            if (206 !== r.status)
            {
                throw new Error('HTTP ' + r.status);
            }
            return r.arrayBuffer();
        });
        p.catch(function()
        {
            // A failure cached is a failure forever; evicted, the
            // next read fetches again.
            if (S.blocks.get(b) === p)
            {
                S.blocks.delete(b);
            }
        });
    }
    S.blocks.set(b, p);
    while (S.blocks.size > CACHE_BLOCKS)
    {
        S.blocks.delete(S.blocks.keys().next().value);
    }
    return p;
}

// A view of the byte range: a subarray of the whole-file buffer where
// there is one (no copy at all), a pooled assembly from the block
// cache where there is not. The codec chunks copy at construction, so
// a view is enough -- the caller drops it back to the pool when the
// chunk is made.
function readRangeView(S, offset, size)
{
    if (S.base)
    {
        var n = Math.min(size, S.size - offset);
        return offset >= 0 && n > 0 ?
            readRangeView(S.base, S.off + offset, n) :
            Promise.resolve(new Uint8Array(0));
    }
    var end = Math.min(offset + size, S.size);
    if (offset >= end)
    {
        return Promise.resolve(new Uint8Array(0));
    }
    if (S.buffer)
    {
        return Promise.resolve(
            new Uint8Array(S.buffer, offset, end - offset));
    }
    if (S.head && end <= S.head.byteLength)
    {
        return Promise.resolve(
            new Uint8Array(S.head, offset, end - offset));
    }
    var b0 = Math.floor(offset / BLOCK);
    var b1 = Math.floor((end - 1) / BLOCK);
    var blocks = [];
    for (var b = b0; b <= b1; ++b)
    {
        blocks.push(readBlock(S, b));
    }
    return Promise.all(blocks).then(function(abs)
    {
        var out = poolOf(S).bytes(end - offset);
        for (var i = 0; i < abs.length; ++i)
        {
            var bStart = (b0 + i) * BLOCK;
            var src = new Uint8Array(abs[i]);
            var lo = Math.max(offset, bStart);
            var hi = Math.min(end, bStart + src.length);
            out.set(
                src.subarray(lo - bStart, hi - bStart),
                lo - offset);
        }
        return out;
    });
}

// The byte range alone, where reading it through the cache would
// fetch the megabyte blocks around it: a few samples of sound from
// here and there along a file, for a waveform, would otherwise
// download all of it. What the cache already has is taken from it.
// The answers are kept, a few of them: two tracks can play the same
// file.
var EXACT_KEEP = 64;
function readExact(S, offset, size)
{
    if (S.base)
    {
        var n = Math.min(size, S.size - offset);
        return offset >= 0 && n > 0 ?
            readExact(S.base, S.off + offset, n) :
            Promise.resolve(new Uint8Array(0));
    }
    var end = Math.min(offset + size, S.size);
    if (offset >= end)
    {
        return Promise.resolve(new Uint8Array(0));
    }
    var cached = !!S.buffer || (S.head && end <= S.head.byteLength);
    if (!cached)
    {
        cached = true;
        var b1 = Math.floor((end - 1) / BLOCK);
        for (var b = Math.floor(offset / BLOCK); b <= b1 && cached; ++b)
        {
            cached = S.blocks.has(b);
        }
    }
    if (cached)
    {
        return readRangeView(S, offset, end - offset);
    }
    if (!S.exact)
    {
        S.exact = new Map();
    }
    var key = offset + '+' + (end - offset);
    var p = S.exact.get(key);
    if (!p)
    {
        p = fetch(
            S.url,
            {
                headers: { 'Range': 'bytes=' + offset + '-' + (end - 1) },
                cache: 'no-store'
            })
        .then(function(r)
        {
            if (206 !== r.status)
            {
                throw new Error('HTTP ' + r.status);
            }
            return r.arrayBuffer();
        }).then(function(ab) { return new Uint8Array(ab); });
        p.catch(function()
        {
            if (S.exact.get(key) === p)
            {
                S.exact.delete(key);
            }
        });
        S.exact.set(key, p);
        while (S.exact.size > EXACT_KEEP)
        {
            S.exact.delete(S.exact.keys().next().value);
        }
    }
    return p;
}

// The byte range alone, as a buffer of its own.
function readExactBuffer(S, offset, size)
{
    return readExact(S, offset, size).then(function(bytes)
    {
        return bytes.buffer.slice(
            bytes.byteOffset, bytes.byteOffset + bytes.length);
    });
}

// A copy of the byte range, for a caller that keeps it.
function readRange(S, offset, size)
{
    return readRangeView(S, offset, size).then(function(v)
    {
        var ab = new ArrayBuffer(v.length);
        new Uint8Array(ab).set(v);
        poolOf(S).drop(v);
        return ab;
    });
}

// The demuxer only ever sees the file's structure: the top level
// boxes are walked by hand and the demuxer is handed the ftyp and the
// moov as one contiguous stream, so the index costs the moov and not
// the media -- wherever in the file the moov is. The sample offsets
// are absolute, so the media reads are unaffected by the splice.
function parseIndex(S)
{
    if (!S.index)
    {
        var ftyp = null;
        var moov = null;
        function walk(off)
        {
            if (off + 16 > S.size)
            {
                return Promise.reject(new Error('no moov'));
            }
            // These bytes alone, and the index's below: a bundle has a
            // movie a clip, and finding each one's index through the
            // block cache read megabytes of every movie to open it.
            return readExactBuffer(S, off, 16).then(function(ab)
            {
                var v = new DataView(ab);
                var size = v.getUint32(0);
                var type = String.fromCharCode(
                    v.getUint8(4), v.getUint8(5),
                    v.getUint8(6), v.getUint8(7));
                if (1 === size)
                {
                    size = Number(v.getBigUint64(8));
                }
                else if (0 === size)
                {
                    // A box to the end of the file; nothing follows,
                    // and a read past an unknown end also lands here.
                    if ('moov' !== type)
                    {
                        return Promise.reject(new Error('no moov'));
                    }
                    size = S.size - off;
                }
                if ('ftyp' === type)
                {
                    ftyp = { off: off, size: size };
                }
                if ('moov' === type)
                {
                    moov = { off: off, size: size };
                    return;
                }
                return walk(off + size);
            });
        }
        S.index = walk(0).then(function()
        {
            if (!isFinite(moov.size))
            {
                return Promise.reject(new Error('no moov size'));
            }
            return Promise.all([
                ftyp ? readExactBuffer(S, ftyp.off, ftyp.size) : null,
                readExactBuffer(S, moov.off, moov.size)]);
        }).then(function(boxes)
        {
            return new Promise(function(resolve, reject)
            {
                var file = MP4Box.createFile();
                var done = false;
                file.onError = function(e)
                {
                    if (!done) { done = true; reject(new Error(String(e))); }
                };
                file.onReady = function(info)
                {
                    if (!done)
                    {
                        done = true;
                        resolve({ file: file, info: info });
                    }
                };
                var pos = 0;
                for (var i = 0; i < boxes.length; ++i)
                {
                    if (boxes[i])
                    {
                        boxes[i].fileStart = pos;
                        pos += boxes[i].byteLength;
                        file.appendBuffer(boxes[i]);
                    }
                }
                file.flush();
                if (!done)
                {
                    done = true;
                    reject(new Error('no index'));
                }
            });
        }).then(function(ix)
        {
            // When the server would not say the size, the index says
            // it: nothing past the last sample is ever wanted, and a
            // range past the real end of the file stalled for tens of
            // seconds in Firefox.
            if (!isFinite(S.size))
            {
                var end = moov.off + moov.size;
                var tracks = [].concat(
                    ix.info.videoTracks || [], ix.info.audioTracks || []);
                for (var i = 0; i < tracks.length; ++i)
                {
                    var samples = ix.file.getTrackById(tracks[i].id).samples;
                    for (var j = 0; j < samples.length; ++j)
                    {
                        end = Math.max(
                            end, samples[j].offset + samples[j].size);
                    }
                }
                S.size = end;
            }
            // The tail is wanted the moment a player exists: the
            // loop's read-behind wraps the first frame to the end of
            // the file, and that fetch pending while the main thread
            // stalls deadlocked in Firefox until the read timeouts.
            // Fetched here, it is in the cache before anything waits.
            // Not for a member of a bundle: the timeline's end is one
            // member's, and this read a megabyte of every one opened.
            if (!S.base && !S.buffer && isFinite(S.size) && S.size > 0)
            {
                readBlock(S, Math.floor((S.size - 1) / BLOCK));
            }
            return ix;
        });
    }
    return S.index;
}

// A QuickTime movie's start timecode, as a count of frames: the one
// sample of its timecode track. The clips of an edit are written
// against it. Zero when there is none.
function readTimecode(S, ix)
{
    if (!S.timecode)
    {
        var sample = null;
        try
        {
            var traks = ix.file.moov.traks;
            for (var i = 0; i < traks.length && !sample; ++i)
            {
                if ('tmcd' === traks[i].mdia.hdlr.handler)
                {
                    var samples = ix.file.getTrackById(
                        traks[i].tkhd.track_id).samples;
                    if (samples && samples.length && samples[0].size >= 4)
                    {
                        sample = samples[0];
                    }
                }
            }
        }
        catch (e) {}
        S.timecode = sample ?
            readRange(S, sample.offset, 4).then(function(ab)
            {
                return 4 === ab.byteLength ?
                    new DataView(ab).getUint32(0) :
                    0;
            }, function() { return 0; }) :
            Promise.resolve(0);
    }
    return S.timecode;
}

function fourCC(ab, offset)
{
    var b = new Uint8Array(ab);
    return offset + 4 <= b.length ?
        String.fromCharCode(
            b[offset], b[offset + 1], b[offset + 2], b[offset + 3]) :
        '';
}

var WAV_HEAD = 8192;

// A WAV file: the format chunk says how the samples are stored and the
// data chunk is the samples, so a range of samples is a range of bytes.
function openWav(A)
{
    var S = A.src;
    var fmt = null;
    var data = null;
    var dataSize64 = 0;
    function walk(off)
    {
        // Enough for the header and all of a format chunk; these
        // bytes alone, since the reader may be for a waveform. From
        // the start of the file already read where they are in it:
        // every read is a trip to the server, and the timeline waits
        // for a file to open.
        var head = A.head;
        var read = head && off + 8 + 40 <= head.length ?
            Promise.resolve(head.subarray(off, off + 8 + 40)) :
            readExact(S, off, 8 + 40);
        return read.then(function(bytes)
        {
            var ab = bytes.buffer.slice(
                bytes.byteOffset, bytes.byteOffset + bytes.length);
            if (ab.byteLength < 8)
            {
                return;
            }
            var v = new DataView(ab);
            var id = fourCC(ab, 0);
            var size = v.getUint32(4, true);
            if ('ds64' === id && ab.byteLength >= 8 + 16)
            {
                // The sizes of a file over four gigabytes.
                dataSize64 = Number(v.getBigUint64(8 + 8, true));
            }
            else if ('fmt ' === id && ab.byteLength >= 8 + 16)
            {
                fmt = {
                    tag: v.getUint16(8, true),
                    channels: v.getUint16(8 + 2, true),
                    rate: v.getUint32(8 + 4, true),
                    align: v.getUint16(8 + 12, true),
                    bits: v.getUint16(8 + 14, true)
                };
                if (0xFFFE === fmt.tag && ab.byteLength >= 8 + 26)
                {
                    // The extensible format names the real one in its
                    // sub-format.
                    fmt.tag = v.getUint16(8 + 24, true);
                }
            }
            else if ('data' === id)
            {
                data = {
                    off: off + 8,
                    size: 0xFFFFFFFF === size && dataSize64 ? dataSize64 : size
                };
                return;
            }
            return walk(off + 8 + size + (size & 1));
        });
    }
    return walk(12).then(function()
    {
        if (!fmt || !data)
        {
            throw new Error('no audio in the WAV file');
        }
        var bytes = fmt.bits >> 3;
        var pcm = 1 === fmt.tag &&
            (1 === bytes || 2 === bytes || 3 === bytes || 4 === bytes);
        var float = 3 === fmt.tag && (4 === bytes || 8 === bytes);
        if ((!pcm && !float) || fmt.channels < 1 || fmt.rate < 1 ||
            fmt.align !== bytes * fmt.channels)
        {
            throw new Error('unsupported audio: WAV format ' + fmt.tag +
                ', ' + fmt.bits + ' bits');
        }
        // A file still being written, or cut short, says more than it
        // holds.
        if (isFinite(S.size))
        {
            data.size = Math.min(data.size || Infinity, S.size - data.off);
        }
        A.wav = { off: data.off, align: fmt.align, bytes: bytes, float: float };
        A.rate = fmt.rate;
        A.channels = fmt.channels;
        A.total = Math.max(0, Math.floor(data.size / fmt.align));
        var v = views(A.ctrl);
        v.i32[10] = A.rate;
        v.i32[11] = A.channels;
        v.i32[12] = A.total;
        v.f64[7] = A.total / A.rate * 1e6;
        respond(A, 1);
        watch(A);
    });
}

// A range of a WAV file's samples, converted into the reader's buffer;
// what the file does not cover is silence.
function requestWav(A, seq)
{
    var v = views(A.ctrl);
    var start = Math.round(v.f64[1]);
    var ptr = v.u32[4];
    var count = Math.floor(v.u32[5] / (A.channels * 4));
    var lo = Math.max(0, start);
    var hi = Math.min(A.total, start + count);
    var W = A.wav;
    var read = hi > lo ?
        (1 === v.i32[18] ? readExact : readRangeView)(
            A.src, W.off + lo * W.align, (hi - lo) * W.align) :
        Promise.resolve(null);
    read.then(function(bytes)
    {
        var heap = new Float32Array(buf());
        var base = ptr >> 2;
        heap.fill(0, base, base + count * A.channels);
        if (bytes)
        {
            var d = new DataView(
                bytes.buffer, bytes.byteOffset, bytes.length);
            var n = Math.floor(bytes.length / W.bytes);
            var out = base + (lo - start) * A.channels;
            var i = 0;
            var o = 0;
            if (W.float)
            {
                if (4 === W.bytes)
                {
                    for (; i < n; ++i, o += 4)
                    {
                        heap[out + i] = d.getFloat32(o, true);
                    }
                }
                else
                {
                    for (; i < n; ++i, o += 8)
                    {
                        heap[out + i] = d.getFloat64(o, true);
                    }
                }
            }
            else if (3 === W.bytes)
            {
                for (; i < n; ++i, o += 3)
                {
                    heap[out + i] =
                        ((bytes[o] | (bytes[o + 1] << 8) |
                            (bytes[o + 2] << 24 >> 8))) / 8388608;
                }
            }
            else if (2 === W.bytes)
            {
                for (; i < n; ++i, o += 2)
                {
                    heap[out + i] = d.getInt16(o, true) / 32768;
                }
            }
            else if (4 === W.bytes)
            {
                for (; i < n; ++i, o += 4)
                {
                    heap[out + i] = d.getInt32(o, true) / 2147483648;
                }
            }
            else
            {
                // Eight bits are unsigned.
                for (; i < n; ++i)
                {
                    heap[out + i] = (bytes[i] - 128) / 128;
                }
            }
            poolOf(A.src).drop(bytes);
        }
        var v2 = views(A.ctrl);
        v2.i32[7] = 0;
        v2.f64[4] = start / A.rate * 1e6;
        respond(A, seq);
    }).catch(function(e)
    {
        console.error('tl::webcodecs:', String(e));
        var v2 = views(A.ctrl);
        v2.i32[7] = 0;
        v2.f64[4] = -1;
        respond(A, seq);
    });
}

function openAudio(A)
{
    function fail(e)
    {
        A.error = String(e);
        console.error('tl::webcodecs:', A.error);
        var v = views(A.ctrl);
        v.i32[10] = 0;
        v.i32[11] = 0;
        v.i32[12] = 0;
        respond(A, 1);
    }
    getSource(A.url, A.off, A.size).then(function(S)
    {
        A.src = S;
        // What says the kind of file, and with it the start of the
        // file, where a WAV file's header usually all is.
        return readExact(S, 0, WAV_HEAD);
    }).then(function(bytes)
    {
        A.head = bytes;
        var ab = bytes.buffer.slice(
            bytes.byteOffset, bytes.byteOffset + Math.min(bytes.length, 12));
        var tag = fourCC(ab, 0);
        if (('RIFF' === tag || 'RF64' === tag) && 'WAVE' === fourCC(ab, 8))
        {
            return openWav(A);
        }
        return parseIndex(A.src);
    }).then(function(ix)
    {
        if (!ix)
        {
            return;
        }
        return readTimecode(A.src, ix).then(function(timecode)
        {
            A.timecode = timecode;
            return ix;
        });
    }).then(function(ix)
    {
        if (!ix)
        {
            return;
        }
        var track = ix.info.audioTracks[0];
        if (!track)
        {
            // No audio track is an answer, not an error.
            var v = views(A.ctrl);
            v.i32[10] = 0;
            v.i32[11] = 0;
            v.i32[12] = 0;
            respond(A, 1);
            watch(A);
            return;
        }
        A.rate = track.audio.sample_rate;
        A.channels = track.audio.channel_count;
        A.config = {
            codec: track.codec,
            sampleRate: A.rate,
            numberOfChannels: A.channels
        };
        // The AudioSpecificConfig, from the esds box.
        try
        {
            var esds = ix.file.getTrackById(track.id)
                .mdia.minf.stbl.stsd.entries[0].esds;
            A.config.description = esds.esd.descs[0].descs[0].data;
        }
        catch (e) {}
        var raw = ix.file.getTrackById(track.id).samples;
        A.frames = [];
        for (var i = 0; i < raw.length; ++i)
        {
            var s = raw[i];
            A.frames.push({
                off: s.offset,
                size: s.size,
                pos: Math.round(s.dts * A.rate / s.timescale)
            });
        }
        var last = raw.length ? raw[raw.length - 1] : null;
        A.total = last ?
            Math.round((last.dts + last.duration) * A.rate / last.timescale) :
            0;
        A.cache = {};
        // The timecode counts the video's frames.
        var start = 0;
        var video = ix.info.videoTracks[0];
        if (A.timecode > 0 && video &&
            video.nb_samples > 0 && video.duration > 0)
        {
            start = Math.floor(
                A.timecode * (video.duration / video.timescale) /
                video.nb_samples * A.rate);
        }
        var v = views(A.ctrl);
        v.i32[10] = A.rate;
        v.i32[11] = A.channels;
        v.i32[12] = A.total;
        v.f64[7] = A.total / A.rate * 1e6;
        v.f64[10] = start;
        respond(A, 1);
        watch(A);
    }).catch(fail);
}

// The last frame starting at or before the position.
function frameForPos(A, pos)
{
    var lo = 0;
    var hi = A.frames.length - 1;
    while (lo < hi)
    {
        var mid = (lo + hi + 1) >> 1;
        if (A.frames[mid].pos <= pos)
        {
            lo = mid;
        }
        else
        {
            hi = mid - 1;
        }
    }
    return lo;
}

// Decode the frames covering the range into the cache. Every AAC
// frame is a key frame, so any window is decodable on its own; the
// one extra leading frame warms the decoder's overlap.
function ensureAudio(A, start, count, exact)
{
    if (!A.frames.length || start >= A.total || start + count <= 0)
    {
        return Promise.resolve();
    }
    var f0 = frameForPos(A, Math.max(0, start));
    var f1 = frameForPos(A, Math.min(A.total, start + count) - 1);
    var missing = false;
    for (var i = f0; i <= f1; ++i)
    {
        if (!A.cache[i]) { missing = true; break; }
    }
    if (!missing)
    {
        return Promise.resolve();
    }
    var d0 = Math.max(0, f0 - 1);
    var reads = [];
    if (exact)
    {
        // The frames that follow one another in the file are read as
        // one range, and cut apart.
        var runs = [];
        for (var i = d0; i <= f1; ++i)
        {
            var frame = A.frames[i];
            var run = runs.length ? runs[runs.length - 1] : null;
            if (run && run.end === frame.off)
            {
                run.end += frame.size;
            }
            else
            {
                runs.push({ first: i, off: frame.off, end: frame.off + frame.size });
            }
        }
        runs.forEach(function(run, r)
        {
            var last = r + 1 < runs.length ? runs[r + 1].first - 1 : f1;
            var read = readExact(A.src, run.off, run.end - run.off);
            for (var i = run.first; i <= last; ++i)
            {
                (function(i)
                {
                    reads.push(read.then(function(bytes)
                    {
                        var at = A.frames[i].off - run.off;
                        return bytes.subarray(at, at + A.frames[i].size);
                    }));
                })(i);
            }
        });
    }
    else
    {
        for (var i = d0; i <= f1; ++i)
        {
            (function(i)
            {
                reads.push(
                    readRangeView(A.src, A.frames[i].off, A.frames[i].size)
                    .then(function(v) { return v; }));
            })(i);
        }
    }
    return Promise.all(reads).then(function(datas)
    {
        return new Promise(function(resolve, reject)
        {
            var batch = [];
            if (!A.adec || 'closed' === A.adec.state)
            {
                A.adec = new AudioDecoder({
                    output: function(data)
                    {
                        var planes = [];
                        for (var c = 0; c < data.numberOfChannels; ++c)
                        {
                            var f = poolOf(A.src).floats(
                                data.numberOfFrames);
                            data.copyTo(
                                f, { planeIndex: c, format: 'f32-planar' });
                            planes.push(f);
                        }
                        A.batch.push({
                            pos: Math.round(data.timestamp * A.rate / 1e6),
                            len: data.numberOfFrames,
                            planes: planes
                        });
                        data.close();
                    },
                    error: function(e)
                    {
                        console.error('tl::webcodecs:', String(e));
                    }
                });
            }
            else
            {
                A.adec.reset();
            }
            A.batch = batch;
            A.adec.configure(A.config);
            for (var i = d0; i <= f1; ++i)
            {
                A.adec.decode(new EncodedAudioChunk({
                    type: 'key',
                    timestamp: Math.round(A.frames[i].pos / A.rate * 1e6),
                    data: datas[i - d0]
                }));
            }
            // The chunks copied the data at construction.
            for (var i = 0; i < datas.length; ++i)
            {
                poolOf(A.src).drop(datas[i]);
            }
            A.adec.flush().then(function()
            {
                for (var i = 0; i < batch.length; ++i)
                {
                    A.cache[frameForPos(A, batch[i].pos)] = batch[i];
                }
                // What is outside the request will be decoded again if
                // it is ever wanted again. The whole request stays: a
                // waveform reads tens of seconds at once, and evicting
                // by distance from the start silenced everything past
                // it.
                var lo = start - A.rate * 10;
                var hi = start + count + A.rate * 10;
                for (var k in A.cache)
                {
                    var pos = A.frames[k].pos;
                    if (pos < lo || pos > hi)
                    {
                        var planes = A.cache[k].planes;
                        for (var c = 0; c < planes.length; ++c)
                        {
                            poolOf(A.src).drop(planes[c]);
                        }
                        delete A.cache[k];
                    }
                }
                resolve();
            }).catch(reject);
        });
    });
}

// A range of samples, interleaved into the reader's buffer; what the
// track does not cover is silence.
function requestAudio(A, seq)
{
    if (A.wav)
    {
        requestWav(A, seq);
        return;
    }
    var v = views(A.ctrl);
    var start = Math.round(v.f64[1]);
    A.ptr = v.u32[4];
    A.cap = v.u32[5];
    if (!A.frames)
    {
        v.i32[7] = 0;
        v.f64[4] = -1;
        respond(A, seq);
        return;
    }
    var count = Math.floor(A.cap / (A.channels * 4));
    ensureAudio(A, start, count, 1 === v.i32[18]).then(function()
    {
        var heap = new Float32Array(buf());
        var base = A.ptr >> 2;
        heap.fill(0, base, base + count * A.channels);
        if (A.frames.length && start < A.total && start + count > 0)
        {
            var f0 = frameForPos(A, Math.max(0, start));
            var f1 = frameForPos(A, Math.min(A.total, start + count) - 1);
            for (var i = f0; i <= f1; ++i)
            {
                var c = A.cache[i];
                if (!c)
                {
                    continue;
                }
                var lo = Math.max(c.pos, start);
                var hi = Math.min(c.pos + c.len, start + count);
                for (var s = lo; s < hi; ++s)
                {
                    for (var ch = 0; ch < A.channels; ++ch)
                    {
                        heap[base + (s - start) * A.channels + ch] =
                            c.planes[ch][s - c.pos];
                    }
                }
            }
        }
        var v2 = views(A.ctrl);
        v2.i32[7] = 0;
        v2.f64[4] = start / A.rate * 1e6;
        respond(A, seq);
    }).catch(function(e)
    {
        console.error('tl::webcodecs:', String(e));
        var v2 = views(A.ctrl);
        v2.i32[7] = 0;
        v2.f64[4] = -1;
        respond(A, seq);
    });
}

// Whether the file starts as a JPEG does.
function isStill(ab)
{
    var b = new Uint8Array(ab);
    return b.length >= 3 && 0xFF === b[0] && 0xD8 === b[1] && 0xFF === b[2];
}

// A still image: the browser decodes it, once, and every request is
// answered with that picture.
function openStill(R)
{
    var S = R.src;
    var whole = S.buffer ?
        Promise.resolve(S.buffer) :
        (isFinite(S.size) ?
            readRange(S, 0, S.size) :
            wholeSource(S.url).then(function(W) { return W.buffer; }));
    return whole.then(function(ab)
    {
        return createImageBitmap(new Blob([ab]));
    }).then(function(bitmap)
    {
        R.still = bitmap;
        R.w = bitmap.width;
        R.h = bitmap.height;
        R.frameDur = 1e6 / 24;
        var v = views(R.ctrl);
        v.i32[10] = R.w;
        v.i32[11] = R.h;
        v.i32[12] = 1;
        v.i32[13] = 1;
        v.f64[7] = R.frameDur;
        v.f64[8] = R.frameDur;
        respond(R, 1);
        watch(R);
    });
}

function requestStill(R, seq)
{
    var v = views(R.ctrl);
    var ptr = v.u32[4];
    var cap = v.u32[5];
    function fail(e)
    {
        console.error('tl::webcodecs: still:', String(e));
        var v2 = views(R.ctrl);
        v2.i32[7] = 0;
        v2.f64[4] = -1;
        respond(R, seq);
    }
    if (1 === v.i32[18])
    {
        // A copy for the main thread to import and close; this one is
        // kept for the next reader that asks.
        createImageBitmap(R.still).then(function(copy)
        {
            postMessage(
                { ctrl: R.ctrl, seq: seq, ts: 0, frame: copy },
                [copy]);
        }).catch(fail);
        return;
    }
    try
    {
        var w = R.w;
        var h = R.h;
        if (w * 4 * h > cap)
        {
            throw new Error('the image does not fit');
        }
        var canvas = new OffscreenCanvas(w, h);
        var ctx = canvas.getContext('2d');
        ctx.drawImage(R.still, 0, 0);
        var pixels = ctx.getImageData(0, 0, w, h).data;
        var heap = new Uint8Array(buf());
        // Top down to bottom up.
        for (var y = 0; y < h; ++y)
        {
            heap.set(
                pixels.subarray(y * w * 4, (y + 1) * w * 4),
                ptr + (h - 1 - y) * w * 4);
        }
        v.i32[7] = 0;
        v.f64[4] = 0;
        respond(R, seq);
    }
    catch (e)
    {
        fail(e);
    }
}

function open(R)
{
    function fail(e)
    {
        R.error = String(e);
        console.error('tl::webcodecs:', R.error);
        var v = views(R.ctrl);
        v.i32[10] = 0;
        v.i32[11] = 0;
        v.i32[12] = 0;
        respond(R, 1);
    }
    // The downloads run a little ahead of the decode; a sample's
    // bytes are dropped once they are fed, so the store only ever
    // holds the window. A second ahead while frames are asked for one
    // after another, which is playing; only as far as the frame asked
    // for otherwise -- a thumbnail, a scrub -- which read a second of
    // the movie for one picture.
    var AHEAD = 24;
    R.playing = function() { return R.streak >= 2; };
    R.prefetch = function()
    {
        var last = Math.min(
            R.samples.length - 1,
            Math.max(R.next + (R.playing() ? AHEAD : 2), R.need));
        for (var i = R.next; i <= last; ++i)
        {
            if (R.store[i] || R.pending[i])
            {
                continue;
            }
            (function(i)
            {
                R.pending[i] = true;
                var s = R.samples[i];
                readRangeView(R.src, s.off, s.size).then(function(v)
                {
                    delete R.pending[i];
                    R.store[i] = v;
                    R.pump();
                }).catch(function(e)
                {
                    delete R.pending[i];
                    console.error('tl::webcodecs: fetch:', String(e));
                });
            })(i);
        }
    };
    R.pump = function()
    {
        while (R.dec &&
            'configured' === R.dec.state &&
            R.next < R.samples.length &&
            R.dec.decodeQueueSize < 8 &&
            R.queue.length < (R.playing() ? 8 : 3))
        {
            var d = R.store[R.next];
            if (!d)
            {
                break;
            }
            var s = R.samples[R.next];
            delete R.store[R.next];
            ++R.next;
            R.dec.decode(new EncodedVideoChunk({
                type: s.key ? 'key' : 'delta',
                timestamp: s.ts,
                duration: s.dur,
                data: d
            }));
            // The chunk copied the data at construction.
            poolOf(R.src).drop(d);
        }
        R.prefetch();
        if (R.dec &&
            'configured' === R.dec.state &&
            R.next >= R.samples.length &&
            R.samples.length > 0 &&
            !R.flushed)
        {
            R.flushed = true;
            R.dec.flush().then(function()
            {
                R.eos = true;
                R.service();
            }).catch(function() {});
        }
    };
    R.recycle = function(item)
    {
        // A frame kept whole goes back to the decoder.
        if (item && item.frame)
        {
            item.frame.close();
            return;
        }
        // Safari's collector falls behind a fresh 8MB copy buffer per
        // decoded frame -- the process grows by a gigabyte a minute
        // until the page is killed -- so the buffers are reused
        // instead of left as garbage.
        if (item && item.buf && R.pool.length < 12)
        {
            R.pool.push(item.buf);
        }
    };
    R.push = function(item)
    {
        var i = R.queue.length;
        while (i > 0 && R.queue[i - 1].ts > item.ts)
        {
            --i;
        }
        R.queue.splice(i, 0, item);
    };
    R.service = function()
    {
        if (R.target < 0)
        {
            return;
        }
        var t = R.target;
        while (R.queue.length >= 2 && R.queue[1].ts <= t)
        {
            R.recycle(R.queue.shift());
            R.pump();
        }
        var head = R.queue.length ? R.queue[0] : null;
        var proven = head && head.ts <= t &&
            (R.queue.length >= 2 ?
                R.queue[1].ts > t :
                (R.eos && R.next >= R.samples.length) ||
                    t - head.ts < R.frameDur);
        if (!proven)
        {
            R.pump();
            return;
        }
        var f = R.queue.shift();
        R.target = -1;
        R.floor = f.ts;
        if (f.frame)
        {
            // Whole, to the main thread: it imports the frame into a
            // texture and writes the answer, since the context is
            // there. The transfer closes this side's handle.
            postMessage(
                { ctrl: R.ctrl, seq: R.seq, ts: f.ts, frame: f.frame },
                [f.frame]);
            R.pump();
            return;
        }
        var ts = f.ts;
        var fmt = 0;
        var heap = new Uint8Array(buf());
        var w = R.w;
        var h = R.h;
        var cw = (w + 1) >> 1;
        var ch = (h + 1) >> 1;
        var L = f.layout;
        // The frame is top down and the image is bottom up, so every
        // plane's rows are written in reverse.
        function rows(srcOff, srcStride, dstOff, rowBytes, rowCount)
        {
            for (var y = 0; y < rowCount; ++y)
            {
                var s = srcOff + y * srcStride;
                heap.set(
                    f.buf.subarray(s, s + rowBytes),
                    dstOff + (rowCount - 1 - y) * rowBytes);
            }
        }
        if (!L || 1 === L.length)
        {
            var stride = L ? L[0].stride : w * 4;
            var off = L ? L[0].offset : 0;
            if (w * 4 * h <= R.cap &&
                off + (h - 1) * stride + w * 4 <= f.buf.length)
            {
                rows(off, stride, R.ptr, w * 4, h);
            }
            else
            {
                ts = -1;
            }
        }
        else if (w * h + cw * ch * 2 <= R.cap)
        {
            // The native planes become planar 4:2:0; NV12's
            // interleaved chroma is split on the way.
            fmt = 1;
            rows(L[0].offset, L[0].stride, R.ptr, w, h);
            var uOff = R.ptr + w * h;
            var vOff = uOff + cw * ch;
            if (2 === L.length)
            {
                for (var y = 0; y < ch; ++y)
                {
                    var s = L[1].offset + y * L[1].stride;
                    var dU = uOff + (ch - 1 - y) * cw;
                    var dV = vOff + (ch - 1 - y) * cw;
                    for (var x = 0; x < cw; ++x)
                    {
                        heap[dU + x] = f.buf[s + x * 2];
                        heap[dV + x] = f.buf[s + x * 2 + 1];
                    }
                }
            }
            else
            {
                rows(L[1].offset, L[1].stride, uOff, cw, ch);
                rows(L[2].offset, L[2].stride, vOff, cw, ch);
            }
        }
        else
        {
            ts = -1;
        }
        var v = views(R.ctrl);
        v.i32[7] = fmt;
        v.f64[4] = ts;
        respond(R, R.seq);
        R.recycle(f);
        R.pump();
    };
    function fallbackConvert(frame)
    {
        // Safari: the copy does not convert, and drawing a VideoFrame
        // does not work everywhere either -- an ImageBitmap does.
        var w = frame.displayWidth;
        var h = frame.displayHeight;
        var ts = frame.timestamp;
        createImageBitmap(frame).then(function(bmp)
        {
            frame.close();
            if (!R.cnv)
            {
                R.cnv = new OffscreenCanvas(w, h);
                R.ctx = R.cnv.getContext('2d', { willReadFrequently: true });
            }
            R.ctx.drawImage(bmp, 0, 0);
            bmp.close();
            var d = R.ctx.getImageData(0, 0, w, h);
            R.push({ ts: ts, buf: new Uint8Array(d.data.buffer) });
            R.service();
        }).catch(function(e)
        {
            console.error('tl::webcodecs: convert:', e);
            frame.close();
            R.pump();
        });
    }
    function onFrame(frame)
    {
        // The frames on the way to a seek target are decode work only:
        // dropped before the conversion, which is the expensive step.
        if (R.target >= 0 && frame.timestamp <= R.target - R.frameDur)
        {
            frame.close();
            R.pump();
            return;
        }
        if (1 === R.mode)
        {
            // Kept as it is, on the GPU, for the main thread to import.
            R.push({ ts: frame.timestamp, frame: frame });
            R.service();
            return;
        }
        var opts = { format: 'RGBA' };
        var size = 0;
        try { size = frame.allocationSize(opts); } catch (e) {}
        if (size > 0)
        {
            var buf =
                R.pool.length &&
                R.pool[R.pool.length - 1].length === size ?
                R.pool.pop() :
                new Uint8Array(size);
            frame.copyTo(buf, opts).then(function(layout)
            {
                // Safari resolves the copy without converting; the
                // layout is the truth of what was written, and the
                // native planes are delivered as they are -- the
                // renderer draws planar YUV itself.
                R.push({
                    ts: frame.timestamp,
                    buf: buf,
                    fmt: frame.format,
                    layout: layout });
                frame.close();
                R.service();
            }).catch(function() { fallbackConvert(frame); });
        }
        else
        {
            fallbackConvert(frame);
        }
    }
    function description(trak)
    {
        var entry = trak.mdia.minf.stbl.stsd.entries[0];
        var box = entry.avcC || entry.hvcC || entry.vpcC || entry.av1C;
        if (!box)
        {
            return null;
        }
        var stream = new DataStream(undefined, 0, DataStream.BIG_ENDIAN);
        box.write(stream);
        // Past the box header.
        return new Uint8Array(stream.buffer, 8);
    }
    getSource(R.url, R.off, R.size).then(function(S)
    {
        R.src = S;
        return readRange(S, 0, 12);
    }).then(function(ab)
    {
        if (isStill(ab))
        {
            return openStill(R);
        }
        return parseIndex(R.src);
    }).then(function(ix)
    {
        if (!ix)
        {
            return;
        }
        return readTimecode(R.src, ix).then(function(timecode)
        {
            R.timecode = timecode;
            return ix;
        });
    }).then(function(ix)
    {
        if (!ix)
        {
            return;
        }
        var track = ix.info.videoTracks[0];
        if (!track)
        {
            fail('no video track');
            return;
        }
        R.w = track.video.width;
        R.h = track.video.height;
        R.dur = track.duration / track.timescale * 1e6;
        R.config = {
            codec: track.codec,
            codedWidth: R.w,
            codedHeight: R.h
        };
        var desc = description(ix.file.getTrackById(track.id));
        if (desc)
        {
            R.config.description = desc;
        }
        // The composition times carry the B frame delay; the edit
        // list is what normally corrects it, so the smallest time
        // is subtracted from all of them.
        var raw = ix.file.getTrackById(track.id).samples;
        var offset = Infinity;
        for (var i = 0; i < raw.length; ++i)
        {
            offset = Math.min(offset, raw[i].cts);
        }
        for (var i = 0; i < raw.length; ++i)
        {
            var s = raw[i];
            R.samples.push({
                ts: Math.round((s.cts - offset) * 1e6 / s.timescale),
                dur: Math.round(s.duration * 1e6 / s.timescale),
                key: !!s.is_sync,
                off: s.offset,
                size: s.size
            });
        }
        if (R.samples.length)
        {
            R.frameDur = R.samples[0].dur || 42000;
        }
        // Support differs by browser -- a stream one engine decodes
        // can be refused by another, and the refusal should say so.
        var check = VideoDecoder.isConfigSupported ?
            VideoDecoder.isConfigSupported(R.config) :
            Promise.resolve({ supported: true });
        return check.then(function(res)
        {
            if (res && false === res.supported)
            {
                fail('unsupported video: ' + R.config.codec +
                    ' ' + R.w + 'x' + R.h);
                return;
            }
            R.dec = new VideoDecoder({
                output: onFrame,
                error: fail
            });
            // The decoder can want more input before its first
            // output; this is what feeds it when the queue drains.
            R.dec.ondequeue = function() { R.pump(); };
            R.dec.configure(R.config);
            var v = views(R.ctrl);
            v.i32[10] = R.w;
            v.i32[11] = R.h;
            v.i32[12] = R.samples.length;
            v.f64[7] = R.dur;
            v.f64[8] = R.frameDur;
            v.f64[10] = R.timecode;
            respond(R, 1);
            watch(R);
        });
    }).catch(fail);
}

function request(R, seq)
{
    if (R.still)
    {
        requestStill(R, seq);
        return;
    }
    var v = views(R.ctrl);
    var t = v.f64[1];
    R.seq = seq;
    R.target = t;
    R.ptr = v.u32[4];
    R.cap = v.u32[5];
    // A change of what is delivered restarts the decode below, so the
    // queue never mixes frames with copies.
    var mode = v.i32[18];
    var modeChanged = mode !== R.mode;
    R.mode = mode;
    // The keyframe at or before the time. Decode continues forward
    // when it can: backward, or forward past a keyframe that has not
    // been fed yet, restarts there instead -- resetting the decoder is
    // what costs, and decoding across a skipped gap costs more.
    var key = 0;
    var i = 0;
    for (; i < R.samples.length; ++i)
    {
        if (R.samples[i].ts > t)
        {
            break;
        }
        if (R.samples[i].key)
        {
            key = i;
        }
    }
    // How far the samples have to be read for this frame, with the one
    // after it that proves it; and whether the frames are being asked
    // for one after another.
    R.need = Math.min(R.samples.length - 1, i + 2);
    var step = t - R.last;
    R.streak = R.last >= 0 && step > 0 && step <= R.frameDur * 2.5 ?
        R.streak + 1 : 0;
    R.last = t;
    var floorTs = R.queue.length ? R.queue[0].ts : R.floor;
    if (t < floorTs || key > R.next || modeChanged)
    {
        R.next = key;
        R.flushed = false;
        R.eos = false;
        for (var q = 0; q < R.queue.length; ++q)
        {
            R.recycle(R.queue[q]);
        }
        R.queue = [];
        // Scrubbing leaves stragglers behind; anything the new decode
        // will not feed goes.
        for (var k in R.store)
        {
            if (k < key || k > key + 256)
            {
                poolOf(R.src).drop(R.store[k]);
                delete R.store[k];
            }
        }
        R.dec.reset();
        R.dec.configure(R.config);
    }
    R.service();
}

// Wait for the next command. Atomics.waitAsync where the browser has
// it; a short poll where it does not.
function watch(R)
{
    var v = views(R.ctrl);
    // Starts at zero rather than the current value: a command can land
    // between the open response and this watch arming, and it must not
    // read as already seen.
    var seen = 0;
    function handle()
    {
        var seq = Atomics.load(v.i32, 0);
        if (seq !== seen)
        {
            seen = seq;
            var command = Atomics.load(v.i32, 1);
            if (1 === command)
            {
                if (R.isAudio)
                {
                    requestAudio(R, seq);
                }
                else
                {
                    request(R, seq);
                }
            }
            else if (2 === command)
            {
                if (R.dec)
                {
                    try { R.dec.close(); } catch (e) {}
                }
                if (R.adec)
                {
                    try { R.adec.close(); } catch (e) {}
                }
                if (R.still)
                {
                    R.still.close();
                }
                delete readers[R.handle];
                return;
            }
        }
        wait();
    }
    // A plain poll: Atomics.waitAsync misses wakes now and then in
    // practice, and a few milliseconds of latency is nothing next to a
    // decode.
    function wait()
    {
        setTimeout(handle, 4);
    }
    wait();
}

onmessage = function(event)
{
    var data = event.data;
    if (data.memory)
    {
        memory = data.memory;
    }
    if (data.url && data.audio)
    {
        var A = {
            handle: data.handle,
            ctrl: data.ctrl,
            url: data.url,
            off: data.off || 0,
            size: data.size || 0,
            isAudio: true,
            src: null,
            frames: null,
            cache: null,
            wav: null,
            head: null,
            timecode: 0,
            adec: null,
            config: null,
            batch: null,
            total: 0,
            rate: 0,
            channels: 0,
            ptr: 0,
            cap: 0,
            error: ''
        };
        readers[data.handle] = A;
        openAudio(A);
    }
    else if (data.url)
    {
        var R = {
            handle: data.handle,
            ctrl: data.ctrl,
            url: data.url,
            off: data.off || 0,
            size: data.size || 0,
            src: null,
            still: null,
            timecode: 0,
            need: 0,
            streak: 0,
            last: -1,
            samples: [],
            store: {},
            pending: {},
            queue: [],
            pool: [],
            next: 0,
            dec: null,
            config: null,
            flushed: false,
            eos: false,
            floor: -1,
            frameDur: 42000,
            w: 0,
            h: 0,
            dur: 0,
            target: -1,
            seq: 0,
            ptr: 0,
            cap: 0,
            mode: 0,
            error: ''
        };
        readers[data.handle] = R;
        open(R);
    }
};
