// cook our glsl 4.20-ish into glsl 1.40 (and 1.20) and generate reflection data
#ifndef UBO_FLATTEN_H
#define UBO_FLATTEN_H

#include <iostream>
#include <string>

struct shader_reflection
{
    int attrib_count = 0;
    int sampler_count = 0;
    int ubo_count = 0;
};

bool process_shader(
    const char *path,
    bool is_vertex,
    const std::string &pretty,
    const std::string &raw,
    std::string &source140,
    std::string &source120,
    shader_reflection &reflection);

void write_reflection(std::ostream &out);

#endif
