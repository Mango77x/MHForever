#pragma once

// Pictures between two of the game's.
//
// The GS gets 3D from the VU1 already placed on the screen, so there is no matrix to blend. What there is: the packets
// arrive in the same order each time, with the same texture coordinates, and Q is one over the depth. That is enough to
// find each triangle in the picture before, to work out how the camera moved from the scenery that stood still, and to move
// every vertex in space instead of across the screen. Nothing here touches OpenGL.

#include <array>
#include <cstdint>
#include <vector>

namespace ps2_blend
{
    struct Vertex
    {
        float x, y, z; // the console's pixels; depth from 0 (far) to 1
        uint8_t rgba[4];
        float s, t, q;
        float fog;
        float bounds[4]; // sprites: the texels they cover, so that filtering does not reach their neighbours
    };

    // Triangles that arrived together: a packet of the VU1's, or one primitive of 2D.
    struct Packet
    {
        uint32_t first = 0, count = 0; // vertices, three to a triangle
        uint32_t texture = 0;
        uint32_t kind = 0; // only the same kind can be the same thing
        bool solid = false;       // 3D
        bool perspective = false; // and Q is one over its depth
    };

    struct Frame
    {
        std::vector<Vertex> vertices;
        std::vector<Packet> packets;
        void clear()
        {
            vertices.clear();
            packets.clear();
        }
    };

    enum How : uint32_t
    {
        Still = 0,    // as it is
        Straight = 1, // across the screen
        InSpace = 2,  // by its depth
    };

    // Where a vertex was in the picture before.
    struct Before
    {
        float x, y, z, q;
        uint8_t rgba[4];
        float fog;
        float how;
    };

    struct Report
    {
        const char *cut = nullptr; // why the two are not to be blended, or null
        float matched = 0.0f;      // of the 3D triangles
        bool camera = false;
        float cameraAgrees = 0.0f; // of what was asked, by size, how much moved just as the camera says
        uint32_t followed = 0;     // triangles with no partner, moved with the camera
        uint32_t still = 0;        // and those left where they are
    };

    class Matcher
    {
    public:
        // Fills `before` with one entry per vertex of `newer`.
        Report match(const Frame &older, const Frame &newer, std::vector<Before> &before);

    private:
        struct Group
        {
            uint64_t key = 0;
            uint32_t newer = 0;
            std::vector<uint32_t> packets; // of the older frame, in order
            uint32_t cursor = 0;
        };
        struct Doubt
        {
            uint32_t newer = 0;           // its first vertex
            uint32_t first = 0, last = 0; // of m_could
            bool hasAnother = false, settled = false;
        };
        uint32_t keepWhole(const Frame &older, const Frame &newer, std::vector<Before> &before);
        struct Corner
        {
            uint64_t key;         // where it is now, or 0
            uint32_t doubts, was; // lists in m_links
        };
        struct Link
        {
            uint32_t what, next;
        };
        std::vector<Corner> m_corners;
        std::vector<Link> m_links;
        struct Expected
        {
            float x, y, q;
        };
        std::vector<Expected> m_expected; // of each vertex of the newer frame, had it stood still
        std::vector<Doubt> m_doubts;    // triangles whose partner was let go, or that are only where they should be
        std::vector<uint32_t> m_could;  // what they could have been: the older picture's first vertices
        std::vector<int32_t> m_chosen;  // for each triangle of the newer frame, the older one's first vertex, when sure
        std::vector<int32_t> m_partner; // for each packet of the newer frame
        std::vector<uint8_t> m_taken;   // of the older frame's
    };
}
