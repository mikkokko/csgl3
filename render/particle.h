#ifndef PARTICLE_H
#define PARTICLE_H

namespace Render
{

// FIXME: what to do with these... also needed in effects.cpp
constexpr short ParticleRamp1[] = { 111, 109, 107, 105, 103, 101, 99, 97 };
constexpr short ParticleRamp3[] = { 109, 107, 6, 5, 4, 3, 0, 0 };

void particleInit();
void particleClear();

// FIXME: decouple update from rendering...
void particleDraw();

// effects need these
particle_t *particleAllocateTo(particle_t **head);
particle_t *particleAllocate();
particle_t *particleAllocateTracer();

// for beams
void particleFreeDead(particle_t **head);
void particleFreeList(particle_t **head);

}

#endif
