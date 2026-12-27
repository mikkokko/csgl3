#ifndef STUDIO_RENDER_H
#define STUDIO_RENDER_H

namespace Render
{

struct StudioCache;
struct StudioContext;

// FIXME: get rid of this...
enum class StudioPass
{
	Solid,
	Translucent,
	Viewmodel
};

extern const VertexFormat g_studioVertexFormat;

void studioRenderInit();

void studioBeginModels(StudioPass pass);
void studioEndModels();
void studioSetGlowShellTexture(GLuint texture);

void studioSetupModel(StudioContext &context, int bodypart, mstudiobodyparts_t **ppbodypart, mstudiomodel_t **ppsubmodel);
void studioEntityLight(StudioContext &context);
void studioSetupLighting(StudioContext &context, const alight_t *lighting);
void studioSetupRenderer(StudioContext &context, int rendermode);
void studioRestoreRenderer(StudioContext &context);
void studioDrawPoints(StudioContext &context);

}

#endif
