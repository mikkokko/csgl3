#include "stdafx.h"
#include "effects.h"
#include "random.h"
#include "particle.h"
#include "beam.h"

namespace Render
{

// a few functions are passed through
static efx_api_t s_engineEfx;

static model_t *s_muzzleflashSprites[3];

static cvar_t *tracerlength;

// fucked up: when nvgs are on, CL_AllocDlight is called *every frame* to allocate a 0.1 seconds lasting dlight
// this means that CL_AllocDlight will run out of dlights, and every call to it will iterate through the
// entire array trying to find a free spot.. this takes a lot of cpu time
// to fix this, try not do do that, actually disable nvg dlights entirely, they look like shit anyway

// populated when CL_AllocDlight is invoked within HUD_Redraw
// if it's an nvg dlight, we'll let the renderer know
// otherwise they're added as normal
static int s_capturedDlightCount;
static dlight_t s_capturedDlights[MAX_DLIGHTS];
static bool s_capturingDlights;

static void R_SparkStreaks(float *pos, int count, int velocityMin, int velocityMax);
static BEAM *R_BeamLightning(float *start, float *end, int modelIndex, float life, float width, float amplitude, float brightness, float speed);

static Vector3 RandomVector(float min, float max)
{
    return { randomFloat(min, max), randomFloat(min, max), randomFloat(min, max) };
}

void effectsBeginDlightCapture()
{
    s_capturingDlights = true;
}

void effectsEndDlightCapture()
{
    s_capturingDlights = false;

    for (int i = 0; i < s_capturedDlightCount; i++)
    {
        dlight_t &light = s_capturedDlights[i];
        if (light.color.r == 1 && light.color.g == 20 && light.color.b == 1)
        {
            // ignore nvg dlights
        }
        else
        {
            dlight_t *memory = g_engfuncs.pEfxAPI->CL_AllocDlight(light.key);
            *memory = light; // should be fine (key is already set)
        }
    }

    s_capturedDlightCount = 0;
}

static particle_t *R_AllocParticle(void (*callback)(struct particle_s *particle, float frametime))
{
    if (!g_state.active)
    {
        return s_engineEfx.R_AllocParticle(callback);
    }

    particle_t *particle = particleAllocate();
    if (!particle)
    {
        g_engfuncs.Con_Printf("Not enough free particles\n");
        return nullptr;
    }

    particle->type = pt_clientcustom;
    particle->die = g_engfuncs.GetClientTime();
    particle->color = 0;
    particle->callback = callback;
    particle->deathfunc = nullptr;
    particle->ramp = 0;
    particle->org = {};
    particle->vel = {};
    particle->packedColor = 0;

    return particle;
}

static void R_BlobExplosion(float *org)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BlobExplosion(org);
    }

    for (int i = 0; i < 1024; i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->die = g_engfuncs.GetClientTime() + randomFloat(1.0f, 1.4f);
        if (i & 1)
        {
            particle->type = pt_blob;
            particle->color = (short)randomInt(66, 71);
        }
        else
        {
            particle->type = pt_blob2;
            particle->color = (short)randomInt(150, 155);
        }

        particle->packedColor = 0;

        particle->org.x = org[0] + randomFloat(-16, 16);
        particle->org.y = org[1] + randomFloat(-16, 16);
        particle->org.z = org[2] + randomFloat(-16, 16);

        particle->vel.x = randomFloat(-256, 256);
        particle->vel.y = randomFloat(-256, 256);
        particle->vel.z = randomFloat(-256, 256);
    }
}

static void R_Blood(float *org, float *dir, int pcolor, int speed)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_Blood(org, dir, pcolor, speed);
    }

    Vector3 direction{ dir };
    VectorNormalize(direction);

    float clientTime = g_engfuncs.GetClientTime();
    float particleSpeed = 3.0f * speed;

    for (int i = 0; i < speed / 2; i++)
    {
        Vector3 origin = Vector3{ org } + RandomVector(-3, 3);
        Vector3 velocity = (direction + RandomVector(-0.06f, 0.06f)) * particleSpeed;

        for (int j = 0; j < 8; j++)
        {
            particle_t *particle = particleAllocate();
            if (!particle)
            {
                return;
            }

            particle->die = clientTime + 1.5f;
            particle->color = static_cast<short>(pcolor + randomInt(0, 9));
            particle->packedColor = 0;
            particle->type = pt_vox_grav;
            particle->org = origin + RandomVector(-1, 1);
            particle->vel = velocity;
        }

        particleSpeed -= speed;
    }
}

