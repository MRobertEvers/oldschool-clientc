/*
 * WebAudio backend (Emscripten).
 *
 * Compiled only for __EMSCRIPTEN__ and selected by the current PLATFORM=web
 * lane. The browser-specific constraints below are registered centrally in
 * docs/platform_quirks.md.
 *
 * What the browser forces on the design:
 *
 *   - **The game cannot own the clock.** Playback is scheduled by the browser's
 *     AudioContext. A command queue drained once per frame fits that; a
 *     callback mixer the game drives would not.
 *   - **Audio may not start before a user gesture.** Every major browser
 *     suspends a fresh AudioContext until a click or key. So Init cannot fail
 *     just because the context is suspended: it reports success, resumes on the
 *     first gesture, and blocks rendered before then are dropped -- counted,
 *     not queued, because audio that arrives seconds late is worse than audio
 *     that never played.
 *   - **Buffers must be copied, not referenced.** The heap moves under
 *     WebAssembly memory growth, so each mixed block is copied into a JS-side
 *     AudioBuffer at schedule time.
 *
 * The mix itself is `ToriRS_Mixer`, the same one the native backend runs, so
 * voices, loops, fades and bus volumes behave identically in a browser and out
 * of one. What is left here is scheduling: keep a playhead ahead of the
 * context's clock and queue AudioBuffers at it.
 *
 * ## Why the schedule is refilled in a loop, and how deep
 *
 * This is the only backend whose device is fed from the frame loop rather than
 * from a device callback, so the frame rate is the only thing keeping the
 * schedule alive. That makes two numbers load-bearing:
 *
 *   - **How much is queued per Update.** One block per frame caps playback at
 *     one block of audio per frame, so a block that is one 50Hz tick long
 *     breaks even at exactly 50fps and starves below it -- the schedule drains
 *     a little further every frame until the playhead falls behind the context
 *     clock and the listener hears a gap, every frame, for as long as the frame
 *     rate stays down. So Update refills to the lead however many blocks that
 *     takes, which is what platform_audio.h has always said a backend does.
 *   - **How far ahead the lead sits.** The schedule has to survive the gap
 *     between two Updates, so a fixed lead is only ever right for one frame
 *     rate. The lead tracks a decaying peak of the measured Update interval:
 *     it sits at the floor while frames are quick, and deepens when they are
 *     not. It is clamped at both ends -- below, so a quick frame cannot drive
 *     latency to nothing; above, because past WASM_AUDIO_LEAD_MAX the delay
 *     before a click is heard is worse than the gap the depth would prevent.
 *
 * ## Why the playhead is whole frames
 *
 * The blocks are separate AudioBufferSourceNodes laid end to end, so the
 * listener hears one continuous signal only if every block starts on the
 * exact frame the previous one ended. A start between two frames is honoured
 * by the browser (sub-sample accurate start): the block's edges are
 * interpolated against silence, and every seam becomes a click -- fifty a
 * second, about as loud as the audio on bright content (-26 dB error/signal
 * against one continuous buffer, peak error 0.64 on a 0.6 signal). The old
 * playhead was `currentTime + 0.01` seconds, 220.5 frames at 22050 Hz, so
 * every block sat half a frame off the grid: that was the "scratchy" web
 * audio. So the playhead is an integer frame count at the context's rate, and
 * when a browser does not give the context the mixer's rate, push() resamples
 * into it with its state carried across blocks -- an AudioBuffer at the
 * mixer's rate would be resampled per block, edges against nothing, which is
 * the same click (-30 dB). Both paths now match one continuous buffer to
 * float precision (WEB-AUDIO-003).
 *
 * ## Why music runs a second ahead of everything else
 *
 * A main-thread stall longer than the lead is a gap however the refill is
 * written: nothing runs to refill it. The page's black box saw stalls of 580
 * to 730 ms on real sessions, past even WASM_AUDIO_LEAD_MAX. A deeper lead for
 * everything would make every click land that much later, so the schedule is
 * two layers over the one mixer (ToriRS_Mixer_RenderBuses):
 *
 *   - **near**: effects and area sounds, at the lead above. A sound the game
 *     starts is heard within a frame or two.
 *   - **bed**: the music bus, kept WASM_AUDIO_BED_LEAD ahead. During a stall
 *     the music plays on from what is already scheduled. Nothing new can start
 *     during a stall anyway -- the game is not ticking -- so what a stall
 *     costs is now only the tails of effects already playing.
 *
 * The bed's depth is latency for whatever changes the music, and three things
 * keep that from being heard:
 *
 *   - **The music volume is a gain node, not a mixer bus volume.** The mixer
 *     runs the music bus at unity and BUS_VOLUME for it moves the bed layer's
 *     GainNode instead, so the slider and mute act at once rather than a
 *     second later.
 *   - **A new song cuts the bed back to the near playhead.** When a VOICE_START
 *     leaves its voice the only thing on the music bus, or a command leaves
 *     nothing there, everything the bed scheduled past the near playhead was
 *     the old song's -- so it is stopped there, and the bed renders on from
 *     that point. A jingle starts when a sound started on the same tick would.
 *   - **A cut never lands inside a fade-out.** A fade (VOICE_UPDATE to 0, or
 *     VOICE_STOP, with fade_ms) is applied where the bed's render has got to,
 *     a second ahead, so the cut is held until that fade has played out.
 *     Otherwise a song switch with a fade shorter than the bed would be heard
 *     as a hard cut at full volume.
 *
 * What remains: a fade begins up to a bed lead late, and a Swap reads the
 * outgoing track's position a bed lead ahead of what was heard.
 *
 * ## When a layer does run dry
 *
 * A schedule that ends with nothing behind it used to stop mid-waveform -- a
 * click -- and restart mid-waveform -- another. Each layer now keeps a 5 ms
 * decay tail queued after its last block (replaced on every Update, so it only
 * plays if the next Update is late), and a restart after an underrun fades its
 * first 5 ms in. A gap is heard as a dip, not as two clicks. Each underrun is
 * also reported to the page's black box (`audio_underrun`, rate-limited) so
 * the field shows how often this still happens.
 */

