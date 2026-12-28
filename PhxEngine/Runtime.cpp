#include "Runtime.h"

#include <PhxEngine/IApplication.h>

#include <PhxEngine/Core/Profile.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/CVar.h>
#include <PhxEngine/Core/CoreSystems.h>
#include <PhxEngine/Core/SystemTime.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Profile.h>

#include <PhxEngine/VFS/VFS.h>
#include <PhxEngine/IO/IOQueue.h>

#include <PhxEngine/Memory/Memory.h>
#include <PhxEngine/Memory/MemoryHelpers.h>

#include <PhxEngine/RHI/RHI.h>

#include <PhxEngine/Platform/OSWindow.h>

using namespace phx;

PHX_CVAR_INT(max_frames, 0, "Max Number of frames");
PHX_CVAR_INT(engine_window_width, 1280, "Initial window width");
PHX_CVAR_INT(engine_window_height, 720, "Initial window height");
PHX_CVAR_BOOL(engine_headless, false, "Run the engine without creating a window or initializing the RHI. Useful for dedicated servers or command-line tools.");
PHX_CVAR_INT(engine_max_fps, 0, "CPU frame rate cap when windowed (0 = uncapped; v-sync still applies)");
PHX_CVAR_INT(engine_headless_max_fps, 60, "CPU frame rate cap in headless mode (0 = uncapped)");

PHX_CVAR_BOOL(rhi_enable_validation, false, "Enable RHI validation layers (if supported by the platform)");
PHX_CVAR_BOOL(rhi_enable_best_practices, true, "Enable best practices validation (if supported by the platform)");
PHX_CVAR_BOOL(rhi_enable_sync_validation, false, "Enable synchronization validation (if supported by the platform)");
PHX_CVAR_BOOL(rhi_enable_gpu_assisted, false, "Enable GPU assisted validation (if supported by the platform) (Warning: Very Expensive!)");

PHX_CVAR_BOOL(rhi_enable_fullscreen, false, "Enable Fullscreen swapchain");
PHX_CVAR_BOOL(rhi_enable_vsync, true, "Enable v-sync");
PHX_CVAR_BOOL(rhi_enable_hdr, false, "Enable enables HDR (if supported by montor)");

namespace
{
    IApplication*   s_app       = nullptr;
    bool            s_running   = false; 
    bool            s_headless  = false;

    u32             s_frame_idx = 0;
    u64             s_max_frames = 0;
    u64             s_frame_count = 0;

    phx::platform::OSWindowHandle s_window;

    int64_t s_last_frame_tick = 0;
    int64_t s_next_frame_tick = 0;   // Limiter deadline; 0 = not pacing.

    // Paces the loop to max_fps using an accumulating deadline: each frame's
    // deadline is the previous one + period, so oversleep jitter averages out
    // instead of drifting the rate down. If we fall more than a frame behind
    // we resync rather than bursting frames to catch up.
    void LimitFrameRate()
    {
        const int max_fps = s_headless
            ? CVar_engine_headless_max_fps.Get()
            : CVar_engine_max_fps.Get();

        if (max_fps <= 0)
        {
            s_next_frame_tick = 0;
            return;
        }

        const int64_t period_ticks = static_cast<int64_t>(
            (1.0 / static_cast<double>(max_fps)) / phx::platform::SystemTime::GetTickDelta());

        const int64_t now_tick = SystemTime::GetCurrentTick();

        if (s_next_frame_tick == 0 || now_tick - s_next_frame_tick > period_ticks)
        {
            s_next_frame_tick = now_tick;
        }
        else if (now_tick < s_next_frame_tick)
        {
            PHX_PROFILE_SCOPE_N("Frame Limiter Wait");
            SystemTime::WaitUntilTick(s_next_frame_tick);
        }

        s_next_frame_tick += period_ticks;
    }
}