static void R_BloodStream(float *org, float *dir, int pcolor, int speed)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BloodStream(org, dir, pcolor, speed);
    }

    Vector3 origin{ org };
    Vector3 direction{ dir };
    VectorNormalize(direction);

    float clientTime = g_engfuncs.GetClientTime();

    float drop = 0.05f;
    int speedDecay = speed;

    for (int i = 0; i < 100; i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            return;
        }

        particle->die = clientTime + 2.0f;

        particle->color = static_cast<short>(pcolor + randomInt(0, 9));
        particle->packedColor = 0;
        particle->type = pt_vox_grav;
        particle->org = origin;

        Vector3 velDir = direction;
        velDir.z -= drop;
        drop -= 0.005f;

        particle->vel = velDir * static_cast<float>(speedDecay);

        if (speedDecay > 0)
        {
            speedDecay--;
        }
    }

    drop = 0.075f;
    int splashCount = speed / 5;

    for (int i = 0; i < splashCount; i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            return;
        }

        particle->die = clientTime + 3.0f;

        particle->color = static_cast<short>(pcolor + randomInt(0, 9));
        particle->packedColor = 0;
        particle->type = pt_vox_slowgrav;
        particle->org = origin;

        Vector3 velDir = direction;
        velDir.z -= drop;
        drop -= 0.005f;

        float speedScale = randomFloat(0.0f, 1.0f);
        speedDecay = static_cast<int>(static_cast<float>(speed) * speedScale);
        float dirScale = speedScale * 1.7f;

        particle->vel = velDir * (dirScale * static_cast<float>(speedDecay));

        for (int j = 0; j < 2; j++)
        {
            particle_t *extra = particleAllocate();
            if (!extra)
            {
                return;
            }

            extra->die = clientTime + 3.0f;

            extra->color = static_cast<short>(pcolor + randomInt(0, 9));
            extra->packedColor = 0;
            extra->type = pt_vox_slowgrav;

            extra->org.x = origin.x + randomFloat(-1.0f, 1.0f);
            extra->org.y = origin.y + randomFloat(-1.0f, 1.0f);
            extra->org.z = origin.z + randomFloat(-1.0f, 1.0f);

            velDir = direction;
            velDir.z -= drop;

            extra->vel = velDir * (dirScale * static_cast<float>(speedDecay));
        }
    }
}

static void R_BulletImpactParticles(float *pos)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BulletImpactParticles(pos);
    }

    int count = 4;
    int color = 3;

    float distance = VectorLength(Vector3{ pos } - g_state.viewOrigin);
    if (distance <= 1000.0f)
    {
        int dist = static_cast<int>((1000.0f - distance) / 100.0f);
        if (dist)
        {
            count = 4 * dist;
            color = 3 - 30 * dist / 100;
        }
    }

    R_SparkStreaks(pos, 2, -200, 200);

    for (int i = 0; i < count; i++)
    {
        particle_t *particle = particleAllocate();
        if (particle)
        {
            particle->org = pos;
            particle->vel.x = randomFloat(-1, 1);
            particle->vel.y = randomFloat(-1, 1);
            particle->vel.z = randomFloat(-1, 1);
            particle->vel *= randomFloat(50, 100);
            particle->packedColor = 0;
            particle->type = pt_grav;
            particle->color = (short)(3 - color);
            particle->die = g_engfuncs.GetClientTime() + 0.5f;
        }
    }
}

static void R_EntityParticles(struct cl_entity_s *ent)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_EntityParticles(ent);
    }

    // we can use anorms.h from the sdk
    // FIXME: needed elsehwere?
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4305)
#endif
    static const Vector3 normals[] = {
#include "anorms.h"
    };
#ifdef _MSC_VER
#pragma warning(pop)
#endif

    static Vector3 angularVelocities[Q_countof(normals)];
    if (angularVelocities[0].x == 0.0f)
    {
        for (Vector3 &velocity : angularVelocities)
        {
            velocity = RandomVector(0, 2.55f);
        }
    }

    float clientTime = g_engfuncs.GetClientTime();

    for (int i = 0; i < Q_countof(normals); i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        float sy, cy, sp, cp;
        SinCos(clientTime * angularVelocities[i].x, sy, cy);
        SinCos(clientTime * angularVelocities[i].y, sp, cp);

        Vector3 forward{ cp * cy, cp * sy, -sp };

        particle->die = clientTime + 0.01f;
        particle->color = ParticleRamp1[0];
        particle->packedColor = 0;
        particle->type = pt_explode;
        particle->ramp = 0;
        particle->org = ent->origin + normals[i] * 64.0f + forward * 16.0f;
        particle->vel = {};
    }
}

static void R_FlickerParticles(float *org)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_FlickerParticles(org);
    }

    for (int i = 0; i < 15; i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->org = org;
        particle->vel.x = randomFloat(-32, 32);
        particle->vel.y = randomFloat(-32, 32);
        particle->vel.z = randomFloat(80, 143);
        particle->die = g_engfuncs.GetClientTime() + 2;
        particle->ramp = 0;
        particle->color = 254;
        particle->packedColor = 0;
        particle->type = pt_blob2;
    }
}

