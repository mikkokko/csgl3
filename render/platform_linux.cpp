#include "stdafx.h"
#include "platform.h"

#if defined(__linux__) || defined(__APPLE__)

#include <dlfcn.h>

#if defined(__linux__)
#include <link.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <CoreFoundation/CoreFoundation.h>
#else
#error
#endif

#if !defined(__i386__)
#error
#endif

namespace Render
{

typedef void *(*GetDecalTexture_t)(int index);

static Vector3 *s_origin, *s_forward, *s_right, *s_up;
static void **s_currententity;

static GetDecalTexture_t s_getDecalTexture;

static Lightstyle *s_lightstyle;

// urgh what the fuck!!! we are manually parsing symtab
// FIXME: no way to get these from memory? do we really need to map the file ourselves?
using Symtab = std::vector<std::pair<std::string, void *>>;

static void GetSymtab(const void *addressInModule, Symtab &symbols)
{
    Dl_info info;
    if (!dladdr(addressInModule, &info))
    {
        platformError("Could not get engine load address");
    }

#if defined(__linux__)
    int fd = open(info.dli_fname, O_RDONLY);
    if (fd < 0)
    {
        platformError("Could not open file %s", info.dli_fname);
    }

    off_t fileSize = lseek(fd, 0, SEEK_END);
    void *fileBase = mmap(nullptr, fileSize, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);

    if (fileBase == MAP_FAILED)
    {
        platformError("Could not map file %s", info.dli_fname);
    }

    Elf32_Ehdr *header = (Elf32_Ehdr *)fileBase;
    Elf32_Shdr *sheaders = (Elf32_Shdr *)((uint8_t *)fileBase + header->e_shoff);

    Elf32_Sym *symtab = nullptr;
    size_t symbolCount = 0;
    char *strtab = nullptr;

    for (int i = 0; i < header->e_shnum; i++)
    {
        const Elf32_Shdr &sheader = sheaders[i];
        if (sheader.sh_type == SHT_SYMTAB)
        {
            symtab = (Elf32_Sym *)((uint8_t *)fileBase + sheader.sh_offset);
            symbolCount = sheader.sh_size / sizeof(Elf32_Sym);
            strtab = (char *)((uint8_t *)fileBase + sheaders[sheader.sh_link].sh_offset);
            break;
        }
    }

    if (!symtab)
    {
        platformError("No symtab for %s", info.dli_fname);
    }

    symbols.reserve(symbolCount);

    for (size_t i = 0; i < symbolCount; i++)
    {
        const char *name = &strtab[symtab[i].st_name];
        void *address = (uint8_t *)info.dli_fbase + symtab[i].st_value;
        symbols.emplace_back(name, address);
    }

    munmap(fileBase, fileSize);
#elif defined(__APPLE__)
    const struct mach_header *header = (const struct mach_header *)info.dli_fbase;

    const struct segment_command *textSeg = nullptr;
    const struct segment_command *linkeditSeg = nullptr;
    const struct symtab_command *symtabCmd = nullptr;

    const uint8_t *cmdPtr = (const uint8_t *)(header + 1);
    for (uint32_t i = 0; i < header->ncmds; i++)
    {
        const struct load_command *lc = (const struct load_command *)cmdPtr;
        if (lc->cmd == LC_SEGMENT)
        {
            const struct segment_command *seg = (const struct segment_command *)lc;
            if (strcmp(seg->segname, SEG_TEXT) == 0)
            {
                textSeg = seg;
            }
            else if (strcmp(seg->segname, SEG_LINKEDIT) == 0)
            {
                linkeditSeg = seg;
            }
        }
        else if (lc->cmd == LC_SYMTAB)
        {
            symtabCmd = (const struct symtab_command *)lc;
        }

        cmdPtr += lc->cmdsize;
    }

    if (!textSeg || !linkeditSeg || !symtabCmd)
    {
        platformError("No symtab for %s", info.dli_fname);
    }

    uintptr_t slide = (uintptr_t)header - textSeg->vmaddr;
    uintptr_t linkeditBase = slide + linkeditSeg->vmaddr - linkeditSeg->fileoff;

    const struct nlist *symtab = (const struct nlist *)(linkeditBase + symtabCmd->symoff);
    const char *strtab = (const char *)(linkeditBase + symtabCmd->stroff);

    symbols.reserve(symtabCmd->nsyms);

    for (uint32_t i = 0; i < symtabCmd->nsyms; i++)
    {
        const struct nlist &sym = symtab[i];

        if ((sym.n_type & N_STAB) != 0 || (sym.n_type & N_TYPE) != N_SECT)
        {
            continue;
        }

        if (sym.n_un.n_strx <= 0 || (uint32_t)sym.n_un.n_strx >= symtabCmd->strsize)
        {
            continue;
        }

        const char *name = &strtab[sym.n_un.n_strx];
        if (name[0] == '_')
        {
            name++;
        }

        void *address = (void *)(slide + sym.n_value);
        symbols.emplace_back(name, address);
    }
#else
#error
#endif
}

static void *SymbolAddress(const Symtab &symbols, const char *name)
{
    for (auto &symbol : symbols)
    {
        if (symbol.first == name)
        {
            return symbol.second;
        }
    }

    platformError("Could not find symbol %s", name);
}

static void GetViewVariablePointers(const Symtab &symbols)
{
    s_origin = (Vector3 *)SymbolAddress(symbols, "r_origin");
    s_forward = (Vector3 *)SymbolAddress(symbols, "vpn");
    s_right = (Vector3 *)SymbolAddress(symbols, "vright");
    s_up = (Vector3 *)SymbolAddress(symbols, "vup");
}

static void GetCurrentEntityPointer(const Symtab &symbols)
{
    s_currententity = (void **)SymbolAddress(symbols, "currententity");
}

static void FindGetDecalTexture(const Symtab &symbols)
{
    s_getDecalTexture = (GetDecalTexture_t)SymbolAddress(symbols, "Draw_DecalTexture");
}

static void FindLightstyle(const Symtab &symbols)
{
    s_lightstyle = (Lightstyle *)SymbolAddress(symbols, "cl_lightstyle");
}

void platformInit(void *pfnGetViewInfo, void *, void *)
{
    Symtab symbols;
    GetSymtab(pfnGetViewInfo, symbols);

    GetViewVariablePointers(symbols);
    GetCurrentEntityPointer(symbols);
    FindGetDecalTexture(symbols);
    FindLightstyle(symbols);
}

[[noreturn]] void platformError(const char *format, ...)
{
    va_list ap;
    char buffer[4096];

    va_start(ap, format);
    Q_vsprintf(buffer, format, ap);
    va_end(ap);

    fprintf(stderr, PRODUCT_NAME ": %s\n", buffer);

#if defined(__linux__)
    // display a message box if we can
    // i don't want to link to sdl2 directly nor do i want it as a build dependency
    void *libSDL2 = dlopen("libSDL2-2.0.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (libSDL2)
    {
        typedef int (*SDL_ShowSimpleMessageBox_t)(uint32_t flags, const char *title, const char *message, void *window);
        SDL_ShowSimpleMessageBox_t SDL_ShowSimpleMessageBox = (SDL_ShowSimpleMessageBox_t)dlsym(libSDL2, "SDL_ShowSimpleMessageBox");

        if (SDL_ShowSimpleMessageBox)
        {
            SDL_ShowSimpleMessageBox(0, PRODUCT_NAME, buffer, NULL);
        }

        dlclose(libSDL2);
    }
#elif defined(__APPLE__)
    CFStringRef header = CFStringCreateWithCString(kCFAllocatorDefault, PRODUCT_NAME, kCFStringEncodingUTF8);
    CFStringRef message = CFStringCreateWithCString(kCFAllocatorDefault, buffer, kCFStringEncodingUTF8);

    CFOptionFlags result;
    CFUserNotificationDisplayAlert(0,
        kCFUserNotificationStopAlertLevel,
        NULL,
        NULL,
        NULL,
        header,
        message,
        NULL,
        NULL,
        NULL,
        &result);

    CFRelease(header);
    CFRelease(message);
#else
#error
#endif

    exit(1);
}

void platformSetViewInfo(
    const Vector3 &origin,
    const Vector3 &forward,
    const Vector3 &right,
    const Vector3 &up)
{
    GL3_ASSERT(s_origin && s_forward && s_right && s_up);
    *s_origin = origin;
    *s_forward = forward;
    *s_right = right;
    *s_up = up;
}

void platformSetCurrentEntity(void *entity)
{
    GL3_ASSERT(s_currententity);
    *s_currententity = entity;
}

void *platformGetDecalTexture(int index)
{
    GL3_ASSERT(s_getDecalTexture);
    return s_getDecalTexture(index);
}

const Lightstyle &platformLightstyleString(int style)
{
    GL3_ASSERT(style >= 0 && style < MAX_LIGHTSTYLES);
    return s_lightstyle[style];
}

}

#endif
