// Everything that touches the Unreal SDK lives in this file.
// Game-state work runs on the GAME thread (from a ProcessEvent hook), never the render thread,
// because spawning actors / calling UFunctions from the render thread will crash UE.

#include "game.h"
#include "globals.h"

#include <Windows.h>
#include <TlHelp32.h>
#include <algorithm>
#include <cctype>
#include <functional>
#include <mutex>

#include <MinHook.h>
#include "SDK.hpp"   // Dumper-7 output, see README

using namespace SDK;

namespace
{
    using ProcessEvent_t = void(__fastcall*)(const UObject*, UFunction*, void*);
    ProcessEvent_t oProcessEvent = nullptr;
    void*          peTarget      = nullptr;

    DWORD gameThreadId = 0;
    thread_local bool inWork = false;
    unsigned long long lastFrame = 0;

    // We only do game work inside BP_GameController_C::ReceiveTick (the player controller's
    // per-frame tick) - a well-defined point in the frame, never mid-load or mid-GC.
    UFunction* tickFn = nullptr;
    unsigned long long lastResolveFrame = 0;

    std::mutex qMtx;
    std::vector<std::function<void()>> taskQueue;

    std::mutex itemMtx;
    std::vector<game::ItemEntry> pendingItems;
    bool itemsReady = false;

    std::mutex statusMtx;
    std::string status = "waiting for game thread...";

    void Enqueue(std::function<void()> fn) { std::lock_guard l(qMtx); taskQueue.push_back(std::move(fn)); }

    // ---------------------------------------------------------------- log file (next to the DLL)
    std::mutex logMtx;
    FILE* logFile = nullptr;