static particle_t *TracerParticle(const Vector3 &org, const Vector3 &vel, float life, short color, float length)
{
    particle_t *particle = particleAllocateTracer();
    if (!particle)
    {
        return nullptr;
    }

    particle->die = g_engfuncs.GetClientTime() + life;
    particle->color = color;
    particle->packedColor = 255;
    particle->type = pt_static;
    particle->ramp = length;
    particle->org = org;
    particle->vel = vel;

    return particle;
}

static void R_Implosion(float *end, float radius, int count, float life)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_Implosion(end, radius, count, life);
    }

    for (int i = 0; i < count; i++)
    {
        Vector3 offset;
        offset.x = randomFloat(-radius, radius);
        offset.y = randomFloat(-radius, radius);
        offset.z = randomFloat(0, radius);

        Vector3 start = Vector3{ end } + offset;
        Vector3 velocity = offset * (-1.0f / life);
        if (!TracerParticle(start, velocity, life, 4, tracerlength->value))
        {
            break;
        }
    }
}

static void R_LargeFunnel(float *org, int reverse)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_LargeFunnel(org, reverse);
    }

    Vector3 origin{ org };
    float clientTime = g_engfuncs.GetClientTime();

    for (float x = -256; x <= 256; x += 32)
    {
        for (float y = -256; y <= 256; y += 32)
        {
            particle_t *particle = particleAllocate();
            if (!particle)
            {
                return;
            }

            Vector3 offset{ x, y, randomFloat(100, 800) };
            Vector3 outer = origin + offset;
            float speed = Q_max(64.0f, outer.z * 0.125f) + randomFloat(64, 128);
            float life = VectorLength(offset) / speed;

            particle->die = clientTime + life;
            particle->color = 244;
            particle->packedColor = 0;
            particle->type = pt_static;
            particle->org = reverse ? origin : outer;
            particle->vel = offset * ((reverse ? 1.0f : -1.0f) / life);
        }
    }
}

static void R_LavaSplash(float *org)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_LavaSplash(org);
    }

    float clientTime = g_engfuncs.GetClientTime();

    for (float y = -128; y < 128; y += 8)
    {
        for (float x = -128; x < 128; x += 8)
        {
            particle_t *particle = particleAllocate();
            if (!particle)
            {
                return;
            }

            particle->die = clientTime + randomFloat(2.0f, 2.62f);
            particle->color = static_cast<short>(randomInt(224, 231));
            particle->packedColor = 0;
            particle->type = pt_slowgrav;

            Vector3 direction{ x + randomFloat(0, 7), y + randomFloat(0, 7), 256 };
            particle->org.x = org[0] + direction.x;
            particle->org.y = org[1] + direction.y;
            particle->org.z = org[2] + randomFloat(0, 63);

            VectorNormalize(direction);
            particle->vel = direction * randomFloat(50, 113);
        }
    }
}

// engine's R_MuzzleFlash calls AppendTEntity directly, which won't work for us
static void R_MuzzleFlash(float *pos1, int type)
{
    if (!g_state.active)
    {
        s_engineEfx.R_MuzzleFlash(pos1, type);
        return;
    }

    int idx = (type % 10) % 3;

    float scale = (float)(type / 10) * 0.1f;
    if (scale == 0.0f)
    {
        scale = 0.5f;
    }

    // this will break if the model is a studio model, but that won't ever happen... right
    int frameMax = s_muzzleflashSprites[idx]->numframes;

    TEMPENTITY *tent = s_engineEfx.CL_TempEntAlloc(pos1, s_muzzleflashSprites[idx]);
    if (tent)
    {
        tent->die = g_engfuncs.GetClientTime() + 0.01f;
        tent->frameMax = (float)frameMax;

        cl_entity_t &entity = tent->entity;
        entity.curstate.rendermode = kRenderTransAdd;
        entity.curstate.renderamt = 255;
        entity.curstate.renderfx = 0;
        entity.curstate.scale = scale;
        entity.curstate.rendercolor.r = 255;
        entity.curstate.rendercolor.g = 255;
        entity.curstate.rendercolor.b = 255;
        entity.origin = pos1;
        entity.angles = {};
        entity.curstate.frame = (float)randomInt(0, frameMax - 1);

        entity.angles.z = (float)randomInt(0, idx ? 359 : 20);

        // FIXME: does this work as intended now???
        AddEntity(ET_TEMPENTITY, &entity);
    }
}

static void ParticleLine(const Vector3 &start, const Vector3 &end, short color, float life)
{
    Vector3 direction = end - start;
    float length = VectorLength(direction);
    VectorNormalize(direction);

    float clientTime = g_engfuncs.GetClientTime();

    for (float distance = 0; distance <= length; distance += 2)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->die = clientTime + life;
        particle->color = color;
        particle->packedColor = 0;
        particle->type = pt_static;
        particle->org = start + direction * distance;
        particle->vel = {};
    }
}

