---
layout: default
title: Video Resources and Playback
document_id: video-guide
locale: en
permalink: /Docs/en/how-to/content/video.html
---

# Video Resources and Playback

> Engine-owned documentation. This guide describes the revision-pinned
> Ogg/Theora decoder and presentation primitives in `cvet/fonline`. A game owns
> its cinematic catalog, triggers, recipients, skip policy, subtitles,
> localization, save-state consequences, mastering, provenance, and visible
> acceptance tests.

Use the generated [video reference](../../reference/video/index.md) for stable
contract IDs, checked source anchors, and machine-readable values.

## Contract status

The stock video path is **experimental**. It is useful for controlled project
integration, but it is not yet a versioned production media subsystem:

- only Ogg carrying Theora video is recognized by the implementation;
- the complete compressed resource is loaded into memory before decoding;
- decoding and YCbCr-to-RGBA conversion run on the client CPU;
- the Ogg container's audio is not decoded;
- there is no focused native video decoder, rendering, or loop fixture;
  `Test_VideoClip.cpp` checks only the rejection of malformed Ogg input;
- there is no built-in fullscreen player, subtitle, accessibility, aspect-fit,
  streaming, or cinematic-state layer.

Pin the exact Engine revision and re-run visible acceptance tests whenever the
decoder, rendering, or resource path changes.

## Source map

- `Source/Client/VideoClip.*` owns Ogg packet ingestion, Theora setup, frame
  timing, pixel conversion, stop/pause state, and the loop flag.
- `Source/Client/Client.h` declares `VideoPlayback`, the script-owned pair of a
  clip and its texture.
- `Source/Scripting/ClientGlobalScriptMethods.cpp` exports the methods that
  create and draw a playback.
- `Source/Client/SpriteManager.cpp` defines the target-rectangle behavior used
  by video drawing.
- `Source/Common/Settings.inc` declares `.ogv` as a raw-copy extension.
- `Source/Tools/RawCopyBaker.*` delivers authored bytes without transcoding.
- `BuildTools/cmake/stages/ThirdParty.cmake` links Ogg and Theora into client
  targets.
- `BuildTools/VideoInterface.json` is the checked documentation contract.

## Delivering video

There is no video baker. The default `Baking.RawCopyFileExtensions` contains
`ogv`; an embedding project must also put `RawCopy` in the client-visible
resource pack that owns the files. Prefer a dedicated, client-only video pack
so server and mapper payload decisions stay explicit.

Playback uses an exact resource path:

```angelscript
VideoPlayback video = Game.CreateVideoPlayback("Video/Terminal.ogv", false);
```

Include the `.ogv` suffix. There is no default extension, normalized video-stem
index, language fallback, or filesystem search. Path spelling and case must
match the delivered resource on case-sensitive targets.

The presence of `ogv` in `Baking.RawCopyFileExtensions` only permits copying. It
does not select a resource pack, prove that the client received the file, or
validate its container and codec.

## Authoring requirements

Author an Ogg resource with a valid Theora stream. The decoder requires valid
picture dimensions, frame-rate numerator and denominator, setup headers, and
one of these Theora pixel formats:

- `TH_PF_420`;
- `TH_PF_422`;
- `TH_PF_444`.

The Engine does not invoke an authoring tool. A conventional starting point for
a silent asset is:

```powershell
ffmpeg -i input.mov -an -c:v libtheora output.ogv
```

Treat that command as an authoring example, not a compatibility proof. Inspect
the produced stream, bake its exact bytes, and run it in every supported client.
Choose dimensions and frame rate from measured platform budgets. Avoid assuming
that another codec in an Ogg container will work.

Keep the file to at most ten logical streams. The decoder has a fixed table of
ten stream states and rejects a further beginning-of-stream page; while headers
are read, that rejection fails the clip with `Decode header packet failed`.

The video path does not decode audio from the container. Export sound
separately in a format accepted by [Audio Resources and Playback](audio.md) and
start it from the script that starts the clip. The Engine does not provide
sample-accurate synchronization, alternate tracks, dialogue ducking, or language
selection.

## Memory and performance

`Resources.ReadFile(...).GetData()` moves the complete compressed file into
`VideoClip`. The implementation does not stream from disk, package storage, or
the network. Each active playback also owns:

- a CPU buffer of one opaque RGBA frame;
- an Ogg/Theora decoder state;
- a GPU texture matching the encoded picture dimensions.

Budget at least `compressed file size + width * height * 4` CPU bytes plus the
GPU texture and decoder overhead for every simultaneous playback. Each
`VideoPlayback` retains its own copy and texture. Do not preload many long clips
by creating dormant objects.

Ogg input is fed to the parser in 1024-byte portions from the resident buffer.
That implementation detail is not resource streaming. Frame selection uses a
monotonic clock and the encoded frame-rate ratio; when presentation falls
behind, one draw call may decode multiple packets before uploading a frame.
Profile CPU conversion and texture upload on the weakest supported target.

## Fullscreen playback

The Engine has no fullscreen player. A project draws its own playback over the
whole screen and owns the queue, the skip input, and the sound:

