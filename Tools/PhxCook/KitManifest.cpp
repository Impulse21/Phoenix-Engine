#include "KitManifest.h"
#include "JsonRead.h"

#include <format>
#include <unordered_set>

using namespace phx;
using namespace phx::cook;

bool phx::cook::ParseKitManifest(const char* path, KitManifest& out)
{
    out = {};

    JsonErrors errors(path);
    Json root;
    if (!LoadJsonFile(path, errors, root))
        return false;

    if (!CheckHeader(root, "phx.kit", kKitManifestVersion, errors))
        return false;

    ReadString(root, "name", "", errors, out.name);
    ReadString(root, "glb",  "", errors, out.glb);

    if (const Json* pieces = FindArray(root, "pieces", "", errors))
    {
        if (pieces->empty())
            errors.Add("pieces", "is empty; a kit needs at least one piece");

        // Piece names are the keys of the kit table, so they must be unique.
        std::unordered_set<std::string> seen;
        out.pieces.reserve(pieces->size());

        for (size_t i = 0; i < pieces->size(); ++i)
        {
            const Json& item = (*pieces)[i];
            std::string where = std::format("pieces[{}]", i);

            if (!item.is_object())
            {
                errors.Add(where, std::format("expected an object, got {}", item.type_name()));
                continue;
            }

            KitPiece& piece = out.pieces.emplace_back();
            if (ReadString(item, "piece", where, errors, piece.name))
            {
                where = std::format("pieces[{}] '{}'", i, piece.name);

                if (piece.name.empty())
                    errors.Add(where, "piece name is empty");
                else if (!seen.insert(piece.name).second)
                    errors.Add(where, "duplicate piece name");
            }

            ReadFloats     (item, "bbox_min",  where, 3, errors, piece.bbox_min);
            ReadFloats     (item, "bbox_max",  where, 3, errors, piece.bbox_max);
            ReadU32        (item, "tris",      where,    errors, piece.tris);
            ReadStringArray(item, "materials", where,    errors, piece.materials);
        }
    }

    return errors.Count() == 0;
}
