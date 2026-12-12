# Measuring the cutting of a film

A timeline of a project knows its cuts exactly: `timeline_stats` counts them
from the document. A film that has no document — a reference reel someone
points to, an ad to take after, a film delivered from elsewhere — has only its
pictures. `measure_cuts` reads them and gives what an editor would note by
hand, film by film: where it cuts, how, at what pace, and whether the cuts
land on the beat of its music. The reel procedure can then start from a
reference measured rather than watched.

## Asking for it

The film is a media of the project, like a rush: `ingest_media`, then
`measure_cuts` with its `media_id` (MCP; CLI:
`--measure-cuts <project> <media-id>`). Nothing in the project is modified.
The report is cached at `.cutmachine/cuts/<media-id>.json` and answered from
there the next time, until the file changes or the engine writes another
format. Every picture is decoded: count a few seconds per minute of film. In a
server, the tool takes `async: true`.

## What it gives

Each picture of the video stream is decoded at 96 pixels wide, as it is,
never resampled to a frame rate: a duplicated picture would read as a frozen
one. Times come from the stream's own timestamps, so a phone's variable-rate
file gives the instant each picture is shown (`timestamps: "stream"`); a file
whose timestamps do not match its decoded pictures is timed on its counting
grid instead, and says so (`"grid"`).

For each shot, in `shots`:

| Field | What it is |
|---|---|
| `first_frame`, `end_frame` | the shot's pictures, half-open, as decoded |
| `source_frame` | the first picture's frame on the media's source grid: what `read_frame` and a clip's `source_in` name ([Time decisions](decisions-de-temps.md)) |
| `start`, `duration` | exact times, from the first picture |
| `transition` | how the shot is entered; absent on the first shot |
| `still_changes` | frames inside the shot where a still picture gives way to another with no cut: a card or a slide changing over a fixed ground |

A `transition` gives its `kind`, the frames over which the old picture becomes
the new one (`first_frame`, the last picture of the old shot, to `last_frame`,
the first that is wholly the new one; one frame apart for a cut), their
`duration`, and `strength_permille`, the detector's confidence:

| `kind` | The picture passes |
|---|---|
| `cut` | at once |
| `jump` | at once, inside one camera setup: a jump cut |
| `fade` | through a flat colour; `via` is `black` or `white` |
| `dissolve` | each frame a blend of the two pictures |
| `wipe` | region by region; `direction`: `left`, `right`, `up`, `down`, `center_out`, `edges_in`, `diagonal` |
| `slide` | the pictures move; `mode`: `push`, `cover`, `reveal`, and a `direction` |
| `flash` | burns up to white and the next shot comes out of it |
| `blur` | out of focus and back as the next shot |
| `glitch` | through a burst of displaced frames |
| `effect` | through something of no kind above |

