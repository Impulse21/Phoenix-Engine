// PhxCook: offline cook for the asset pipeline (Docs/asset-pipeline-kits-levels-components.md).
// Tools/Pipeline/phx_build.py decides what is stale and runs this once per kit or level:
//
//   PhxCook kit   -cook_in=<name>.kit.glb -cook_manifest=<name>.kit.manifest.json -cook_out=<dir>
//   PhxCook level -cook_in=<name>.level.json -cook_kits=<dir> -cook_out=<dir>
//
// The exit code is what phx_build.py checks: 0 means cooked. Anything else
// means failed, and the script does not write the stamp.
//
// The tool has its own main() instead of going through Runtime, because it needs
// no window, RHI or frame loop, and it has to return an exit code.

#include "KitCook.h"
#include "LevelCook.h"

#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/CVar.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/Thread.h>
#include <PhxEngine/Core/SystemTime.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Memory/Memory.h>
#include <PhxEngine/VFS/VFS.h>

#include <cstdio>
#include <cstring>

using namespace phx;

PHX_CVAR_STRING(cook_in,       "", "Input file: <name>.kit.glb for 'kit', <name>.level.json for 'level'");
PHX_CVAR_STRING(cook_manifest, "", "Kit manifest (<name>.kit.manifest.json). Used by 'kit' only");
PHX_CVAR_STRING(cook_kits,     "", "Directory of cooked kit tables that a level resolves piece names against. Used by 'level' only");
PHX_CVAR_STRING(cook_out,      "", "Output directory for cooked files");

namespace
{
    enum ExitCode : int
    {
        Exit_Success    = 0,
        Exit_CookFailed = 1,
        Exit_BadUsage   = 2,
    };

    enum class CookMode
    {
        Invalid,
        Kit,
        Level,
    };

    CookMode ParseMode(int argc, char* argv[])
    {
        if (argc < 2)
            return CookMode::Invalid;

        if (std::strcmp(argv[1], "kit") == 0)
            return CookMode::Kit;
        if (std::strcmp(argv[1], "level") == 0)
            return CookMode::Level;

        return CookMode::Invalid;
    }

    void PrintUsage()
    {
        std::fprintf(stderr,
            "usage:\n"
            "  PhxCook kit   -cook_in=<kit.glb> -cook_manifest=<kit.manifest.json> -cook_out=<dir>\n"
            "  PhxCook level -cook_in=<level.json> -cook_kits=<dir> -cook_out=<dir>\n");
    }

    // Logs which CVar is missing so the failure points at the command line.
    bool Require(const CVarTyped<const char*>& cvar)
    {
        const char* value = cvar.Get();
        if (value && value[0] != '\0')
            return true;

        PHX_LOG_ERROR(Log::Channels::App, "Missing required argument -{}=...  ({})", cvar.name, cvar.description);
        return false;
    }

    // Each cook checks its own required arguments first. A missing argument is a usage error, not a cook failure.
    // Require() goes first in each && so that every missing argument is reported, not only the first.
    int RunKit()
    {
        bool ok = true;
        ok = Require(CVar_cook_in)       && ok;
        ok = Require(CVar_cook_manifest) && ok;
        ok = Require(CVar_cook_out)      && ok;
        if (!ok)
            return Exit_BadUsage;

        const cook::KitCookArgs args = {
            .glb_path       = CVar_cook_in.Get(),
            .manifest_path  = CVar_cook_manifest.Get(),
            .out_dir        = CVar_cook_out.Get(),
        };

        return cook::CookKit(args) ? Exit_Success : Exit_CookFailed;
    }

    int RunLevel()
    {
        bool ok = true;
        ok = Require(CVar_cook_in)   && ok;
        ok = Require(CVar_cook_kits) && ok;
        ok = Require(CVar_cook_out)  && ok;
        if (!ok)
            return Exit_BadUsage;

        const cook::LevelCookArgs args = {
            .level_json_path = CVar_cook_in.Get(),
            .kits_dir        = CVar_cook_kits.Get(),
            .out_dir         = CVar_cook_out.Get(),
        };

        return cook::CookLevel(args) ? Exit_Success : Exit_CookFailed;
    }
}

int main(int argc, char* argv[])
{
    const CookMode mode = ParseMode(argc, argv);
    if (mode == CookMode::Invalid)
    {
        PrintUsage();
        return Exit_BadUsage;
    }

    // -- Bring-up: same order as Runtime::Initialize, minus window and RHI ---
    CVar::Initialize(Span<char*>(argv, argc));
    Log::Initialize();
    Thread::Initialize();
    SystemTime::Initialize();
    Memory::Initialize();
    Jobs::Initialize();
    VFS::Initialize();

    int exit_code = Exit_BadUsage;
    switch (mode)
    {
        case CookMode::Kit:     exit_code = RunKit();   break;
        case CookMode::Level:   exit_code = RunLevel(); break;
    }

    // -- Shutdown: same order as Runtime::Shutdown ---
    Jobs::Shutdown();
    VFS::Shutdown();
    Memory::Shutdown();
    Log::Shutdown();
    CVar::Shutdown();

    return exit_code;
}
