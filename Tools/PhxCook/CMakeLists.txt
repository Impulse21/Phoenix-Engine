add_executable(PhxCook
    "PhxCook.cpp"
    "AssetCook.cpp"
    "CookFiles.cpp"
    "KitCook.cpp"
    "LevelCook.cpp"
    "JsonRead.cpp"
    "KitManifest.cpp"
    "MaterialCook.cpp"
    "MeshCook.cpp"
    "MeshOptimizer.cpp"
    "ResourceFileBuilder.cpp"
    "TextureCook.cpp"
    "LevelFile.cpp"
    "Importers/GltfImporter.cpp"
)

phx_add_app(PhxCook)

# Lets PhxCook's own headers be included by full path, the same way the engine's
# are: #include <PhxCook/Intermediate/IntermediateAssets.h>
target_include_directories(PhxCook PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")

# cgltf: headers only. Its function bodies are compiled once, in PhxEngine's
# PhxEngine/Core/cgltf_impl.cpp, and PhxCook's calls resolve to that copy
# through the PhxEngine link above. Do not define CGLTF_IMPLEMENTATION here:
# that would give duplicate symbols. If PhxEngine ever stops compiling
# cgltf_impl.cpp, PhxCook will fail to link with undefined cgltf_* symbols.
#
# stb: same as cgltf, compiled once in PhxEngine/Core/stb_impl.cpp. Do not define
# STB_IMAGE_IMPLEMENTATION here.
#
# bc7enc, meshoptimizer: normal static libraries, so nothing to watch out for.
#
# nlohmann/json: header-only. Include it only from the parser .cpp files (via
# JsonRead.h), never from a header, to keep its compile cost contained.
target_link_libraries(PhxCook PRIVATE
    cgltf::cgltf
    stb::stb
    bc7enc::bc7enc
    meshoptimizer
    nlohmann_json::nlohmann_json
)
