#ifndef STDAFX_H
#define STDAFX_H

#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <emmintrin.h>
#include <xmmintrin.h>

// FIXME: bruh
template<typename T>
class Span
{
public:
    Span() = default;

    template<int N>
    Span(T (&data)[N])
        : m_data{ data }
        , m_size{ N }
    {
    }

    T *data() const { return m_data; }
    int size() const { return m_size; }

    T &operator[](int i) { return m_data[i]; };

    T *begin() const { return m_data; }
    T *end() const { return m_data + m_size; }

private:
    T *m_data{};
    int m_size{};
};

#ifndef NDEBUG
#define SCHIZO_DEBUG
#endif

#ifdef SCHIZO_DEBUG
#define GL3_ASSERT(exp) \
    do \
    { \
        if (!(exp)) \
        { \
            platformError("Assertion failed: %s:%d: %s", __FILE__, __LINE__, #exp); \
        } \
    } while (0)
#else
#define GL3_ASSERT(exp) (void)0
#endif

/************************************************/
/* cdll_int.dll begin
 */

// hack so we can use our math types with the sdk
#include "linmath.h"
#define vec3_t Render::Vector3

typedef float vec_t;
typedef int (*pfnUserMsgHook)(const char *pszName, int iSize, void *pbuf);

typedef struct rect_s
{
    int left, right, top, bottom;
} wrect_t;

#include "enums.h" // netsrc_s
#include "cdll_int.h"

/*
 * cdll_int.dll end
 ************************************************/

// other sdk includes
#include "cvardef.h"
#include "r_studioint.h"
#include "com_model.h"
#include "studio.h"
#include "event_api.h"
#include "entity_types.h"
#include "pm_defs.h"
#include "triangleapi.h"
#include "pm_movevars.h"
#include "screenfade.h"
#include "shake.h"
#include "customentity.h"

#define PRODUCT_NAME "csgl3"

// not defined in the sdk
#define MAX_LIGHTSTYLES 64
#define MAX_DLIGHTS 32
#define MAX_ELIGHTS 64

// used for schizo checks
#define NULL_LIGHTSTYLE (MAX_LIGHTSTYLES - 1)

// these are in the sdk but in the utils folder, so define them here
#define PLANE_X 0
#define PLANE_Y 1
#define PLANE_Z 2
#define PLANE_ANYX 3
#define PLANE_ANYY 4
#define PLANE_ANYZ 5

// manually define to avoid conflicts with windows.h on msvc
#if defined(_MSC_VER)
#define WINAPI __stdcall
#define APIENTRY WINAPI
#endif
#include <glad/glad.h>

// FIXME: cull these, can't support anything older than gl 3.1 now with vtf
extern bool GLAD_GL_ARB_uniform_buffer_object;
#define GLAD_GL_ARB_map_buffer_range true

#include "../shaders/shader_common.h"

#include "render_interface.h"

#include "platform.h"
#include "shader.h"
#include "utility.h"
#include "vertexformat.h"

#include "render.h"

#ifdef SCHIZO_DEBUG
#define GL_ERROR_CHECK
#endif

#ifndef GL_ERROR_CHECK
#define GL_ERRORS() (void)0
#define GL_ERRORS_QUIET() (void)0
#else
inline void GLErrors(const char *file, int line, bool message)
{
    int error = 0;

    while ((error = glGetError()) != 0)
    {
        if (message)
        {
            Render::g_engfuncs.Con_Printf("OpenGL error 0x%x (%s:%d)\n", error, file, line);
        }
    }
}

#define GL_ERRORS() GLErrors(__FILE__, __LINE__, true)
#define GL_ERRORS_QUIET() GLErrors(__FILE__, __LINE__, false)
#endif

#endif