#if defined(__EMSCRIPTEN__)

#include "telemetry/telemetry.h"
#include "platform/platform_audio.h"
#include "platform/platform_web_telemetry.h"
#include "audio/torirs_mixer.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** Frames per scheduled block: one 50Hz tick. */
#define WASM_AUDIO_BLOCK_FRAMES (TORIRS_AUDIO_SAMPLE_RATE / 50)
/** Shallowest the schedule is allowed to sit, in seconds. */
#define WASM_AUDIO_LEAD_MIN 0.08
/** Deepest the schedule is allowed to sit, in seconds. */
#define WASM_AUDIO_LEAD_MAX 0.50
/** Update intervals the lead covers, over and above the block being queued. */
#define WASM_AUDIO_LEAD_INTERVALS 2.0
/** Per-Update decay of the interval peak: ~2s to halve at 60fps, so one slow
 *  frame deepens the schedule and a recovered frame rate walks it back. */
#define WASM_AUDIO_PEAK_DECAY 0.995
/** Safety valve on one Update's refill. Above the deepest lead, so it only
 *  binds if the loop ever fails to make progress. */
#define WASM_AUDIO_MAX_BLOCKS_PER_UPDATE 64

/** The two schedules over the one mixer. */
enum
{
    WASM_AUDIO_LAYER_NEAR = 0,
    WASM_AUDIO_LAYER_BED = 1,
    WASM_AUDIO_LAYER_COUNT
};
/** The bus the bed layer carries. One bus, so the bed's GainNode can stand in
 *  for that bus's volume. */
#define WASM_AUDIO_BED_BUS TORIRS_AUDIO_BUS_MUSIC
#define WASM_AUDIO_BED_MASK TORIRS_AUDIO_BUS_BIT(WASM_AUDIO_BED_BUS)
#define WASM_AUDIO_NEAR_MASK (TORIRS_AUDIO_BUS_ALL & ~WASM_AUDIO_BED_MASK)
/** How far ahead the bed sits, in seconds. Past the longest stalls the page's
 *  black box has recorded (730 ms). */
#define WASM_AUDIO_BED_LEAD 1.0
/** Bed blocks rendered per Update beyond what the near lead needs, so filling
 *  the bed after a cut or at startup is spread over frames rather than one
 *  second of synthesis landing on a single frame. 4 blocks is 80 ms of music
 *  per Update: a full bed in a quarter second at 60fps. */
#define WASM_AUDIO_BED_REFILL_BLOCKS 4
/** `audio_underrun` events sent to the black box per session, at most. */
#define WASM_AUDIO_UNDERRUN_REPORTS_MAX 32

