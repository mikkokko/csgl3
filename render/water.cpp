#include "stdafx.h"
#include "water.h"
#include "commandbuffer.h"

namespace Render
{

static ShaderHandle s_shader;

void waterInit()
{
    s_shader = shaderRegister("water");
}

void waterDrawBegin()
{
    // can't remember why this was done but ok
    commandCullFace(GL_FALSE);

    commandUseProgram(s_shader);
}

void waterDrawEnd()
{
    // can't remember why this was done but ok
    commandCullFace(GL_TRUE);
}

}
