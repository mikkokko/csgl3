#include "ubo_flatten.h"
#include <cctype>
#include <cstdlib>
#include <map>
#include <sstream>
#include <vector>

struct type_props
{
    const char *glsl_name;
    const char *enum_name;
    int align;
    int size;
};

struct sampler_props
{
    const char *glsl_name;
    const char *func120;
};

struct ubo_member
{
    std::string type;
    std::string name;
    bool is_array = false;
    int count = 1;
    int offset = 0;

    bool operator==(const ubo_member &o) const
    {
        return type == o.type && name == o.name && is_array == o.is_array && count == o.count;
    }
};

struct ubo_layout
{
    std::string block_name;
    int binding = -1;
    std::vector<ubo_member> members;
};

// same name can have different layouts, e.g. brush and studio ModelConstants
struct block_group
{
    std::string name;
    std::vector<ubo_layout> variants;
};

struct binding_entry
{
    std::string name;
    int slot;
};

struct shader_entry
{
    std::string pretty;
    std::vector<std::pair<int, int>> ubos; // (group index, variant index)
    std::vector<binding_entry> attribs;
    std::vector<binding_entry> samplers;
};

enum class token_kind
{
    directive,
    word,
    punct,
};

struct token
{
    token_kind kind;
    size_t start;
    size_t end;
};

// FIXME: tied to shader.h UboType
static const type_props s_type_props[] = {
    { "float", "UboType::Float", 4, 4 },
    { "int", "UboType::Int", 4, 4 },
    { "bool", "UboType::Bool", 4, 4 },
    { "vec2", "UboType::Vec2", 8, 8 },
    { "vec3", "UboType::Vec3", 16, 12 },
    { "vec4", "UboType::Vec4", 16, 16 },
    { "mat4", "UboType::Mat4", 16, 64 },
    { "mat3x4", "UboType::Mat3x4", 16, 48 },
};

static const sampler_props s_sampler_props[] = {
    { "sampler1D", "texture1D" },
    { "sampler2D", "texture2D" },
    { "sampler3D", "texture3D" },
    { "samplerCube", "textureCube" },
    { "sampler1DShadow", "shadow1D" },
    { "sampler2DShadow", "shadow2D" },
};

static std::vector<block_group> s_block_groups;
static std::vector<shader_entry> s_shaders;

static bool fail(const char *path, const std::string &msg)
{
    std::cerr << path << ": " << msg << "\n";
    return false;
}

