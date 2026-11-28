#pragma once

namespace IWXMVM::Types
{
    // A model's shape as its first level of detail has it, for a picture of it (the prop browser's): each surface's
    // triangles (three positions each, in the model's space, and where on its colour map each corner is), and where
    // the game keeps that colour map's texture (as a camo's: none, or something else, till it loads)
    struct ModelMesh
    {
        struct Surface
        {
            std::vector<glm::vec3> positions;
            std::vector<glm::vec2> uvs;
            void* const* texture = nullptr;
        };
        std::vector<Surface> surfaces;
    };
}  // namespace IWXMVM::Types