```angelscript
VideoPlayback? Cinematic = null;

[[ModuleInit]]
void InitCinematic()
{
    Game.OnRenderIface.Subscribe(DrawCinematic, EventPriority::Low);
    Game.OnKeyDown.Subscribe(SkipCinematic);
}

void PlayCinematic(string videoName)
{
    Cinematic = Game.CreateVideoPlayback(videoName, false);
}

[[Event]]
void DrawCinematic()
{
    VideoPlayback? clip = Cinematic;

    if (clip == null) {
        return;
    }

    Game.DrawVideoPlayback(clip, ipos(0, 0), ScreenSize);

    if (clip.Stopped) {
        Cinematic = null;
    }
}

[[Event]]
void SkipCinematic(KeyCode key, string text)
{
    if (key == KeyCode::Escape) {
        Cinematic = null;
    }
}
```

- `EventPriority::Low` draws the frame after the ordinary interface handlers.
  `Lowest` runs later still and accepts one handler per event.
- There is no stop call. Release the object to end the playback: assign `null`
  in AngelScript, call `Dispose()` in Managed C#.
- Create the next clip of a queue only when the current one reports `Stopped`.
  Its clock starts at creation, and from then on it holds its file, decoder, and
  texture.
- The clip neither starts nor stops music. Use `Game.PlayMusic(path, repeatTime)`,
  where an empty path stops the current track, and restore the previous music in
  project code.
- The frame is stretched to the rectangle. To keep the aspect ratio, fill the
  screen first and pass a fitted rectangle.

## Embedded playback

Create a script-owned instance with:

```angelscript
VideoPlayback video = Game.CreateVideoPlayback("Video/Terminal.ogv", false);
```

A missing resource throws `Video file not found`. The returned ref-counted object
owns independent decoder state and a texture.

Draw it only during `Game.OnRenderIface`:

```angelscript
void RenderTerminalVideo()
{
    Game.DrawVideoPlayback(video, ipos(120, 80), isize(640, 360));
}
```

The exact event subscription syntax belongs to the embedding script module.
The target width and height must be positive. A non-positive size skips frame
decode, upload, and drawing, so a hidden instance does not advance through this
API.

The Engine draws exactly the requested rectangle and does not preserve aspect
ratio. Compute fit, crop, bars, safe area, and responsive layout in project UI
code. Passing null or an instance whose resources were released is a no-op.

`VideoPlayback.Stopped` becomes true only when a subsequent
`Game.DrawVideoPlayback` call observes the stopped clip, clears its resources,
and updates the field. Continue drawing or polling through a controller until
that cleanup transition has occurred.

## Looping

`Game.CreateVideoPlayback(path, true)` exposes the `VideoClip` loop flag. At
end-of-stream, the current source calls `Stop()` followed by `Resume()`, but
there is no focused fixture proving decoder rewind, packet-state reset, frame
counter reset, or uninterrupted multi-cycle output.

Treat looping as experimental even within this experimental subsystem. Do not
promise a production ambient loop until a visible test has completed several
cycles for the exact asset and every claimed platform. Prefer an explicit
project fallback when continuity matters.

## Diagnostics

Construction and frame decode can report failures such as:

- packet seek or Theora header decode failure;
- missing setup data or decoder allocation failure;
- malformed encoded frame data;
- color-buffer output failure;
- unsupported Theora pixel format.

Inspect the client log around the first attempted frame. When it reports
`Video file not found`, inspect the baked client resources. A successful
constructor still does not prove sustained rendering, correct aspect,
synchronized audio, cleanup, or loop continuity.

## Validation workflow

Run the source-backed documentation checks:

```powershell
python BuildTools\docs_video.py --check
python -m unittest BuildTools.tests.test_docs_video
python BuildTools\docs_validate.py
```

Then validate each representative asset in a visible client:

1. Bake and confirm the exact client resource path and byte identity.
2. Show the first frame and sustained motion at the intended resolution.
3. Reach natural completion and verify resource cleanup.
4. Exercise every input of the project's skip policy.
5. Exercise the project's replacement and queue rules and a deliberately missing
   path.
6. Verify target resize, aspect policy, safe area, overlays, and captions.
7. Verify that the project starts, stops, and restores music with acceptable
   drift.
8. Profile memory, CPU decode/conversion, frame pacing, and texture upload.
9. For looped playback, observe several complete cycles.
10. Repeat on every native, web, Android, and mapper target the project claims.

Apart from the malformed-input checks in `Test_VideoClip.cpp`, there is no
focused native video fixture. Source-backed checks keep
the documentation honest; they do not replace player-visible evidence.

## Project boundary

The Engine owns:

- exact-path client resource loading;
- Ogg/Theora packet and frame decoding;
- CPU RGBA conversion and texture upload;
- script-owned playback creation and rectangular interface drawing.

An embedding game owns:

- a video resource pack and asset catalog;
- cinematic triggers, recipients, authority, and replay rules;
- the fullscreen player, skip/queue policy, and save-state consequences;
- subtitles, localization, accessibility, aspect, safe area, and overlays;
- music/voice strategy and restoration;
- source assets, licenses, attribution, and provenance;
- file, memory, CPU, GPU, package, and download budgets;
- visible acceptance tests and platform support claims.

Project documentation may link here for Engine mechanics. It must document its
own integration rather than treating another game's scripts or assets as an
Engine contract.

## Maintenance

When video behavior changes:

1. update `BuildTools/VideoInterface.json` and its source anchors;
2. run `python BuildTools/docs_video.py --write`;
3. update this guide when authoring or operational meaning changed;
4. add or update focused native tests when the decoder becomes testable;
5. run the documentation contract diff and disposition workflow;
6. require embedding projects to repeat visible acceptance for affected assets
   and targets.

The generated reference is machine-checkable evidence for the current revision,
not a substitute for a compatibility policy or production media tests.
