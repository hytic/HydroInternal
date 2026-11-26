#pragma once
#include <atomic>

// Shared settings. Written by the menu (render thread), read by game.cpp (game thread).
// Plain floats/bools are fine here - worst case a value is one frame stale.
struct Settings
{
    bool  menuOpen      = true;

    // Player
    bool  speedHack     = false;  float walkSpeed    = 1500.f;
    bool  jumpHack      = false;  float jumpZ        = 1200.f;
    bool  gravityHack   = false;  float gravityScale = 0.35f;
    bool  fly           = false;
    bool  noclip        = false;  float flySpeed     = 1500.f;

    // Visuals
    bool  fovHack       = false;  float fov          = 100.f;

    // World
    bool  timeHack      = false;  float timeDilation = 2.f;

    // Spawner
    float spawnDistance = 250.f;
    int   spawnCount    = 1;
};

inline Settings g_S;
inline std::atomic<bool> g_Unload{ false };
inline std::atomic<unsigned long long> g_Frame{ 0 };   // bumped every Present