    void OpenLog()
    {
        wchar_t path[MAX_PATH]{};
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&OpenLog), &self);
        GetModuleFileNameW(self, path, MAX_PATH);
        std::wstring p = path;
        p = p.substr(0, p.find_last_of(L"\\/") + 1) + L"HydroInternal.log";
        _wfopen_s(&logFile, p.c_str(), L"w");
    }

    void Log(const std::string& msg)
    {
        std::lock_guard l(logMtx);
        if (!logFile) return;
        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(logFile, "[%02d:%02d:%02d.%03d] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, msg.c_str());
        fflush(logFile);   // flush every line so it survives a crash
    }

    void SetStatus(const std::string& s)
    {
        bool changed;
        { std::lock_guard l(statusMtx); changed = (status != s); status = s; }
        if (changed) Log("status: " + s);
    }

    // Logs whenever any feature toggle/value changes, so a crash log shows what was active.
    std::string lastSettingsLine;
    void LogSettingsIfChanged()
    {
        char buf[512];
        snprintf(buf, sizeof(buf),
            "settings: menu=%d speed=%d(%.0f) jump=%d(%.0f) grav=%d(%.2f) fly=%d noclip=%d flySpeed=%.0f fov=%d(%.0f) time=%d(%.1f)",
            g_S.menuOpen, g_S.speedHack, g_S.walkSpeed, g_S.jumpHack, g_S.jumpZ, g_S.gravityHack, g_S.gravityScale,
            g_S.fly, g_S.noclip, g_S.flySpeed, g_S.fovHack, g_S.fov, g_S.timeHack, g_S.timeDilation);
        if (lastSettingsLine != buf) { lastSettingsLine = buf; Log(buf); }
    }

    // ---------------------------------------------------------------- helpers

    // UE's game thread is the process main thread = the oldest thread.
    DWORD FindMainThreadId()
    {
        const DWORD pid = GetCurrentProcessId();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;

        THREADENTRY32 te{ sizeof(te) };
        ULONGLONG best = ~0ull; DWORD bestId = 0;
        if (Thread32First(snap, &te))
        {
            do
            {
                if (te.th32OwnerProcessID != pid) continue;
                HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
                if (!h) continue;
                FILETIME c, e, k, u;
                if (GetThreadTimes(h, &c, &e, &k, &u))
                {
                    ULONGLONG t = (ULONGLONG(c.dwHighDateTime) << 32) | c.dwLowDateTime;
                    if (t < best) { best = t; bestId = te.th32ThreadID; }
                }
                CloseHandle(h);
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
        return bestId;
    }

    FVector Vec(float x, float y, float z) { FVector v{}; v.X = x; v.Y = y; v.Z = z; return v; }

    bool IsChildOf(const UStruct* s, const UStruct* base)
    {
        for (; s; s = s->SuperStruct) if (s == base) return true;
        return false;
    }

    bool IsLiveObject(const void* p)
    {
        for (int i = 0; i < UObject::GObjects->Num(); i++)
            if (UObject::GObjects->GetByIndex(i) == p) return true;
        return false;
    }

    APlayerController* GetPC()
    {
        UWorld* w = UWorld::GetWorld();
        if (!w || !w->OwningGameInstance) return nullptr;
        auto& lp = w->OwningGameInstance->LocalPlayers;
        if (lp.Num() <= 0 || !lp[0]) return nullptr;
        return lp[0]->PlayerController;
    }

    // Run arbitrary work without taking the game down if a pointer is bad.
    // (No C++ objects with destructors allowed in this function because of __try.)
    // Returns the exception code, or 0 on success.
    DWORD SehInvoke(void (*fn)(void*), void* ctx)
    {
        __try { fn(ctx); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return GetExceptionCode(); }
    }

    // ---------------------------------------------------------------- features

    // State used to apply/restore values only on toggle edges, so we don't
    // fight the game (e.g. sprint changing MaxWalkSpeed).
    ACharacter* lastChar = nullptr;
    float defWalk = 600.f, defJump = 420.f, defGravity = 1.f, defFly = 600.f, defFlyBrake = 0.f;
    bool  speedWas = false, jumpWas = false, gravWas = false, flyWas = false, noclipWas = false;
    bool  fovWas = false, timeWas = false, menuWas = false;
    float lastFov = -1.f, lastTime = -1.f;

    void ApplyFeatures()
    {
        APlayerController* pc = GetPC();
        UWorld* world = UWorld::GetWorld();
        if (!pc || !world) { SetStatus("no local player controller (main menu / loading?)"); return; }

        // Mouse cursor for the menu
        if (g_S.menuOpen != menuWas) { pc->bShowMouseCursor = g_S.menuOpen; menuWas = g_S.menuOpen; }

        // FOV - APlayerController::FOV locks the camera manager FOV; 0 unlocks it.
        if (g_S.fovHack && (!fovWas || g_S.fov != lastFov)) { pc->FOV(g_S.fov); lastFov = g_S.fov; }
        else if (!g_S.fovHack && fovWas) { pc->FOV(0.f); lastFov = -1.f; }
        fovWas = g_S.fovHack;

        // Global time dilation (speeds up machines, ore processing, day cycle...)
        if (g_S.timeHack && (!timeWas || g_S.timeDilation != lastTime))
        { UGameplayStatics::SetGlobalTimeDilation(world, g_S.timeDilation); lastTime = g_S.timeDilation; }
        else if (!g_S.timeHack && timeWas) { UGameplayStatics::SetGlobalTimeDilation(world, 1.f); lastTime = -1.f; }
        timeWas = g_S.timeHack;

        ACharacter* ch = pc->Character;
        if (!ch || !ch->CharacterMovement) { SetStatus("player controller found, no character"); return; }
        UCharacterMovementComponent* m = ch->CharacterMovement;

        if (ch != lastChar)   // new character (respawn / level load) -> capture defaults
        {
            lastChar   = ch;
            defWalk    = m->MaxWalkSpeed;
            defJump    = m->JumpZVelocity;
            defGravity = m->GravityScale;
            defFly     = m->MaxFlySpeed;
            defFlyBrake= m->BrakingDecelerationFlying;
            speedWas = jumpWas = gravWas = flyWas = noclipWas = false;
        }

        if (g_S.speedHack) m->MaxWalkSpeed = g_S.walkSpeed; else if (speedWas) m->MaxWalkSpeed = defWalk;
        speedWas = g_S.speedHack;

        if (g_S.jumpHack) m->JumpZVelocity = g_S.jumpZ; else if (jumpWas) m->JumpZVelocity = defJump;
        jumpWas = g_S.jumpHack;

        if (g_S.gravityHack) m->GravityScale = g_S.gravityScale; else if (gravWas) m->GravityScale = defGravity;
        gravWas = g_S.gravityHack;

        const bool flyOn = g_S.fly || g_S.noclip;
        if (flyOn)
        {
            if (m->MovementMode != EMovementMode::MOVE_Flying)
                m->SetMovementMode(EMovementMode::MOVE_Flying, 0);
            m->MaxFlySpeed = g_S.flySpeed;
            m->BrakingDecelerationFlying = 4096.f;   // stop instead of drifting

            if (!g_S.menuOpen && GetForegroundWindow())
            {
                float up = 0.f;
                if (GetAsyncKeyState(VK_SPACE)    & 0x8000) up += 1.f;
                if (GetAsyncKeyState(VK_LCONTROL) & 0x8000) up -= 1.f;
                if (up != 0.f) ch->AddMovementInput(Vec(0, 0, 1), up, true);
            }
        }
        else if (flyWas)
        {
            m->SetMovementMode(EMovementMode::MOVE_Walking, 0);
            m->MaxFlySpeed = defFly;
            m->BrakingDecelerationFlying = defFlyBrake;
        }
        flyWas = flyOn;

        if (g_S.noclip != noclipWas) { ch->SetActorEnableCollision(!g_S.noclip); noclipWas = g_S.noclip; }

        // Only look up the class name when the character changes - avoids calling into
        // the game's FName code every frame.
        static ACharacter* statusChar = nullptr;
        if (ch != statusChar) { statusChar = ch; SetStatus("in game - " + ch->Class->GetName()); }
    }

    void ScanItems()
    {
        std::vector<game::ItemEntry> out;
        // Only real items (resources, tools, buildables, coins) - all derive from BP_ParentItem_C.
        // Spawning arbitrary actors (controllers, managers, the player...) can corrupt the game.
        UClass* actorCls = ABP_ParentItem_C::StaticClass();
        UClass* bpClass  = UBlueprintGeneratedClass::StaticClass();
        if (!actorCls) { SetStatus("item base class not loaded yet - load into a save first"); return; }

        for (int i = 0; i < UObject::GObjects->Num(); i++)
        {
            UObject* o = UObject::GObjects->GetByIndex(i);
            if (!o || !o->Class || !o->IsA(bpClass)) continue;

            UClass* c = static_cast<UClass*>(o);
            if (!IsChildOf(c, actorCls)) continue;

            std::string n = c->GetName();
            if (n.rfind("SKEL_", 0) == 0 || n.rfind("REINST_", 0) == 0) continue;
            if (n.rfind("BP_Parent", 0) == 0) continue;   // abstract base classes, not real items

            std::string lower = n;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
            out.push_back({ std::move(n), std::move(lower), c });
        }
        std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.lower < b.lower; });

        std::lock_guard l(itemMtx);
        pendingItems = std::move(out);
        itemsReady = true;
    }

    void SpawnItem(UClass* cls, int count, float dist)
    {
        if (!IsLiveObject(cls)) { SetStatus("spawn failed: class no longer loaded, hit Refresh"); return; }
        Log("spawning " + std::to_string(count) + "x " + cls->GetName());

        APlayerController* pc = GetPC();
        UWorld* world = UWorld::GetWorld();
        if (!pc || !world || !pc->PlayerCameraManager) return;

        FVector  camLoc = pc->PlayerCameraManager->GetCameraLocation();
        FRotator camRot = pc->PlayerCameraManager->GetCameraRotation();
        FVector  fwd    = UKismetMathLibrary::GetForwardVector(camRot);

        int spawned = 0;
        for (int i = 0; i < count; i++)
        {
            FTransform t{};
            t.Rotation.X = t.Rotation.Y = t.Rotation.Z = 0.f; t.Rotation.W = 1.f;
            t.Translation = Vec(camLoc.X + fwd.X * dist, camLoc.Y + fwd.Y * dist, camLoc.Z + fwd.Z * dist + i * 25.f);
            t.Scale3D = Vec(1, 1, 1);

            AActor* a = UGameplayStatics::BeginDeferredActorSpawnFromClass(
                world, TSubclassOf<AActor>(cls), t,
                ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn, nullptr);
            if (a) { UGameplayStatics::FinishSpawningActor(a, t); spawned++; }
        }
        SetStatus("spawned " + std::to_string(spawned) + "x " + cls->GetName());
    }

    // Hydroneer money = physical BP_Coin_C piles with an Amount. Spawn one with the value we want.
    void SpawnCoins(int amount)
    {
        UClass* coinCls = ABP_Coin_C::StaticClass();
        if (!coinCls) { SetStatus("coin class not loaded yet - sell something once, then retry"); return; }
        Log("spawning coin pile $" + std::to_string(amount));

        APlayerController* pc = GetPC();
        UWorld* world = UWorld::GetWorld();
        if (!pc || !world || !pc->PlayerCameraManager) return;

        FVector camLoc = pc->PlayerCameraManager->GetCameraLocation();
        FVector fwd    = UKismetMathLibrary::GetForwardVector(pc->PlayerCameraManager->GetCameraRotation());
        const float dist = 150.f;

        FTransform t{};
        t.Rotation.W  = 1.f;
        t.Translation = Vec(camLoc.X + fwd.X * dist, camLoc.Y + fwd.Y * dist, camLoc.Z + fwd.Z * dist);
        t.Scale3D     = Vec(1, 1, 1);

        auto* coin = static_cast<ABP_Coin_C*>(UGameplayStatics::BeginDeferredActorSpawnFromClass(
            world, TSubclassOf<AActor>(coinCls), t,
            ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn, nullptr));
        if (!coin) { SetStatus("coin spawn failed"); return; }

        coin->Amount = amount;                       // ExposeOnSpawn value
        UGameplayStatics::FinishSpawningActor(coin, t);
        coin->InitAmount(amount, true);              // updates the label / tracking like the game does
        SetStatus("spawned $" + std::to_string(amount) + " coin pile");
    }

    // ---------------------------------------------------------------- game-thread pump

    void RunTask(void* p) { (*static_cast<std::function<void()>*>(p))(); }
    void RunApply(void*)  { ApplyFeatures(); }

    void LogException(const char* where, DWORD code)
    {
        char buf[128];
        snprintf(buf, sizeof(buf), "EXCEPTION 0x%08lX caught in %s", code, where);
        Log(buf);
    }

    void GameThreadWork()
    {
        std::vector<std::function<void()>> tasks;
        { std::lock_guard l(qMtx); tasks.swap(taskQueue); }
        for (auto& t : tasks)
            if (DWORD code = SehInvoke(RunTask, &t)) LogException("queued task", code);

        LogSettingsIfChanged();
        if (!g_Unload)
            if (DWORD code = SehInvoke(RunApply, nullptr)) LogException("ApplyFeatures", code);
    }

    void ResolveTickFn(void*)
    {
        UClass* pcClass = ABP_GameController_C::StaticClass();
        if (!pcClass) return;
        tickFn = pcClass->GetFunction("BP_GameController_C", "ReceiveTick");
        if (tickFn) Log("found BP_GameController_C::ReceiveTick - game work will run in the player controller tick");
    }

    void __fastcall hkProcessEvent(const UObject* obj, UFunction* fn, void* parms)
    {
        if (!inWork && GetCurrentThreadId() == gameThreadId)
        {
            if (!tickFn)
            {
                // Look it up at most once per frame until the controller class is loaded.
                const unsigned long long f = g_Frame.load();
                if (f != lastResolveFrame)
                {
                    lastResolveFrame = f;
                    inWork = true;
                    if (DWORD code = SehInvoke(ResolveTickFn, nullptr)) LogException("ResolveTickFn", code);
                    inWork = false;
                }
            }
            else if (fn == tickFn)
            {
                const unsigned long long f = g_Frame.load();
                if (f != lastFrame)      // at most once per rendered frame
                {
                    lastFrame = f;
                    inWork = true;
                    GameThreadWork();
                    inWork = false;
                }
            }
        }
        oProcessEvent(obj, fn, parms);
    }
}