void phx::Runtime::Initialize(IApplication* app, Span<char*> args) 
{
    PHX_ASSERT(app);

    PHX_PROFILE_SCOPE

    s_app = app;
    s_running = true;

    CoreSystems::Initialize(args);
    PHX_LOG_INFO(Log::Channels::Engine, "Initialising PhxEngine");
    
    VFS::Mount("engine_shaders://", PHX_ENGINE_SHADER_DIR);

    // Read once: Run and Shutdown must agree with what Initialize created, even if the CVar changes later.
    s_headless = CVar_engine_headless.Get();
    if (s_headless)
    {
        PHX_LOG_INFO(Log::Channels::Engine, "Running in headless mode (no window or RHI)");
    }
    else
    {
        s_window = phx::platform::CreateOSWindow({ 
            .width = static_cast<u32>(CVar_engine_window_width.Get()), 
            .height = static_cast<u32>(CVar_engine_window_height.Get()), 
            .title = s_app->GetName()
        });

        bool success = phx::rhi::Initialize({
            .app_name = s_app->GetName(),
            .viewport = {
                .window_handle = s_window,
                .width         = static_cast<u32>(CVar_engine_window_width.Get()),
                .height        = static_cast<u32>(CVar_engine_window_height.Get()),
                .fullscreen    = CVar_rhi_enable_fullscreen.Get(),
                .v_sync        = CVar_rhi_enable_vsync.Get(),
                .enable_hdr    = CVar_rhi_enable_hdr.Get(),
            },
            .enable_validation = CVar_rhi_enable_validation.Get(),
            .enable_best_practices = CVar_rhi_enable_best_practices.Get(),
            .enable_sync_validation = CVar_rhi_enable_sync_validation.Get(),
            .enable_gpu_assisted = CVar_rhi_enable_gpu_assisted.Get()});

        if (!success)
        {
            PHX_LOG_ERROR(
                Log::Channels::Engine,
                "Failed to initialize RHI. Exiting application");
            std::abort();
        }
    }

    IO::Initialize({});

    s_max_frames = CVar_max_frames.Get();
    if (s_max_frames == 0)
        s_max_frames = ~s_max_frames;

    s_running = true;

    app->OnInit();

    PHX_LOG_INFO(Log::Channels::Engine, "Init complete");    
}

void phx::Runtime::Run() 
{
    PHX_ASSERT(s_app != nullptr);
    PHX_ASSERT(s_running);

    s_last_frame_tick = SystemTime::GetCurrentTick();

    s_running = s_frame_count < s_max_frames;
    
    while (s_running)
    {
        PHX_PROFILE_FRAME();

        // Before polling input so the frame samples input as late as possible.
        LimitFrameRate();

        // No window in headless mode, so the platform layer was never started.
        if (!s_headless)
            phx::platform::PollEvents();

        if (s_window.IsValid() && phx::platform::ShouldClose(s_window))
        {
            RequestExit();
            continue;
        }
        
        const int64_t now_tick = SystemTime::GetCurrentTick();
        const float dt = static_cast<float>(SystemTime::TimeBetweenTicks(s_last_frame_tick, now_tick));
        s_last_frame_tick = now_tick;

        if (!s_headless && !rhi::BeginFrame())
            return;

        {
            Jobs::Barrier prerender_done;
            {

                PHX_PROFILE_SCOPE_N("Frame Pre Render");
                s_app->FramePreRender(prerender_done);
            
            }
            
            PHX_PROFILE_SCOPE_N("Frame Pre Render Wait");
            Jobs::Wait(prerender_done);
        }
        
        Jobs::Barrier frame_done;
        Jobs::Submit([dt, &frame_done]() {
            
            PHX_PROFILE_SCOPE_N("Frame Update");
            s_app->FrameUpdate(dt, frame_done);
        }, frame_done);
        
        
        {
            PHX_PROFILE_SCOPE_N("Frame Render");
            s_app->FrameRender(frame_done);
        }

        {
            PHX_PROFILE_SCOPE_N("Frame Wait");
            Jobs::Wait(frame_done);
        }

        Memory::EndFrame();
        
        s_frame_idx ^= 1;
        s_frame_count++;

        if (s_frame_count >= s_max_frames)
            RequestExit();
    }
}

void phx::Runtime::Shutdown() 
{
    PHX_PROFILE_SCOPE
    PHX_LOG_INFO(Log::Channels::Engine, "Shutting down PhxEngine");

    IO::Shutdown();
    Jobs::Wait();

    s_app->OnShutdown();

    // Viewport teardown happens inside rhi::Shutdown() — it's owned by the
    // context, not a separate resource the app destroys.
    if (!s_headless)
        phx::rhi::Shutdown();

    if (s_window.IsValid())
    {
        phx::platform::DestroyOSWindow(s_window);
    }
    
    CoreSystems::Shutdown();
}

void phx::Runtime::RequestExit()
{
    s_running = false;
}

bool phx::Runtime::IsHeadless()
{
    return s_headless;
}
