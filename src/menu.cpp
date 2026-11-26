#include "hooks.h"
#include "game.h"
#include "globals.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>
#include "imgui.h"

namespace
{
    std::vector<game::ItemEntry> items;
    std::vector<int> filtered;
    char filterBuf[128] = "";
    std::string lastFilter = "\x01";
    int  selected = -1;          // index into items
    bool requestedOnce = false;

    void RebuildFilter()
    {
        std::string f = filterBuf;
        std::transform(f.begin(), f.end(), f.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        filtered.clear();
        for (int i = 0; i < (int)items.size(); i++)
            if (f.empty() || items[i].lower.find(f) != std::string::npos)
                filtered.push_back(i);
        lastFilter = filterBuf;
    }

    void PlayerTab()
    {
        ImGui::Checkbox("Speed", &g_S.speedHack);
        ImGui::SameLine(140); ImGui::SliderFloat("##walk", &g_S.walkSpeed, 300.f, 6000.f, "%.0f");

        ImGui::Checkbox("Jump height", &g_S.jumpHack);
        ImGui::SameLine(140); ImGui::SliderFloat("##jump", &g_S.jumpZ, 300.f, 5000.f, "%.0f");

        ImGui::Checkbox("Low gravity", &g_S.gravityHack);
        ImGui::SameLine(140); ImGui::SliderFloat("##grav", &g_S.gravityScale, 0.f, 2.f, "%.2f");

        ImGui::Separator();
        ImGui::Checkbox("Fly", &g_S.fly);
        ImGui::SameLine(); ImGui::Checkbox("Noclip", &g_S.noclip);
        ImGui::SliderFloat("Fly speed", &g_S.flySpeed, 300.f, 8000.f, "%.0f");
        ImGui::TextDisabled("Fly: SPACE up, LEFT CTRL down");
    }

    void VisualsTab()
    {
        ImGui::Checkbox("Custom FOV", &g_S.fovHack);
        ImGui::SliderFloat("FOV", &g_S.fov, 60.f, 150.f, "%.0f");
    }

    void WorldTab()
    {
        ImGui::Checkbox("Time dilation", &g_S.timeHack);
        ImGui::SliderFloat("Speed", &g_S.timeDilation, 0.1f, 10.f, "%.1fx");
        ImGui::TextDisabled("Speeds up the whole game (machines, processing, etc).");
    }

    void MoneyTab()
    {
        static int custom = 50000;
        ImGui::TextWrapped("Hydroneer money is physical coins. This spawns a coin pile in front of you - pick it up or drop it in your wallet like normal.");
        ImGui::Spacing();
        if (ImGui::Button("+$1,000"))     game::RequestCoins(1000);      ImGui::SameLine();
        if (ImGui::Button("+$10,000"))    game::RequestCoins(10000);     ImGui::SameLine();
        if (ImGui::Button("+$100,000"))   game::RequestCoins(100000);    ImGui::SameLine();
        if (ImGui::Button("+$1,000,000")) game::RequestCoins(1000000);
        ImGui::Spacing();
        ImGui::InputInt("Amount", &custom, 1000, 10000);
        if (custom < 1) custom = 1;
        if (ImGui::Button("Spawn custom amount")) game::RequestCoins(custom);
    }

    void SpawnerTab()
    {
        if (!requestedOnce) { game::RequestItemScan(); requestedOnce = true; }

        if (game::TakeItemList(items)) { selected = -1; lastFilter = "\x01"; }

        if (ImGui::Button("Refresh")) game::RequestItemScan();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "search (e.g. ore, bar, pan, shovel)", filterBuf, sizeof(filterBuf));
        if (lastFilter != filterBuf) RebuildFilter();

        ImGui::Text("%d / %d classes", (int)filtered.size(), (int)items.size());

        if (ImGui::BeginListBox("##items", ImVec2(-1, 260)))
        {
            ImGuiListClipper clip;
            clip.Begin((int)filtered.size());
            while (clip.Step())
                for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++)
                {
                    int idx = filtered[r];
                    ImGui::PushID(idx);
                    if (ImGui::Selectable(items[idx].name.c_str(), selected == idx)) selected = idx;
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0))
                        game::RequestSpawn(items[idx].cls, g_S.spawnCount);
                    ImGui::PopID();
                }
            ImGui::EndListBox();
        }

        ImGui::SliderInt("Count", &g_S.spawnCount, 1, 50);
        ImGui::SliderFloat("Distance", &g_S.spawnDistance, 100.f, 1500.f, "%.0f");

        ImGui::BeginDisabled(selected < 0 || selected >= (int)items.size());
        if (ImGui::Button("Spawn", ImVec2(-1, 0)))
            game::RequestSpawn(items[selected].cls, g_S.spawnCount);
        ImGui::EndDisabled();
        ImGui::TextDisabled("Double-click an entry to spawn it. Spawns where you're looking.");
    }
}

namespace menu
{
    void Draw()
    {
        ImGui::SetNextWindowSize(ImVec2(480, 520), ImGuiCond_FirstUseEver);
        ImGui::Begin("Hydroneer Internal  [INSERT] toggle  [END] unload", nullptr, ImGuiWindowFlags_NoCollapse);

        if (ImGui::BeginTabBar("tabs"))
        {
            if (ImGui::BeginTabItem("Player"))  { PlayerTab();  ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Visuals")) { VisualsTab(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Money"))   { MoneyTab();   ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("World"))   { WorldTab();   ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Spawner")) { SpawnerTab(); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }

        ImGui::Separator();
        ImGui::TextDisabled("%s", game::StatusText().c_str());
        ImGui::End();
    }
}