namespace game
{
    bool InstallHooks()
    {
        OpenLog();
        Log("HydroInternal loaded");

        gameThreadId = FindMainThreadId();
        Log("game thread id: " + std::to_string(gameThreadId));
        if (!gameThreadId) return false;

        UObject* any = UObject::GObjects->GetByIndex(0);
        if (!any) return false;
        void** vtable = *reinterpret_cast<void***>(any);
        peTarget = vtable[Offsets::ProcessEventIdx];

        if (MH_CreateHook(peTarget, &hkProcessEvent, reinterpret_cast<void**>(&oProcessEvent)) != MH_OK) { Log("ProcessEvent hook: create failed"); return false; }
        const bool ok = MH_EnableHook(peTarget) == MH_OK;
        Log(ok ? "ProcessEvent hook installed" : "ProcessEvent hook: enable failed");
        return ok;
    }

    void RemoveHooks()
    {
        Log("unloading");
        // Turn everything off and give the game thread a few frames to restore defaults.
        g_S.speedHack = g_S.jumpHack = g_S.gravityHack = g_S.fly = g_S.noclip = false;
        g_S.fovHack = g_S.timeHack = false;
        g_S.menuOpen = false;
        Sleep(300);

        if (peTarget) { MH_DisableHook(peTarget); MH_RemoveHook(peTarget); peTarget = nullptr; }
    }

    void RequestItemScan() { Enqueue([] { ScanItems(); }); }

    void RequestSpawn(void* cls, int count)
    {
        const float dist = g_S.spawnDistance;
        Enqueue([cls, count, dist] { SpawnItem(static_cast<UClass*>(cls), count, dist); });
    }

    void RequestCoins(int amount) { Enqueue([amount] { SpawnCoins(amount); }); }

    bool TakeItemList(std::vector<ItemEntry>& out)
    {
        std::lock_guard l(itemMtx);
        if (!itemsReady) return false;
        out = std::move(pendingItems);
        pendingItems.clear();
        itemsReady = false;
        return true;
    }

    std::string StatusText() { std::lock_guard l(statusMtx); return status; }
}