static void R_ParticleBox(float *mins, float *maxs, unsigned char r, unsigned char g, unsigned char b, float life)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_ParticleBox(mins, maxs, r, g, b, life);
    }

    static constexpr int faces[][4] = {
        { 4, 0, 2, 6 },
        { 1, 0, 4, 5 },
        { 2, 0, 1, 3 },
        { 5, 7, 3, 1 },
        { 3, 7, 6, 2 },
        { 6, 7, 5, 4 }
    };

    Vector3 corners[8];
    for (int i = 0; i < Q_countof(corners); i++)
    {
        corners[i].x = (i & 1) ? mins[0] : maxs[0];
        corners[i].y = (i & 2) ? mins[1] : maxs[1];
        corners[i].z = (i & 4) ? mins[2] : maxs[2];
    }

    short color = s_engineEfx.R_LookupColor(r, g, b);
    for (const auto &face : faces)
    {
        for (int i = 0; i < 4; i++)
        {
            ParticleLine(corners[face[i]], corners[face[(i + 1) % 4]], color, life);
        }
    }
}

static void R_ParticleBurst(float *pos, int size, int color, float life)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_ParticleBurst(pos, size, color, life);
    }

    float clientTime = g_engfuncs.GetClientTime();
    float radius = static_cast<float>(size);

    for (int i = 0; i < 1024; i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->color = static_cast<short>(color + randomInt(0, 10));
        particle->packedColor = 0;
        particle->type = pt_static;
        particle->org = pos;
        particle->vel = RandomVector(-radius, radius) * (1.0f / life);
        particle->die = clientTime + life + randomFloat(-0.5f, 0.5f);
    }
}

static void R_ParticleExplosion(float *org)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_ParticleExplosion(org);
    }

    float clientTime = g_engfuncs.GetClientTime();

    for (int i = 0; i < 1024; i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->die = clientTime + 5.0f;
        particle->color = ParticleRamp1[0];
        particle->packedColor = 0;
        particle->ramp = static_cast<float>(randomInt(0, 3));
        particle->type = (i & 1) ? pt_explode : pt_explode2;

        do
        {
            particle->vel = RandomVector(-512, 512);
        } while (VectorLengthSquared(particle->vel) > 512.0f * 512.0f);

        particle->org = Vector3{ org } + particle->vel * 0.25f;
    }
}

static void R_ParticleExplosion2(float *org, int colorStart, int colorLength)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_ParticleExplosion2(org, colorStart, colorLength);
    }

    float clientTime = g_engfuncs.GetClientTime();

    for (int i = 0; i < 512; i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->die = clientTime + 0.3f;
        particle->color = static_cast<short>(colorStart + i % colorLength);
        particle->packedColor = 0;
        particle->type = pt_blob;
        particle->ramp = 0;
        particle->org = Vector3{ org } + RandomVector(-16, 16);
        particle->vel = RandomVector(-256, 256);
    }
}

static void R_ParticleLine(float *start, float *end, unsigned char r, unsigned char g, unsigned char b, float life)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_ParticleLine(start, end, r, g, b, life);
    }

    ParticleLine(start, end, s_engineEfx.R_LookupColor(r, g, b), life);
}

static void R_RocketTrail(float *start, float *end, int type)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_RocketTrail(start, end, type);
    }

    static int tracerCount;

    Vector3 origin{ start };
    Vector3 step = Vector3{ end } - origin;
    float length = VectorLength(step);
    VectorNormalize(step);

    float spacing = 3.0f;
    if (type >= 128)
    {
        type -= 128;
        spacing = 1.0f;
    }

    Vector3 right, up;
    if (type == 7)
    {
        spacing = 1.0f;
        if (step.x == 0.0f && step.y == 0.0f)
        {
            right = { 1, 0, 0 };
            up = { -step.z, 0, 0 };
        }
        else
        {
            right = Cross(step, { 0, 0, 1 });
            VectorNormalize(right);
            up = Cross(right, step);
            VectorNormalize(up);
        }
    }

    step *= spacing;

    float clientTime = g_engfuncs.GetClientTime();

    while (length > 0.0f)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->die = clientTime + 2.0f;
        particle->packedColor = 0;
        particle->org = origin;
        particle->vel = {};

        switch (type)
        {
        case 0:
        case 1:
        case 6:
        {
            int ramp = type == 1 ? randomInt(2, 5) : randomInt(0, 3);
            particle->type = pt_fire;
            particle->ramp = static_cast<float>(ramp);
            particle->color = ParticleRamp3[ramp];
            if (type != 6)
            {
                particle->org += RandomVector(-3, 3);
            }
            break;
        }

        case 2:
        case 4:
            particle->type = pt_grav;
            particle->color = static_cast<short>(randomInt(67, type == 2 ? 74 : 70));
            particle->org += RandomVector(-3, 3);
            if (type == 4)
            {
                length -= 3.0f;
            }
            break;

        case 3:
        case 5:
        {
            particle->die = clientTime + 0.5f;
            particle->type = pt_static;
            particle->color = static_cast<short>((type == 3 ? 52 : 230) + ((tracerCount & 4) << 1));
            tracerCount++;

            float speed = (tracerCount & 1) ? 30.0f : -30.0f;
            particle->vel.x = step.y * speed;
            particle->vel.y = -step.x * speed;
            break;
        }

        case 7:
        {
            float sine, cosine;
            SinCos(static_cast<float>(randomInt(0, 65535)), sine, cosine);
            float radius = static_cast<float>(randomInt(8, 16));

            Vector3 offset = (right * sine + up * cosine) * radius;
            particle->org += offset;
            particle->vel = step * randomFloat(96, 111) - offset * 2.0f;

            int ramp = randomInt(0, 3);
            particle->type = pt_explode2;
            particle->ramp = static_cast<float>(ramp);
            particle->color = ParticleRamp3[ramp];
            break;
        }
        }

        origin += step;
        length -= spacing;
    }
}

