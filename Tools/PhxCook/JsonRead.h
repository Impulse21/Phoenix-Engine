#pragma once

// Shared helpers for the cook's JSON parsers (KitManifest.cpp, LevelFile.cpp).
// Include this only from .cpp files: it pulls in nlohmann/json, and the parsed
// structs in KitManifest.h and LevelFile.h are kept free of JSON types.

#include <PhxEngine/Core/PhxDefines.h>

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace phx::cook
{
    using Json = nlohmann::json;

    class JsonErrors
    {
    public:
        explicit JsonErrors(const char* file) : m_file(file) {}

        void Add(std::string_view where, std::string_view message);
        u32  Count() const { return m_count; }

    private:
        const char* m_file;
        u32         m_count = 0;
    };

    std::string Join(std::string_view where, std::string_view key);

    bool LoadJsonFile(const char* path, JsonErrors& errors, Json& out);

    // -- Checks json resource header fields for expected values. Returns false if invalid header.
    bool CheckHeader(const Json& root, const char* expected_format, u32 expected_version, JsonErrors& errors);

    bool ReadString     (const Json& obj, const char* key, std::string_view where, JsonErrors& errors, std::string& out);
    bool ReadU32        (const Json& obj, const char* key, std::string_view where, JsonErrors& errors, u32& out);
    bool ReadBool       (const Json& obj, const char* key, std::string_view where, JsonErrors& errors, bool& out);
    bool ReadFloats     (const Json& obj, const char* key, std::string_view where, u32 count, JsonErrors& errors, float* out);
    bool ReadStringArray(const Json& obj, const char* key, std::string_view where, JsonErrors& errors, std::vector<std::string>& out);

    const Json* FindObject(const Json& obj, const char* key, std::string_view where, JsonErrors& errors);
    const Json* FindArray (const Json& obj, const char* key, std::string_view where, JsonErrors& errors);

    bool ReadFloatArray(const Json& value, std::string_view where, u32 count, JsonErrors& errors, float* out);
}