EM_JS(int, torirs_audio_js_init, (int sample_rate, int layer_count), {
    if( !Module.torirsAudio )
        Module.torirsAudio = {};
    var state = Module.torirsAudio;
    if( state.context )
        return 1;
    var Ctor = window.AudioContext || window.webkitAudioContext;
    if( !Ctor )
        return 0;
    // Ask for the mixer's rate so the browser's own (good) resampler does the
    // one conversion to the device, at the output. A browser that refuses the
    // rate gets a context at its own, and push() resamples into it.
    try
    {
        state.context = new Ctor({ sampleRate: sample_rate });
    }
    catch( e )
    {
        state.context = new Ctor();
    }
    var context = state.context;
    state.gain = context.createGain();
    state.gain.gain.value = 1.0;
    state.gain.connect(context.destination);
    state.dropped = 0;
    state.layers = [];
    for( var i = 0; i < layer_count; i++ )
    {
        var layerGain = context.createGain();
        layerGain.gain.value = 1.0;
        layerGain.connect(state.gain);
        state.layers.push({
            gain : layerGain,
            // The schedule's end, in whole frames of the CONTEXT's rate. Never
            // a time in seconds: see push().
            playFrame : 0,
            // Resampler carry-over, used only when the context is not at the
            // mixer's rate: the last source frame of the previous block, and
            // where the next output frame sits past it, in source frames.
            carryL : 0,
            carryR : 0,
            phase : 1,
            // The last frame scheduled, for the decay tail.
            lastL : 0,
            lastR : 0,
            started : 0,
            underruns : 0,
            lastGapMs : 0,
            // What is scheduled and not yet played, oldest first, so a cut
            // can stop it: { node, start, end } in context frames.
            nodes : [],
            tail : null,
            // A cut may not land before this frame: a fade-out is playing up
            // to it.
            holdUntil : 0
        });
    }

    // One render quantum: a start inside it may already have been rendered.
    var QUANTUM = 128;
    var fadeFrames = function() { return Math.ceil(0.005 * context.sampleRate); };
    var padFrames = function() { return Math.ceil(0.01 * context.sampleRate); };
    var nowFrame = function() { return Math.round(context.currentTime * context.sampleRate); };
    var stopTail = function(layer) {
        if( !layer.tail )
            return;
        try { layer.tail.stop(); } catch( e ) {}
        layer.tail = null;
    };

    // Schedule one interleaved stereo int16 block on a layer. 1 if queued.
    state.push = function(index, ptr, frames, sampleRate) {
        var layer = state.layers[index];
        if( context.state !== 'running' )
        {
            state.dropped += frames;
            return 0;
        }
        var ctxRate = context.sampleRate;
        var now = nowFrame();
        // Blocks are about to follow the tail's start: it must never play.
        stopTail(layer);
        while( layer.nodes.length && layer.nodes[0].end <= now )
            layer.nodes.shift();
        // Restart only when the schedule has run dry, or is about to: less
        // than one render quantum left means the next start would land in a
        // quantum the browser has already rendered. Counted as an underrun --
        // either way the listener hears a gap. A schedule that merely runs
        // short is appended to where it ends, never moved: moving it is a gap.
        var fadeIn = 0;
        if( layer.playFrame < now + QUANTUM )
        {
            if( layer.started )
            {
                layer.underruns++;
                layer.lastGapMs = Math.max(0, now - layer.playFrame) * 1000 / ctxRate;
                fadeIn = fadeFrames();
            }
            layer.playFrame = now + padFrames();
            // Phase 1 is the block's own first frame: a fresh schedule starts
            // on the audio, not interpolated in from a carried silence.
            layer.phase = 1;
            layer.carryL = 0;
            layer.carryR = 0;
        }
        var base = ptr >> 1;
        var buffer;
        var left;
        var right;
        var out = 0;
        if( ctxRate === sampleRate )
        {
            out = frames;
            buffer = context.createBuffer(2, out, ctxRate);
            left = buffer.getChannelData(0);
            right = buffer.getChannelData(1);
            for( var i = 0; i < frames; i++ )
            {
                left[i] = HEAP16[base + i * 2] / 32768;
                right[i] = HEAP16[base + i * 2 + 1] / 32768;
            }
        }
        else
        {
            // The browser refused the mixer's rate. Resample here, linearly,
            // with the position and the last frame carried from block to
            // block: a block resampled on its own interpolates its edges
            // against nothing, which is a click per block. Source position t
            // indexes [carry, block...]: 0 is the carried frame.
            var step = sampleRate / ctxRate;
            var t = layer.phase;
            var cap = Math.ceil(frames / step) + 2;
            var tmpL = new Float32Array(cap);
            var tmpR = new Float32Array(cap);
            while( t < frames && out < cap )
            {
                var k = Math.floor(t);
                var f = t - k;
                var aL = k === 0 ? layer.carryL : HEAP16[base + (k - 1) * 2] / 32768;
                var aR = k === 0 ? layer.carryR : HEAP16[base + (k - 1) * 2 + 1] / 32768;
                var bL = HEAP16[base + k * 2] / 32768;
                var bR = HEAP16[base + k * 2 + 1] / 32768;
                tmpL[out] = aL + (bL - aL) * f;
                tmpR[out] = aR + (bR - aR) * f;
                out++;
                t += step;
            }
            layer.phase = t - frames;
            layer.carryL = HEAP16[base + (frames - 1) * 2] / 32768;
            layer.carryR = HEAP16[base + (frames - 1) * 2 + 1] / 32768;
            if( out === 0 )
                return 1;
            buffer = context.createBuffer(2, out, ctxRate);
            left = buffer.getChannelData(0);
            right = buffer.getChannelData(1);
            left.set(tmpL.subarray(0, out));
            right.set(tmpR.subarray(0, out));
        }
        // After a gap, come back in over a few ms instead of mid-waveform.
        for( var j = 0; j < fadeIn && j < out; j++ )
        {
            var g = j / fadeIn;
            left[j] *= g;
            right[j] *= g;
        }
        var source = context.createBufferSource();
        source.buffer = buffer;
        source.connect(layer.gain);
        // Whole frames only. A start between two frames is interpolated by
        // the browser (sub-sample accurate start), so the block's first and
        // last frames are blended against silence -- the seam between every
        // pair of blocks became a click, fifty a second.
        source.start(layer.playFrame / ctxRate);
        layer.nodes.push({ node : source, start : layer.playFrame, end : layer.playFrame + out });
        layer.playFrame += out;
        layer.lastL = left[out - 1];
        layer.lastR = right[out - 1];
        layer.started = 1;
        return 1;
    };

    // Queue a short decay from the last frame to silence right after the
    // schedule's end. The next push stops it before it can start; it plays
    // only if the main thread is too late to refill, and then the schedule
    // ends in a 5 ms dip instead of a step.
    state.seal = function(index) {
        var layer = state.layers[index];
        stopTail(layer);
        if( !layer.started || context.state !== 'running' )
            return;
        if( layer.lastL === 0 && layer.lastR === 0 )
            return;
        var n = fadeFrames();
        var buffer = context.createBuffer(2, n, context.sampleRate);
        var left = buffer.getChannelData(0);
        var right = buffer.getChannelData(1);
        for( var i = 0; i < n; i++ )
        {
            var g = 1 - (i + 1) / n;
            left[i] = layer.lastL * g;
            right[i] = layer.lastR * g;
        }
        var source = context.createBufferSource();
        source.buffer = buffer;
        source.connect(layer.gain);
        source.start(layer.playFrame / context.sampleRate);
        layer.tail = source;
    };

    // Stop everything `index` scheduled past `toIndex`'s playhead (or past a
    // held fade-out, whichever is later), and continue the layer from there.
    // 1 if anything was cut.
    state.truncate = function(index, toIndex) {
        var layer = state.layers[index];
        var ctxRate = context.sampleRate;
        var cut = Math.max(
            state.layers[toIndex].playFrame, nowFrame() + QUANTUM + padFrames(), layer.holdUntil);
        if( cut >= layer.playFrame )
            return 0;
        stopTail(layer);
        var kept = [];
        for( var i = 0; i < layer.nodes.length; i++ )
        {
            var entry = layer.nodes[i];
            if( entry.end <= cut )
            {
                kept.push(entry);
                continue;
            }
            // A stop before its start means the block never plays.
            try { entry.node.stop(cut / ctxRate); } catch( e ) {}
            if( entry.start < cut )
            {
                entry.end = cut;
                kept.push(entry);
            }
        }
        layer.nodes = kept;
        layer.playFrame = cut;
        layer.phase = 1;
        layer.carryL = 0;
        layer.carryR = 0;
        layer.lastL = 0;
        layer.lastR = 0;
        return 1;
    };

    // A fade of `ms` starts where the layer's render has got to: no cut
    // before it has played out.
    state.hold = function(index, ms) {
        var layer = state.layers[index];
        var until = layer.playFrame + Math.ceil(ms * context.sampleRate / 1000);
        if( until > layer.holdUntil )
            layer.holdUntil = until;
    };

    state.layerGain = function(index, value) {
        var param = state.layers[index].gain.gain;
        param.cancelScheduledValues(context.currentTime);
        param.setTargetAtTime(value, context.currentTime, 0.01);
    };

    // Seconds of audio scheduled on a layer but not yet played.
    state.scheduled = function(index) {
        var ahead = state.layers[index].playFrame / context.sampleRate - context.currentTime;
        return ahead > 0 ? ahead : 0;
    };

    // A suspended context cannot play; resume on the first gesture the page
    // sees. iOS Safari honours touchend and not always click, so register
    // every gesture event; resume() on a running context is a no-op.
    var resume = function() {
        if( context.state === 'suspended' )
            context.resume();
    };
    ['click', 'keydown', 'touchend', 'pointerdown'].forEach(function(name) {
        window.addEventListener(name, resume, { once : false, passive : true });
    });
    return 1;
});