static void R_RunParticleEffect(float *org, float *dir, int color, int count)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_RunParticleEffect(org, dir, color, count);
    }

    float clientTime = g_engfuncs.GetClientTime();

    for (int i = 0; i < count; i++)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->packedColor = 0;

        if (count == 1024)
        {
            particle->die = clientTime + 5.0f;
            particle->color = ParticleRamp1[0];
            particle->ramp = static_cast<float>(randomInt(0, 3));
            particle->type = (i & 1) ? pt_explode : pt_explode2;
            particle->org = Vector3{ org } + RandomVector(-16, 16);
            particle->vel = RandomVector(-256, 256);
        }
        else
        {
            particle->die = clientTime + randomFloat(0, 0.4f);
            particle->color = static_cast<short>((color & ~7) + randomInt(0, 7));
            particle->type = pt_slowgrav;
            particle->org = Vector3{ org } + RandomVector(-8, 8);
            particle->vel = Vector3{ dir } * 15.0f;
        }
    }
}

static void R_ShowLine(float *start, float *end)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_ShowLine(start, end);
    }

    Vector3 origin{ start };
    Vector3 direction = Vector3{ end } - origin;
    float length = VectorLength(direction);
    VectorNormalize(direction);

    float clientTime = g_engfuncs.GetClientTime();

    for (float distance = 0; distance < length; distance += 5)
    {
        particle_t *particle = particleAllocate();
        if (!particle)
        {
            break;
        }

        particle->die = clientTime + 30.0f;
        particle->color = 75;
        particle->packedColor = 0;
        particle->type = pt_static;
        particle->org = origin + direction * distance;
        particle->vel = {};
    }
}

static void R_SparkStreaks(float *pos, int count, int velocityMin, int velocityMax)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_SparkStreaks(pos, count, velocityMin, velocityMax);
    }

    for (int i = 0; i < count; i++)
    {
        particle_t *tracer = particleAllocateTracer();
        if (!tracer)
        {
            break;
        }

        tracer->die = g_engfuncs.GetClientTime() + randomFloat(0.1f, 0.5f);
        tracer->color = 5;
        tracer->packedColor = 255;
        tracer->type = pt_grav;
        tracer->ramp = 0.5f;
        tracer->org = pos;
        tracer->vel.x = randomFloat(static_cast<float>(velocityMin), static_cast<float>(velocityMax));
        tracer->vel.y = randomFloat(static_cast<float>(velocityMin), static_cast<float>(velocityMax));
        tracer->vel.z = randomFloat(static_cast<float>(velocityMin), static_cast<float>(velocityMax));
    }
}

static void R_StreakSplash(float *pos, float *dir, int color, int count, float speed, int velocityMin, int velocityMax)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_StreakSplash(pos, dir, color, count, speed, velocityMin, velocityMax);
    }

    Vector3 velocity = Vector3{ dir } * speed;

    for (int i = 0; i < count; i++)
    {
        particle_t *particle = particleAllocateTracer();
        if (!particle)
        {
            break;
        }

        particle->die = g_engfuncs.GetClientTime() + randomFloat(0.1f, 0.5f);
        particle->color = (short)color;
        particle->packedColor = 255;
        particle->type = pt_grav;
        particle->ramp = 1.0f;
        particle->org = pos;
        particle->vel = velocity;
        particle->vel.x += randomFloat(static_cast<float>(velocityMin), static_cast<float>(velocityMax));
        particle->vel.y += randomFloat(static_cast<float>(velocityMin), static_cast<float>(velocityMax));
        particle->vel.z += randomFloat(static_cast<float>(velocityMin), static_cast<float>(velocityMax));
    }
}

