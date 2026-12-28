#pragma once

#include <PhxEngine/Core/StringHash.h>

#include "IResourceLoader.h"

#include <memory>

namespace phx::resources
{
    void RegisterLoader(StringHash resource_id, std::unique_ptr<IResourceLoader>&& loader);
    
    template<ResourceLoaderType T>
    void RegisterLoader(StringHash resource_id)
    {
        RegisterLoader(resource_id, std::make_unique<T>());
    }
}