EM_JS(int, torirs_audio_js_push, (int layer, int ptr, int frames, int sample_rate), {
    var state = Module.torirsAudio;
    if( !state || !state.context )
        return 0;
    return state.push(layer, ptr, frames, sample_rate);
});

EM_JS(void, torirs_audio_js_seal, (int layer), {
    var state = Module.torirsAudio;
    if( state && state.context )
        state.seal(layer);
});

EM_JS(int, torirs_audio_js_truncate, (int layer, int to_layer), {
    var state = Module.torirsAudio;
    if( !state || !state.context )
        return 0;
    return state.truncate(layer, to_layer);
});

EM_JS(void, torirs_audio_js_hold, (int layer, int ms), {
    var state = Module.torirsAudio;
    if( state && state.context )
        state.hold(layer, ms);
});

EM_JS(void, torirs_audio_js_layer_gain, (int layer, double value), {
    var state = Module.torirsAudio;
    if( state && state.context )
        state.layerGain(layer, value);
});

EM_JS(double, torirs_audio_js_scheduled, (int layer), {
    var state = Module.torirsAudio;
    if( !state || !state.context )
        return 0;
    return state.scheduled(layer);
});

EM_JS(int, torirs_audio_js_dropped, (), {
    var state = Module.torirsAudio;
    return state ? (state.dropped | 0) : 0;
});

