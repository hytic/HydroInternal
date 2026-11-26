#pragma once
#include <string>
#include <vector>

namespace game
{
    struct ItemEntry
    {
        std::string name;
        std::string lower;   // lowercase copy for filtering
        void*       cls;     // SDK::UClass*
    };

    bool InstallHooks();
    void RemoveHooks();

    // Called from the menu; the actual work is queued and runs on the game thread.
    void RequestItemScan();
    void RequestSpawn(void* cls, int count);
    void RequestCoins(int amount);   // spawns a coin pile worth `amount`

    // Moves a freshly scanned list into `out` if one is ready. Returns true if it did.
    bool TakeItemList(std::vector<ItemEntry>& out);

    std::string StatusText();
}