static bool is_ident(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

static const type_props *find_type(const std::string &name)
{
    for (const type_props &props : s_type_props)
    {
        if (name == props.glsl_name)
        {
            return &props;
        }
    }

    return nullptr;
}

static const char *find_sampler_func120(const std::string &name)
{
    for (const sampler_props &props : s_sampler_props)
    {
        if (name == props.glsl_name)
        {
            return props.func120;
        }
    }

    return nullptr;
}

static std::vector<token> tokenize(const std::string &text)
{
    std::vector<token> tokens;
    bool at_line_start = true;
    size_t i = 0;

    while (i < text.size())
    {
        char c = text[i];

        if (c == '\n')
        {
            at_line_start = true;
            i++;
        }
        else if (c == ' ' || c == '\t' || c == '\r')
        {
            i++;
        }
        else if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
        {
            i = text.find('\n', i + 2);
            if (i == std::string::npos)
            {
                break;
            }
        }
        else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*')
        {
            size_t end = text.find("*/", i + 2);
            size_t stop = (end == std::string::npos) ? text.size() : end;
            if (text.find('\n', i + 2) < stop)
            {
                at_line_start = true;
            }
            i = (end == std::string::npos) ? text.size() : end + 2;
        }
        else if (c == '#' && at_line_start)
        {
            size_t end = text.find('\n', i);
            if (end == std::string::npos)
            {
                end = text.size();
            }
            tokens.push_back({ token_kind::directive, i, end });
            at_line_start = false;
            i = end;
        }
        else if (is_ident(c))
        {
            size_t start = i++;
            while (i < text.size() && is_ident(text[i]))
            {
                i++;
            }
            tokens.push_back({ token_kind::word, start, i });
            at_line_start = false;
        }
        else
        {
            tokens.push_back({ token_kind::punct, i, i + 1 });
            at_line_start = false;
            i++;
        }
    }

    return tokens;
}

struct patcher
{
    const std::string &src;
    std::string out;
    size_t cursor = 0;

    explicit patcher(const std::string &src)
        : src(src)
    {
        out.reserve(src.size());
    }

    void replace(size_t start, size_t end, const std::string &with)
    {
        out.append(src, cursor, start - cursor);
        out.append(with);
        cursor = end;
    }

    std::string finish()
    {
        out.append(src, cursor, src.size() - cursor);
        if (!out.empty() && out.back() != '\n')
        {
            out.push_back('\n');
        }
        return std::move(out);
    }
};

struct shader_context
{
    const char *path;
    bool is_vertex;
    const std::string &raw;
    std::vector<token> tokens;
    std::map<std::string, std::string> defines;
    std::map<std::string, const char *> sampler_funcs;
    std::vector<binding_entry> ubo_bindings;
    shader_entry entry;
    patcher p140;
    patcher p120;

    shader_context(const char *path, bool is_vertex, const std::string &pretty, const std::string &raw)
        : path{ path }
        , is_vertex{ is_vertex }
        , raw{ raw }
        , tokens{ tokenize(raw) }
        , p140{ raw }
        , p120{ raw }
    {
        entry.pretty = pretty;
    }

    bool tok_is(size_t idx, const char *s) const
    {
        return idx < tokens.size() && raw.compare(tokens[idx].start, tokens[idx].end - tokens[idx].start, s) == 0;
    }

    std::string tok_str(size_t idx) const
    {
        return raw.substr(tokens[idx].start, tokens[idx].end - tokens[idx].start);
    }
};

static void parse_define(const std::string &raw, const token &tok, std::map<std::string, std::string> &defines)
{
    std::string line = raw.substr(tok.start + 1, tok.end - tok.start - 1);
    size_t comment = line.find("//");
    if (comment != std::string::npos)
    {
        line.resize(comment);
    }

    std::istringstream ss(line);
    std::string kw, name, val, extra;
    if ((ss >> kw >> name >> val) && kw == "define" && !(ss >> extra) && name.find('(') == std::string::npos)
    {
        defines[name] = val;
    }
}

static bool resolve_int(const std::map<std::string, std::string> &defines, const std::string &tok, int &result, int depth = 0)
{
    if (depth > 8 || tok.empty())
    {
        return false;
    }

    if (std::isdigit(static_cast<unsigned char>(tok[0])))
    {
        char *end = nullptr;
        long val = std::strtol(tok.c_str(), &end, 10);
        if (*end == '\0')
        {
            result = static_cast<int>(val);
            return true;
        }

        return false;
    }

    auto it = defines.find(tok);
    return it != defines.end() && resolve_int(defines, it->second, result, depth + 1);
}

static bool compute_std140(const char *path, ubo_layout &layout)
{
    int offset = 0;

    for (ubo_member &member : layout.members)
    {
        const type_props *props = find_type(member.type);
        int align = props->align;
        int size = props->size;

        if (member.is_array)
        {
            if ((size % 16) != 0)
            {
                return fail(path, layout.block_name + "." + member.name + ": bad array stride");
            }

            align = 16;
            size *= member.count;
        }

        offset = (offset + align - 1) & ~(align - 1);
        member.offset = offset;
        offset += size;
    }

    return true;
}

static std::pair<int, int> register_layout(const ubo_layout &layout)
{
    for (size_t i = 0; i < s_block_groups.size(); i++)
    {
        if (s_block_groups[i].name != layout.block_name)
        {
            continue;
        }

        for (size_t j = 0; j < s_block_groups[i].variants.size(); j++)
        {
            const ubo_layout &v = s_block_groups[i].variants[j];
            if (v.binding == layout.binding && v.members == layout.members)
            {
                return { static_cast<int>(i), static_cast<int>(j) };
            }
        }

        s_block_groups[i].variants.push_back(layout);
        return { static_cast<int>(i), static_cast<int>(s_block_groups[i].variants.size() - 1) };
    }

    s_block_groups.push_back({ layout.block_name, { layout } });
    return { static_cast<int>(s_block_groups.size() - 1), 0 };
}

static bool add_unique_binding(const char *path, const char *kind, std::vector<binding_entry> &entries, const std::string &name, int slot)
{
    for (const binding_entry &existing : entries)
    {
        if (existing.name == name || existing.slot == slot)
        {
            return fail(path, std::string("duplicate ") + kind + " '" + name + "' / slot " + std::to_string(slot));
        }
    }

    entries.push_back({ name, slot });
    return true;
}

struct layout_quals
{
    bool std140 = false;
    int location = -1;
    int binding = -1;
};

static bool parse_layout(const shader_context &ctx, size_t &i, layout_quals &quals)
{
    if (!ctx.tok_is(i + 1, "("))
    {
        return fail(ctx.path, "bad layout(...)");
    }

    size_t j = i + 2;
    while (j < ctx.tokens.size() && !ctx.tok_is(j, ")"))
    {
        if (ctx.tok_is(j, "std140"))
        {
            quals.std140 = true;
            j++;
        }
        else if ((ctx.tok_is(j, "location") || ctx.tok_is(j, "binding")) && ctx.tok_is(j + 1, "=") && j + 2 < ctx.tokens.size())
        {
            int slot = -1;
            if (!resolve_int(ctx.defines, ctx.tok_str(j + 2), slot))
            {
                return fail(ctx.path, "bad layout slot");
            }

            (ctx.tok_is(j, "location") ? quals.location : quals.binding) = slot;
            j += 3;
        }
        else
        {
            return fail(ctx.path, "unsupported layout qualifier '" + ctx.tok_str(j) + "'");
        }

        if (ctx.tok_is(j, ","))
        {
            j++;
        }
        else if (!ctx.tok_is(j, ")"))
        {
            return fail(ctx.path, "bad layout(...)");
        }
    }

    if (!ctx.tok_is(j, ")"))
    {
        return fail(ctx.path, "bad layout(...)");
    }

    i = j;
    return true;
}

static bool parse_ubo(shader_context &ctx, size_t layout_start, size_t &i, int binding)
{
    if (!ctx.tok_is(i, "uniform")
        || i + 2 >= ctx.tokens.size()
        || ctx.tokens[i + 1].kind != token_kind::word
        || !ctx.tok_is(i + 2, "{"))
    {
        return fail(ctx.path, "bad UBO declaration");
    }

    ubo_layout layout;
    layout.block_name = ctx.tok_str(i + 1);
    layout.binding = binding;

    if (!add_unique_binding(ctx.path, "UBO", ctx.ubo_bindings, layout.block_name, binding))
    {
        return false;
    }

    std::string flat120;
    size_t j = i + 3;

    while (j < ctx.tokens.size() && !ctx.tok_is(j, "}"))
    {
        if (ctx.tokens[j].kind != token_kind::word || j + 2 >= ctx.tokens.size())
        {
            return fail(ctx.path, layout.block_name + ": bad UBO member");
        }

        ubo_member member;
        member.type = ctx.tok_str(j);
        member.name = ctx.tok_str(j + 1);

        if (!find_type(member.type))
        {
            return fail(ctx.path, layout.block_name + ": unsupported member type " + member.type);
        }

        j += 2;
        if (ctx.tok_is(j, "["))
        {
            if (!ctx.tok_is(j + 2, "]") || !resolve_int(ctx.defines, ctx.tok_str(j + 1), member.count) || member.count <= 0)
            {
                return fail(ctx.path, layout.block_name + "." + member.name + ": bad array size");
            }

            member.is_array = true;
            j += 3;
        }

        if (!ctx.tok_is(j, ";"))
        {
            return fail(ctx.path, layout.block_name + "." + member.name + ": expected ;");
        }

        if (!flat120.empty())
        {
            flat120.push_back('\n');
        }
        flat120 += "uniform " + member.type + " " + member.name;
        if (member.is_array)
        {
            flat120 += "[" + std::to_string(member.count) + "]";
        }
        flat120.push_back(';');

        layout.members.push_back(std::move(member));
        j++;
    }

    if (!ctx.tok_is(j, "}") || !ctx.tok_is(j + 1, ";") || layout.members.empty())
    {
        return fail(ctx.path, layout.block_name + ": bad UBO block");
    }

    if (!compute_std140(ctx.path, layout))
    {
        return false;
    }

    ctx.p140.replace(layout_start, ctx.tokens[i].start, "layout(std140) ");
    ctx.p120.replace(layout_start, ctx.tokens[j + 1].end, flat120);

    ctx.entry.ubos.push_back(register_layout(layout));
    i = j + 1;
    return true;
}

bool process_shader(
    const char *path,
    bool is_vertex,
    const std::string &pretty,
    const std::string &raw,
    std::string &source140,
    std::string &source120,
    shader_reflection &reflection)
{
    shader_context ctx(path, is_vertex, pretty, raw);

    int brace_depth = 0;
    int paren_depth = 0;

    for (size_t i = 0; i < ctx.tokens.size(); i++)
    {
        const token &tok = ctx.tokens[i];

        if (tok.kind == token_kind::directive)
        {
            parse_define(raw, tok, ctx.defines);
            continue;
        }

        if (brace_depth == 0 && paren_depth == 0 && tok.kind == token_kind::word)
        {
            if (ctx.tok_is(i, "layout"))
            {
                size_t layout_start = tok.start;
                layout_quals quals;
                if (!parse_layout(ctx, i, quals))
                {
                    return false;
                }

                size_t j = i + 1;

                if (quals.std140)
                {
                    if (quals.location != -1 || quals.binding == -1)
                    {
                        return fail(path, "UBO requires layout(std140, binding = ...)");
                    }

                    i = j;
                    if (!parse_ubo(ctx, layout_start, i, quals.binding))
                    {
                        return false;
                    }
                    continue;
                }

                if (quals.location != -1 && quals.binding == -1)
                {
                    if (!is_vertex || !ctx.tok_is(j, "in") || !ctx.tok_is(j + 3, ";"))
                    {
                        return fail(path, "unsupported layout(location = ...)");
                    }

                    if (!add_unique_binding(path, "vertex attribute", ctx.entry.attribs, ctx.tok_str(j + 2), quals.location))
                    {
                        return false;
                    }

                    ctx.p140.replace(layout_start, ctx.tokens[j].start, "");
                    ctx.p120.replace(layout_start, ctx.tokens[j].end, "attribute");
                    i = j + 3;
                    continue;
                }

                if (quals.binding != -1 && quals.location == -1)
                {
                    if (!ctx.tok_is(j, "uniform") || !ctx.tok_is(j + 3, ";"))
                    {
                        return fail(path, "unsupported layout(binding = ...)");
                    }

                    std::string sampler_type = ctx.tok_str(j + 1);
                    const char *func120 = find_sampler_func120(sampler_type);
                    if (!func120)
                    {
                        return fail(path, "unsupported sampler type '" + sampler_type + "'");
                    }

                    std::string name = ctx.tok_str(j + 2);
                    if (!add_unique_binding(path, "sampler", ctx.entry.samplers, name, quals.binding))
                    {
                        return false;
                    }

                    ctx.sampler_funcs[name] = func120;
                    ctx.p140.replace(layout_start, ctx.tokens[j].start, "");
                    ctx.p120.replace(layout_start, ctx.tokens[j].start, "");
                    i = j + 3;
                    continue;
                }

                return fail(path, "unsupported layout(...)");
            }

            if (ctx.tok_is(i, "in"))
            {
                if (is_vertex)
                {
                    return fail(path, "vertex input missing layout(location = ...)");
                }
                ctx.p120.replace(tok.start, tok.end, "varying");
                continue;
            }

            if (ctx.tok_is(i, "out"))
            {
                if (is_vertex)
                {
                    ctx.p120.replace(tok.start, tok.end, "varying");
                    continue;
                }

                if (!ctx.tok_is(i + 3, ";"))
                {
                    return fail(path, "unsupported fragment output");
                }

                ctx.p120.replace(tok.start, ctx.tokens[i + 3].end, "#define " + ctx.tok_str(i + 2) + " gl_FragColor");
                i += 3;
                continue;
            }

            if (ctx.tok_is(i, "uniform") && i + 2 < ctx.tokens.size())
            {
                if (find_sampler_func120(ctx.tok_str(i + 1)) || ctx.tok_is(i + 2, "{"))
                {
                    return fail(path, "'" + ctx.tok_str(i + 1) + "' missing layout(...)");
                }
            }
        }

        if (tok.kind == token_kind::word && ctx.tok_is(i, "texture") && ctx.tok_is(i + 1, "(") && i + 2 < ctx.tokens.size())
        {
            std::string sampler = ctx.tok_str(i + 2);
            auto it = ctx.sampler_funcs.find(sampler);
            if (it == ctx.sampler_funcs.end())
            {
                return fail(path, "unknown sampler '" + sampler + "' in texture()");
            }
            ctx.p120.replace(tok.start, tok.end, it->second);
            continue;
        }

        if (tok.kind == token_kind::punct)
        {
            char c = raw[tok.start];
            if (c == '{')
            {
                brace_depth++;
            }
            else if (c == '}' && brace_depth > 0)
            {
                brace_depth--;
            }
            else if (c == '(')
            {
                paren_depth++;
            }
            else if (c == ')' && paren_depth > 0)
            {
                paren_depth--;
            }
        }
    }

    source140 = ctx.p140.finish();
    source120 = ctx.p120.finish();

    reflection.attrib_count = static_cast<int>(ctx.entry.attribs.size());
    reflection.sampler_count = static_cast<int>(ctx.entry.samplers.size());
    reflection.ubo_count = static_cast<int>(ctx.entry.ubos.size());

    s_shaders.push_back(std::move(ctx.entry));
    return true;
}

static std::string layout_symbol(const block_group &group, int variant_index)
{
    return (group.variants.size() == 1) ? group.name : (group.name + "_" + std::to_string(variant_index));
}

static void write_bindings(std::ostream &out, const char *kind, const std::string &pretty, const std::vector<binding_entry> &entries)
{
    if (entries.empty())
    {
        return;
    }

    out << "\nstatic const ShaderBinding s_shader" << kind << "_" << pretty << "[] = {\n";
    for (const binding_entry &entry : entries)
    {
        out << "    { \"" << entry.name << "\", " << entry.slot << " },\n";
    }
    out << "};\n";
}

void write_reflection(std::ostream &out)
{
    for (const block_group &group : s_block_groups)
    {
        for (size_t i = 0; i < group.variants.size(); i++)
        {
            const ubo_layout &layout = group.variants[i];
            std::string symbol = layout_symbol(group, static_cast<int>(i));

            out << "\nstatic const UboMember s_ubo_" << symbol << "[] = {\n";
            for (const ubo_member &member : layout.members)
            {
                out << "    { \"" << member.name << "\", " << find_type(member.type)->enum_name
                    << ", " << member.count << ", " << member.offset << " },\n";
            }
            out << "};\n\n";

            out << "static const UboLayout s_layout_" << symbol << " = { \"" << group.name << "\", "
                << "s_ubo_" << symbol << ", " << layout.members.size() << ", " << layout.binding << " };\n";
        }
    }

    for (const shader_entry &shader : s_shaders)
    {
        if (shader.ubos.empty())
        {
            continue;
        }

        out << "static const UboLayout *const s_shaderUbos_" << shader.pretty << "[] = { ";
        for (size_t i = 0; i < shader.ubos.size(); i++)
        {
            const block_group &group = s_block_groups[shader.ubos[i].first];
            out << (i ? ", " : "") << "&s_layout_" << layout_symbol(group, shader.ubos[i].second);
        }
        out << " };\n";
    }

    for (const shader_entry &shader : s_shaders)
    {
        write_bindings(out, "Attribs", shader.pretty, shader.attribs);
        write_bindings(out, "Samplers", shader.pretty, shader.samplers);
    }
}