Over the whole film: `cuts`, the count of each kind in `transitions`,
`cuts_per_minute` as an exact ratio (`numerator`, `denominator`), and
`shot_lengths`: the shortest, the quartiles, the median and the longest shot
(nearest rank, so each is a real shot's exact length), and how many shots fall
under half a second, one, two, four and eight seconds, and beyond.

## The music

When the file has sound, `music` measures the cuts against it. Its attacks
are those `analyze_audio_beats` finds, read from its cache or written there
(`.cutmachine/beats/<media-id>.beats`), so `list_tempo_grid` can be asked
about the same music afterwards; the tempo is the grid `list_tempo_grid`
fits, over the whole sound.

- `cuts_on_attacks`: how many cuts fall within one frame (`tolerance`) of an
  attack.
- `tempo`: the grid's `status`; when it is `fitted`, its `bpm`, its period in
  samples, and `cuts_on_beats`: of the cuts inside the stretch the grid
  covers, how many fall within one frame of a beat.

Each count comes with `chance_permille`: the share of the film (or of the
grid's stretch) that lies within one frame of an attack or a beat, which is
how often a cut placed anywhere would land on one. A film cut on the beat
reads well above it; one cut on the speech reads near it. On dense music
the attacks cover most of the film and the attack count says little: the
beats are the measure. On four reels cut on music, the grid fitted every
time (100 to 126 BPM) and read 12 cuts of 12, 17 of 18, 21 of 22 and 12 of
18 on a beat, against 13 to 17 % by chance. A grid refused (`free_tempo`,
`too_few_onsets`) gives no beat count; speech alone is usually refused, and
some music is too: the 40 seconds of a reel cut on a 130 BPM grid were
refused, where the minute of the track they came from was fitted.
`list_tempo_grid` on windows of that sound then says more. The sound's time starts at its
first sample, and the offset between the first sample and the first picture
is taken from the file.

`no_sound`: the file has none. `unreadable`: the analysis of the sound
failed, with its `detail`; the cuts are still measured.

## What it sees, and what it misses

Measured on sixteen timelines edited with CUTMACHINE, rendered by the
engine, the truth taken from their documents and checked by eye where the
document cannot see (cuts inside an archive film used as a rush, changes
inside a motion composition): interviews with jump cuts and burned-in
captions, a music video on archive films, a dance loop, a motion design ad,
a fashion recap cut on its music in two versions (shots from five frames,
titles, speed ramps), two stories on music closed by a card, a fast reel
cut on a 130 BPM grid, a film of dissolves and dips — 381 boundaries.

| | Found |
|---|---|
| Hard cuts, frame-exact | 266 of 270 |
| Jump cuts | 74 of 90: 26 of 27 that skip 20 source frames or more, 22 of 24 from 10 to 19, 21 of 28 from 5 to 9, 5 of 11 under 5 |
| Dissolves | 8 of 10, named; their duration is rough, from two thirds to two and a half times the real one |
| Fades through black or white | 7 of 7, named with their colour, durations within a frame |
| Four-frame white flashes in the fast reel | 4 of 4, named as fades through white |

14 of 373 boundaries were false, none on the four reels cut on music: six
from the exposure flashes and light leaks of old film, three from lasers in
a dance, four from animated text moving in steps over a card, one just after
a slow dissolve. None came from burned-in captions or titles over a shot,
and none from stage lights switching on one shot: a hard cut whose two
frames show the same scene, lined up block for block, under another light
is not a cut. Old film's flashes wash the picture out or light only part of
it, so they still read as cuts. The same films recompressed as a network
would serve them (540 pixels wide, x264 CRF 30) gave 360 boundaries and
three more false ones: on old film, in the dance, and an opening fade
from black read as a dissolve. On 37 minutes of continuous camera takes,
where any boundary is false, it raised 16. 14 of them are in handheld takes
around a stage: a blackout read as a cut, and camera moves read as slides,
wipes, fades or a blur (the camera swung round, a tilt out of the dark,
people passing in front of the lens). Two are jump cuts in interview takes,
and none came from a fashion show filmed by hand. A steady pan or tilt across
one scene is camera work, not a slide, as it was already not a wipe or a
dissolve.

On the same sixteen renders, Premiere Pro 26's Scene Edit Detection found
349 boundaries with 27 false, none of them a dissolve or a fade, and DaVinci
Resolve 21.1's Detect Scene Cuts 288 with 40 false (the comparison is in
REFERENCE-2026-11).

`not_seen` repeats, in each report, what the measure misses:

- a whip pan, a zoom, a spin or a shake that hides a cut is not named: it
  reads as a cut or an effect;
- a jump cut that skips fewer than five frames of the same take is mostly
  not seen: the subject barely moves; one of a subject moving as much on the
  frames around it may not be either;
- light that changes on one shot can read as a cut when it washes the
  picture out or lights only part of it: the measure drops only the hard
  cuts whose two frames line up under another light;
- a fast camera move inside one shot (the camera swung round, a tilt out of
  the dark) or something passing in front of the lens can read as a slide,
  a wipe, a fade or a blur.

Shots shorter than about a third of a second survive between two clean cuts
with nothing moving inside them, or when they are still pictures of a fifth
of a second or more opened by a cut: the recap opens on a dozen six-frame
shots of name labels on the same white wall, where less than a fifth of the
picture changes at each cut, and all of them are found. Between two clean
cuts a few frames apart, a shot that holds still for two frames is a shot:
the two cuts are not joined into one effect, however much softer that shot
is than its neighbours. A short shot also survives next to a flash, a fade
or a wipe when its own frames, outside the transition, last three frames
and hold still: in the fast reel, a four-frame shot cut in and then burnt
to white keeps its cut. The fast reel's 87 boundaries give 82; the five
missed are two two-frame shots, a cut right after a flash, and a jump cut
whose picture barely changes. A wipe has not been measured on a real film:
CUTMACHINE makes none.

This is not the source splitting of `--shot-quality-report`
([Shot quality control](controle-qualite.md#splitting-a-source-clip-into-shots)),
which samples a rush four times a second to name the takes it holds and does
not see a dissolve.

## Origin

The detector is ported from rea-video
([`JuneYaooo/rea-video`](https://github.com/JuneYaooo/rea-video), commit
`70a0d5e`, Apache License 2.0; see
[`THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md)): its thumbnails,
its scores, its adaptive thresholds and its guards against flashes, titles
and slides. It is rewritten in C++ without OpenCV: block matching replaces the
dense optical flow that tells camera movement from a new picture, and the
feature tracking that names a whip, a zoom, a spin or a shake is left out. On
the first twelve timelines above the port and the original find the same
boundaries, 539 of 542, with the same kinds, and exactly the same on the
four reels added since. The music is the engine's own:
the original's tempo, quantised to its analysis step, drifted over a long
excerpt and read a reel cut on the beat as chance.