EM_JS(int, torirs_audio_js_underruns, (int layer), {
    var state = Module.torirsAudio;
    return state && state.layers ? (state.layers[layer].underruns | 0) : 0;
});

EM_JS(double, torirs_audio_js_last_gap_ms, (int layer), {
    var state = Module.torirsAudio;
    return state && state.layers ? state.layers[layer].lastGapMs : 0;
});

struct PlatformAudio
{
    int sample_rate;
    bool device_open;
    struct ToriRS_Mixer mixer;
    int16_t block[WASM_AUDIO_BLOCK_FRAMES * TORIRS_AUDIO_CHANNELS];
    int commands;
    int frames_played;

    /* The music bus volume the game asked for. The mixer runs that bus at
     * unity; this is applied by the bed layer's GainNode, at once. */
    int bed_bus_volume;
    /* A command left the bed's content ended or replaced: cut the bed back to
     * the near playhead on the next Update. */
    bool bed_cut_pending;
    int bed_cuts;

    /* Underruns already reported to the black box, per layer. */
    int underruns_seen[WASM_AUDIO_LAYER_COUNT];
    int underrun_reports;

    /* Scheduling diagnostics, and the interval the lead is derived from. */
    int updates;
    double last_update_ms;
    double interval_peak_s;
    double update_interval_min_ms;
    double update_interval_max_ms;
    double update_interval_sum_ms;
    int queue_min_frames;
    int queue_max_frames;
    int queue_current_frames;
    double queue_sum_frames;
    int queue_samples;
};

struct PlatformAudio*
PlatformAudio_New(void)
{
    struct PlatformAudio* audio = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*audio));
    audio->sample_rate = TORIRS_AUDIO_SAMPLE_RATE;
    audio->bed_bus_volume = TORIRS_AUDIO_VOLUME_MAX;
    ToriRS_Mixer_Init(&audio->mixer, audio->sample_rate);
    return audio;
}

bool
PlatformAudio_Init(
    struct PlatformAudio* audio,
    int sample_rate)
{
    assert(audio);
    audio->sample_rate = sample_rate > 0 ? sample_rate : TORIRS_AUDIO_SAMPLE_RATE;
    ToriRS_Mixer_Init(&audio->mixer, audio->sample_rate);
    audio->device_open =
        torirs_audio_js_init(audio->sample_rate, WASM_AUDIO_LAYER_COUNT) != 0;
    return audio->device_open;
}

void
PlatformAudio_Free(struct PlatformAudio* audio)
{
    if( !audio )
        return;
    ToriRS_Mixer_Free(&audio->mixer);
    ToriMem_Free(ToriMem_Audio(), audio);
}

/**
 * Apply a BUS_VOLUME for the bed's bus: the GainNode takes the volume, the
 * mixer keeps the bus at unity. The bed is a second ahead of the device, so a
 * mixer-side volume would be heard a second late.
 */
