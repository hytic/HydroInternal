#pragma once

namespace hooks
{
    bool Init();       // hooks DXGI Present/ResizeBuffers + game WndProc
    void Shutdown();
}

namespace menu
{
    void Draw();
}