static void R_UserTracerParticle(float *org, float *vel, float life, int colorIndex, float length, unsigned char deathcontext, void (*deathfunc)(struct particle_s *particle))
{
    if (!g_state.active)
    {
        return s_engineEfx.R_UserTracerParticle(org, vel, life, colorIndex, length, deathcontext, deathfunc);
    }

    particle_t *particle = TracerParticle(org, vel, life, static_cast<short>(colorIndex), length);
    if (!particle)
    {
        return;
    }

    particle->context = deathcontext;
    particle->deathfunc = deathfunc;
}

static particle_t *R_TracerParticles(float *org, float *vel, float life)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_TracerParticles(org, vel, life);
    }

    return TracerParticle(org, vel, life, 4, tracerlength->value);
}

static void R_TeleportSplash(float *org)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_TeleportSplash(org);
    }

    float clientTime = g_engfuncs.GetClientTime();

    for (float x = -16; x < 16; x += 4)
    {
        for (float y = -16; y < 16; y += 4)
        {
            for (float z = -24; z < 32; z += 4)
            {
                particle_t *particle = particleAllocate();
                if (!particle)
                {
                    return;
                }

                particle->die = clientTime + randomFloat(0.2f, 0.34f);
                particle->color = static_cast<short>(randomInt(7, 14));
                particle->packedColor = 0;
                particle->type = pt_slowgrav;
                particle->org = Vector3{ org } + Vector3{ x, y, z } + RandomVector(0, 3);

                Vector3 direction{ y, x, z };
                VectorNormalize(direction);
                particle->vel = direction * randomFloat(50, 113);
            }
        }
    }
}

static BEAM *R_BeamCirclePoints(int type, float *start, float *end, int modelIndex, float life, float width, float amplitude, float brightness, float speed, int startFrame, float framerate, float r, float g, float b)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BeamCirclePoints(type, start, end, modelIndex, life, width, amplitude, brightness, speed, startFrame, framerate, r, g, b);
    }

    BEAM *beam = R_BeamLightning(start, end, modelIndex, life, width, amplitude, brightness, speed);
    if (!beam)
    {
        return nullptr;
    }

    beam->type = type;
    if (life == 0.0f)
    {
        beam->flags |= FBEAM_FOREVER;
    }

    beam->frameRate = framerate;
    beam->frame = static_cast<float>(startFrame);
    beam->r = r;
    beam->g = g;
    beam->b = b;

    return beam;
}

static BEAM *R_BeamEntPoint(int startEnt, float *end, int modelIndex, float life, float width, float amplitude, float brightness, float speed, int startFrame, float framerate, float r, float g, float b)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BeamEntPoint(startEnt, end, modelIndex, life, width, amplitude, brightness, speed, startFrame, framerate, r, g, b);
    }

    if (modelIndex < 0)
    {
        return nullptr;
    }

    bool forever = (life == 0.0f);

    cl_entity_t *startEntity = beamGetBeamEntity(startEnt);
    if (!startEntity || (!startEntity->model && !forever))
    {
        return nullptr;
    }

    BEAM *beam = beamAllocate();
    if (!beam)
    {
        return nullptr;
    }

    beamSetup(*beam, Vector3{}, end, modelIndex, life, width, amplitude, brightness, speed);

    beam->type = TE_BEAMPOINTS;
    beam->flags |= FBEAM_STARTENTITY;

    if (forever)
    {
        beam->flags |= FBEAM_FOREVER;
    }

    beam->startEntity = startEnt;
    beam->endEntity = 0;
    beam->frameRate = framerate;
    beam->frame = static_cast<float>(startFrame);
    beam->r = r;
    beam->g = g;
    beam->b = b;

    return beam;
}

static BEAM *R_BeamEnts(int startEnt, int endEnt, int modelIndex, float life, float width, float amplitude, float brightness, float speed, int startFrame, float framerate, float r, float g, float b)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BeamEnts(startEnt, endEnt, modelIndex, life, width, amplitude, brightness, speed, startFrame, framerate, r, g, b);
    }

    if (modelIndex < 0)
    {
        return nullptr;
    }

    bool forever = (life == 0.0f);

    cl_entity_t *startEntity = beamGetBeamEntity(startEnt);
    cl_entity_t *endEntity = beamGetBeamEntity(endEnt);
    if (!startEntity || !endEntity || (!forever && (!startEntity->model || !endEntity->model)))
    {
        return nullptr;
    }

    BEAM *beam = beamAllocate();
    if (!beam)
    {
        return nullptr;
    }

    beamSetup(*beam, Vector3{}, Vector3{}, modelIndex, life, width, amplitude, brightness, speed);

    beam->flags = FBEAM_STARTENTITY | FBEAM_ENDENTITY;

    if (forever)
    {
        beam->flags |= FBEAM_FOREVER;
    }

    beam->startEntity = startEnt;
    beam->endEntity = endEnt;
    beam->frameRate = framerate;
    beam->frame = static_cast<float>(startFrame);
    beam->r = r;
    beam->g = g;
    beam->b = b;

    return beam;
}

