// shader combiner: reads all shader sources, expands their includes and writes
// them as raw string literals + reflection tables to stdout (redirected to shader_sources.inl by cmake)
#include <cstring>
#include "ubo_flatten.h"
#include <vector>

#ifdef _MSC_VER
#pragma warning(push, 0)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_INCLUDE_IMPLEMENTATION
#define STB_INCLUDE_LINE_NONE
#include "stb_include.h"
#ifdef _MSC_VER
#pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

static std::string file_dir(const char *path)
{
    const char *start1 = strrchr(path, '/');
    const char *start2 = strrchr(path, '\\');

    const char *start;
    if (start1 && start2)
    {
        start = (start1 > start2) ? start1 : start2;
    }
    else
    {
        start = start1 ? start1 : (start2 ? start2 : path);
    }

    return { path, start };
}

static std::string file_name(const char *path)
{
    const char *start1 = strrchr(path, '/');
    const char *start2 = strrchr(path, '\\');

    const char *start;
    if (start1 && start2)
    {
        start = (start1 > start2) ? start1 + 1 : start2 + 1;
    }
    else
    {
        start = start1 ? start1 + 1 : (start2 ? start2 + 1 : path);
    }

    return start;
}

static std::string pretty_name(const char *path)
{
    std::string result = file_name(path);

    auto pos = result.rfind('.');
    if (pos != std::string::npos)
    {
        result[pos] = '_';
    }

    return result;
}

static std::string pretty_name_120(const char *path)
{
    std::string result = file_name(path);

    auto pos = result.rfind('.');
    if (pos == std::string::npos)
    {
        return result + "_120";
    }

    return result.substr(0, pos) + "_120_" + result.substr(pos + 1);
}

static void write_shader_source(std::ostream &out, const std::string &symbol, const std::string &source)
{
    std::string delim = "GLSL";
    for (int n = 0; source.find(")" + delim + "\"") != std::string::npos; n++)
    {
        delim = "GLSL" + std::to_string(n);
    }

    out << "\nstatic const char s_" << symbol << "[] = R\"" << delim << "(\n"
        << source
        << ")" << delim << "\";\n";
}

struct shader_data
{
    std::string file_name; // lightmapped.frag
    std::string symbol; // lightmapped_frag
    std::string symbol120; // lightmapped_120_frag
    std::string source; // glsl 1.40 source
    std::string source120; // glsl 1.20 source
    shader_reflection reflection;
};

static bool ends_with(const std::string &s, const char *suffix)
{
    size_t n = strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

int main(int argc, char **argv)
{
    std::vector<shader_data> shaders;

    for (int i = 1; i < argc; i++)
    {
        char *path = argv[i];

        char error[256];
        char *data = stb_include_file(path, nullptr, const_cast<char *>(file_dir(path).c_str()), error);
        if (!data)
        {
            std::cerr << error;
            return 1;
        }

        std::string raw = data;
        free(data);

        shader_data shader;
        shader.file_name = file_name(path);
        shader.symbol = pretty_name(path);
        shader.symbol120 = pretty_name_120(path);

        bool is_vertex = ends_with(shader.file_name, ".vert");

        if (!process_shader(path, is_vertex, shader.symbol, raw, shader.source, shader.source120, shader.reflection))
        {
            return 1;
        }

        shaders.push_back(std::move(shader));
    }

    std::cout << "// automatically generated\n";

    write_reflection(std::cout);

    for (const shader_data &shader : shaders)
    {
        write_shader_source(std::cout, shader.symbol, shader.source);
        write_shader_source(std::cout, shader.symbol120, shader.source120);
    }

    std::cout << "\nstatic const ShaderData s_shaderData[] =\n{\n";
    for (const shader_data &shader : shaders)
    {
        std::cout << "{\"" << shader.file_name << "\","
                  << "s_" << shader.symbol << ",sizeof(s_" << shader.symbol << ")-1,"
                  << "s_" << shader.symbol120 << ",sizeof(s_" << shader.symbol120 << ")-1,";

        if (shader.reflection.attrib_count)
        {
            std::cout << "s_shaderAttribs_" << shader.symbol << "," << shader.reflection.attrib_count << ",";
        }
        else
        {
            std::cout << "nullptr,0,";
        }

        if (shader.reflection.sampler_count)
        {
            std::cout << "s_shaderSamplers_" << shader.symbol << "," << shader.reflection.sampler_count << ",";
        }
        else
        {
            std::cout << "nullptr,0,";
        }

        if (shader.reflection.ubo_count)
        {
            std::cout << "s_shaderUbos_" << shader.symbol << "," << shader.reflection.ubo_count;
        }
        else
        {
            std::cout << "nullptr,0";
        }

        std::cout << "},\n";
    }
    std::cout << "};\n";

    return 0;
}