static void
wasm_audio_bed_volume(
    struct PlatformAudio* audio,
    const struct ToriRS_AudioCommand* command)
{
    struct ToriRS_AudioCommand unity = *command;
    int volume = command->volume;

    assert(audio);
    if( volume < 0 )
        volume = 0;
    if( volume > TORIRS_AUDIO_VOLUME_MAX )
        volume = TORIRS_AUDIO_VOLUME_MAX;
    audio->bed_bus_volume = volume;
    torirs_audio_js_layer_gain(
        WASM_AUDIO_LAYER_BED, (double)volume / (double)TORIRS_AUDIO_VOLUME_MAX);
    unity.volume = TORIRS_AUDIO_VOLUME_MAX;
    ToriRS_Mixer_Apply(&audio->mixer, &unity);
}

void
PlatformAudio_Submit(
    struct PlatformAudio* audio,
    const struct ToriRS_AudioCommand* command)
{
    int bed_before;
    int bed_after;

    assert(audio);
    assert(command);
    audio->commands++;

    if( command->kind == TORIRS_AUDIO_CMD_BUS_VOLUME && command->target_bus == WASM_AUDIO_BED_BUS )
    {
        wasm_audio_bed_volume(audio, command);
        return;
    }

    /* A fade-out on the bed starts where the bed's render has got to, a second
     * ahead of the device: hold any cut until it has played out. Only a fade
     * DOWN to silence -- a new song's fade-in comes in on the same tick as its
     * start, and holding for it would keep the old song's second of audio. */
    if( (command->kind == TORIRS_AUDIO_CMD_VOICE_STOP ||
         (command->kind == TORIRS_AUDIO_CMD_VOICE_UPDATE && command->volume == 0)) &&
        command->fade_ms > 0 &&
        ToriRS_Mixer_VoiceBus(&audio->mixer, command->voice_id) == WASM_AUDIO_BED_BUS )
        torirs_audio_js_hold(WASM_AUDIO_LAYER_BED, command->fade_ms);

    bed_before = ToriRS_Mixer_LiveOnBuses(&audio->mixer, WASM_AUDIO_BED_MASK, -1);
    ToriRS_Mixer_Apply(&audio->mixer, command);

    /*
     * Cut the bed back when what it rendered ahead is no longer wanted: a new
     * voice is now the only thing on the bed bus (a song or jingle starting),
     * or the command left nothing there (a stop without fade, an unload, a
     * stop-all). Anything still sounding from before -- a fade-out in
     * progress -- would jump forward by the cut, so then the bed is left alone
     * and the change is simply heard a bed lead late.
     */
    if( command->kind == TORIRS_AUDIO_CMD_VOICE_START )
    {
        if( command->bus == WASM_AUDIO_BED_BUS && command->voice_id >= 0 &&
            ToriRS_Mixer_LiveOnBuses(&audio->mixer, WASM_AUDIO_BED_MASK, command->voice_id) == 0 )
            audio->bed_cut_pending = true;
        return;
    }
    bed_after = ToriRS_Mixer_LiveOnBuses(&audio->mixer, WASM_AUDIO_BED_MASK, -1);
    if( bed_before > 0 && bed_after == 0 )
        audio->bed_cut_pending = true;
}

void
PlatformAudio_SubmitAll(
    struct PlatformAudio* audio,
    const struct ToriRS_AudioCommand* commands,
    int count)
{
    assert(audio);
    assert(commands);
    for( int i = 0; i < count; i++ )
        PlatformAudio_Submit(audio, &commands[i]);
}

/**
 * How deep the schedule should sit right now, in seconds.
 *
 * Deep enough to survive the Update intervals this run has actually been
 * seeing, clamped so neither a fast run nor a one-off stall can push the
 * latency somewhere useless.
 */
static double
wasm_audio_target_lead(const struct PlatformAudio* audio, double block_seconds)
{
    double lead;

    assert(audio);
    lead = audio->interval_peak_s * WASM_AUDIO_LEAD_INTERVALS + block_seconds;
    if( lead < WASM_AUDIO_LEAD_MIN )
        lead = WASM_AUDIO_LEAD_MIN;
    if( lead > WASM_AUDIO_LEAD_MAX )
        lead = WASM_AUDIO_LEAD_MAX;
    return lead;
}

