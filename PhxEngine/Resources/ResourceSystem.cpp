#include "ResourceSystem.h"

#include "Resource.h"

#include <string>
#include <mutex>
#include <unordered_map>

using namespace phx;
using namespace phx::resources;

namespace
{
    std::mutex g_cache_mutex;
    std::unordered_map<std::string, Resource*> g_cache;
}

FindResult phx::resources::FindOrCreate(StringHash type_id, const char* virtual_path, Resource* (*create_fn)())
{
    std::scoped_lock _(g_cache_mutex);
    auto [itr, inserted] = g_cache.try_emplace(virtual_path);
    if (inserted)
    {
        itr->second = create_fn();
    }

    return FindResult{
        .is_new = inserted,
        .resource = itr->second,
    };
}

void phx::resources::Forget(const char* path) 
{
    std::scoped_lock _(g_cache_mutex);
    
    auto itr = g_cache.find(path);
    if (itr != g_cache.end())
        g_cache.erase(itr);
};