// this file is included by both c++ code and shaders

// FIXME: bullshit way of doing dlights!!!
#define MAX_SHADER_LIGHTS 4

// already defined, will cause a warning if the definition doesn't match
#define MAX_LIGHTSTYLES 64

// weight for style "m"
#define DEFAULT_LIGHTSTYLE_WEIGHT (12.0 * 22.0 / 256.0)

// there's probably an engine constant for this...
#define STUDIO_MAX_ELIGHTS 3

#define STUDIO_MDL_VIEWMODEL (1 << 0)
#define STUDIO_MDL_ADDITIVE (1 << 1)

#define STUDIO_TEX_FULLBRIGHT (1 << 0)
#define STUDIO_TEX_FLATSHADE (1 << 1)
#define STUDIO_TEX_CHROME (1 << 2)

#define T_DIFFUSE 0
#define T_DETAIL 1
#define T_LIGHTMAP 2
#define T_VERTEX 3
#define T_COUNT 4

#define CB_FRAME 0
#define CB_FOG 1
#define CB_MODEL 2
#define CB_TEXTURE 3
#define CB_COUNT 4
