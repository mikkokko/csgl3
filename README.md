## What does this do?

Replaces GoldSrc's late-90s renderer with a more modern OpenGL 3.1 renderer. This allows for substantial performance gains while staying faithful to the original look of the game.

## Why use this?

With stock maps and content, the original engine already runs well on almost any system. This project is aimed at situations where the stock renderer falls apart:
- High wpoly/epoly custom maps and models
- Busy servers (high player counts, lots of entities and effects)
- Older or low-end integrated GPUs, where CPU overhead tanks framerates

## Why is the original renderer so slow, and why is this faster?

GoldSrc's OpenGL renderer was primarily written for late-90s hardware: immediate vertex submission, fixed-function pipeline, CPU skinning/lighting, constant state switches, and CPU lightmap rebuilds + uploads whenever lightstyles or dlights change. On any reasonably modern GPU, this becomes a huge bottleneck: most of the frame time is spent on CPU and driver overhead, and the GPU is left largely idle.

With OpenGL 3.1, a lot of computation can be done on the GPU (e.g. model skinning and lighting, lightstyle blending, and dlights).  OpenGL 3.1 is being targeted rather than newer OpenGL 4.x-era techniques (compute, bindless, persistent mapping, etc.). Hardware new enough to support those features can usually run the game well enough already, while older SM4 graphics chips (such as Intel Sandy Bridge) will benefit far more, and the same techniques work just as well on newer hardware.

## Benchmarks

Rough measurements on vintage systems using timedemos of gameplay against bots.

Specs: AMD A6-3620, Radeon HD 6530D\
Settings: 1280x720, fullscreen, `-nofbo`\
Game build: 10210

| Level | Engine renderer | GL3 renderer | Speedup |
|-|-:|-:|-:|
| de_dust2 | 170 | 295 | 1.7x |
| surf_cyberwave | 29 | 129 | 4.4x |
| chk_section | 29 | 126 | 4.3x |
| de_safehouse_csgo | 51 | 131 | 2.6x |

Specs: i5-2520M, HD Graphics 3000\
Settings: 1920x1080, fullscreen, `-nofbo`\
Game build: 8684

| Level | Engine renderer | GL3 renderer | Speedup |
|-|-:|-:|-:|
| de_dust2 | 140 | 291 | 2.0x |
| surf_cyberwave | 11 | 83 | 7.5x |
| chk_section | 12 | 115 | 9.5x |
| de_safehouse_csgo | 34 | 116 | 3.4x |
| de_dust2_2020 | 25 | 151 | 6.0x |

## Requirements

* OpenGL 3.1 or later
* Any Steam version of CS 1.6 or Condition Zero on Windows or Linux

## Installation

* Download and install [Client-side loader](https://github.com/mikkokko/csldr)
* Download the latest release for your platform from the [releases page](https://github.com/mikkokko/csgl3/releases/latest)
* Move `render.dll` / `render.so` to the `cl_dlls` folder (where `client.dll` / `client.so` resides)
* Launch the game. The cvar gl3_enable should be available

## Half-Life mod support

Half-Life mod support isn't integrated yet, since the current loader is made specifically for CS 1.6 and Condition Zero. Eventually the goal is to make the renderer statically linkable for mods to give the mod developers full control over the rendering pipeline.

## Missing features

* Most rendering related cvars do not work with the renderer (e.g. gl_wireframe, r_fullbright)
* Spectator subviews do not draw properly
* Tiling textures are not implemented
* You tell me (open an issue if you notice anything missing or broken!)

## Behavioral differences

The renderer tries to remain faithful to the engine's renderer, but there are some intentional and incidental differences:

* Dlights are applied per-pixel and do not scale with the lightmap
* Dlights are limited to 4 visible at a time
* Studio model lightmap sampling is interpolated
* Lightstyles are interpolated
* Water waves have no varying height
* Fog behaviour on translucent entities is different
* Underwater fog uses an exponential-squared falloff rather than linear
* Chrome textures on models are not constrained to 64x64 and may appear different
* Fullbright texture flag on studio models is supported
* Skybox textures are no longer limited to 256x256, but all faces must have the same size
* NVGs will not spawn dlights