static BEAM *R_BeamFollow(int startEnt, int modelIndex, float life, float width, float r, float g, float b, float brightness)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BeamFollow(startEnt, modelIndex, life, width, r, g, b, brightness);
    }

    if (modelIndex < 0)
    {
        return nullptr;
    }

    BEAM *beam = beamAllocate();
    if (!beam)
    {
        return nullptr;
    }

    beamSetup(*beam, Vector3{}, Vector3{}, modelIndex, life, width, life, brightness, 1.0f);

    beam->type = TE_BEAMFOLLOW;
    beam->flags = FBEAM_STARTENTITY;
    beam->frame = 0;
    beam->startEntity = startEnt;
    beam->frameRate = 1;
    beam->r = r;
    beam->g = g;
    beam->b = b;

    return beam;
}

static void R_BeamKill(int deadEntity)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BeamKill(deadEntity);
    }

    beamKill(deadEntity);
}

static BEAM *R_BeamLightning(float *start, float *end, int modelIndex, float life, float width, float amplitude, float brightness, float speed)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BeamLightning(start, end, modelIndex, life, width, amplitude, brightness, speed);
    }

    if (modelIndex < 0)
    {
        return nullptr;
    }

    BEAM *beam = beamAllocate();
    if (!beam)
    {
        return nullptr;
    }

    beamSetup(*beam, start, end, modelIndex, life, width, amplitude, brightness, speed);

    return beam;
}

static BEAM *R_BeamPoints(float *start, float *end, int modelIndex, float life, float width, float amplitude, float brightness, float speed, int startFrame, float framerate, float r, float g, float b)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BeamPoints(start, end, modelIndex, life, width, amplitude, brightness, speed, startFrame, framerate, r, g, b);
    }

    if (modelIndex < 0)
    {
        return nullptr;
    }

    bool forever = (life == 0.0f);

    if (!forever && beamCullPvs(start, end))
    {
        return nullptr;
    }

    BEAM *beam = beamAllocate();
    if (!beam)
    {
        return nullptr;
    }

    beamSetup(*beam, start, end, modelIndex, life, width, amplitude, brightness, speed);

    if (forever)
    {
        beam->flags |= FBEAM_FOREVER;
    }

    beam->frameRate = framerate;
    beam->frame = static_cast<float>(startFrame);
    beam->r = r;
    beam->g = g;
    beam->b = b;

    return beam;
}

static BEAM *R_BeamRing(int startEnt, int endEnt, int modelIndex, float life, float width, float amplitude, float brightness, float speed, int startFrame, float framerate, float r, float g, float b)
{
    if (!g_state.active)
    {
        return s_engineEfx.R_BeamRing(startEnt, endEnt, modelIndex, life, width, amplitude, brightness, speed, startFrame, framerate, r, g, b);
    }

    BEAM *beam = R_BeamEnts(startEnt, endEnt, modelIndex, life, width, amplitude, brightness, speed, startFrame, framerate, r, g, b);
    if (beam)
    {
        beam->type = TE_BEAMRING;
    }

    return beam;
}

static dlight_t *CL_AllocDlight(int k)
{
    if (s_capturingDlights)
    {
        if (s_capturedDlightCount < Q_countof(s_capturedDlights))
        {
            dlight_t *result = &s_capturedDlights[s_capturedDlightCount++];
            result->key = k;
            return result;
        }
    }

    return s_engineEfx.CL_AllocDlight(k);
}