/** Fold this Update's arrival into the interval peak and the interval stats. */
static void
wasm_audio_note_interval(struct PlatformAudio* audio, double now_ms)
{
    assert(audio);
    if( audio->updates > 0 )
    {
        double interval_ms = now_ms - audio->last_update_ms;

        if( interval_ms < 0.0 )
            interval_ms = 0.0;
        if( audio->updates == 1 || interval_ms < audio->update_interval_min_ms )
            audio->update_interval_min_ms = interval_ms;
        if( interval_ms > audio->update_interval_max_ms )
            audio->update_interval_max_ms = interval_ms;
        audio->update_interval_sum_ms += interval_ms;

        audio->interval_peak_s *= WASM_AUDIO_PEAK_DECAY;
        if( interval_ms / 1000.0 > audio->interval_peak_s )
            audio->interval_peak_s = interval_ms / 1000.0;
    }
    audio->last_update_ms = now_ms;
    audio->updates++;
}

/** Record how much was queued when this Update found the schedule. */
static void
wasm_audio_note_queue(struct PlatformAudio* audio, double scheduled_seconds)
{
    int frames;

    assert(audio);
    frames = (int)(scheduled_seconds * audio->sample_rate);
    if( audio->queue_samples == 0 || frames < audio->queue_min_frames )
        audio->queue_min_frames = frames;
    if( frames > audio->queue_max_frames )
        audio->queue_max_frames = frames;
    audio->queue_current_frames = frames;
    audio->queue_sum_frames += frames;
    audio->queue_samples++;
}

/**
 * Render one layer's buses into the schedule until it sits `lead` deep.
 *
 * Past `must` seconds the refill stops after `extra_max` more blocks, so a
 * deep target is reached over several Updates rather than in one.
 *
 * A failed push means the context is not running -- no gesture yet. One
 * block is still rendered and dropped, so voices and songs age at the same
 * rate they would if they were audible, and the loop stops there rather than
 * rendering the whole lead into nothing every frame.
 */
static void
wasm_audio_fill_layer(
    struct PlatformAudio* audio,
    int layer,
    unsigned bus_mask,
    double scheduled,
    double must,
    double lead,
    int extra_max)
{
    double block_seconds = (double)WASM_AUDIO_BLOCK_FRAMES / audio->sample_rate;
    int blocks = 0;
    int extra = 0;

    assert(audio);
    while( scheduled < lead && blocks < WASM_AUDIO_MAX_BLOCKS_PER_UPDATE )
    {
        if( scheduled >= must )
        {
            if( extra >= extra_max )
                break;
            extra++;
        }
        ToriRS_Mixer_RenderBuses(&audio->mixer, audio->block, WASM_AUDIO_BLOCK_FRAMES, bus_mask);
        if( !torirs_audio_js_push(
                layer, (int)(intptr_t)audio->block, WASM_AUDIO_BLOCK_FRAMES, audio->sample_rate) )
            break;
        if( layer == WASM_AUDIO_LAYER_NEAR )
            audio->frames_played += WASM_AUDIO_BLOCK_FRAMES;
        scheduled += block_seconds;
        blocks++;
    }
    torirs_audio_js_seal(layer);
}

/** Tell the page's black box about each new underrun, a bounded number of
 *  times per session. */
static void
wasm_audio_report_underruns(
    struct PlatformAudio* audio,
    double lead)
{
    static const char* const names[WASM_AUDIO_LAYER_COUNT] = { "near", "bed" };

    assert(audio);
    for( int layer = 0; layer < WASM_AUDIO_LAYER_COUNT; layer++ )
    {
        int underruns = torirs_audio_js_underruns(layer);

        if( underruns == audio->underruns_seen[layer] )
            continue;
        audio->underruns_seen[layer] = underruns;
        if( audio->underrun_reports >= WASM_AUDIO_UNDERRUN_REPORTS_MAX )
            continue;
        audio->underrun_reports++;
        TORI_TELEM_EVENT(WEB_EVENTS, 
            "audio_underrun",
            "{\"layer\":\"%s\",\"gap_ms\":%d,\"total\":%d,\"lead_ms\":%d}",
            names[layer],
            (int)torirs_audio_js_last_gap_ms(layer),
            underruns,
            (int)(lead * 1000.0));
    }
}

