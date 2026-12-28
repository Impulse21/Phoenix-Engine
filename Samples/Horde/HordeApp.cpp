#include "HordeApp.h"

#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/CVar.h>
#include <PhxEngine/IO/IOQueue.h>
#include <PhxEngine/RHI/RHI.h>
#include <PhxEngine/VFS/VFS.h>

#include <PhxEngine/Platform/EntryPoint.h>
#include <PhxEngine/Runtime.h>

#include <PhxEngine/ECS/EntityId.h>
#include <PhxEngine/ECS/LinearStorage.h>
#include <PhxEngine/ECS/SparseSet.h>

#include "WorldComponents.h"
#include "HordeLevelFactory.h"

using namespace phx;
using namespace horde;

namespace
{
    // TODO: I don't think I need this
    enum RenderViewKind : u32
    {
        Camera = 0,
        SunShadow,
    };
}  // namespace

PHX_DEFINE_APP(HordeApp);

PHX_CVAR_BOOL(use_debug_level, false, "Flag to switch to debug level for GPU debugging");

const char* horde::HordeApp::GetName() const { return "PhxHorde"; }

void horde::HordeApp::OnInit()
{
    // -- Set up mount mounts ---
    VFS::Mount("shaders://", PHX_SHADER_SOURCE_DIR);
    VFS::Mount("assets://", PHX_ASSET_SOURCE_DIR);
    VFS::Mount("assets_core://", PHX_ASSET_CORE_SOURCE_DIR);

    // Headless still builds and updates the world, it just never draws it.
    if (!Runtime::IsHeadless())
    {
        PHX_LOG_INFO(Log::Channels::App, "Initializing Renderer");
        if (!m_renderer.Initialize())
        {
            PHX_LOG_ERROR(Log::Channels::App, "HordeRenderer::Initialize failed");
            return;
        }
    }

    // Headless has no staging heap, so the range is empty and only memory reads work.
    IO::Initialize({ .staging_buffer = m_renderer.GetIoStagingRange() });

    if (CVar_use_debug_level.Get())
    {
        PHX_LOG_INFO(Log::Channels::App, "Buildinging primitives test");
        m_main_camera_id = BuildPrimitiveTests(m_world);
    }
    else
    {
        PHX_LOG_INFO(Log::Channels::App, "Building blockout level");
        m_main_camera_id = BuildBlockoutLevel(m_world);
    }
}

void horde::HordeApp::OnShutdown()
{
    // Before the renderer, which owns the staging heap.
    IO::Shutdown();

    if (!Runtime::IsHeadless())
        m_renderer.Shutdown();
}

void horde::HordeApp::FramePreRender(phx::Jobs::Barrier& /*frame_barrier*/)
{
    if (Runtime::IsHeadless())
        return;

    m_frame_data = phx::Memory::FrameNew<FrameData>();

    // include Build Views
    // Build Views
    m_renderer.PreRender(m_world, m_main_camera_id, *m_frame_data);
}

void horde::HordeApp::FrameUpdate(float dt, phx::Jobs::Barrier& /*frame_barrier*/)
{
    Update(dt);
}

void horde::HordeApp::FrameRender(phx::Jobs::Barrier& /*frame_barrier*/)
{
    if (Runtime::IsHeadless())
        return;

    m_renderer.Render(*m_frame_data);
}

void horde::HordeApp::Update(float)
{
}