void effectsInit(efx_api_t *efx_api, engine_studio_api_t *studio)
{
    s_engineEfx = *efx_api;

    // we only need to hook methods that use particles or beams
    efx_api->R_AllocParticle = R_AllocParticle;
    efx_api->R_BlobExplosion = R_BlobExplosion;
    efx_api->R_Blood = R_Blood;
    //efx_api->R_BloodSprite = R_BloodSprite;
    efx_api->R_BloodStream = R_BloodStream;
    //efx_api->R_BreakModel = R_BreakModel;
    //efx_api->R_Bubbles = R_Bubbles;
    //efx_api->R_BubbleTrail = R_BubbleTrail;
    efx_api->R_BulletImpactParticles = R_BulletImpactParticles;
    efx_api->R_EntityParticles = R_EntityParticles;
    //efx_api->R_Explosion = R_Explosion;
    //efx_api->R_FizzEffect = R_FizzEffect;
    //efx_api->R_FireField = R_FireField;
    efx_api->R_FlickerParticles = R_FlickerParticles;
    //efx_api->R_FunnelSprite = R_FunnelSprite;
    efx_api->R_Implosion = R_Implosion;
    efx_api->R_LargeFunnel = R_LargeFunnel;
    efx_api->R_LavaSplash = R_LavaSplash;
    //efx_api->R_MultiGunshot = R_MultiGunshot;
    efx_api->R_MuzzleFlash = R_MuzzleFlash;
    efx_api->R_ParticleBox = R_ParticleBox;
    efx_api->R_ParticleBurst = R_ParticleBurst;
    efx_api->R_ParticleExplosion = R_ParticleExplosion;
    efx_api->R_ParticleExplosion2 = R_ParticleExplosion2;
    efx_api->R_ParticleLine = R_ParticleLine;
    //efx_api->R_PlayerSprites = R_PlayerSprites;
    //efx_api->R_Projectile = R_Projectile;
    //efx_api->R_RicochetSound = R_RicochetSound;
    //efx_api->R_RicochetSprite = R_RicochetSprite;
    //efx_api->R_RocketFlare = R_RocketFlare;
    efx_api->R_RocketTrail = R_RocketTrail;
    efx_api->R_RunParticleEffect = R_RunParticleEffect;
    efx_api->R_ShowLine = R_ShowLine;
    //efx_api->R_SparkEffect = R_SparkEffect;
    //efx_api->R_SparkShower = R_SparkShower;
    efx_api->R_SparkStreaks = R_SparkStreaks;
    //efx_api->R_Spray = R_Spray;
    //efx_api->R_Sprite_Explode = R_Sprite_Explode;
    //efx_api->R_Sprite_Smoke = R_Sprite_Smoke;
    //efx_api->R_Sprite_Spray = R_Sprite_Spray;
    //efx_api->R_Sprite_Trail = R_Sprite_Trail;
    //efx_api->R_Sprite_WallPuff = R_Sprite_WallPuff;
    efx_api->R_StreakSplash = R_StreakSplash;
    //efx_api->R_TracerEffect = R_TracerEffect;
    efx_api->R_UserTracerParticle = R_UserTracerParticle;
    efx_api->R_TracerParticles = R_TracerParticles;
    efx_api->R_TeleportSplash = R_TeleportSplash;
    //efx_api->R_TempSphereModel = R_TempSphereModel;
    //efx_api->R_TempModel = R_TempModel;
    //efx_api->R_DefaultSprite = R_DefaultSprite;
    //efx_api->R_TempSprite = R_TempSprite;
    //efx_api->Draw_DecalIndex = Draw_DecalIndex;
    //efx_api->Draw_DecalIndexFromName = Draw_DecalIndexFromName;
    //efx_api->R_DecalShoot = R_DecalShoot;
    //efx_api->R_AttachTentToPlayer = R_AttachTentToPlayer;
    //efx_api->R_KillAttachedTents = R_KillAttachedTents;
    efx_api->R_BeamCirclePoints = R_BeamCirclePoints;
    efx_api->R_BeamEntPoint = R_BeamEntPoint;
    efx_api->R_BeamEnts = R_BeamEnts;
    efx_api->R_BeamFollow = R_BeamFollow;
    efx_api->R_BeamKill = R_BeamKill;
    efx_api->R_BeamLightning = R_BeamLightning;
    efx_api->R_BeamPoints = R_BeamPoints;
    efx_api->R_BeamRing = R_BeamRing;
    efx_api->CL_AllocDlight = CL_AllocDlight;
    //efx_api->CL_AllocElight = CL_AllocElight;
    //efx_api->CL_TempEntAlloc = CL_TempEntAlloc;
    //efx_api->CL_TempEntAllocNoModel = CL_TempEntAllocNoModel;
    //efx_api->CL_TempEntAllocHigh = CL_TempEntAllocHigh;
    //efx_api->CL_TentEntAllocCustom = CL_TentEntAllocCustom;
    //efx_api->R_GetPackedColor = R_GetPackedColor;
    //efx_api->R_LookupColor = R_LookupColor;
    //efx_api->R_DecalRemoveAll = R_DecalRemoveAll;
    //efx_api->R_FireCustomDecal = R_FireCustomDecal;

    // local tempent slop
    s_muzzleflashSprites[0] = studio->Mod_ForName("sprites/muzzleflash1.spr", true);
    s_muzzleflashSprites[1] = studio->Mod_ForName("sprites/muzzleflash2.spr", true);
    s_muzzleflashSprites[2] = studio->Mod_ForName("sprites/muzzleflash3.spr", true);

    // mark as client models (should add a constant for this...)
    s_muzzleflashSprites[0]->needload = 3;
    s_muzzleflashSprites[1]->needload = 3;
    s_muzzleflashSprites[2]->needload = 3;

    tracerlength = g_engfuncs.pfnGetCvarPointer("tracerlength");
}

}