void
PlatformAudio_Update(struct PlatformAudio* audio)
{
    double block_seconds;
    double near_scheduled;
    double bed_scheduled;
    double lead;
    double bed_lead;

    assert(audio);
    if( !audio->device_open )
        return;

    wasm_audio_note_interval(audio, emscripten_get_now());

    block_seconds = (double)WASM_AUDIO_BLOCK_FRAMES / audio->sample_rate;
    lead = wasm_audio_target_lead(audio, block_seconds);

    /* Before the near refill: a song started this tick then begins where an
     * effect started this tick does. */
    if( audio->bed_cut_pending )
    {
        audio->bed_cut_pending = false;
        audio->bed_cuts += torirs_audio_js_truncate(WASM_AUDIO_LAYER_BED, WASM_AUDIO_LAYER_NEAR);
    }

    near_scheduled = torirs_audio_js_scheduled(WASM_AUDIO_LAYER_NEAR);
    wasm_audio_note_queue(audio, near_scheduled);
    wasm_audio_fill_layer(
        audio, WASM_AUDIO_LAYER_NEAR, WASM_AUDIO_NEAR_MASK, near_scheduled, lead, lead, 0);

    /* The bed never sits shallower than the near layer -- that much is owed
     * this Update whatever it costs -- and walks out to its own depth a few
     * blocks at a time. */
    bed_lead = WASM_AUDIO_BED_LEAD > lead ? WASM_AUDIO_BED_LEAD : lead;
    bed_scheduled = torirs_audio_js_scheduled(WASM_AUDIO_LAYER_BED);
    wasm_audio_fill_layer(
        audio,
        WASM_AUDIO_LAYER_BED,
        WASM_AUDIO_BED_MASK,
        bed_scheduled,
        lead,
        bed_lead,
        WASM_AUDIO_BED_REFILL_BLOCKS);

    wasm_audio_report_underruns(audio, lead);
}

int
PlatformAudio_BlockFrames(struct PlatformAudio* audio)
{
    return audio ? WASM_AUDIO_BLOCK_FRAMES : 0;
}

struct ToriRS_AudioExclusion
PlatformAudio_Exclusion(struct PlatformAudio* audio)
{
    struct ToriRS_AudioExclusion exclusion;

    /*
     * Nothing to exclude: this backend renders from the frame loop, on the same
     * thread the game mutates from. The zeroed handle's acquire and release are
     * no-ops, so the game locks unconditionally and pays nothing here.
     */
    (void)audio;
    memset(&exclusion, 0, sizeof(exclusion));
    return exclusion;
}

void
PlatformAudio_Feedback(
    struct PlatformAudio* audio,
    struct ToriRS_AudioFeedback* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
    if( !audio )
        return;
    ToriRS_Mixer_Feedback(&audio->mixer, out);
    out->device_open = audio->device_open;
}

struct PlatformAudioStats
PlatformAudio_Stats(struct PlatformAudio* audio)
{
    struct PlatformAudioStats stats;
    struct ToriRS_MixerStats mixer_stats;

    memset(&stats, 0, sizeof(stats));
    assert(audio);
    mixer_stats = ToriRS_Mixer_Stats(&audio->mixer);
    stats.commands = audio->commands;
    stats.assets_live = mixer_stats.assets_live;
    stats.voices_live = mixer_stats.voices_live;
    stats.voices_started = mixer_stats.voices_started;
    stats.voices_stolen = mixer_stats.voices_stolen;
    stats.voices_rejected = mixer_stats.voices_rejected;
    stats.frames_played = audio->frames_played;
    stats.stream_dropped_frames = mixer_stats.stream_dropped_frames + torirs_audio_js_dropped();
    stats.stream_starved_frames = mixer_stats.stream_starved_frames;
    for( int i = 0; i < TORIRS_AUDIO_BUS_COUNT; i++ )
        stats.bus_volume[i] = mixer_stats.bus_volume[i];
    /* The mixer runs the bed's bus at unity; the volume asked for is here. */
    stats.bus_volume[WASM_AUDIO_BED_BUS] = audio->bed_bus_volume;
    stats.device_open = audio->device_open;

    stats.updates = audio->updates;
    /* Either layer running dry is a gap the listener heard. */
    stats.underruns = torirs_audio_js_underruns(WASM_AUDIO_LAYER_NEAR) +
                      torirs_audio_js_underruns(WASM_AUDIO_LAYER_BED);
    stats.queue_min_frames = audio->queue_min_frames;
    stats.queue_max_frames = audio->queue_max_frames;
    stats.queue_current_frames = audio->queue_current_frames;
    if( audio->queue_samples > 0 )
        stats.queue_mean_frames = audio->queue_sum_frames / audio->queue_samples;
    if( audio->updates > 1 )
    {
        stats.update_interval_min_ms = audio->update_interval_min_ms;
        stats.update_interval_max_ms = audio->update_interval_max_ms;
        stats.update_interval_mean_ms =
            audio->update_interval_sum_ms / (audio->updates - 1);
    }
    return stats;
}

int
PlatformAudio_LiveAssetCount(struct PlatformAudio* audio)
{
    return audio ? ToriRS_Mixer_LiveAssetCount(&audio->mixer) : 0;
}

#endif /* __EMSCRIPTEN__ */
